// SPDX-License-Identifier: MIT
// Microcode to Metal source. The listing of a program (shader_disassemble) and this output follow the same order.
//
// The program becomes one function body with the registers as local variables. Jumps and loops become `if` and `for`
// where they nest; any other program runs as a loop around a switch over the control-flow index.
#include "shader_msl.h"
#include "ucode.h"
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <functional>
#include <set>

using namespace ucode;

const char *shader_common_source()
{
    static const char source[] =
#include "shader_common.metal.inc"
        ;
    return source;
}

namespace
{
constexpr int export_memory_address = 32, export_memory_last = 37, export_depth = 61, export_position = 62, export_point = 63;
constexpr char letters[] = "xyzw";

std::string text(const char *format, ...) __attribute__((format(printf, 1, 2)));
std::string text(const char *format, ...)
{
    va_list list, copy;
    va_start(list, format);
    va_copy(copy, list);
    std::string s(size_t(vsnprintf(nullptr, 0, format, copy)), 0);
    va_end(copy);
    vsnprintf(s.data(), s.size() + 1, format, list);
    va_end(list);
    return s;
}
std::string number(double v)
{
    std::string s = text("%.9g", v);
    return s + (s.find_first_of(".e") == std::string::npos ? ".0f" : "f");
}
std::string type(size_t width) { return width == 1 ? "float" : text("float%zu", width); }
std::string mask_letters(uint8_t mask)
{
    std::string s;
    for (int i = 0; i < 4; i++) if (mask >> i & 1) s += letters[i];
    return s;
}
std::string dotted(const std::string &swizzle) { return swizzle == "xyzw" ? "" : "." + swizzle; }
bool same_filter(const ShaderTextureUse &t, const Fetch &f)
{
    return t.constant == f.constant && t.mag == f.mag && t.min == f.min && t.mip == f.mip && t.aniso == f.aniso;
}
uint8_t scalar_component(const Source &s) { return uint8_t(1 << s.component[0]); }

// ---- first pass -------------------------------------------------------------------------------------------------------
struct Analysis
{
    ShaderInfo info;
    uint8_t written[64] = {};       // components surely written so far, on every path
    bool straight = true;           // no jump or loop seen yet
    bool sure = false;              // the current instruction runs on every path

    void read(int reg, bool relative, uint8_t components)
    {
        if (!components) return;
        info.registers = std::max(info.registers, relative ? 64 : reg + 1);
        if (!info.pixel) return;
        if (relative) info.interpolators = 0xFFFF;
        else if (reg < 16 && (components & ~written[reg])) info.interpolators |= 1u << reg;
    }
    void write(int reg, bool relative, uint8_t components)
    {
        if (!components) return;
        info.registers = std::max(info.registers, relative ? 64 : reg + 1);
        if (sure && !relative) written[reg] |= components;
    }
    void read(const Source &s, uint8_t components)
    {
        if (!components) return;
        if (s.temporary) return read(s.index, s.relative, components);
        if (s.relative) info.relative_constants = true;
        else info.constants_used[s.index >> 6] |= 1ull << (s.index & 63);
    }
    void problem(const std::string &p) { if (info.problem.empty()) info.problem = p; }

    void alu(const Alu &a)
    {
        for (int s = 0; s < a.vector_sources(); s++)
        {
            uint8_t components = 0;
            for (int i = 0; i < 4; i++) if (a.vector_slots(s) >> i & 1) components |= 1 << a.source[s].component[i];
            read(a.source[s], components);
        }
        if (a.scalar_use() != ScalarUse::none) read(a.scalar_a, scalar_component(a.scalar_a));
        if (a.scalar_use() == ScalarUse::ab) read(a.scalar_b, scalar_component(a.scalar_b));
        info.kills |= info.pixel && (a.vector_kills() || a.scalar_kills());
        if (!a.export_)
        {
            write(a.vector_dest, a.vector_dest_relative, a.vector_mask);
            write(a.scalar_dest, a.scalar_dest_relative, a.scalar_mask);
            return;
        }
        const uint8_t components = a.export_zero ? 15 : a.vector_mask | a.scalar_mask;
        const int target = a.vector_dest;
        if (!components) return;
        if (target >= export_memory_address && target <= export_memory_last)
        {
            info.memory_export = true;
            problem("memory export is not supported: its writes are dropped");
        }
        else if (info.pixel && target < 4) info.colour_exports |= 1u << target;
        else if (info.pixel && target == export_depth) info.exports_depth = true;
        else if (!info.pixel && target < 16) info.interpolators |= 1u << target;
        else if (!info.pixel && target == export_point) info.exports_point_size |= components & 1;
        else if (info.pixel || target != export_position) problem(text("export register %d is not known", target));
    }
    void fetch(const Fetch &f, bool &full_fetch_seen)
    {
        uint8_t components = 0;
        for (int i = 0; i < f.coordinates(); i++) components |= 1 << f.source_component[i];
        if (f.op != f_vertex || !f.mini) read(f.source, f.source_relative, components);
        if (f.writes())
        {
            uint8_t mask = 0;
            for (int i = 0; i < 4; i++) if (f.dest_swizzle[i] != 7) mask |= 1 << i;
            write(f.dest, f.dest_relative, mask);
        }
        if (f.op == f_vertex)
        {
            if (info.pixel) return problem("vertex fetch in a pixel shader");
            if (f.mini && !full_fetch_seen) return problem("mini fetch without a full fetch before it");
            if (f.format == OPEN_FORMAT) info.open_layout = true;
            if (f.mini) return;
            full_fetch_seen = true;
            if (f.format == OPEN_FORMAT) return;                // the streams are known at the draw
            const bool known = std::any_of(info.streams.begin(), info.streams.end(), [&](const ShaderStreamUse &s) { return s.constant == f.constant && s.stride_dwords == f.stride; });
            if (!known) info.streams.push_back({f.constant, f.stride});
        }
        else if (f.samples())
        {
            uint8_t slots = 0;
            for (const ShaderTextureUse &t : info.textures)
            {
                if (t.constant != f.constant) continue;
                if (same_filter(t, f) && t.dimension == f.dimension) return;
                slots = std::max<uint8_t>(slots, t.sampler + 1);
            }
            // The same filters on another dimension share the sampler.
            const auto shared = std::find_if(info.textures.begin(), info.textures.end(), [&](const ShaderTextureUse &t) { return same_filter(t, f); });
            uint8_t slot = shared == info.textures.end() ? slots : shared->sampler;
            if (slot > 3) problem(text("texture %u is read with more than 4 filter combinations", f.constant)), slot = 3;
            info.textures.push_back({f.constant, f.dimension, f.mag, f.min, f.mip, f.aniso, slot});
        }
    }
    void program(const Program &p)
    {
        bool full_fetch_seen = false;
        for (const Control &c : p.control)
        {
            if (c.tests_bool() || ((c.op == Flow::call || c.op == Flow::jump) && !c.unconditional && !c.predicated))
                info.bools_used[c.bool_index >> 5] |= 1u << (c.bool_index & 31);
            if (c.op == Flow::loop_start || c.op == Flow::loop_end) info.loops_used |= 1u << c.loop;
            // A conditional end that is not taken and a loop entered later leave earlier writes sure; new ones are not.
            if (c.op == Flow::loop_start || c.op == Flow::call || c.op == Flow::jump || c.op == Flow::ret) straight = false;
            for (uint32_t i = 0; c.is_exec() && i < c.count; i++)
            {
                const uint32_t *w = p.words + (c.address + i) * 3;
                const bool always = straight && !c.tests_bool() && !c.tests_predicate();
                if (c.is_fetch(i))
                {
                    const Fetch f = decode_fetch(w);
                    sure = always && !f.predicated;
                    fetch(f, full_fetch_seen);
                }
                else
                {
                    const Alu a = decode_alu(w);
                    sure = always && !a.predicated;
                    alu(a);
                }
            }
        }
        info.uses_param_gen_register = info.pixel && info.interpolators;
    }
};

// ---- second pass ------------------------------------------------------------------------------------------------------
class Translator
{
public:
    Translator(const Program &p, const ShaderInfo &i, const ShaderVariant &v) : program(p), info(i), variant(v), pixel(i.pixel)
    {
        for (const Control &c : p.control)
            for (uint32_t n = 0; c.is_exec() && n < c.count; n++)
            {
                const uint32_t *w = p.words + (c.address + n) * 3;
                if (c.is_fetch(n))
                {
                    const Fetch f = decode_fetch(w);
                    indexed |= f.source_relative || f.dest_relative;
                    continue;
                }
                const Alu a = decode_alu(w);
                indexed |= a.vector_dest_relative || a.scalar_dest_relative;
                for (const Source &s : a.source) indexed |= s.temporary && s.relative;
                exports_point |= !pixel && a.export_ && a.vector_dest == export_point;
            }
        interpolators = info.interpolators & variant.interpolators & 0xFFFF;
        param_gen = pixel && variant.param_gen && variant.param_gen_register < 16 && variant.param_gen_register < info.registers;
    }

