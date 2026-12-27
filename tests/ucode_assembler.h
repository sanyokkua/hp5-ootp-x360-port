// SPDX-License-Identifier: MIT
// A small assembler for tests: builds microcode from the documented field layouts, on purpose without using ucode.h's decoder.
#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace assembler
{
struct Operand { int index = 0; bool temporary = true; std::string swizzle = "xyzw"; bool negate = false, absolute = false, relative = false; };
inline Operand r(int index, const char *swizzle = "xyzw") { return {index, true, swizzle}; }
inline Operand c(int index, const char *swizzle = "xyzw") { return {index, false, swizzle}; }
inline Operand operator-(Operand o) { o.negate = true; return o; }
inline Operand absolute(Operand o) { o.absolute = true; return o; }
inline Operand relative(Operand o) { o.relative = true; return o; }

struct Instruction
{
    uint32_t w[3] = {};
    bool fetch = false;
    Instruction when(bool condition) const          // run only if p0 equals the condition
    {
        Instruction i = *this;
        if (fetch) i.w[1] |= 1u << 31, i.w[2] |= uint32_t(condition) << 31;
        else i.w[1] |= 1u << 28 | uint32_t(condition) << 27;
        return i;
    }
};

inline uint32_t component(char c) { return c == 'x' ? 0 : c == 'y' ? 1 : c == 'z' ? 2 : 3; }
inline uint32_t mask_bits(const std::string &mask)
{
    uint32_t bits = 0;
    for (char c : mask) bits |= 1u << component(c);
    return bits;
}

struct Alu
{
    int vector = 2, vector_dest = 0;
    std::string vector_mask = "";
    std::vector<Operand> sources = {};
    int scalar = 50, scalar_dest = 0;
    std::string scalar_mask = "";
    bool exported = false, export_zero = false, vector_clamp = false, scalar_clamp = false, base_a0 = false, dest_relative = false;

    operator Instruction() const
    {
        Instruction i;
        Operand all[3];
        for (size_t s = 0; s < sources.size(); s++) all[s] = sources[s];
        bool constant_absolute = false, seen_constant = false;
        for (int s = 0; s < 3; s++)
        {
            const Operand &o = all[s];
            uint32_t swizzle = 0;
            for (int n = 0; n < 4; n++) swizzle |= ((component(o.swizzle[size_t(n)]) - uint32_t(n)) & 3) << (2 * n);
            i.w[1] |= swizzle << (16 - 8 * s) | uint32_t(o.negate) << (26 - s);
            uint32_t reg = uint32_t(o.index);
            if (o.temporary) reg |= uint32_t(o.relative) << 6 | uint32_t(o.absolute) << 7;
            else
            {
                constant_absolute |= o.absolute;
                i.w[1] |= uint32_t(o.relative) << (seen_constant ? 30 : 31);
                seen_constant = true;
            }
            i.w[2] |= reg << (16 - 8 * s) | uint32_t(o.temporary) << (31 - s);
        }
        i.w[0] = uint32_t(vector_dest) | uint32_t(dest_relative) << 6 | uint32_t(constant_absolute) << 7 | uint32_t(scalar_dest) << 8 | uint32_t(export_zero) << 14 |
                 uint32_t(exported) << 15 | mask_bits(vector_mask) << 16 | mask_bits(scalar_mask) << 20 | uint32_t(vector_clamp) << 24 | uint32_t(scalar_clamp) << 25 | uint32_t(scalar) << 26;
        i.w[1] |= uint32_t(base_a0) << 29;
        i.w[2] |= uint32_t(vector) << 24;
        return i;
    }
};
inline Instruction vector(int op, int dest, const char *mask, std::vector<Operand> sources) { return Alu{.vector = op, .vector_dest = dest, .vector_mask = mask, .sources = sources}; }
// a, b: one component each, of the same register: "x", "y".
inline Instruction scalar(int op, int dest, const char *mask, Operand source, char a, char b = 'x')
{
    source.swizzle = std::string({b, 'x', 'x', a});
    return Alu{.sources = {r(0), r(0), source}, .scalar = op, .scalar_dest = dest, .scalar_mask = mask};
}
inline Instruction move(int dest, const char *mask, Operand source) { return vector(2, dest, mask, {source, source}); }
inline Instruction export_(int target, Operand source, const char *mask = "xyzw") { return Alu{.vector = 2, .vector_dest = target, .vector_mask = mask, .sources = {source, source}, .exported = true}; }

inline uint32_t destination_swizzle(const std::string &s)
{
    uint32_t bits = 0;
    for (size_t i = 0; i < 4; i++) bits |= (s[i] == '0' ? 4u : s[i] == '1' ? 5u : s[i] == '_' ? 7u : component(s[i])) << (3 * i);
    return bits;
}
struct VertexFetch
{
    int dest = 1, stream = 0, format = 38, stride = 4, offset = 0;
    std::string swizzle = "xyzw";
    bool is_signed = false, integer = false, no_zero = false, rounded = false, mini = false;
    int exponent = 0, source = 0;
    operator Instruction() const
    {
        Instruction i;
        i.fetch = true;
        i.w[0] = uint32_t(source) << 5 | uint32_t(dest) << 12 | 1u << 19 | uint32_t(stream / 3) << 20 | uint32_t(stream % 3) << 25;
        i.w[1] = destination_swizzle(swizzle) | uint32_t(is_signed) << 12 | uint32_t(integer) << 13 | uint32_t(no_zero) << 14 | uint32_t(rounded) << 15 | uint32_t(format) << 16 |
                 (uint32_t(exponent) & 63) << 24 | uint32_t(mini) << 30;
        i.w[2] = uint32_t(stride) | (uint32_t(offset) & 0x7FFFFF) << 8;
        return i;
    }
};
struct TextureFetch
{
    int op = 1, dest = 0, source = 0, texture = 0, dimension = 1;
    std::string swizzle = "xyzw", coordinates = "xyz";
    int mag = 3, min = 3, mip = 3, aniso = 7;
    bool computed_lod = true, register_lod = false, register_gradients = false, unnormalised = false;
    int bias = 0, offset_x = 0, offset_y = 0, offset_z = 0;      // 1/16 levels, 1/2 texels
    operator Instruction() const
    {
        Instruction i;
        i.fetch = true;
        i.w[0] = uint32_t(op) | uint32_t(source) << 5 | uint32_t(dest) << 12 | uint32_t(texture) << 20 | uint32_t(unnormalised) << 25;
        for (size_t n = 0; n < 3; n++) i.w[0] |= component(coordinates[n]) << (26 + 2 * n);
        i.w[1] = destination_swizzle(swizzle) | uint32_t(mag) << 12 | uint32_t(min) << 14 | uint32_t(mip) << 16 | uint32_t(aniso) << 18 | 7u << 21 | 15u << 24 | uint32_t(computed_lod) << 28 | uint32_t(register_lod) << 29;
        i.w[2] = uint32_t(register_gradients) | (uint32_t(bias) & 127) << 2 | uint32_t(dimension) << 14 | (uint32_t(offset_x) & 31) << 16 | (uint32_t(offset_y) & 31) << 21 | (uint32_t(offset_z) & 31) << 26;
        return i;
    }
};

// One control-flow instruction; blocks carry their instructions.
struct Control { uint32_t low = 0, high = 0; std::vector<Instruction> body = {}; };
inline Control exec(std::vector<Instruction> body, bool end = false) { return {0, end ? 2u << 12 : 1u << 12, body}; }
inline Control exec_bool(int index, bool condition, std::vector<Instruction> body, bool end = false) { return {0, (end ? 4u : 3u) << 12 | uint32_t(condition) << 10 | uint32_t(index) << 2, body}; }
inline Control exec_predicate(bool condition, std::vector<Instruction> body, bool end = false) { return {0, (end ? 6u : 5u) << 12 | uint32_t(condition) << 10, body}; }
inline Control loop_start(int loop, int skip_to, bool repeat = false) { return {uint32_t(skip_to) | uint32_t(repeat) << 13 | uint32_t(loop) << 16, 7u << 12}; }
inline Control loop_end(int loop, int back_to, bool breaks = false, bool condition = false) { return {uint32_t(back_to) | uint32_t(loop) << 16 | uint32_t(breaks) << 21, 8u << 12 | uint32_t(condition) << 10}; }
inline Control jump(int target) { return {uint32_t(target) | 1u << 13, 11u << 12}; }
inline Control jump_bool(int target, int index, bool condition) { return {uint32_t(target), 11u << 12 | uint32_t(condition) << 10 | uint32_t(index) << 2}; }
inline Control jump_predicate(int target, bool condition) { return {uint32_t(target) | 1u << 14, 11u << 12 | uint32_t(condition) << 10}; }
inline Control call(int target) { return {uint32_t(target) | 1u << 13, 9u << 12}; }
inline Control ret() { return {0, 10u << 12}; }

inline std::vector<uint32_t> program(std::vector<Control> control)
{
    if (control.size() & 1) control.push_back({});
    std::vector<uint32_t> words(control.size() / 2 * 3), bodies;
    for (size_t n = 0; n < control.size(); n++)
    {
        Control &k = control[n];
        if (!k.body.empty())
        {
            k.low = uint32_t((words.size() + bodies.size()) / 3) | uint32_t(k.body.size()) << 12;
            for (size_t i = 0; i < k.body.size(); i++)
            {
                k.low |= uint32_t(k.body[i].fetch) << (16 + 2 * i);
                bodies.insert(bodies.end(), k.body[i].w, k.body[i].w + 3);
            }
        }
        uint32_t *w = &words[n / 2 * 3];
        if (n & 1) w[1] |= k.low << 16, w[2] = k.low >> 16 | k.high << 16;
        else w[0] = k.low, w[1] = k.high;
    }
    words.insert(words.end(), bodies.begin(), bodies.end());
    return words;
}
} // namespace assembler
