// SPDX-License-Identifier: MIT
// Guest index lists and primitive types to what Metal draws. Pure functions.
#pragma once
#include <cstddef>
#include <cstdint>

namespace gpu
{
enum HostPrimitive : uint8_t { HOST_POINTS, HOST_LINES, HOST_LINE_STRIP, HOST_TRIANGLES, HOST_TRIANGLE_STRIP };

struct IndexSource
{
    const uint8_t *data = nullptr;      // guest memory; null: 0, 1, 2...
    bool wide = false;                  // 32 bit
    uint8_t endian = 0;
    uint32_t count = 0;
    bool restart = false;
    uint32_t restart_index = 0;         // 24 bits
};

struct IndexResult
{
    HostPrimitive primitive = HOST_TRIANGLES;
    bool direct = false;                // no index list: draw `count` vertices from 0
    uint32_t count = 0;                 // host indices or vertices
    bool wide = false;
    uint32_t lowest = ~0u, highest = 0; // guest indices used, before the index offset; lowest > highest: none
};

// Space to reserve in `out`, in bytes.
size_t index_bytes(uint32_t primitive, uint32_t count);
// Rectangle lists come out as the plain guest list, 32 bit: the vertex shader makes six host vertices of three.
IndexResult convert_indices(uint32_t primitive, const IndexSource &source, void *out);
} // namespace gpu