    std::string run()
    {
        if (can_nest(0, program.control.size())) nested(0, program.control.size());
        else state_machine();
        end_condition();
        return pixel ? pixel_source() : vertex_source();
    }

private:
    const Program &program;
    const ShaderInfo &info;
    const ShaderVariant &variant;
    const bool pixel;
    bool indexed = false;           // registers are addressed through aL: keep them in an array
    bool exports_point = false, param_gen = false;
    uint32_t interpolators = 0;
    std::string code;
    int depth = 1, names = 0, loop_depth = 0;
    bool finished = false;          // everything after an unconditional end is dead
    std::string loop_address = "0"; // name of the current aL
    std::string condition;          // of the open `if` around instructions
    std::string quad_condition;     // of the open `if (quad_any())` around that
    std::string block_condition;    // extra condition of a control block that is not an `if`
    const Fetch *full_fetch = nullptr;
    Fetch last_full{};

    void line(const std::string &s) { code.append(size_t(depth) * 4, ' ').append(s).append("\n"); }
    void open(const std::string &s) { if (!s.empty()) line(s); line("{"), depth++; }
    void close() { depth--, line("}"); }
    bool uses(const char *word) const { return code.find(word) != std::string::npos; }

    // Instructions with the same condition share one `if`.
    void end_inner_condition()
    {
        if (!condition.empty()) close();
        condition.clear();
    }
    void end_condition()
    {
        end_inner_condition();
        if (!quad_condition.empty()) close();
        quad_condition.clear();
    }
    void begin_condition(const std::string &wanted)
    {
        if (condition == wanted && (quad_condition.empty() || quad_condition == wanted)) return;
        if (quad_condition.empty() || quad_condition != wanted) end_condition();
        if (!wanted.empty()) open("if (" + wanted + ")");
        condition = wanted;
    }
    // Screen derivatives need all four pixels of a quad: such fetches run when any of them wants the result, the others with
    // whatever their registers hold (as on the console), and only the writes are under the condition itself.
    void begin_quad(const std::string &wanted)
    {
        end_inner_condition();
        if (quad_condition == wanted) return;
        end_condition();
        if (!wanted.empty()) open("if (quad_any(" + wanted + "))");
        quad_condition = wanted;
    }
    std::string instruction_condition(bool predicated, bool value) const
    {
        const std::string own = predicated ? value ? "p0" : "!p0" : "";
        if (block_condition.empty() || own.empty()) return block_condition + own;
        return block_condition + " && " + own;
    }

    // ---- operands ----
    std::string reg(int index, bool relative) const
    {
        if (relative) return text("r[(%d + ", index) + loop_address + ") & 63]";
        return text(indexed ? "r[%d]" : "r%d", index);
    }
    std::string operand(const Source &s, const std::vector<int> &slots, bool base_a0) const
    {
        std::string t;
        if (s.temporary) t = reg(s.index, s.relative);
        else if (s.relative) t = text("xe_constant(constants, %d + ", s.index) + (base_a0 ? "a0" : loop_address) + ")";
        else t = text("constants[%d]", s.index);
        std::string swizzle;
        for (int slot : slots) swizzle += letters[s.component[slot]];
        t += dotted(swizzle);
        if (s.absolute) t = "abs(" + t + ")";
        return s.negate ? "-" + t : t;
    }
    // Empty: the export goes nowhere.
    std::string destination(const Alu &a, bool scalar) const
    {
        if (!a.export_) return scalar ? reg(a.scalar_dest, a.scalar_dest_relative) : reg(a.vector_dest, a.vector_dest_relative);
        const int target = a.vector_dest;
        if (pixel) return target < 4 ? text("out.colour%d", target) : target == export_depth ? "out.depth" : "";
        if (target < 16) return interpolators >> target & 1 ? text("out.i%d", target) : "";
        return target == export_position ? "out.position" : target == export_point ? "point" : "";
    }

