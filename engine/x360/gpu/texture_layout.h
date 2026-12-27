// SPDX-License-Identifier: MIT
// Where the texels of a console texture lie in memory. Pure functions on numbers and bytes; no Metal, no state.
#pragma once
#include <cstddef>
#include <cstdint>

namespace gpu
{
// Texture and copy destination formats.
enum TextureFormat : uint8_t
{
    TF_8 = 2, TF_1_5_5_5 = 3, TF_5_6_5 = 4, TF_6_5_5 = 5, TF_8_8_8_8 = 6, TF_2_10_10_10 = 7, TF_8_A = 8, TF_8_B = 9, TF_8_8 = 10,
    TF_8_8_8_8_A = 14, TF_4_4_4_4 = 15, TF_10_11_11 = 16, TF_11_11_10 = 17, TF_DXT1 = 18, TF_DXT2_3 = 19, TF_DXT4_5 = 20,
    TF_24_8 = 22, TF_24_8_FLOAT = 23, TF_16 = 24, TF_16_16 = 25, TF_16_16_16_16 = 26, TF_16_EXPAND = 27, TF_16_16_EXPAND = 28,
    TF_16_16_16_16_EXPAND = 29, TF_16_FLOAT = 30, TF_16_16_FLOAT = 31, TF_16_16_16_16_FLOAT = 32, TF_32_FLOAT = 36,
    TF_32_32_FLOAT = 37, TF_32_32_32_32_FLOAT = 38, TF_DXN = 49, TF_8_8_8_8_AS_16 = 50, TF_DXT1_AS_16 = 51, TF_DXT2_3_AS_16 = 52,
    TF_DXT4_5_AS_16 = 53, TF_2_10_10_10_AS_16 = 54, TF_DXT5A = 59,
};

struct FormatInfo { uint8_t block = 0, log2_bytes = 0; };      // block: 1 or 4 texels a side; 0 = not a texture format we read
FormatInfo format_info(uint32_t format);
uint32_t plain_format(uint32_t format);                        // the _AS_16 and _EXPAND twins to their plain form

// The sign modes of a texture constant (2 bits each for x y z w) as far as they change what is read: a float brings its own sign, so
// "signed" says nothing new.
uint32_t useful_signs(uint32_t format, uint32_t signs);

enum Dimension : uint8_t { DIM_1D = 0, DIM_2D = 1, DIM_3D = 2, DIM_CUBE = 3 };

struct TextureInfo
{
    bool valid = false, tiled = false, packed_mips = false;
    uint8_t format = 0, endian = 0, dimension = DIM_2D, min_mip = 0, max_mip = 0;
    uint32_t width = 0, height = 0, depth = 1;                 // depth: slices of a 3D texture
    uint32_t layers = 1;                                       // array layers or the 6 faces
    uint32_t pitch = 0;                                        // texels a row of level 0
    uint32_t base = 0, mips = 0;                               // physical addresses
};
TextureInfo decode_fetch_constant(const uint32_t c[6]);

struct LevelLayout
{
    bool in_mips = false;                                      // offset counts from the mip address
    uint32_t offset = 0;                                       // of the first layer
    uint32_t slice_bytes = 0;                                  // from one layer to the next
    uint32_t pitch = 0, rows = 0;                              // storage, in blocks
    uint32_t x = 0, y = 0;                                     // position inside the storage (packed tail), in blocks
    uint32_t width = 1, height = 1, depth = 1;                 // texels
    uint32_t blocks_wide = 1, blocks_high = 1;
};
LevelLayout level_layout(const TextureInfo &t, uint32_t level);
uint32_t base_bytes(const TextureInfo &t);                     // storage of level 0, all layers
uint32_t mip_bytes(const TextureInfo &t);                      // storage at the mip address

// Byte offset of a block. pitch and rows in blocks, multiples of 32.
uint32_t tiled_offset_2d(uint32_t x, uint32_t y, uint32_t pitch, uint32_t log2_bytes);
uint32_t tiled_offset_3d(uint32_t x, uint32_t y, uint32_t z, uint32_t pitch, uint32_t rows, uint32_t log2_bytes);

// One picture of a level (layer or 3D slice z) to rows of blocks, endian swapped. `storage` points to the level's layer.
void read_level(const uint8_t *storage, const TextureInfo &t, const LevelLayout &l, uint32_t z, uint8_t *out, size_t out_row_bytes);

float depth_from_unorm24(uint32_t v);
float depth_from_float24(uint32_t v);                          // 20e4
uint32_t depth_to_unorm24(float d);
uint32_t depth_to_float24(float d);
} // namespace gpu
