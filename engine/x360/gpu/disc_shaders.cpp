// SPDX-License-Identifier: MIT
#include "disc_shaders.h"
#include "ucode.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace gpu
{
namespace
{
constexpr uint32_t CONTAINER = 0x102A0E00, LATER = 0x102A1100, EFFECT = 0xA3D70101, LATER_EFFECT = 0xA3D70141;
constexpr uint32_t VERTEX = 1, TWO_SHADERS = 0x20;          // bits of a container's first word; the second one only in LATER
constexpr uint32_t MOST_INPUTS = 32;

struct Reader
{
    const uint8_t *data;
    size_t size;
    bool good = true;
    uint32_t word(size_t at)
    {
        if (at > size || size - at < 4) return good = false, 0;
        uint32_t v;
        memcpy(&v, data + at, 4);
        return __builtin_bswap32(v);
    }
    std::string text(size_t at)
    {
        std::string s;
        for (; at < size && data[at]; at++) s += (char)data[at];
        if (at >= size) good = false;
        return s;
    }
};

// Calls `visit` with the first dword of every fetch and arithmetic instruction that can run, if it is a fetch, and its block's number.
template <typename Visit>
void instructions(const std::vector<uint32_t> &code, Visit visit)
{
    const ucode::Program p = ucode::decode(code.data(), code.size());
    std::vector<bool> seen(p.units);
    // Blocks one after another that always run count as one, but not where a jump or a loop may land.
    std::vector<bool> landing(p.control.size() + 1);
    for (const ucode::Control &c : p.control)
        if ((c.op == ucode::Flow::jump || c.op == ucode::Flow::call || c.op == ucode::Flow::loop_start || c.op == ucode::Flow::loop_end) && c.address < landing.size()) landing[c.address] = true;
    size_t block = 0;
    bool plain_before = false;
    for (size_t n = 0; n < p.control.size(); n++)
    {
        const ucode::Control &c = p.control[n];
        const bool plain = c.op == ucode::Flow::exec || c.op == ucode::Flow::exec_end;
        if (!plain || !plain_before || landing[n]) block++;
        plain_before = plain;
        if (c.is_exec())
            for (uint32_t i = 0; i < c.count && c.address + i < p.units; i++)
                if (!seen[c.address + i]) seen[c.address + i] = true, visit((size_t)(c.address + i) * 3, c.is_fetch(i), block);
    }
}
constexpr uint32_t STREAM = 0x07F80000, SOURCE = 0xC0000FE0, HINT = 0x38000000;     // of a vertex fetch's first dword; STREAM with its fixed bit 19
constexpr uint32_t ROUND = 1u << 15, MINI = 1u << 30;                               // of the second
}

bool read_container(const uint8_t *data, size_t size, DiscShader &shader, bool depth_only)
{
    Reader r{data, size};
    const uint32_t magic = r.word(0), head = r.word(4), part = r.word(8);
    const bool later = (magic & ~(VERTEX | TWO_SHADERS)) == LATER;      // compilers from 2006 on: literals may stand before the code
    if (!r.good || (!later && (magic & ~VERTEX) != CONTAINER) || head > size || part > size - head) return false;
    if (depth_only && !(later && magic & TWO_SHADERS)) return false;
    const uint32_t at = r.word(depth_only ? 32 : later ? 24 : 20), before = later ? r.word(at) : 0, bytes = later ? r.word((size_t)at + 4) : part;
    if (!r.good || before % 4 || before > part || bytes > part - before || bytes % 12 || !bytes) return false;
    shader = {};
    shader.pixel = !(magic & VERTEX);
    for (uint32_t i = 0; i < bytes; i += 4) shader.code.push_back(r.word((size_t)head + before + i));
    shader.code = without_rest(std::move(shader.code));
    if (shader.pixel && later && r.word((size_t)at + 8) >> 18 & 1) shader.generated = (int)(r.word((size_t)at + 12) >> 8 & 0xFF);      // SQ_PROGRAM_CNTL, SQ_CONTEXT_MISC
    if (later && !depth_only)                                   // after the inputs; {first of its exports in the list behind, mask, place, usage, index}
    {
        const uint32_t count = r.word((size_t)at + 20) & 31, inputs = shader.pixel ? 0 : r.word((size_t)at + 28), exports = shader.pixel ? 0 : r.word((size_t)at + 32);
        const size_t links = (size_t)at + (shader.pixel ? 32 : 40 + (size_t)inputs * 4);
        for (uint32_t i = 0; r.good && inputs <= MOST_INPUTS && i < count && count <= 16; i++)
        {
            const uint32_t v = r.word(links + i * 4);
            DiscShader::Link link{v >> 4 & 15, v & 15, v >> 8 & 15};
            for (uint32_t e = v >> 16; !shader.pixel && r.good && e < exports; e++)
            {
                const uint32_t unit = r.word(links + (count + (size_t)e) * 4);
                link.units.push_back(unit & 0xFFF);
                if (unit >> 12 & 1) break;                      // its last
            }
            shader.links.push_back(std::move(link));
        }
        if (!r.good) r.good = true, shader.links.clear();       // no such list
    }
    if (shader.generated >= 16) shader.generated = -1;          // no register: the renderer leaves it out too
    if (!shader.pixel)
    {
        const uint32_t count = r.word((size_t)at + 28);
        if (count > MOST_INPUTS) return false;
        for (uint32_t i = 0; i < count; i++)
        {
            const uint32_t v = r.word((size_t)at + (later ? 40 : 44) + i * 4);
            shader.inputs.push_back({v & 0xFFF, v >> 12 & 15, v >> 16 & 15});
        }
    }
    return r.good && (!shader.pixel || ucode::decode(shader.code.data(), shader.code.size()).problem.empty());     // a vertex shader has no formats yet
}

std::vector<EffectPass> read_effect(const uint8_t *data, size_t size, std::string &error)
{
    constexpr uint32_t NO_NAME = 0xFFFFFFFF;
    constexpr size_t BASE = 12;                 // every offset in the file counts from after its first three words
    Reader r{data, size};
    std::vector<EffectPass> passes;
    const bool later = r.word(0) == LATER_EFFECT;          // a compiler of 2006: a technique has one word more
    if (r.word(0) != EFFECT && !later) return error = "not a compiled effect", passes;
    const uint32_t techniques = r.word(0x218), table = r.word(0x20C);
    for (uint32_t t = 0; r.good && t < techniques && t < 256; t++)
    {
        const size_t technique = r.word(BASE + table + t * 4) + BASE;
        const uint32_t count = r.word(technique + 4), first = r.word(technique + (later ? 16 : 12));
        for (uint32_t p = 0; r.good && p < count && p < 64; p++)
        {
            const size_t pass = first + BASE + p * 20, block = r.word(pass + 8);
            EffectPass e{r.text(r.word(technique) + BASE), r.word(pass) == NO_NAME ? "" : r.text(r.word(pass) + (size_t)BASE), {}, {}};
            for (int kind = 0; kind < 2; kind++)
            {
                const size_t at = (size_t)r.word(block + 0x54 + (size_t)kind * 4) + BASE;       // {0, size, container}
                if (!r.good || at + 8 > size || !r.word(at + 4)) continue;                       // no shader of this kind
                if (!read_container(data + at + 8, size - at - 8, kind ? e.pixel : e.vertex)) return error = "a damaged shader in " + e.technique, std::vector<EffectPass>();
            }
            if (!e.vertex.code.empty()) passes.push_back(std::move(e));
        }
    }
    if (!r.good || passes.empty()) error = "a damaged effect", passes.clear();
    return passes;
}

std::vector<DiscShader> find_containers(const uint8_t *data, size_t size)
{
    std::vector<DiscShader> found;
    DiscShader s;
    for (size_t at = 0; at + 24 <= size; at += 4)
    {
        uint32_t v;
        memcpy(&v, data + at, 4);
        if (__builtin_bswap32(v) >> 16 != CONTAINER >> 16) continue;
        for (const bool depth_only : {false, true})
            if (read_container(data + at, size - at, s, depth_only)) found.push_back(s);
    }
    return found;
}

std::vector<uint32_t> without_rest(std::vector<uint32_t> code)
{
    std::vector<bool> used(code.size() / 3);
    size_t first = used.size();                                 // before it: the flow of the program
    instructions(code, [&](size_t at, bool, size_t) { used[at / 3] = true, first = std::min(first, at / 3); });
    for (size_t unit = first; unit < used.size(); unit++) if (!used[unit]) std::fill_n(code.begin() + (ptrdiff_t)unit * 3, 3, 0u);
    return code;
}

std::vector<uint32_t> normal_form(std::vector<uint32_t> code)
{
    const std::vector<uint32_t> before = code;
    uint32_t stream = 0, source = 0, round = 0;
    int strides[96];
    std::fill_n(strides, 96, -1);
    bool same = true;
    struct Place { size_t at, block; };
    std::vector<Place> fetches;
    instructions(before, [&](size_t at, bool fetch, size_t block) {
        const ucode::Fetch f = ucode::decode_fetch(&before[at]);
        if (!fetch || f.op != ucode::f_vertex) return;
        uint32_t *w = &code[at];
        if (!f.mini)
        {
            stream = w[0] & STREAM, source = w[0] & SOURCE, round = w[1] & ROUND;
            if (f.constant >= 96 || (strides[f.constant] >= 0 && strides[f.constant] != f.stride)) same = false;
            else strides[f.constant] = f.stride;
        }
        // A mini fetch counts from the whole one before it. In another block, the index may be another by then: left as it is.
        else if (fetches.empty() || fetches.back().block != block || fetches.back().at + 3 != at) same = false;
        // STREAM's highest bits are the constant's; HINT overlaps none of them.
        w[0] = (w[0] & ~(STREAM | SOURCE | HINT)) | stream | source;
        w[1] = (w[1] & ~(ROUND | MINI)) | round;
        w[2] &= ~0xFFu;
        fetches.push_back({at, block});
    });
    if (!same) return before;
    // Direct3D also orders neighbouring fetches by their place in the vertex. Whole fetches can stand in any order as long as the one
    // that overwrites the index comes last.
    std::sort(fetches.begin(), fetches.end(), [](const Place &a, const Place &b) { return a.at < b.at; });
    for (size_t i = 0, end; i < fetches.size(); i = end)
    {
        const auto alike = [&](size_t a, size_t b) { return !((code[a] ^ code[b]) & (SOURCE | 1u << 18)) && !((code[a + 1] ^ code[b + 1]) & 1u << 31) && !((code[a + 2] ^ code[b + 2]) & 1u << 31); };
        for (end = i + 1; end < fetches.size() && fetches[end].at == fetches[end - 1].at + 3 && fetches[end].block == fetches[i].block && alike(fetches[i].at, fetches[end].at);) end++;
        std::vector<std::array<uint32_t, 3>> run;
        for (size_t k = i; k < end; k++) run.push_back({code[fetches[k].at], code[fetches[k].at + 1], code[fetches[k].at + 2]});
        std::stable_sort(run.begin(), run.end(), [](const auto &a, const auto &b) {
            const auto order = [](const std::array<uint32_t, 3> &w) {
                const ucode::Fetch f = ucode::decode_fetch(w.data());
                return std::array<int, 4>{f.dest == f.source, -f.constant, f.offset, f.dest};
            };
            return order(a) < order(b);
        });
        const auto overwrites = [](const std::array<uint32_t, 3> &w) { const ucode::Fetch f = ucode::decode_fetch(w.data()); return f.dest == f.source; };
        // Several that overwrite the index: the later ones take the address of the first, which only works for one stream.
        for (size_t k = 1; k < run.size(); k++)
        {
            if (!overwrites(run[k - 1])) continue;
            if ((run[k][0] ^ run[k - 1][0]) & STREAM) return before;
            run[k][1] |= MINI;
        }
        for (size_t k = i; k < end; k++) std::copy_n(run[k - i].begin(), 3, code.begin() + (ptrdiff_t)fetches[k].at);
    }
    return code;
}

std::vector<uint32_t> with_layout(const DiscShader &shader, const std::vector<VertexElement> &layout, bool fill)
{
    std::vector<uint32_t> code = shader.code;
    for (const DiscShader::Input &input : shader.inputs)
    {
        const auto e = std::find_if(layout.begin(), layout.end(), [&](const VertexElement &v) { return v.usage == input.usage && v.index == input.index; });
        const bool lacks = e == layout.end();
        if ((lacks && !fill) || (size_t)input.unit * 3 + 3 > code.size() || (!lacks && e->stream > 95)) return {};
        uint32_t *w = &code[(size_t)input.unit * 3];
        if (lacks)
        {
            w[0] = (w[0] & ~STREAM) | 1u << 19 | (95 / 3) << 20 | (95 % 3) << 25;
            for (int i = 0; i < 12; i += 3) if ((w[1] >> i & 7) < 4) w[1] = (w[1] & ~(7u << i)) | 4u << i;
            w[1] = (w[1] & 0xBF000FFF) | 6 << 16, w[2] &= 0x80000000;
            continue;
        }
        const uint32_t constant = 95 - e->stream;               // Direct3D counts down
        w[0] = (w[0] & ~STREAM) | 1u << 19 | (constant / 3) << 20 | (constant % 3) << 25;
        // The type: format, byte order, signed, integer, and where x y z w come from. Streams are read as whole dwords (order 2): a
        // type of 16-bit parts (order 1) then has its halves exchanged.
        const uint32_t halves = (e->type >> 6 & 3) == 1;
        uint32_t swizzle = 0;
        for (int i = 0; i < 4; i++)
        {
            const uint32_t wanted = w[1] >> (3 * i) & 7;
            uint32_t from = wanted < 4 ? e->type >> (10 + 3 * wanted) & 7 : wanted;
            if (from < 4) from ^= halves;
            swizzle |= from << (3 * i);
        }
        w[1] = (w[1] & 0xBF000000) | (e->type & 63) << 16 | (e->type >> 8 & 3) << 12 | swizzle;
        w[2] = (w[2] & 0x80000000) | (e->offset / 4) << 8;
    }
    return normal_form(code);
}

static FetchRow fetch_row(const ucode::Fetch &f)
{
    FetchRow row = {.stream = f.constant, .offset = f.offset, .exponent = std::exp2f((float)f.exponent)};
    const ucode::VertexFormat *format = ucode::vertex_format(f.format);
    if (!format) return row.kind = 4 << 8 | 4 << 11 | 4 << 14 | 4 << 17, row;       // reads 0
    enum : uint32_t { whole, half, plain, with_sign };
    row.words = format->words;
    row.kind = format->kind == ucode::VertexFormat::whole_float ? whole : format->kind == ucode::VertexFormat::half_float ? half : f.is_signed ? with_sign : plain;
    if (row.kind >= plain && !f.integer) row.kind |= f.is_signed ? f.no_zero ? 4 : 8 : f.format == 6 ? 16 : 0;
    for (int i = 0; i < 4; i++)
    {
        const auto field = format->field[i < format->components ? i : 0];
        row.word[i] = field.word, row.left[i] = 32u - field.shift - field.size, row.right[i] = 32u - field.size;
        row.scale[i] = f.integer ? 1.0f : (float)(1 / (f.is_signed && !f.no_zero ? std::exp2(field.size - 1) - 1 : std::exp2(field.size) - 1));
        const uint32_t from = f.dest_swizzle[i];
        row.kind |= (from < format->components || from == 5 ? from : 4u) << (8 + 3 * i);
    }
    return row;
}

std::vector<uint32_t> open_form(std::vector<uint32_t> code, std::vector<FetchRow> &rows)
{
    rows.clear();
    struct Place { size_t at, block; std::array<uint32_t, 3> words; };
    std::vector<Place> fetches;
    bool good = true;
    instructions(code, [&](size_t at, bool fetch, size_t block) {
        if (!fetch || ucode::decode_fetch(&code[at]).op != ucode::f_vertex) return;
        Place p = {at, block, {code[at], code[at + 1], code[at + 2]}};
        if (p.words[1] & MINI)                                  // whole again, as in normal_form()
        {
            if (fetches.empty() || fetches.back().block != block || fetches.back().at + 3 != at) return void(good = false);
            const auto &before = fetches.back().words;
            p.words[0] = (p.words[0] & ~(STREAM | SOURCE)) | (before[0] & (STREAM | SOURCE)), p.words[1] = (p.words[1] & ~(MINI | ROUND)) | (before[1] & ROUND);
        }
        fetches.push_back(p);
    });
    if (!good || fetches.empty() || fetches.size() > MOST_ROWS) return {};
    constexpr uint32_t PREDICATE = 1u << 31;
    const auto overwrites = [](const std::array<uint32_t, 3> &w) { const ucode::Fetch f = ucode::decode_fetch(w.data()); return f.dest == f.source; };
    for (size_t i = 0, end; i < fetches.size(); i = end)
    {
        const auto alike = [&](const Place &a, const Place &b) {
            return !((a.words[0] ^ b.words[0]) & (SOURCE | 1u << 18)) && !((a.words[1] ^ b.words[1]) & (PREDICATE | ROUND)) && !((a.words[2] ^ b.words[2]) & PREDICATE);
        };
        for (end = i + 1; end < fetches.size() && fetches[end].at == fetches[end - 1].at + 3 && fetches[end].block == fetches[i].block && alike(fetches[i], fetches[end]);) end++;
        std::vector<std::array<uint32_t, 3>> run;
        for (size_t k = i; k < end; k++) run.push_back(fetches[k].words);
        std::stable_sort(run.begin(), run.end(), [&](const auto &a, const auto &b) {
            const auto order = [&](const std::array<uint32_t, 3> &w) {
                const ucode::Fetch f = ucode::decode_fetch(w.data());
                int mask = 0;
                for (int c = 0; c < 4; c++) mask |= (f.dest_swizzle[c] != 7) << c;
                return std::array<int, 3>{overwrites(w), f.dest, mask};
            };
            return order(a) < order(b);
        });
        for (size_t k = 0; k < run.size(); k++)
        {
            const std::array<uint32_t, 3> &w = run[k];
            uint32_t *to = &code[fetches[i + k].at], swizzle = 0;
            for (uint32_t c = 0; c < 4; c++) swizzle |= ((w[1] >> 3 * c & 7) == 7 ? 7 : c) << 3 * c;
            to[0] = (w[0] & (SOURCE | 0x7F01F)) | 1u << 19;     // SOURCE, register and opcode
            to[1] = (w[1] & (PREDICATE | ROUND)) | (uint32_t)ucode::OPEN_FORMAT << 16 | swizzle | (k && overwrites(run[k - 1]) ? MINI : 0);     // a later one takes the index the first has read
            to[2] = (w[2] & PREDICATE) | (uint32_t)rows.size() << 8;
            rows.push_back(fetch_row(ucode::decode_fetch(w.data())));
        }
    }
    return code;
}

std::vector<uint32_t> open_form(const DiscShader &shader)
{
    std::vector<uint32_t> code = shader.code;
    for (const DiscShader::Input &input : shader.inputs)        // any whole layout will do
    {
        if ((size_t)input.unit * 3 + 3 > code.size()) return {};
        uint32_t *w = &code[(size_t)input.unit * 3];
        w[1] = (w[1] & 0x80000FFF) | 38 << 16, w[2] &= 1u << 31;
    }
    std::vector<FetchRow> rows;
    return open_form(std::move(code), rows);
}

DiscShader linked(const DiscShader &vertex, const DiscShader &pixel)
{
    const auto partner = [](const DiscShader::Link &l, const DiscShader &other) {
        return std::find_if(other.links.begin(), other.links.end(), [&](const DiscShader::Link &o) { return o.usage == l.usage && o.index == l.index; });
    };
    for (const DiscShader::Link &wanted : pixel.links) if (partner(wanted, vertex) == vertex.links.end()) return {};
    if (std::all_of(pixel.links.begin(), pixel.links.end(), [&](const DiscShader::Link &wanted) { return partner(wanted, vertex)->place == wanted.place; })) return vertex;
    DiscShader made = vertex;
    for (DiscShader::Link &link : made.links)
    {
        const auto to = partner(link, pixel);
        for (const uint32_t unit : link.units)
        {
            if ((size_t)unit * 3 + 3 > made.code.size()) return {};
            uint32_t *w = &made.code[(size_t)unit * 3];
            const ucode::Alu alu = ucode::decode_alu(w);
            if (!alu.export_ || alu.vector_dest != link.place) return {};
            if (to == pixel.links.end()) w[0] = 0xC8000000, w[1] = 0, w[2] = 0x02000000;        // an instruction that does nothing
            else w[0] = (w[0] & ~63u) | to->place;
        }
        if (to != pixel.links.end()) link.place = to->place;
    }
    std::erase_if(made.links, [&](const DiscShader::Link &l) { return partner(l, pixel) == pixel.links.end(); });
    return made;
}

const DiscShader *find_original(const std::vector<uint32_t> &changed, const std::vector<DiscShader> &originals)
{
    const DiscShader *best = nullptr;
    size_t fewest = ~(size_t)0;
    enum Kind : uint8_t { other, vertex_fetch, arithmetic };
    std::vector<Kind> kind(changed.size() / 3);
    instructions(changed, [&](size_t at, bool fetch, size_t) {
        kind[at / 3] = !fetch ? arithmetic : ucode::decode_fetch(&changed[at]).op == ucode::f_vertex ? vertex_fetch : other;
    });
    for (const DiscShader &o : originals)
    {
        if (o.pixel || o.code.size() != changed.size()) continue;
        size_t cut = 0;
        uint64_t registers = 0, wanted = 0;                                         // the fetches' order differs: compared as a set
        bool fits = true;
        for (size_t i = 0; fits && i < changed.size(); i += 3)
        {
            const uint32_t *a = &o.code[i], *b = &changed[i];
            if (kind[i / 3] == vertex_fetch) wanted |= 1ull << (a[0] >> 12 & 63), registers |= 1ull << (b[0] >> 12 & 63);
            else if (!memcmp(a, b, 12)) continue;
            else if (kind[i / 3] == arithmetic)
            {
                const ucode::Alu x = ucode::decode_alu(a), y = ucode::decode_alu(b);
                // an export is cut whole or not at all, and only what goes to the pixel shader (below 16), never the position
                fits = x.export_ && x.vector_dest < 16 && !y.export_ && !y.vector_mask && !y.scalar_mask;
                cut++;
            }
            else fits = false;
        }
        // Two that fit equally well differ only in what was cut, which the pixel shader does not read: either will do, the first is taken.
        if (fits && registers == wanted && cut < fewest) best = &o, fewest = cut;
    }
    return best;
}

std::vector<uint32_t> restored(const std::vector<uint32_t> &changed, const DiscShader &original)
{
    std::vector<uint32_t> code = original.code;
    instructions(changed, [&](size_t at, bool fetch, size_t) {
        if (fetch && ucode::decode_fetch(&changed[at]).op == ucode::f_vertex) std::copy_n(changed.begin() + (ptrdiff_t)at, 3, code.begin() + (ptrdiff_t)at);
    });
    return code;
}
} // namespace gpu
