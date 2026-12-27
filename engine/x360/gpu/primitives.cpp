// SPDX-License-Identifier: MIT
#include "primitives.h"
#include "registers.h"
#include <algorithm>
#include <arm_neon.h>
#include <cstring>

namespace gpu
{
namespace
{
uint16_t half(const uint8_t *data, uint32_t i, uint32_t endian)
{
    uint16_t v;
    memcpy(&v, data + (size_t)i * 2, 2);
    return endian == 1 || endian == 2 ? __builtin_bswap16(v) : v;
}

struct Reader
{
    const IndexSource &s;
    uint32_t operator()(uint32_t i) const
    {
        if (!s.data) return i;
        if (!s.wide) return half(s.data, i, s.endian);
        uint32_t v;
        memcpy(&v, s.data + (size_t)i * 4, 4);
        return endian_swap(v, s.endian) & 0xFFFFFF;
    }
};

// The bulk of the world: 16-bit lists and strips. Swaps and finds the range; false: a 0xFFFF is in it.
bool swap16(const IndexSource &s, uint16_t *out, uint32_t &lowest, uint32_t &highest)
{
    const bool swap = s.endian == 1 || s.endian == 2;
    uint16x8_t low = vdupq_n_u16(0xFFFF), high = vdupq_n_u16(0);
    uint32_t i = 0;
    for (; i + 8 <= s.count; i += 8)
    {
        uint8x16_t raw = vld1q_u8(s.data + (size_t)i * 2);
        if (swap) raw = vrev16q_u8(raw);
        const uint16x8_t v = vreinterpretq_u16_u8(raw);
        low = vminq_u16(low, v), high = vmaxq_u16(high, v);
        vst1q_u16(out + i, v);
    }
    uint32_t a = vminvq_u16(low), b = vmaxvq_u16(high);
    for (; i < s.count; i++)
    {
        const uint16_t v = half(s.data, i, s.endian);
        a = std::min<uint32_t>(a, v), b = std::max<uint32_t>(b, v);
        out[i] = v;
    }
    lowest = a, highest = b;
    return b != 0xFFFF;
}

struct Writer
{
    uint32_t *out;
    uint32_t n = 0, lowest = ~0u, highest = 0;
    void add(uint32_t v) { lowest = std::min(lowest, v), highest = std::max(highest, v), out[n++] = v; }
    void triangle(uint32_t a, uint32_t b, uint32_t c) { add(a), add(b), add(c); }
};

HostPrimitive host_primitive(uint32_t primitive)
{
    switch (primitive)
    {
    case POINTS: return HOST_POINTS;
    case LINE_LIST: case LINE_LOOP: return HOST_LINES;
    case LINE_STRIP: return HOST_LINE_STRIP;
    case TRIANGLE_STRIP: return HOST_TRIANGLE_STRIP;
    default: return HOST_TRIANGLES;
    }
}
bool is_strip(uint32_t p) { return p == LINE_STRIP || p == TRIANGLE_STRIP; }
bool is_native(uint32_t p) { return is_strip(p) || p == POINTS || p == LINE_LIST || p == TRIANGLE_LIST; }

// One run of indices between restarts, `at` maps a position in the run to an index.
template <typename At> void emit(uint32_t primitive, uint32_t n, Writer &w, At at)
{
    switch (primitive)
    {
    case LINE_LOOP:
        for (uint32_t i = 0; n > 1 && i < n; i++) w.add(at(i)), w.add(at(i + 1 == n ? 0 : i + 1));
        break;
    case TRIANGLE_FAN: case POLYGON:
        for (uint32_t i = 2; i < n; i++) w.triangle(at(0), at(i - 1), at(i));
        break;
    case QUAD_LIST:
        for (uint32_t i = 0; i + 4 <= n; i += 4) w.triangle(at(i), at(i + 1), at(i + 2)), w.triangle(at(i), at(i + 2), at(i + 3));
        break;
    case QUAD_STRIP:                                                   // corners a b c d: a b d, a d c
        for (uint32_t i = 0; i + 4 <= n; i += 2) w.triangle(at(i), at(i + 1), at(i + 3)), w.triangle(at(i), at(i + 3), at(i + 2));
        break;
    default:
    {
        const uint32_t unit = primitive == LINE_LIST ? 2 : primitive == TRIANGLE_LIST || primitive == RECTANGLE_LIST ? 3 : 1;
        for (uint32_t i = 0; i < n / unit * unit; i++) w.add(at(i));
    }
    }
}
} // namespace

size_t index_bytes(uint32_t primitive, uint32_t count)
{
    const size_t n = count;
    switch (primitive)
    {
    case LINE_LOOP: return n * 2 * 4;
    case TRIANGLE_FAN: case POLYGON: case QUAD_STRIP: return n * 3 * 4;
    case QUAD_LIST: return (n / 4 * 6 + 1) * 4;
    default: return (n + 1) * 4;
    }
}

IndexResult convert_indices(uint32_t primitive, const IndexSource &s, void *out)
{
    IndexResult r;
    r.primitive = host_primitive(primitive);
    if (!s.count) return r;
    const bool restart = s.restart && s.data;
    if (!s.data && (is_native(primitive) || primitive == RECTANGLE_LIST))
    {
        r.direct = true, r.count = s.count, r.lowest = 0, r.highest = s.count - 1;
        return r;
    }
    if (is_native(primitive) && !s.wide && (!restart || s.restart_index > 0xFFFF || (is_strip(primitive) && s.restart_index == 0xFFFF)))
    {
        uint16_t *to = (uint16_t *)out;
        const bool plain = swap16(s, to, r.lowest, r.highest);
        if (plain || !is_strip(primitive) || (restart && s.restart_index == 0xFFFF))
        {
            if (!plain && restart)                                       // 0xFFFF is no vertex: look for the real range
            {
                r.lowest = ~0u, r.highest = 0;
                for (uint32_t i = 0; i < s.count; i++)
                    if (to[i] != 0xFFFF) r.lowest = std::min<uint32_t>(r.lowest, to[i]), r.highest = std::max<uint32_t>(r.highest, to[i]);
            }
            r.count = s.count;
            return r;
        }
    }
    r.wide = true;
    const Reader read{s};
    Writer w{(uint32_t *)out};
    if (is_strip(primitive))                                             // Metal cuts strips at all ones by itself
    {
        for (uint32_t i = 0; i < s.count; i++)
        {
            const uint32_t v = read(i);
            if (restart && v == s.restart_index) w.out[w.n++] = ~0u;
            else w.add(v);
        }
    }
    else
        for (uint32_t start = 0; start < s.count;)
        {
            uint32_t end = restart ? start : s.count;
            while (end < s.count && read(end) != s.restart_index) end++;
            emit(primitive, end - start, w, [&](uint32_t i) { return read(start + i); });
            start = end + 1;
        }
    r.count = w.n, r.lowest = w.lowest, r.highest = w.highest;
    return r;
}
} // namespace gpu
