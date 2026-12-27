// SPDX-License-Identifier: MIT
#include "ucode.h"
#include "shader_msl.h"
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <iterator>

namespace ucode
{
namespace
{
uint32_t field(uint32_t word, int low, int bits) { return word >> low & ((1u << bits) - 1); }
bool bit(uint32_t word, int n) { return word >> n & 1; }
int signed_field(uint32_t word, int low, int bits) { return int32_t(word << (32 - low - bits)) >> (32 - bits); }

struct VectorInfo { const char *name; uint8_t sources; };
constexpr VectorInfo vector_info[v_count] = {
    {"add", 2}, {"mul", 2}, {"max", 2}, {"min", 2}, {"seq", 2}, {"sgt", 2}, {"sge", 2}, {"sne", 2}, {"frc", 1}, {"trunc", 1},
    {"floor", 1}, {"mad", 3}, {"cndeq", 3}, {"cndge", 3}, {"cndgt", 3}, {"dp4", 2}, {"dp3", 2}, {"dp2add", 3}, {"cube", 1},
    {"max4", 1}, {"setp_eq_push", 2}, {"setp_ne_push", 2}, {"setp_gt_push", 2}, {"setp_ge_push", 2}, {"kill_eq", 2},
    {"kill_gt", 2}, {"kill_ge", 2}, {"kill_ne", 2}, {"dst", 2}, {"maxa", 2}};

constexpr ScalarUse none = ScalarUse::none, one = ScalarUse::a, two = ScalarUse::ab;
struct ScalarInfo { const char *name; ScalarUse use; };
constexpr ScalarInfo scalar_info[s_count] = {
    {"adds", two}, {"adds_prev", one}, {"muls", two}, {"muls_prev", one}, {"muls_prev2", two}, {"maxs", two}, {"mins", two},
    {"seqs", one}, {"sgts", one}, {"sges", one}, {"snes", one}, {"frcs", one}, {"truncs", one}, {"floors", one}, {"exp", one},
    {"logc", one}, {"log", one}, {"rcpc", one}, {"rcpf", one}, {"rcp", one}, {"rsqc", one}, {"rsqf", one}, {"rsq", one},
    {"maxas", two}, {"maxasf", two}, {"subs", two}, {"subs_prev", one}, {"setp_eq", one}, {"setp_ne", one}, {"setp_gt", one},
    {"setp_ge", one}, {"setp_inv", one}, {"setp_pop", one}, {"setp_clr", none}, {"setp_rstr", one}, {"kills_eq", one},
    {"kills_gt", one}, {"kills_ge", one}, {"kills_ne", one}, {"kills_one", one}, {"sqrt", one}, {nullptr, none}, {"mulsc", two},
    {"mulsc", two}, {"addsc", two}, {"addsc", two}, {"subsc", two}, {"subsc", two}, {"sin", one}, {"cos", one},
    {"retain_prev", none}};

struct FormatEntry { uint8_t code; VertexFormat format; };
constexpr auto bits = VertexFormat::bits;
constexpr auto half_float = VertexFormat::half_float;
constexpr auto whole_float = VertexFormat::whole_float;
constexpr FormatEntry formats[] = {
    {6, {"8_8_8_8", bits, 1, 4, {{0, 0, 8}, {0, 8, 8}, {0, 16, 8}, {0, 24, 8}}}},
    {7, {"2_10_10_10", bits, 1, 4, {{0, 0, 10}, {0, 10, 10}, {0, 20, 10}, {0, 30, 2}}}},
    {16, {"10_11_11", bits, 1, 3, {{0, 0, 11}, {0, 11, 11}, {0, 22, 10}}}},
    {17, {"11_11_10", bits, 1, 3, {{0, 0, 10}, {0, 10, 11}, {0, 21, 11}}}},
    {25, {"16_16", bits, 1, 2, {{0, 0, 16}, {0, 16, 16}}}},
    {26, {"16_16_16_16", bits, 2, 4, {{0, 0, 16}, {0, 16, 16}, {1, 0, 16}, {1, 16, 16}}}},
    {31, {"16_16_FLOAT", half_float, 1, 2, {{0, 0, 16}, {0, 16, 16}}}},
    {32, {"16_16_16_16_FLOAT", half_float, 2, 4, {{0, 0, 16}, {0, 16, 16}, {1, 0, 16}, {1, 16, 16}}}},
    {33, {"32", bits, 1, 1, {{0, 0, 32}}}},
    {34, {"32_32", bits, 2, 2, {{0, 0, 32}, {1, 0, 32}}}},
    {35, {"32_32_32_32", bits, 4, 4, {{0, 0, 32}, {1, 0, 32}, {2, 0, 32}, {3, 0, 32}}}},
    {36, {"32_FLOAT", whole_float, 1, 1, {{0, 0, 32}}}},
    {37, {"32_32_FLOAT", whole_float, 2, 2, {{0, 0, 32}, {1, 0, 32}}}},
    {38, {"32_32_32_32_FLOAT", whole_float, 4, 4, {{0, 0, 32}, {1, 0, 32}, {2, 0, 32}, {3, 0, 32}}}},
    {57, {"32_32_32_FLOAT", whole_float, 3, 3, {{0, 0, 32}, {1, 0, 32}, {2, 0, 32}}}}};

std::string text(const char *format, ...) __attribute__((format(printf, 1, 2)));
std::string text(const char *format, ...)
{
    char buffer[256];
    va_list list;
    va_start(list, format);
    vsnprintf(buffer, sizeof buffer, format, list);
    va_end(list);
    return buffer;
}

Control decode_control(uint32_t low, uint32_t high)
{
    Control c;
    c.op = Flow(field(high, 12, 4));
    c.condition = bit(high, 10);
    if (c.is_exec())
    {
        c.address = field(low, 0, 12), c.count = field(low, 12, 3), c.sequence = field(low, 16, 12);
        c.bool_index = c.tests_bool() ? field(high, 2, 8) : 0;
        return c;
    }
    c.address = field(low, 0, 13);
    switch (c.op)
    {
    case Flow::loop_start: c.repeat = bit(low, 13), c.loop = field(low, 16, 5); break;
    case Flow::loop_end: c.loop = field(low, 16, 5), c.predicated = bit(low, 21); break;
    case Flow::call:
    case Flow::jump: c.unconditional = bit(low, 13), c.predicated = bit(low, 14), c.bool_index = field(high, 2, 8); break;
    case Flow::alloc: c.alloc_type = field(high, 9, 2); break;
    default: break;
    }
    return c;
}

// Empty: fine.
std::string check(const Control &c, const uint32_t *unit, uint32_t i)
{
    if (c.is_fetch(i))
    {
        const Fetch f = decode_fetch(unit);
        if (!fetch_name(f.op)) return text("fetch opcode %u is not defined", f.op);
        if (f.op == f_vertex && f.writes() && f.format != OPEN_FORMAT && !vertex_format(f.format)) return text("vertex format %u is not known", f.format);
        return {};
    }
    const Alu a = decode_alu(unit);
    if (field(unit[2], 24, 5) >= v_count) return text("vector opcode %u is not defined", field(unit[2], 24, 5));
    if (field(unit[0], 26, 6) >= s_count || !name(a.scalar_op)) return text("scalar opcode %u is not defined", field(unit[0], 26, 6));
    return {};
}
} // namespace

const char *name(VectorOp op) { return op < v_count ? vector_info[op].name : nullptr; }
const char *name(ScalarOp op) { return op < s_count ? scalar_info[op].name : nullptr; }
const char *fetch_name(uint32_t op)
{
    switch (op)
    {
    case f_vertex: return "vfetch";
    case f_texture: return "tfetch";
    case f_border_fraction: return "getBCF";
    case f_computed_lod: return "getLOD";
    case f_gradients: return "getGradients";
    case f_weights: return "getWeights";
    case f_set_lod: return "setLOD";
    case f_set_gradient_h: return "setGradientH";
    case f_set_gradient_v: return "setGradientV";
    default: return nullptr;
    }
}
const VertexFormat *vertex_format(uint32_t code)
{
    const auto it = std::find_if(std::begin(formats), std::end(formats), [&](const FormatEntry &e) { return e.code == code; });
    return it == std::end(formats) ? nullptr : &it->format;
}

int Alu::vector_sources() const { return vector_op < v_count ? vector_info[vector_op].sources : 0; }
ScalarUse Alu::scalar_use() const { return scalar_op < s_count ? scalar_info[scalar_op].use : ScalarUse::none; }
uint8_t Alu::vector_slots(int s) const
{
    if (!vector_runs() || s >= vector_sources()) return 0;
    // An export component with both mask bits is the constant 1.
    const uint8_t mask = export_ ? vector_mask & ~scalar_mask : vector_mask;
    if (vector_kills()) return 15;
    if (vector_sets_predicate()) return 9;
    if (vector_op == v_maxa) return mask | (s == 0 ? 8 : 0);
    if (!mask) return 0;
    switch (vector_op)
    {
    case v_dp4: case v_max4: return 15;
    case v_dp3: return 7;
    case v_dp2add: return s == 2 ? 1 : 3;
    case v_cube: return 13;
    case v_dst: return mask & (s == 0 ? 6 : 10);
    default: return mask;
    }
}

int Fetch::coordinates() const
{
    if (op == f_vertex || op == f_set_lod) return 1;
    if (op == f_set_gradient_h || op == f_set_gradient_v) return 3;
    if (op == f_gradients) return 2;
    return std::min(dimension + 1, 3);
}

Alu decode_alu(const uint32_t *w)
{
    Alu a{};
    a.vector_dest = field(w[0], 0, 6), a.vector_dest_relative = bit(w[0], 6);
    const bool absolute_constants = bit(w[0], 7);
    a.scalar_dest = field(w[0], 8, 6), a.scalar_dest_relative = bit(w[0], 14);
    a.export_ = bit(w[0], 15);
    a.vector_mask = field(w[0], 16, 4), a.scalar_mask = field(w[0], 20, 4);
    a.vector_clamp = bit(w[0], 24), a.scalar_clamp = bit(w[0], 25);
    a.scalar_op = ScalarOp(field(w[0], 26, 6)), a.vector_op = VectorOp(field(w[2], 24, 5));
    a.condition = bit(w[1], 27), a.predicated = bit(w[1], 28), a.base_a0 = bit(w[1], 29);
    if (a.export_) a.export_zero = a.scalar_dest_relative, a.vector_dest_relative = a.scalar_dest_relative = false;

    // The first constant operand has its own relative bit, the later ones share the other.
    bool seen_constant = false;
    for (int s = 0; s < 3; s++)
    {
        Source &o = a.source[s];
        const uint32_t reg = field(w[2], 16 - 8 * s, 8), swizzle = field(w[1], 16 - 8 * s, 8);
        o.temporary = bit(w[2], 31 - s), o.negate = bit(w[1], 26 - s);
        if (o.temporary) o.index = reg & 63, o.relative = bit(reg, 6), o.absolute = bit(reg, 7);
        else
        {
            o.index = reg, o.absolute = absolute_constants, o.relative = bit(w[1], seen_constant ? 30 : 31);
            seen_constant = true;
        }
        for (int i = 0; i < 4; i++) o.component[i] = ((swizzle >> 2 * i) + i) & 3;
    }

    const Source &third = a.source[2];
    a.scalar_a = a.scalar_b = third;
    a.scalar_a.component[0] = third.component[3];
    if (a.scalar_op >= s_mulsc0 && a.scalar_op <= s_subsc1)
    {
        // Constant times temporary: the temporary's number is spread over unused fields.
        const bool relative = bit(w[1], !a.source[0].temporary || !a.source[1].temporary ? 30 : 31);
        a.scalar_a.temporary = false, a.scalar_a.index = field(w[2], 0, 8), a.scalar_a.relative = relative;
        a.scalar_a.absolute = a.scalar_b.absolute = absolute_constants;
        a.scalar_b.temporary = true, a.scalar_b.relative = false;
        a.scalar_b.index = (a.scalar_op & 1) | bit(w[2], 29) << 1 | (w[1] & 0x3C);
    }
    return a;
}

Fetch decode_fetch(const uint32_t *w)
{
    Fetch f{};
    f.op = field(w[0], 0, 5);
    f.source = field(w[0], 5, 6), f.source_relative = bit(w[0], 11);
    f.dest = field(w[0], 12, 6), f.dest_relative = bit(w[0], 18);
    for (int i = 0; i < 4; i++)
    {
        f.dest_swizzle[i] = field(w[1], 3 * i, 3);
        if (f.dest_swizzle[i] == 6) f.dest_swizzle[i] = 4;
    }
    f.predicated = bit(w[1], 31), f.condition = bit(w[2], 31);
    if (f.op == f_vertex)
    {
        f.constant = field(w[0], 20, 5) * 3 + field(w[0], 25, 2);
        f.source_component[0] = field(w[0], 30, 2);
        f.is_signed = bit(w[1], 12), f.integer = bit(w[1], 13), f.no_zero = bit(w[1], 14), f.round_index = bit(w[1], 15);
        f.format = field(w[1], 16, 6), f.exponent = signed_field(w[1], 24, 6), f.mini = bit(w[1], 30);
        f.stride = field(w[2], 0, 8), f.offset = signed_field(w[2], 8, 23);
        return f;
    }
    f.constant = field(w[0], 20, 5), f.unnormalised = bit(w[0], 25);
    for (int i = 0; i < 3; i++) f.source_component[i] = field(w[0], 26 + 2 * i, 2), f.texel_offset[i] = signed_field(w[2], 16 + 5 * i, 5) * 0.5f;
    f.mag = field(w[1], 12, 2), f.min = field(w[1], 14, 2), f.mip = field(w[1], 16, 2), f.aniso = field(w[1], 18, 3);
    f.computed_lod = bit(w[1], 28), f.register_lod = bit(w[1], 29);
    f.register_gradients = bit(w[2], 0), f.lod_bias = signed_field(w[2], 2, 7) / 16.0f, f.dimension = field(w[2], 14, 2);
    return f;
}

Program decode(const uint32_t *words, size_t dwords)
{
    Program p;
    p.words = words, p.units = dwords / 3;
    size_t limit = p.units;         // the control part ends where the first instruction block starts
    for (size_t unit = 0; unit < limit; unit++)
    {
        const uint32_t *w = words + unit * 3;
        const Control pair[2] = {decode_control(w[0], w[1] & 0xFFFF), decode_control(w[1] >> 16 | w[2] << 16, w[2] >> 16)};
        for (const Control &c : pair)
        {
            p.control.push_back(c);
            if (!c.is_exec() || !c.count) continue;
            if (c.count > 6 || c.address + c.count > p.units || c.address == 0)
            {
                p.problem = text("control instruction %zu: bad block %u + %u", p.control.size() - 1, c.address, c.count);
                return p;
            }
            limit = std::min<size_t>(limit, c.address);
        }
    }
    for (const Control &c : p.control)
    {
        const bool has_target = c.op == Flow::loop_start || c.op == Flow::loop_end || c.op == Flow::call || c.op == Flow::jump;
        if (has_target && c.address >= p.control.size() + (c.op == Flow::loop_start)) p.problem = text("control target %u is outside the program", c.address);
        for (uint32_t i = 0; c.is_exec() && i < c.count && p.problem.empty(); i++)
            p.problem = check(c, words + (c.address + i) * 3, i);
    }
    if (p.control.empty()) p.problem = "empty program";
    return p;
}

// ---- listing ------------------------------------------------------------------------------------------------------------
namespace
{
constexpr char letters[] = "xyzw01?_";

std::string mask_text(uint8_t mask)
{
    std::string s = ".";
    for (int i = 0; i < 4; i++) s += mask >> i & 1 ? letters[i] : '_';
    return mask == 15 ? "" : s;
}
std::string source_text(const Source &s, int slots, bool base_a0)
{
    std::string t = text("%c%u", s.temporary ? 'r' : 'c', s.index);
    if (s.relative) t = text("%c[%u+%s]", s.temporary ? 'r' : 'c', s.index, s.temporary || !base_a0 ? "aL" : "a0");
    std::string swizzle;
    for (int i = 0; i < slots; i++) swizzle += letters[s.component[i]];
    if (swizzle != "xyzw") t += "." + swizzle;
    if (s.absolute) t = "|" + t + "|";
    return s.negate ? "-" + t : t;
}
std::string dest_text(uint8_t index, bool relative, bool exported, bool pixel)
{
    if (relative) return text("r[%u+aL]", index);
    if (!exported) return text("r%u", index);
    if (index == 32) return "eA";
    if (index > 32 && index <= 37) return text("eM%u", index - 33);
    if (pixel) return index == 61 ? "oDepth" : text("oC%u", index);
    return index == 62 ? "oPos" : index == 63 ? "oPts" : text("o%u", index);
}
std::string alu_text(const Alu &a, bool pixel)
{
    std::string line = a.predicated ? a.condition ? "(p0) " : "(!p0) " : "";
    line += name(a.vector_op) ? name(a.vector_op) : "undefined";
    if (a.vector_clamp) line += "_sat";
    line += " " + dest_text(a.vector_dest, a.vector_dest_relative, a.export_, pixel) + mask_text(a.vector_mask);
    for (int s = 0; s < a.vector_sources(); s++) line += ", " + source_text(a.source[s], 4, a.base_a0);
    if (a.scalar_op != s_retain_prev || a.scalar_mask)
    {
        line += std::string("  + ") + (name(a.scalar_op) ? name(a.scalar_op) : "undefined") + (a.scalar_clamp ? "_sat " : " ");
        line += dest_text(a.export_ ? a.vector_dest : a.scalar_dest, a.scalar_dest_relative, a.export_, pixel) + mask_text(a.scalar_mask);
        if (a.scalar_use() != ScalarUse::none) line += ", " + source_text(a.scalar_a, 1, a.base_a0);
        if (a.scalar_use() == ScalarUse::ab) line += ", " + source_text(a.scalar_b, 1, a.base_a0);
    }
    if (a.export_ && a.export_zero) line += "  (rest 0)";
    return line;
}
std::string fetch_text(const Fetch &f)
{
    std::string line = f.predicated ? f.condition ? "(p0) " : "(!p0) " : "";
    line += fetch_name(f.op) ? fetch_name(f.op) : "undefined";
    if (f.op == f_vertex && f.mini) line += "_mini";
    if (f.op == f_texture) line += f.dimension == 0 ? "1D" : f.dimension == 1 ? "2D" : f.dimension == 2 ? "3D" : "Cube";
    if (f.op < f_set_lod)
    {
        line += " " + dest_text(f.dest, f.dest_relative, false, false) + ".";
        for (uint8_t c : f.dest_swizzle) line += letters[c];
        line += ",";
    }
    line += " " + dest_text(f.source, f.source_relative, false, false) + ".";
    for (int i = 0; i < f.coordinates(); i++) line += letters[f.source_component[i]];
    if (f.op >= f_set_lod) return line;
    if (f.op == f_vertex)
    {
        const VertexFormat *format = vertex_format(f.format);
        line += text(", vf%u, format %u %s", f.constant, f.format, format ? format->name : "?");
        if (format && format->kind == VertexFormat::bits) line += text(" %s %s%s", f.is_signed ? "signed" : "unsigned", f.integer ? "integer" : "normalised", f.is_signed && f.no_zero ? " nozero" : "");
        if (!f.mini) line += text(", stride %u", f.stride);
        line += text(", offset %d", f.offset);
        if (f.exponent) line += text(", exponent %d", f.exponent);
        return line + (f.round_index ? ", rounded" : "");
    }
    line += text(", tf%u", f.constant);
    if (f.unnormalised) line += ", texels";
    if (f.mag != 3 || f.min != 3 || f.mip != 3) line += text(", filter %u %u %u", f.mag, f.min, f.mip);
    if (f.aniso != 7) line += text(", aniso %u", f.aniso);
    if (!f.computed_lod) line += ", no computed lod";
    if (f.register_lod) line += ", + register lod";
    if (f.register_gradients) line += ", register gradients";
    if (f.lod_bias) line += text(", bias %g", f.lod_bias);
    if (f.texel_offset[0] || f.texel_offset[1] || f.texel_offset[2]) line += text(", offset %g %g %g", f.texel_offset[0], f.texel_offset[1], f.texel_offset[2]);
    return line;
}
} // namespace
} // namespace ucode