    // ---- arithmetic ----
    // Value of the vector part for the components of `mask`; `width` 1 with several components: the same value in all.
    std::string vector_value(const Alu &a, uint8_t mask, size_t &width)
    {
        std::vector<int> slots;
        for (int i = 0; i < 4; i++) if (mask >> i & 1) slots.push_back(i);
        width = slots.size();
        const auto s = [&](int n, const std::vector<int> &which) { return operand(a.source[n], which, a.base_a0); };
        const auto call = [](const char *function, const std::string &x, const std::string &y) { return std::string(function) + "(" + x + ", " + y + ")"; };
        const auto each = [&](const char *function) { return call(function, s(0, slots), s(1, slots)); };
        const auto choose = [&](const char *test) { return "select(" + s(2, slots) + ", " + s(1, slots) + ", " + s(0, slots) + test + ")"; };
        const auto push = [&](const char *test) { return "xe_setp_push(" + s(0, {0, 3}) + ", " + s(1, {0, 3}) + test + ", p0)"; };
        const auto dot = [&](const char *function, const std::vector<int> &which)
        {
            const std::string x = s(0, which), y = s(1, which);
            return x == y ? call("dot", x, y) : call(function, x, y);     // a square needs no zero rule
        };
        switch (a.vector_op)
        {
        case v_add: return s(0, slots) + " + " + s(1, slots);
        case v_mul: return s(0, slots) == s(1, slots) ? s(0, slots) + " * " + s(1, slots) : each("xe_mul");
        case v_max: return s(0, slots) == s(1, slots) ? s(0, slots) : each("xe_max");      // the usual move
        case v_min: return each("xe_min");
        case v_seq: return each("xe_seq");
        case v_sgt: return each("xe_sgt");
        case v_sge: return each("xe_sge");
        case v_sne: return each("xe_sne");
        case v_frc: return "xe_frc(" + s(0, slots) + ")";
        case v_trunc: return "trunc(" + s(0, slots) + ")";
        case v_floor: return "floor(" + s(0, slots) + ")";
        case v_mad: return "xe_mad(" + s(0, slots) + ", " + s(1, slots) + ", " + s(2, slots) + ")";
        case v_cndeq: return choose(" == 0.0f");
        case v_cndge: return choose(" >= 0.0f");
        case v_cndgt: return choose(" > 0.0f");
        case v_dp4: width = 1; return dot("xe_dp4", {0, 1, 2, 3});
        case v_dp3: width = 1; return dot("xe_dp3", {0, 1, 2});
        case v_dp2add: width = 1; return "xe_dp2(" + s(0, {0, 1}) + ", " + s(1, {0, 1}) + ", " + s(2, {0}) + ")";
        case v_max4: width = 1; return "xe_max4(" + s(0, {0, 1, 2, 3}) + ")";
        case v_cube: return "xe_cube(" + s(0, {2, 3, 0}) + ")" + dotted(mask_letters(mask));
        case v_setp_eq_push: width = 1; return push(" == 0.0f");
        case v_setp_ne_push: width = 1; return push(" != 0.0f");
        case v_setp_gt_push: width = 1; return push(" > 0.0f");
        case v_setp_ge_push: width = 1; return push(" >= 0.0f");
        case v_dst:
        {
            std::string parts;
            for (int i : slots)
            {
                if (!parts.empty()) parts += ", ";
                parts += i == 0 ? "1.0f" : i == 1 ? call("xe_mul", s(0, {1}), s(1, {1})) : i == 2 ? s(0, {2}) : s(1, {3});
            }
            return type(width) + "(" + parts + ")";
        }
        case v_maxa: return each("xe_max");
        default: return "0.0f";
        }
    }
    const char *kill_test(VectorOp op) { return op == v_kill_eq ? " == " : op == v_kill_gt ? " > " : op == v_kill_ge ? " >= " : " != "; }

    std::string scalar_value(const Alu &a)
    {
        const std::string x = a.scalar_use() != ScalarUse::none ? operand(a.scalar_a, {0}, a.base_a0) : "";
        const std::string y = a.scalar_use() == ScalarUse::ab ? operand(a.scalar_b, {0}, a.base_a0) : "";
        const auto test = [&](const char *t) { return "(" + x + t + " ? 1.0f : 0.0f)"; };
        const auto set = [&](const char *t) { return "xe_setp(" + x + t + ", p0)"; };
        switch (a.scalar_op)
        {
        case s_adds: case s_addsc0: case s_addsc1: return x + " + " + y;
        case s_adds_prev: return x + " + ps";
        case s_muls: case s_mulsc0: case s_mulsc1: return x == y ? x + " * " + y : "xe_mul(" + x + ", " + y + ")";
        case s_muls_prev: return "xe_mul(" + x + ", ps)";
        case s_muls_prev2: return "xe_muls_prev2(" + x + ", " + y + ", ps)";
        case s_maxs: case s_maxas: case s_maxasf: return x == y ? x : "xe_max(" + x + ", " + y + ")";
        case s_mins: return "xe_min(" + x + ", " + y + ")";
        case s_seqs: return test(" == 0.0f");
        case s_sgts: return test(" > 0.0f");
        case s_sges: return test(" >= 0.0f");
        case s_snes: return test(" != 0.0f");
        case s_frcs: return "xe_frc(" + x + ")";
        case s_truncs: return "trunc(" + x + ")";
        case s_floors: return "floor(" + x + ")";
        case s_exp: return "exp2(" + x + ")";
        case s_logc: return "max(log2(" + x + "), -FLT_MAX)";
        case s_log: return "log2(" + x + ")";
        case s_rcpc: return "xe_limit(1.0f / " + x + ")";
        case s_rcpf: return "xe_flush(1.0f / " + x + ")";
        case s_rcp: return "1.0f / " + x;
        case s_rsqc: return "xe_limit(xe_rsq(" + x + "))";
        case s_rsqf: return "xe_flush(xe_rsq(" + x + "))";
        case s_rsq: return "xe_rsq(" + x + ")";
        case s_subs: case s_subsc0: case s_subsc1: return x + " - (" + y + ")";
        case s_subs_prev: return x + " - ps";
        case s_setp_eq: return set(" == 0.0f");
        case s_setp_ne: return set(" != 0.0f");
        case s_setp_gt: return set(" > 0.0f");
        case s_setp_ge: return set(" >= 0.0f");
        case s_setp_inv: return "xe_setp_inv(" + x + ", p0)";
        case s_setp_pop: return "xe_setp_pop(" + x + ", p0)";
        case s_setp_rstr: return "xe_setp_rstr(" + x + ", p0)";
        case s_setp_clr: return "FLT_MAX";
        case s_kills_eq: return test(" == 0.0f");
        case s_kills_gt: return test(" > 0.0f");
        case s_kills_ge: return test(" >= 0.0f");
        case s_kills_ne: return test(" != 0.0f");
        case s_kills_one: return test(" == 1.0f");
        case s_sqrt: return "sqrt(" + x + ")";
        case s_sin: return "sin(" + x + ")";
        case s_cos: return "cos(" + x + ")";
        default: return "ps";
        }
    }

