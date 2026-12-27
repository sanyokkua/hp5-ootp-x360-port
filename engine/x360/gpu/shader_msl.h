// SPDX-License-Identifier: MIT
// Console shader microcode to Metal Shading Language. No Metal or guest state here, so tests run without a GPU.
//
// What the generated code expects (the renderer fills it, gpu/shader_common.metal.inc declares it):
//   vertex stage    buffer(0) constant float4 *constants          the stage's 256 vectors (already offset by its base)
//                   buffer(1) constant XeFlow &flow                bool and loop constants
//                   buffer(2) constant XeDraw &draw                viewport transform, index base, alpha reference...
//                   buffer(3) const device uint *memory            console physical memory as raw dwords
//                   buffer(4) const device uint *copies            this frame's copies of data the CPU will rewrite
//                   buffer(5) constant XeVertexFetch *streams      96 entries, by vertex fetch constant
//                   buffer(6) constant XeTexture *textures         32 entries, by texture fetch constant
//                   buffer(7) const device uint *indices           used when draw.index_mode != 0 (see XeDraw)
//                   buffer(9) constant XeFetchRow *rows            only for a shader in open form (disc_shaders.h)
//   fragment stage  buffers 0, 1, 2 and 6 with the same meaning
// Vertices are pulled: the vertex function has no vertex descriptor. XeTexture holds bindless handles (argument buffers
// tier 2: every shape of view plus the sampler), so there is no limit of 16 samplers.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct ShaderTextureUse
{
    uint8_t constant;               // texture fetch constant 0..31
    uint8_t dimension;              // 0 1D, 1 2D or stacked, 2 3D, 3 cube
    uint8_t mag, min, mip, aniso;   // the instruction's own filter; 3 (aniso 7) = the constant's
    uint8_t sampler;                // slot of this filter combination: XeTexture::samplers[sampler], 0..3
};

struct ShaderStreamUse { uint8_t constant; uint16_t stride_dwords; };

struct ShaderInfo
{
    bool pixel = false, valid = false;
    std::string problem;                        // what the translator could not do (logged by the renderer)
    bool open_layout = false;                   // vertex: in open form, its layout comes with the draw
    uint32_t interpolators = 0;                 // written (vertex) or read (pixel) slots, bit mask
    uint32_t colour_exports = 0;                // bit i: colour i is exported
    bool exports_depth = false, kills = false, exports_point_size = false, memory_export = false;
    bool uses_param_gen_register = false;       // reads some input register; which one: test `interpolators` for its bit
    bool relative_constants = false;            // reads constants through a0 or aL
    uint64_t constants_used[4] = {};            // bit mask of the 256 vectors
    uint32_t bools_used[8] = {}, loops_used = 0;
    int registers = 0;                          // highest temporary + 1
    std::vector<ShaderTextureUse> textures;
    std::vector<ShaderStreamUse> streams;
};

// What changes the code of a shader, apart from its microcode.
struct ShaderVariant
{
    uint32_t interpolators = 0xFFFF;            // vertex: slots to pass on. pixel: slots the vertex shader writes
    bool alpha_test = false;                    // pixel: compare colour 0's alpha with draw.alpha_reference by draw.alpha_function
    bool param_gen = false;                     // pixel: SQ_PROGRAM_CNTL.param_gen
    uint8_t param_gen_register = 0;
    uint8_t colour_targets = 1;                 // pixel: bit mask of targets that exist
    bool depth_target = true;                   // pixel: false: a depth it exports goes nowhere, and Metal does not allow it then
    uint32_t flat = 0;                          // interpolator slots with flat shading
    bool rectangle = false;                     // vertex: rectangle list, 6 host vertices make one from 3 guest ones
    bool centroid = false;
    uint8_t clip_planes = 0;                    // vertex: how many planes, dense at buffer 8, cut the guest position
};

// First pass: reads the microcode (host order dwords).
ShaderInfo shader_analyse(const uint32_t *ucode, size_t dwords, bool pixel);
// Full source of one function, "xe_vertex" or "xe_pixel", without the common header (shader_common_source()).
std::string shader_to_msl(const uint32_t *ucode, size_t dwords, const ShaderInfo &info, const ShaderVariant &variant);
const char *shader_common_source();
// A readable listing for logs and tests.
std::string shader_disassemble(const uint32_t *ucode, size_t dwords, bool pixel);
