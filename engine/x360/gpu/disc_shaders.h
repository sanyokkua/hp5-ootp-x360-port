// SPDX-License-Identifier: MIT
// Shaders as the game's files hold them: containers, and compiled effects with their techniques and passes. Direct3D changes a vertex
// shader before the GPU sees it: it fills in the vertex fetches from the vertex layout, and cuts exports the pixel shader does not
// read. Here the same is done ahead, and a changed shader is led back to its original, so that both get the same pipeline.
// No Metal and no guest state here.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace gpu
{
struct VertexElement { uint32_t stream, offset, type, usage, index; };      // offset in bytes, type: a D3DDECLTYPE of the console
struct DiscShader
{
    struct Input { uint32_t unit, usage, index; };      // the fetch at `unit` (3 dwords) wants this element
    bool pixel = false;
    std::vector<uint32_t> code;                         // host order
    std::vector<Input> inputs;
    int generated = -1;                                 // pixel, containers of 2006 on: the register that gets its place on the screen; -1: none does
    struct Link { uint32_t usage, index, place; std::vector<uint32_t> units = {}; };       // what goes from a vertex to a pixel shader, and in which of the 16 places
    std::vector<Link> links = {};                       // containers of 2006 on. vertex: units has its exports
    bool operator==(const DiscShader &o) const { return pixel == o.pixel && code == o.code; }
};
struct EffectPass { std::string technique, pass; DiscShader vertex, pixel; };       // pixel.code may be empty

// size: what is left of the file. A container may hold a second shader, for passes that write depth only.
bool read_container(const uint8_t *data, size_t size, DiscShader &shader, bool depth_only = false);
std::vector<EffectPass> read_effect(const uint8_t *data, size_t size, std::string &error);
std::vector<DiscShader> find_containers(const uint8_t *data, size_t size);      // in a program's image; depth-only ones too

// Zeros for the words no instruction uses. Compilers leave anything there (the last 8 bytes), and a game may keep one of two shaders that
// differ only so. Containers are read so, and so is what the GPU gets.
std::vector<uint32_t> without_rest(std::vector<uint32_t> code);
// The vertex fetches filled in, in normal form. An element the layout lacks: empty, or with `fill` the constant 0 that Direct3D puts there.
std::vector<uint32_t> with_layout(const DiscShader &shader, const std::vector<VertexElement> &layout, bool fill = false);
// The vertex shader as Direct3D draws it with this pixel shader: what both know by usage and index gets the pixel shader's place, and what
// that does not read is cut. The shader itself where the places agree already. A place the pixel shader reads and nobody writes: no code.
DiscShader linked(const DiscShader &vertex, const DiscShader &pixel);
// Every vertex fetch whole, without hints; stride 0: it comes with the stream. Of several that overwrite the index, all but the first are
// mini fetches: they take its address. The code itself when two strides share a constant.
std::vector<uint32_t> normal_form(std::vector<uint32_t> code);
// One function for every vertex layout: the fetches of any form in a fixed order, each with only its register and components. What the
// layout says goes into `rows`, which the vertex function reads at draw time (buffer 9). Empty: this code has no such form.
struct FetchRow                             // XeFetchRow of shader_common.metal.inc
{
    uint32_t stream; int32_t offset; uint32_t words, kind;          // kind: bits 0-1 Kind, 2 twice and one more, 3 not below -1, 4 four plain bytes; 8-19 where x y z w come from
    uint32_t word[4], left[4], right[4];
    float scale[4], exponent, reserved[3];
};
constexpr size_t MOST_ROWS = 32;
std::vector<uint32_t> open_form(std::vector<uint32_t> code, std::vector<FetchRow> &rows);
std::vector<uint32_t> open_form(const DiscShader &shader);          // needs no layout
// `changed` (normal form) with the arithmetic of the original it was made from, null when it is none's.
const DiscShader *find_original(const std::vector<uint32_t> &changed, const std::vector<DiscShader> &originals);
std::vector<uint32_t> restored(const std::vector<uint32_t> &changed, const DiscShader &original);
} // namespace gpu