    void assign(const std::string &dest, uint8_t mask, const std::string &value, size_t value_width, bool clamp)
    {
        const std::string swizzle = mask_letters(mask);
        std::string v = clamp ? "saturate(" + value + ")" : value;
        if (swizzle.size() > 1 && value_width == 1) v = type(swizzle.size()) + "(" + v + ")";
        line(dest + dotted(swizzle) + " = " + v + ";");
    }

    void alu(const Alu &a)
    {
        const std::string vector_dest = destination(a, false), scalar_dest = destination(a, true);
        uint8_t vector_mask = a.vector_mask, scalar_mask = a.scalar_mask, ones = 0, zeros = 0;
        if (a.export_)
        {
            ones = vector_mask & scalar_mask, zeros = a.export_zero ? ~(vector_mask | scalar_mask) & 15 : 0;
            scalar_mask &= ~ones;
            if (vector_dest.empty()) vector_mask = scalar_mask = ones = zeros = 0;
        }
        // The scalar result is written last.
        vector_mask &= ~(a.export_ ? ones : a.vector_dest == a.scalar_dest && a.vector_dest_relative == a.scalar_dest_relative ? scalar_mask : 0);

        const bool vector_kills = a.vector_kills() && (pixel || vector_mask), sets_p0 = a.vector_sets_predicate() || a.scalar_sets_predicate();
        const bool vector_part = vector_mask || vector_kills || a.vector_sets_predicate();
        const bool scalar_part = a.scalar_op != s_retain_prev;
        if (!vector_part && !scalar_part && !scalar_mask && !ones && !zeros && a.vector_op != v_maxa) return;
        begin_condition(instruction_condition(a.predicated, a.condition));

        // Both parts read the registers from before the instruction: keep results aside when more than one is written.
        const bool vector_address = a.vector_op == v_maxa, scalar_address = a.scalar_op == s_maxas || a.scalar_op == s_maxasf;
        const bool aside = (vector_part && (scalar_part || scalar_mask)) || vector_kills || a.vector_sets_predicate() || vector_address || scalar_address;
        size_t width = 1;
        std::string value;
        if (aside) open("");
        if (vector_address) line("int address = xe_address(" + operand(a.source[0], {3}, a.base_a0) + ", 0.5f);");
        if (vector_kills)
        {
            line("bool killed = any(" + operand(a.source[0], {0, 1, 2, 3}, a.base_a0) + kill_test(a.vector_op) + operand(a.source[1], {0, 1, 2, 3}, a.base_a0) + ");");
            value = "float(killed)";
        }
        else if (vector_part) value = vector_value(a, vector_mask, width);
        if (aside && vector_part && !vector_kills) line(type(width) + " v = " + value + ";"), value = "v";
        if (scalar_address) line(std::string(vector_address ? "" : "int ") + "address = xe_address(" + operand(a.scalar_a, {0}, a.base_a0) + (a.scalar_op == s_maxas ? ", 0.5f);" : ", 0.0f);"));
        if (scalar_part) line("ps = " + scalar_value(a) + ";");
        if (a.scalar_op == s_setp_clr) line("p0 = false;");

        if (vector_mask) assign(vector_dest, vector_mask, value, width, a.vector_clamp);
        if (scalar_mask) assign(scalar_dest, scalar_mask, "ps", 1, a.scalar_clamp);
        if (ones) assign(vector_dest, ones, "1.0f", 1, false);
        if (zeros) assign(vector_dest, zeros, "0.0f", 1, false);
        if (vector_address || scalar_address) line("a0 = address;");
        if (pixel && vector_kills) line("if (killed) discard_fragment();");
        if (pixel && a.scalar_kills()) line("if (ps != 0.0f) discard_fragment();");
        if (aside) close();
        if (sets_p0) end_condition();
    }

    // ---- fetches ----
    // `available`: components the value has; the others are 0.
    void assign_fetched(const Fetch &f, const std::string &value, int available)
    {
        const std::string dest = reg(f.dest, f.dest_relative);
        uint8_t from_value = 0, ones = 0, zeros = 0;
        std::string swizzle;
        for (int i = 0; i < 4; i++)
        {
            const uint8_t c = f.dest_swizzle[i];
            if (c == 7) continue;
            if (c < available) from_value |= 1 << i, swizzle += letters[c];
            else (c == 5 ? ones : zeros) |= 1 << i;
        }
        if (from_value) line(dest + dotted(mask_letters(from_value)) + " = " + value + dotted(swizzle) + ";");
        if (ones) assign(dest, ones, "1.0f", 1, false);
        if (zeros) assign(dest, zeros, "0.0f", 1, false);
    }

