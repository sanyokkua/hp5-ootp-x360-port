// SPDX-License-Identifier: MIT
// From the register file to what a draw or a resolve means. Pure functions: `r` is the register file in host order.
#pragma once
#include "registers.h"
#include <algorithm>

namespace gpu
{
struct Rect
{
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    bool empty() const { return x1 <= x0 || y1 <= y0; }
    int width() const { return x1 - x0; }
    int height() const { return y1 - y0; }
    bool operator==(const Rect &) const = default;
};
inline Rect intersect(const Rect &a, const Rect &b) { return {std::max(a.x0, b.x0), std::max(a.y0, b.y0), std::min(a.x1, b.x1), std::min(a.y1, b.y1)}; }

// ---- EDRAM: 2048 tiles of 80 x 16 samples of 32 bits ------------------------------------------------------------------
constexpr uint32_t EDRAM_TILES = 2048;
enum ColourFormat : uint8_t
{
    CF_8_8_8_8 = 0, CF_8_8_8_8_GAMMA = 1, CF_2_10_10_10 = 2, CF_2_10_10_10_FLOAT = 3, CF_16_16 = 4, CF_16_16_16_16 = 5,
    CF_16_16_FLOAT = 6, CF_16_16_16_16_FLOAT = 7, CF_2_10_10_10_AS_16 = 10, CF_2_10_10_10_FLOAT_AS_16 = 12, CF_32_FLOAT = 14, CF_32_32_FLOAT = 15,
};
constexpr bool colour_is_64bit(uint32_t format) { return format == CF_16_16_16_16 || format == CF_16_16_16_16_FLOAT || format == CF_32_32_FLOAT; }

struct SurfaceLayout
{
    uint16_t base = 0, pitch = 0;       // tiles, pixels
    uint8_t msaa = 0;                   // 0, 1, 2 = 1, 2, 4 samples
    uint8_t format = 0;                 // colour or depth format
    bool depth = false;
    uint32_t tiles_per_row() const { return ((uint32_t)(pitch << (msaa == 2)) + 79) / 80 << (!depth && colour_is_64bit(format)); }
    uint32_t rows_per_tile() const { return 16u >> (msaa > 0); }                   // pixel rows in a row of tiles
    uint32_t rows() const { return pitch ? (EDRAM_TILES - std::min<uint32_t>(base, EDRAM_TILES)) / tiles_per_row() * rows_per_tile() : 0; }
    uint64_t key() const { return (uint64_t)base | (uint64_t)pitch << 16 | (uint64_t)msaa << 32 | (uint64_t)format << 40 | (uint64_t)depth << 48; }
};
SurfaceLayout colour_layout(const uint32_t *r, int index);
SurfaceLayout depth_layout(const uint32_t *r);

// ---- predicated tiling --------------------------------------------------------------------------------------------------
// D3D replays a scene for each EDRAM-sized tile. We draw the first replay over the whole picture and leave the others out.
enum class TilePass { None, First, Later };
TilePass tile_pass(const uint32_t *r, uint64_t bin_select);
// ---- draws --------------------------------------------------------------------------------------------------------------
Rect window_scissor(const uint32_t *r);                         // window and screen scissor, in target pixels
bool viewport_rect(const uint32_t *r, Rect &out);               // false: positions are pixels already

// The first tile's bounds after one more draw of its pass. known: from the draws before, empty when none. A scissor that is
// larger than EDRAM (a clear with everything open) is no tile and tells nothing.
Rect first_tile_bounds(const uint32_t *r, const Rect &known);

struct DrawArea
{
    Rect clip;                          // pixels this draw may touch, inside the surface
    int width = 0, height = 0;          // the surface must be at least this large
};
// known: size of the picture in these surfaces so far, 0 when new. tile: the first tile's bounds (TilePass::First).
DrawArea draw_area(const uint32_t *r, TilePass pass, const Rect &tile, int known_width, int known_height, uint32_t edram_rows);

struct Transform                        // XeDraw's position fields, and Metal's viewport depth range
{
    float scale[3], offset[3];
    double z_near = 0, z_far = 1;
    float slope_bias = 0;
};
Transform draw_transform(const uint32_t *r, int width, int height, int resolution_scale, bool first_sample_centred = false);

struct DepthStencil                     // equal values share one Metal object
{
    uint32_t control = 0;               // RB_DEPTHCONTROL, normalised: 0x700 | 0x70 = nothing to do
    uint32_t masks = 0;                 // front read, write, back read, write
    bool operator==(const DepthStencil &) const = default;
};
DepthStencil depth_stencil(const uint32_t *r);
bool uses_depth(const uint32_t *r);                             // depth or stencil on
bool writes_z(const uint32_t *r);                               // the depth itself
bool writes_stencil(const uint32_t *r);
bool writes_depth(const uint32_t *r);                           // may change depth or stencil
constexpr uint32_t NO_BLEND = 0x00010001;
uint32_t blend_control(const uint32_t *r, int target);          // NO_BLEND when it does nothing
bool culls_everything(const uint32_t *r, uint32_t primitive);

// ---- resolves -----------------------------------------------------------------------------------------------------------
struct ResolveInfo
{
    bool depth = false, copies = false, clears_colour = false, clears_depth = false, swap_red_blue = false, array = false, is_signed = false;
    uint8_t source = 0, samples = 0, command = 0;               // colour target, RB_COPY_CONTROL's sample choice
    uint8_t endian = 0, format = 0, slice = 0;
    int exponent = 0;
    SurfaceLayout surface;
    Rect rect;                                                  // in the target (after the window offset)
    int offset_x = 0, offset_y = 0;                             // the window offset
    int to_x = 0, to_y = 0;                                     // rect's corner in the destination
    uint32_t base = 0, pitch = 0, height = 0;                   // destination
    uint32_t clear_colour = 0, clear_colour_low = 0, clear_depth = 0;
};
// corners: the three vertices of vertex fetch constant 0.
ResolveInfo resolve_info(const uint32_t *r, const float corners[6]);

struct Colour { float v[4]; };
Colour unpack_colour(uint32_t format, uint32_t high, uint32_t low);     // a clear value as stored in EDRAM
float unpack_7e3(uint32_t v);
} // namespace gpu
