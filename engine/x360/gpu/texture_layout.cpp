// SPDX-License-Identifier: MIT
#include "texture_layout.h"
#include "registers.h"
#include <algorithm>
#include <arm_neon.h>
#include <cstring>

namespace gpu
{
namespace
{
constexpr uint32_t align(uint32_t v, uint32_t to) { return (v + to - 1) & ~(to - 1); }
uint32_t log2_up(uint32_t v) { return v <= 1 ? 0 : 32 - __builtin_clz(v - 1); }

// The common end of both address forms: bank, pipe and the lowest row bit go between the bits of the linear part.
uint32_t place(uint32_t linear, uint32_t y, uint32_t pipe, uint32_t bank)
{
    return (linear & 15) | (y & 1) << 4 | (linear >> 4 & 1) << 5 | pipe << 6 | (linear >> 5 & 7) << 8 | bank << 11 | linear >> 8 << 12;
}

void copy_swapped(uint8_t *to, const uint8_t *from, size_t n, uint32_t endian)
{
    if (endian == 0) { memcpy(to, from, n); return; }
    const size_t inside = (uintptr_t)from & 3;
    size_t i = 0;
    if (inside) from -= inside;
    else for (; i + 16 <= n; i += 16)
    {
        uint8x16_t v = vld1q_u8(from + i);
        v = endian == 1 ? vrev16q_u8(v) : endian == 2 ? vrev32q_u8(v) : vreinterpretq_u8_u16(vrev32q_u16(vreinterpretq_u16_u8(v)));
        vst1q_u8(to + i, v);
    }
    if (!inside) for (; i + 8 <= n; i += 8)
    {
        uint8x8_t v = vld1_u8(from + i);
        v = endian == 1 ? vrev16_u8(v) : endian == 2 ? vrev32_u8(v) : vreinterpret_u8_u16(vrev32_u16(vreinterpret_u16_u8(v)));
        vst1_u8(to + i, v);
    }
    for (; i < n; i++) to[i] = from[(inside + i) ^ (endian == 1 ? 1 : endian == 2 ? 3 : 2)];
}
} // namespace

FormatInfo format_info(uint32_t format)
{
    switch (plain_format(format))
    {
    case TF_8: case TF_8_A: case TF_8_B: return {1, 0};
    case TF_1_5_5_5: case TF_5_6_5: case TF_6_5_5: case TF_4_4_4_4: case TF_8_8: case TF_16: case TF_16_FLOAT: return {1, 1};
    case TF_8_8_8_8: case TF_8_8_8_8_A: case TF_2_10_10_10: case TF_10_11_11: case TF_11_11_10: case TF_24_8: case TF_24_8_FLOAT:
    case TF_16_16: case TF_16_16_FLOAT: case TF_32_FLOAT: return {1, 2};
    case TF_16_16_16_16: case TF_16_16_16_16_FLOAT: case TF_32_32_FLOAT: return {1, 3};
    case TF_32_32_32_32_FLOAT: return {1, 4};
    case TF_DXT1: case TF_DXT5A: return {4, 3};
    case TF_DXT2_3: case TF_DXT4_5: case TF_DXN: return {4, 4};
    default: return {};
    }
}

uint32_t useful_signs(uint32_t format, uint32_t signs)
{
    switch (plain_format(format))
    {
    case TF_24_8_FLOAT: case TF_16_FLOAT: case TF_16_16_FLOAT: case TF_16_16_16_16_FLOAT: case TF_32_FLOAT: case TF_32_32_FLOAT: case TF_32_32_32_32_FLOAT: break;
    default: return signs;
    }
    for (uint32_t i = 0; i < 8; i += 2) if ((signs >> i & 3) == 1) signs &= ~(3u << i);
    return signs;
}

uint32_t plain_format(uint32_t format)
{
    switch (format)
    {
    case TF_16_EXPAND: return TF_16_FLOAT;
    case TF_16_16_EXPAND: return TF_16_16_FLOAT;
    case TF_16_16_16_16_EXPAND: return TF_16_16_16_16_FLOAT;
    case TF_8_8_8_8_AS_16: return TF_8_8_8_8;
    case TF_DXT1_AS_16: return TF_DXT1;
    case TF_DXT2_3_AS_16: return TF_DXT2_3;
    case TF_DXT4_5_AS_16: return TF_DXT4_5;
    case TF_2_10_10_10_AS_16: return TF_2_10_10_10;
    default: return format;
    }
}

TextureInfo decode_fetch_constant(const uint32_t c[6])
{
    TextureInfo t;
    t.tiled = bit(c[0], 31);
    t.pitch = bits(c[0], 22, 9) * 32;
    t.format = (uint8_t)bits(c[1], 0, 6);
    t.endian = (uint8_t)bits(c[1], 6, 2);
    t.base = (c[1] & 0xFFFFF000) & 0x1FFFFFFF;
    t.mips = (c[5] & 0xFFFFF000) & 0x1FFFFFFF;
    t.dimension = (uint8_t)bits(c[5], 9, 2);
    t.packed_mips = bit(c[5], 11);
    switch (t.dimension)
    {
    case DIM_1D: t.width = bits(c[2], 0, 24) + 1; t.height = 1; break;
    case DIM_3D: t.width = bits(c[2], 0, 11) + 1; t.height = bits(c[2], 11, 11) + 1; t.depth = bits(c[2], 22, 10) + 1; break;
    default:
        t.width = bits(c[2], 0, 13) + 1; t.height = bits(c[2], 13, 13) + 1;
        t.layers = t.dimension == DIM_CUBE ? 6 : bit(c[1], 10) ? bits(c[2], 26, 6) + 1 : 1;
    }
    const FormatInfo f = format_info(t.format);
    if (!t.pitch) t.pitch = align(t.width, 32);
    const uint32_t highest = log2_up(std::max(t.width, t.height) + 1) - 1;     // floor(log2(largest side))
    t.min_mip = (uint8_t)std::min(bits(c[4], 2, 4), highest);
    t.max_mip = (uint8_t)std::min(bits(c[4], 6, 4), highest);
    if (!t.mips) t.max_mip = 0;
    t.min_mip = std::min(t.min_mip, t.max_mip);
    const uint64_t size = f.block ? base_bytes(t) : 0;
    t.valid = bits(c[0], 0, 2) == 2 && f.block && t.base && t.width <= 8192 && t.height <= 8192 && t.base + size <= 0x20000000;
    if (t.valid && t.max_mip && (uint64_t)t.mips + mip_bytes(t) > 0x20000000) t.max_mip = t.min_mip = 0;
    return t;
}

LevelLayout level_layout(const TextureInfo &t, uint32_t level)
{
    const FormatInfo f = format_info(t.format);
    const uint32_t block = std::max<uint32_t>(f.block, 1), wide2 = 1u << log2_up(t.width), high2 = 1u << log2_up(t.height);
    const uint32_t tail = t.packed_mips ? (uint32_t)std::max<int>((int)log2_up(std::min(t.width, t.height)) - 4, 0) : 32;

    auto storage = [&](uint32_t n, LevelLayout &l) {
        const uint32_t w = level ? std::max(1u, wide2 >> n) : t.pitch, h = level ? std::max(1u, high2 >> n) : t.height;
        l.pitch = align((w + block - 1) / block, 32);
        if (!t.tiled) l.pitch = align(l.pitch << f.log2_bytes, 256) >> f.log2_bytes;
        l.rows = align((h + block - 1) / block, 32);
        const uint32_t z = t.dimension == DIM_3D ? align(std::max(1u, t.depth >> n), 4) : 1;
        l.slice_bytes = align(l.pitch * l.rows * z << f.log2_bytes, 4096);
    };

    LevelLayout l;
    l.in_mips = level > 0;
    if (level)
        for (uint32_t n = 1; n < std::min(level, tail); n++)
        {
            LevelLayout before;
            storage(n, before);
            l.offset += before.slice_bytes * t.layers;
        }
    storage(std::min(level, tail), l);
    if (level >= tail)
    {
        const uint32_t n = level - tail, longest = std::max(wide2, high2) >> tail;
        const bool wide = t.width > t.height;
        const uint32_t along = n < 3 ? 0 : longest >> (n - 2), across = n < 3 ? 16u >> n : 0;
        l.x = (wide ? along : across) / block;
        l.y = (wide ? across : along) / block;
    }
    l.width = std::max(1u, t.width >> level);
    l.height = std::max(1u, t.height >> level);
    l.depth = std::max(1u, t.depth >> level);
    l.blocks_wide = (l.width + block - 1) / block;
    l.blocks_high = (l.height + block - 1) / block;
    return l;
}

uint32_t base_bytes(const TextureInfo &t) { return level_layout(t, 0).slice_bytes * t.layers; }

uint32_t mip_bytes(const TextureInfo &t)
{
    if (!t.max_mip) return 0;
    const LevelLayout l = level_layout(t, t.max_mip);
    return l.offset + l.slice_bytes * t.layers;
}

uint32_t tiled_offset_2d(uint32_t x, uint32_t y, uint32_t pitch, uint32_t log2_bytes)
{
    const uint32_t tile = (y >> 5) * (pitch >> 5) + (x >> 5), inside = (x & 7) | (y >> 1 & 7) << 3;
    return place((tile * 64 + inside) << log2_bytes, y, (x >> 3 & 3) ^ (y >> 3 & 1) << 1, y >> 4 & 1);
}

uint32_t tiled_offset_3d(uint32_t x, uint32_t y, uint32_t z, uint32_t pitch, uint32_t rows, uint32_t log2_bytes)
{
    const uint32_t tile = ((z >> 2) * (rows >> 4) + (y >> 4)) * (pitch >> 5) + (x >> 5);
    const uint32_t inside = (x & 7) | (y >> 1 & 3) << 3 | (z & 3) << 5, bank = (y >> 3 ^ z >> 2) & 1;
    return place((tile * 128 + inside) << log2_bytes, y, (x >> 3 & 3) ^ bank << 1, bank);
}

void read_level(const uint8_t *storage, const TextureInfo &t, const LevelLayout &l, uint32_t z, uint8_t *out, size_t out_row_bytes)
{
    const uint32_t b = format_info(t.format).log2_bytes;
    if (!t.tiled)
    {
        const uint8_t *slice = storage + ((size_t)z * l.pitch * l.rows << b);
        for (uint32_t y = 0; y < l.blocks_high; y++)
            copy_swapped(out + y * out_row_bytes, slice + ((size_t)(y + l.y) * l.pitch + l.x << b), (size_t)l.blocks_wide << b, t.endian);
        return;
    }
    const uint32_t run = std::min(8u, 16u >> b);       // blocks that always lie side by side
    for (uint32_t y = 0; y < l.blocks_high; y++)
    {
        uint8_t *row = out + y * out_row_bytes;
        for (uint32_t x = 0; x < l.blocks_wide;)
        {
            const uint32_t sx = x + l.x, sy = y + l.y, n = std::min(run - (sx & (run - 1)), l.blocks_wide - x);
            const uint32_t from = t.dimension == DIM_3D ? tiled_offset_3d(sx, sy, z, l.pitch, l.rows, b) : tiled_offset_2d(sx, sy, l.pitch, b);
            copy_swapped(row + ((size_t)x << b), storage + from, (size_t)n << b, t.endian);
            x += n;
        }
    }
}

float depth_from_unorm24(uint32_t v) { return (float)((v & 0xFFFFFF) / 16777215.0); }

float depth_from_float24(uint32_t v)
{
    const uint32_t exponent = v >> 20 & 15, mantissa = v & 0xFFFFF;
    if (!exponent) return (float)mantissa * 0x1p-34f;
    return as_float((exponent + 112) << 23 | mantissa << 3);
}

uint32_t depth_to_unorm24(float d)
{
    if (!(d > 0)) return 0;
    return d >= 1 ? 0xFFFFFF : std::min((uint32_t)((double)d * 16777215.0 + 0.5), 0xFFFFFFu);
}

uint32_t depth_to_float24(float d)
{
    if (!(d > 0)) return 0;
    const uint32_t v = std::bit_cast<uint32_t>(d);
    if (v >= 0x3FFFFFF8) return 0xFFFFFF;
    if (v < 0x38800000) return (uint32_t)(d * 0x1p34f + 0.5f);    // below 2^-14: no exponent left
    return std::min((v - 0x38000000 + 4) >> 3, 0xFFFFFFu);
}
} // namespace gpu