    void vertex_fetch(const Fetch &f)
    {
        if (f.format == OPEN_FORMAT)
        {
            if (!f.mini) line("vertex_base = int(floor(" + reg(f.source, f.source_relative) + "." + letters[f.source_component[0]] + (f.round_index ? " + 0.5f" : "") + "));");
            if (!f.writes()) return;
            open("");
            line(text("float4 v = xe_fetch(memory, copies, streams, rows[%d], vertex_base);", f.offset));
            assign_fetched(f, "v", 4);
            return close();
        }
        if (!f.mini)
        {
            const std::string index = reg(f.source, f.source_relative) + "." + letters[f.source_component[0]];
            // Stride 0: the renderer gives it with the stream, so that one shader serves every layout (disc_shaders.h).
            line("vertex_base = int(floor(" + index + (f.round_index ? " + 0.5f" : "") + ")) * " + (f.stride ? text("%u;", f.stride) : text("int(streams[%u].stride);", f.constant)));
            last_full = f, full_fetch = &last_full;
        }
        const VertexFormat *format = vertex_format(f.format);
        if (!f.writes()) return;
        if (!format || !full_fetch) return assign_fetched(f, "", 0);

        open("");
        line(text("uint4 w = xe_words<%u>(memory, copies, streams[%u], vertex_base + %d);", format->words, full_fetch->constant, f.offset));
        std::string value, words, left, right, scale;
        for (int i = 0; i < 4; i++)
        {
            const auto field = i < format->components ? format->field[i] : format->field[0];
            words += letters[field.word];
            left += (i ? ", " : "") + std::to_string(32 - field.shift - field.size);
            right += (i ? ", " : "") + std::to_string(32 - field.size);
            const double top = f.is_signed && !f.no_zero ? std::exp2(field.size - 1) - 1 : std::exp2(field.size) - 1;
            scale += (i ? ", " : "") + number(1 / top);
        }
        if (format->kind == VertexFormat::whole_float) value = "as_type<float4>(w)";
        else if (format->kind == VertexFormat::half_float) value = text("xe_half(uint4(w.x & 0xFFFF, w.x >> 16, w.y & 0xFFFF, w.y >> 16))");
        else if (format->components == 4 && format->words == 1 && f.format == 6 && !f.is_signed && !f.integer) value = "unpack_unorm4x8_to_float(w.x)";
        else
        {
            value = std::string(f.is_signed ? "xe_signed(w." : "xe_unsigned(w.") + words + ", uint4(" + left + "), uint4(" + right + "))";
            if (!f.integer)
            {
                if (f.is_signed && f.no_zero) value = "(2.0f * " + value + " + 1.0f)";
                value += " * float4(" + scale + ")";
                if (f.is_signed && !f.no_zero) value = "max(" + value + ", -1.0f)";
            }
        }
        if (f.exponent) value = "(" + value + ") * " + number(std::exp2(f.exponent));
        line("float4 v = " + value + ";");
        assign_fetched(f, "v", format->components);
        close();
    }

    std::string coordinates(const Fetch &f) const
    {
        const int n = f.coordinates(), moved = f.dimension == 3 ? 2 : n;      // a cube's third component is the face
        std::string swizzle, offset;
        bool any = false;
        for (int i = 0; i < n; i++) swizzle += letters[f.source_component[i]];
        for (int i = 0; i < moved; i++) offset += (i ? ", " : "") + number(f.texel_offset[i]), any |= f.texel_offset[i] != 0;
        const std::string source = reg(f.source, f.source_relative), size = text("textures[%u].size.", f.constant) + std::string("xyz", size_t(moved));
        if (moved > 1) offset = type(size_t(moved)) + "(" + offset + ")";
        std::string c = source + "." + swizzle.substr(0, size_t(moved));
        if (f.unnormalised && f.dimension != 3) c = (any ? "(" + c + " + " + offset + ")" : c) + " / " + size;
        else if (any) c += " + " + offset + " / " + size;
        return f.dimension == 3 ? "xe_cube_direction(" + c + ", " + source + "." + swizzle[2] + ")" : c;
    }