std::string shader_disassemble(const uint32_t *words, size_t dwords, bool pixel)
{
    using namespace ucode;
    static constexpr const char *names[] = {"nop", "exec", "exec_end", "exec", "exec_end", "exec", "exec_end", "loop", "endloop",
                                            "call", "return", "jump", "alloc", "exec", "exec_end", "vertex_fetches_done"};
    static constexpr const char *allocs[] = {"none", "position", "exports", "memory"};
    const Program p = decode(words, dwords);
    std::string out = pixel ? "pixel shader\n" : "vertex shader\n";
    for (size_t n = 0; n < p.control.size(); n++)
    {
        const Control &c = p.control[n];
        std::string line = text("%3zu  %s", n, names[int(c.op)]);
        const char *not_ = c.condition ? "" : "!";
        if (c.tests_bool()) line += text(" if %sb%u", not_, c.bool_index);
        if (c.tests_predicate()) line += text(" if %sp0", not_);
        if (c.op == Flow::loop_start) line += text(" i%u, skip to %u%s", c.loop, c.address, c.repeat ? ", repeat" : "");
        if (c.op == Flow::loop_end) line += text(" i%u, back to %u", c.loop, c.address) + (c.predicated ? text(", break if %sp0", not_) : "");
        if (c.op == Flow::call || c.op == Flow::jump)
        {
            line += text(" %u", c.address);
            if (!c.unconditional) line += c.predicated ? text(" if %sp0", not_) : text(" if %sb%u", not_, c.bool_index);
        }
        if (c.op == Flow::alloc) line += text(" %s", allocs[c.alloc_type]);
        out += line + "\n";
        for (uint32_t i = 0; c.is_exec() && i < c.count && c.address + i < p.units; i++)
        {
            const uint32_t *w = words + (c.address + i) * 3;
            out += text("  %4u    ", c.address + i) + (c.is_fetch(i) ? fetch_text(decode_fetch(w)) : alu_text(decode_alu(w), pixel)) + "\n";
        }
    }
    return p.problem.empty() ? out : out + "problem: " + p.problem + "\n";
}
