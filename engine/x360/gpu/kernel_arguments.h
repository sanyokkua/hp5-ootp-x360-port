// SPDX-License-Identifier: MIT
// What the kernels of kernels.metal.inc take. The same layout is declared there.
#pragma once
#include <cstdint>

namespace gpu
{
struct ResolveArguments
{
    uint32_t from[2], to[2], size[2];           // guest pixels
    uint32_t base, pitch, rows;                 // destination: byte address, blocks
    uint32_t format, endian, log2_bytes;
    uint32_t sample_mask, scale;
    float exponent;
    uint32_t flags;                             // RESOLVE_*
    uint32_t slice, image_x, image_y;          // image_x, y: where the destination's corner lies in the picture
};
enum : uint32_t { RESOLVE_SWAP = 1, RESOLVE_IMAGE = 2, RESOLVE_GUEST_IMAGE = 4, RESOLVE_3D = 8, RESOLVE_SIGNED = 16, RESOLVE_FIXED = 32 };

struct UntileArguments
{
    uint32_t base, pitch, rows, log2_bytes, endian;
    uint32_t x, y, z;                           // first block
    uint32_t size[2];                           // blocks
    uint32_t out_row_bytes, flags;              // UNTILE_*
};
enum : uint32_t { UNTILE_3D = 1, UNTILE_DEPTH = 2, UNTILE_FLOAT_DEPTH = 4, UNTILE_LINEAR = 8 };

struct PresentArguments { uint32_t swizzle, use_ramp, size[2]; };       // followed by 256 float4 of ramp
struct CarryArguments { float rect[4]; float step[2]; uint32_t samples; uint32_t reserved; };      // step: source pixels in a pixel here
struct ClearArguments { float rect[4]; float colour[4]; float depth; float reserved[3]; };
} // namespace gpu