    void texture_fetch(const Fetch &f)
    {
        const std::string source = reg(f.source, f.source_relative);
        const std::string wanted = instruction_condition(f.predicated, f.condition);
        if (f.op >= f_set_lod)
        {
            begin_condition(wanted);
            std::string swizzle;
            for (int i = 0; i < f.coordinates(); i++) swizzle += letters[f.source_component[i]];
            line(std::string(f.op == f_set_lod ? "register_lod" : f.op == f_set_gradient_h ? "gradient_h" : "gradient_v") + " = " + source + "." + swizzle + ";");
            return;
        }
        if (!f.writes()) return;

        static constexpr const char *shapes[] = {"1d", "2d", "3d", "cube"};
        const char *shape = shapes[f.dimension];
        const auto use = std::find_if(info.textures.begin(), info.textures.end(), [&](const ShaderTextureUse &t) { return same_filter(t, f); });
        const std::string texture = text("textures[%u], %u", f.constant, use == info.textures.end() ? 0 : use->sampler);
        const std::string where = f.op == f_gradients ? "" : coordinates(f);
        const std::string levels = text("textures[%u].lod_bias", f.constant) + (f.lod_bias ? " + " + number(f.lod_bias) : "") + (f.register_lod ? " + register_lod" : "");
        const bool from_registers = f.computed_lod && f.register_gradients;
        bool derivatives = pixel && f.computed_lod && !from_registers;      // of the screen
        std::string value;
        int available = 4;
        switch (f.op)
        {
        case f_texture:
            if (f.dimension == 0) value = "xe_sample_1d(" + texture + ", " + where + ")", derivatives = false;
            else
            {
                value = std::string("xe_sample_") + shape + "(" + texture + ", " + where + ", ";
                // Register gradients are per guest pixel, like the results of getGradients.
                if (from_registers) value += pixel ? "gradient_h / draw.pixel_scale.x, gradient_v / draw.pixel_scale.y, " : "gradient_h, gradient_v, ";
                value += from_registers ? "exp2(" + levels + "))" : (derivatives ? "bias(" : "level(") + levels + "))";
            }
            break;
        case f_border_fraction:
        case f_weights:
        {
            std::string position = f.dimension == 3 ? coordinates_plain_cube(f) : f.dimension == 2 ? where : f.dimension == 1 ? "float3(" + where + ", 0.0f)" : "float3(" + where + ", 0.0f, 0.0f)";
            if (f.op == f_border_fraction)
            {
                value = "xe_border_fraction(" + text("textures[%u], ", f.constant) + position + text(", %u)", f.mag);
                available = 1, derivatives = false;
                break;
            }
            static constexpr const char *axes[] = {"1, 0, 0", "1, 1, 0", "1, 1, 1", "1, 1, 0"};
            derivatives &= f.dimension != 0;
            const std::string lod = derivatives ? std::string("xe_lod_") + shape + "(" + texture + ", " + where + ") + " + levels : levels;
            value = text("xe_weights(textures[%u], ", f.constant) + position + ", float3(" + axes[f.dimension] + "), " + lod + text(", %u, %u)", f.mag, f.mip);
            break;
        }
        case f_computed_lod:
            derivatives = pixel && f.dimension != 0;
            value = derivatives ? std::string("xe_lod_") + shape + "(" + texture + ", " + where + ")" : "0.0f";
            available = 1;
            break;
        case f_gradients:
        {
            derivatives = pixel;
            const std::string s = source + "." + letters[f.source_component[0]], t = source + "." + letters[f.source_component[1]];
            value = pixel ? "float4(dfdx(" + s + "), dfdy(" + s + "), dfdx(" + t + "), dfdy(" + t + ")) * draw.pixel_scale.xyxy" : "float4(0.0f)";
            break;
        }
        }
        if (derivatives) begin_quad(wanted);
        else begin_condition(wanted);
        const std::string name = text("t%d", names++);
        line("float4 " + name + " = " + (available == 1 ? "float4(" + value + ", 0.0f, 0.0f, 0.0f)" : value) + ";");
        begin_condition(wanted);
        assign_fetched(f, name, available);
    }
    // Texel position on a cube's face, for the weights.
    std::string coordinates_plain_cube(const Fetch &f) const
    {
        const std::string source = reg(f.source, f.source_relative) + ".";
        return "float3(" + source + letters[f.source_component[0]] + letters[f.source_component[1]] + " - 1.0f, 0.0f)";
    }

    void fetch(const Fetch &f)
    {
        if (f.op != f_vertex) return texture_fetch(f);
        if (pixel) return;
        begin_condition(instruction_condition(f.predicated, f.condition));
        vertex_fetch(f);
    }

    // ---- control flow ----
    std::string bool_test(const Control &c) const { return text("%sxe_bool(flow, %u)", c.condition ? "" : "!", c.bool_index); }
    std::string test(const Control &c) const { return c.predicated ? c.condition ? "p0" : "!p0" : bool_test(c); }

    void instructions(const Control &c)
    {
        for (uint32_t i = 0; i < c.count; i++)
        {
            const uint32_t *w = program.words + (c.address + i) * 3;
            if (c.is_fetch(i)) fetch(decode_fetch(w));
            else alu(decode_alu(w));
        }
        end_condition();
    }
    void block(const Control &c)
    {
        if (c.tests_bool())
        {
            open("if (" + bool_test(c) + ")");
            instructions(c);
            if (c.ends()) line("return;");
            return close();
        }
        if (c.tests_predicate())
        {
            // The compiler normally repeats the condition on every instruction: then the block needs none of its own.
            bool repeated = true, fetches = false;
            for (uint32_t i = 0; i < c.count; i++)
            {
                const uint32_t *w = program.words + (c.address + i) * 3;
                fetches |= c.is_fetch(i);
                repeated &= bool(w[1] >> (c.is_fetch(i) ? 31 : 28) & 1) && bool((c.is_fetch(i) ? w[2] >> 31 : w[1] >> 27) & 1) == c.condition;
            }
            const std::string p0 = c.condition ? "p0" : "!p0";
            if (!repeated && !(pixel && fetches))
            {
                open("if (" + p0 + ")");
                instructions(c);
                if (c.ends()) line("return;");
                return close();
            }
            // Texture fetches must stay outside of a plain `if`: carry the condition to each instruction.
            const std::string runs = text("runs%d", names++);
            if (!repeated || c.ends()) line("bool " + runs + " = " + p0 + ";");
            if (!repeated) block_condition = runs;
            instructions(c);
            block_condition.clear();
            if (c.ends()) line("if (" + runs + ") return;");
            return;
        }
        instructions(c);
        if (c.ends())
        {
            line("return;");
            finished = depth == 1;
        }
    }

    // Loops and forward jumps that lie inside each other in [begin, end).
    bool can_nest(size_t begin, size_t end) const
    {
        for (size_t i = begin; i < end;)
        {
            const Control &c = program.control[i];
            if (c.op == Flow::loop_start)
            {
                const size_t last = size_t(c.address) - 1;
                if (c.address < i + 2 || last >= end) return false;
                const Control &e = program.control[last];
                if (e.op != Flow::loop_end || e.address != i + 1 || e.loop != c.loop || !can_nest(i + 1, last)) return false;
                i = last + 1;
            }
            else if (c.op == Flow::jump)
            {
                if (c.unconditional || c.address <= i || c.address > end || !can_nest(i + 1, c.address)) return false;
                i = c.address;
            }
            else if (c.op == Flow::call || c.op == Flow::loop_end) return false;
            else i++;
        }
        return true;
    }
    void nested(size_t begin, size_t end)
    {
        for (size_t i = begin; i < end && !finished;)
        {
            const Control &c = program.control[i];
            if (c.op == Flow::loop_start)
            {
                const size_t last = size_t(c.address) - 1;
                const Control &e = program.control[last];
                const std::string outer = loop_address, n = std::to_string(++loop_depth), aL = "aL" + n;
                open("");
                line("const uint loop" + n + text(" = flow.loops[%u];", c.loop));
                line("const int start" + n + " = " + (c.repeat ? outer : "xe_loop_start(loop" + n + ")") + ";");
                open("for (int n" + n + " = 0; n" + n + " < xe_loop_count(loop" + n + "); n" + n + "++)");
                line("const int " + aL + " = xe_loop_address(start" + n + ", loop" + n + ", n" + n + ");");
                loop_address = aL;
                nested(i + 1, last);
                loop_address = outer, loop_depth--;
                if (e.predicated) line(std::string("if (") + (e.condition ? "p0" : "!p0") + ") break;");
                close(), close();
                i = last + 1;
            }
            else if (c.op == Flow::jump)
            {
                open("if (!(" + test(c) + "))");
                nested(i + 1, c.address);
                close();
                i = c.address;
            }
            else
            {
                if (c.is_exec()) block(c);
                i++;
            }
        }
    }

    // Any control flow: one case for each place that is jumped to. The step limit only guards the GPU against a hang.
    void state_machine()
    {
        std::set<uint32_t> targets = {0};
        for (size_t i = 0; i < program.control.size(); i++)
        {
            const Control &c = program.control[i];
            if (c.op == Flow::loop_start || c.op == Flow::loop_end || c.op == Flow::call || c.op == Flow::jump) targets.insert(c.address);
            if (c.op == Flow::call) targets.insert(uint32_t(i) + 1);
        }
        loop_address = "aL";
        line("int aL = 0, pc = 0, loops = 0, calls = 0;");
        line("int outer[4] = {}, start[4] = {}, iteration[4] = {}, back[4] = {};");
        open("for (int step = 0; step < 65536; step++)");
        line("switch (pc)");
        open("");
        const auto go = [](uint32_t target) { return text("{ pc = %u; continue; }", target); };
        for (size_t i = 0; i < program.control.size(); i++)
        {
            const Control &c = program.control[i];
            if (targets.count(uint32_t(i)))
            {
                if (i) close();
                open(text("case %zu:", i));
            }
            const std::string loop = text("flow.loops[%u]", c.loop);
            if (c.is_exec()) block(c);
            else if (c.op == Flow::loop_start)
            {
                line("if (xe_loop_count(" + loop + ") == 0) " + go(c.address));
                line("outer[loops & 3] = aL, iteration[loops & 3] = 0;");
                line("aL = start[loops & 3] = " + (c.repeat ? "aL" : "xe_loop_start(" + loop + ")") + ";");
                line("loops++;");
            }
            else if (c.op == Flow::loop_end)
            {
                open("");
                line("const int l = (loops - 1) & 3;");
                line("const bool again = ++iteration[l] < xe_loop_count(" + loop + ")" + (c.predicated ? c.condition ? " && !p0" : " && p0" : "") + ";");
                line("aL = again ? xe_loop_address(start[l], " + loop + ", iteration[l]) : outer[l];");
                line("if (again) " + go(c.address));
                line("loops = l;");
                close();
            }
            else if (c.op == Flow::jump) line((c.unconditional ? "" : "if (" + test(c) + ") ") + go(c.address));
            else if (c.op == Flow::call)
                line((c.unconditional ? "" : "if (" + test(c) + ") ") + text("{ back[calls++ & 3] = %zu; pc = %u; continue; }", i + 1, c.address));
            else if (c.op == Flow::ret) line("if (calls > 0) { pc = back[--calls & 3]; continue; }");
        }
        close(), close();
        line("return;");
        close();
    }

    // ---- functions around the body ----
    std::string variables() const
    {
        std::string s;
        if (indexed) s += "    float4 r[64] = {};\n";
        else for (int i = 0; i < info.registers; i++) s += text("    float4 r%d = 0;\n", i);
        for (const char *name : {"p0", "a0", "ps", "vertex_base", "register_lod", "gradient_h", "gradient_v"})
        {
            if (!uses(name)) continue;
            const std::string n = name;
            s += "    " + std::string(n == "p0" ? "bool " : n == "a0" || n == "vertex_base" ? "int " : n[0] == 'g' ? "float3 " : "float ") + n + (n == "p0" ? " = false;\n" : " = 0;\n");
        }
        return s;
    }
    std::string interpolator_fields(bool in) const
    {
        std::string s;
        for (int i = 0; i < 16; i++)
        {
            if (!(interpolators >> i & 1)) continue;
            const char *how = !in ? "" : variant.flat >> i & 1 ? ", flat" : variant.centroid ? ", centroid_perspective" : "";
            s += text("    float4 i%d [[user(i%d)%s]];\n", i, i, how);
        }
        return s;
    }

    std::string vertex_source() const
    {
        const std::string rows = info.open_layout ? ", constant XeFetchRow *rows" : "", planes = variant.clip_planes ? ", constant float4 *planes" : "", clip = std::to_string(variant.clip_planes);
        const std::string parameters = "constant float4 *constants, constant XeFlow &flow, constant XeDraw &draw, const device uint *memory,\n"
                                       "    const device uint *copies, constant XeVertexFetch *streams, constant XeTexture *textures" + planes + rows;
        const std::string arguments = std::string("constants, flow, draw, memory, copies, streams, textures") + (variant.clip_planes ? ", planes" : "") + (info.open_layout ? ", rows" : "");
        std::string s = "struct XeVertexOut\n{\n    float4 position [[position, invariant]];\n" + interpolator_fields(false);
        if (info.exports_point_size) s += "    float size [[point_size]];\n";
        if (variant.clip_planes) s += "    float clip [[clip_distance]][" + clip + "];\n";
        s += "};\n\nstatic void xe_vertex_body(uint index, thread XeVertexOut &out, thread float4 &point,\n    " + parameters + ")\n{\n";
        s += variables();
        if (info.registers) s += indexed ? "    r[0].x = float(index);\n" : "    r0.x = float(index);\n";
        s += code + "}\n\n";
        s += "static XeVertexOut xe_vertex_run(uint index,\n    " + parameters + ")\n{\n";
        s += "    XeVertexOut out = {};\n    float4 point = 0;\n    xe_vertex_body(index, out, point, " + arguments + ");\n";
        if (variant.clip_planes) s += "    for (uint i = 0; i < " + clip + "; i++) out.clip[i] = dot(out.position, planes[i]);\n";
        s += "    out.position = xe_position(out.position, draw);\n";
        if (info.exports_point_size) s += "    out.size = point.x * draw.pixel_scale.x;\n";
        if (exports_point) s += "    if (as_type<uint>(point.z) & 0x7FFFFFFF) out.position = NAN;    // the shader dropped the vertex\n";
        s += "    return out;\n}\n\n";
        s += "vertex XeVertexOut xe_vertex(uint id [[vertex_id]],\n    constant float4 *constants [[buffer(0)]], constant XeFlow &flow [[buffer(1)]], constant XeDraw &draw [[buffer(2)]],\n"
             "    const device uint *memory [[buffer(3)]], const device uint *copies [[buffer(4)]], constant XeVertexFetch *streams [[buffer(5)]],\n"
             "    constant XeTexture *textures [[buffer(6)]], const device uint *indices [[buffer(7)]]" + (variant.clip_planes ? planes + " [[buffer(8)]]" : "") + (info.open_layout ? rows + " [[buffer(9)]]" : "") + ")\n{\n";
        if (!variant.rectangle) return s + "    return xe_vertex_run(xe_index(xe_guest_vertex(id, draw), indices, draw), " + arguments + ");\n}\n";

        s += "    XeVertexOut corner[3];\n    for (uint i = 0; i < 3; i++) corner[i] = xe_vertex_run(xe_index(id / 6 * 3 + i, indices, draw), " + arguments + ");\n";
        s += "    // The right angle, its neighbours a and b, and the fourth corner: triangles (right, a, b) and (b, a, fourth).\n"
             "    const uint right = xe_rectangle_corner(corner[0].position, corner[1].position, corner[2].position, draw);\n"
             "    const XeVertexOut a = corner[(right + 1) % 3], b = corner[(right + 2) % 3];\n"
             "    const uint which = id % 6;\n"
             "    if (which == 0) return corner[right];\n"
             "    if (which == 1 || which == 4) return a;\n"
             "    if (which == 2 || which == 3) return b;\n"
             "    XeVertexOut out = a;\n";
        s += "    out.position = a.position + (b.position - corner[right].position);\n";
        for (int i = 0; i < 16; i++) if (interpolators >> i & 1) s += text("    out.i%d = a.i%d + (b.i%d - corner[right].i%d);\n", i, i, i, i);
        if (variant.clip_planes) s += "    for (uint i = 0; i < " + clip + "; i++) out.clip[i] = a.clip[i] + (b.clip[i] - corner[right].clip[i]);\n";
        return s + "    return out;\n}\n";
    }

    std::string pixel_source() const
    {
        const uint32_t targets = info.colour_exports & variant.colour_targets;
        const bool alpha_test = variant.alpha_test && (info.colour_exports & 1), depth = info.exports_depth && variant.depth_target, has_output = targets || depth || alpha_test;
        std::string s = "struct XePixelIn\n{\n    float4 position [[position]];\n" + interpolator_fields(true) + "};\n";
        s += "struct XePixelResult\n{\n    float4 depth;\n";
        for (int i = 0; i < 4; i++) if (info.colour_exports >> i & 1) s += text("    float4 colour%d;\n", i);
        s += "};\n";
        if (has_output)
        {
            s += "struct XePixelOut\n{\n";
            for (int i = 0; i < 4; i++) if (targets >> i & 1) s += text("    float4 colour%d [[color(%d)]];\n", i, i);
            s += std::string(depth ? "    float depth [[depth(any)]];\n" : "") + (alpha_test ? "    uint mask [[sample_mask]];\n" : "") + "};\n";
        }
        s += "\nstatic void xe_pixel_body(XePixelIn in, float4 param_gen, thread XePixelResult &out,\n"
             "    constant float4 *constants, constant XeFlow &flow, constant XeDraw &draw, constant XeTexture *textures)\n{\n" + variables();
        for (int i = 0; i < std::min(info.registers, 16); i++)
        {
            const bool generated = param_gen && variant.param_gen_register == i;
            if (generated || (interpolators >> i & 1)) s += "    " + reg(i, false) + (generated ? " = param_gen;\n" : text(" = in.i%d;\n", i));
        }
        s += code + "}\n\n";
        s += std::string("fragment ") + (has_output ? "XePixelOut" : "void") + " xe_pixel(XePixelIn in [[stage_in]]," + (param_gen ? " bool front [[front_facing]], float2 sprite [[point_coord]]," : "") +
             "\n    constant float4 *constants [[buffer(0)]], constant XeFlow &flow [[buffer(1)]], constant XeDraw &draw [[buffer(2)]],\n"
             "    constant XeTexture *textures [[buffer(6)]])\n{\n    float4 param_gen = 0;\n";
        if (param_gen)
            s += "    param_gen = xe_param_gen(in.position, front, draw);\n"
                 "    if (draw.primitive == 1) param_gen.zw = saturate(sprite);\n";
        s += "    XePixelResult result = {};\n    xe_pixel_body(in, param_gen, result, constants, flow, draw, textures);\n";
        if (alpha_test) s += "    const uint mask = xe_alpha_mask(result.colour0.w, in.position.xy, draw);\n    if (!mask) discard_fragment();\n";
        if (!has_output) return s + "}\n";
        s += "    XePixelOut out;\n";
        for (int i = 0; i < 4; i++) if (targets >> i & 1) s += text("    out.colour%d = xe_colour(result.colour%d, draw.small_float >> %d & 1);\n", i, i, i);
        if (depth) s += "    out.depth = saturate(result.depth.x);\n";
        if (alpha_test) s += "    out.mask = mask;\n";
        return s + "    return out;\n}\n";
    }
};
} // namespace

ShaderInfo shader_analyse(const uint32_t *words, size_t dwords, bool pixel)
{
    Analysis a;
    a.info.pixel = pixel;
    const Program p = decode(words, dwords);
    a.info.problem = p.problem;
    if (!p.problem.empty()) return a.info;
    a.info.valid = true;
    a.program(p);
    return a.info;
}

std::string shader_to_msl(const uint32_t *words, size_t dwords, const ShaderInfo &info, const ShaderVariant &variant)
{
    if (!info.valid) return "";
    const Program p = decode(words, dwords);
    return Translator(p, info, variant).run();
}
