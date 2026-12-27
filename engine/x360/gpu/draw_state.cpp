// SPDX-License-Identifier: MIT
#include "draw_state.h"
#include "texture_layout.h"
#include <cmath>

namespace gpu
{
SurfaceLayout colour_layout(const uint32_t *r, int index)
{
    const uint32_t info = r[index ? RB_COLOR1_INFO + index - 1 : RB_COLOR_INFO], surface = r[RB_SURFACE_INFO];
    return {(uint16_t)bits(info, 0, 12), (uint16_t)bits(surface, 0, 14), (uint8_t)std::min(bits(surface, 16, 2), 2u), (uint8_t)bits(info, 16, 4), false};
}

SurfaceLayout depth_layout(const uint32_t *r)
{
    const uint32_t info = r[RB_DEPTH_INFO], surface = r[RB_SURFACE_INFO];
    return {(uint16_t)bits(info, 0, 12), (uint16_t)bits(surface, 0, 14), (uint8_t)std::min(bits(surface, 16, 2), 2u), (uint8_t)bits(info, 16, 1), true};
}

static int window_x(const uint32_t *r) { return signed_bits(r[PA_SC_WINDOW_OFFSET], 0, 15); }
static int window_y(const uint32_t *r) { return signed_bits(r[PA_SC_WINDOW_OFFSET], 16, 15); }

Rect window_scissor(const uint32_t *r)
{
    const uint32_t tl = r[PA_SC_WINDOW_SCISSOR_TL], br = r[PA_SC_WINDOW_SCISSOR_BR], stl = r[PA_SC_SCREEN_SCISSOR_TL], sbr = r[PA_SC_SCREEN_SCISSOR_BR];
    Rect w{(int)bits(tl, 0, 14), (int)bits(tl, 16, 14), (int)bits(br, 0, 14), (int)bits(br, 16, 14)};
    if (!bit(tl, 31))
    {
        const int x = window_x(r), y = window_y(r);
        w.x0 += x, w.x1 += x, w.y0 += y, w.y1 += y;
    }
    w = intersect(w, {(int)bits(stl, 0, 15), (int)bits(stl, 16, 15), (int)bits(sbr, 0, 15), (int)bits(sbr, 16, 15)});
    return intersect(w, {0, 0, 8192, 8192});
}

bool viewport_rect(const uint32_t *r, Rect &out)
{
    const uint32_t vte = r[PA_CL_VTE_CNTL];
    if (!bit(vte, 0) || !bit(vte, 2)) return false;
    const float xs = std::fabs(as_float(r[PA_CL_VPORT_XSCALE])), ys = std::fabs(as_float(r[PA_CL_VPORT_YSCALE]));
    float xo = bit(vte, 1) ? as_float(r[PA_CL_VPORT_XOFFSET]) : 0, yo = bit(vte, 3) ? as_float(r[PA_CL_VPORT_YOFFSET]) : 0;
    if (!(xs <= 16384) || !(ys <= 16384) || !(std::fabs(xo) <= 16384) || !(std::fabs(yo) <= 16384)) return false;
    if (bit(r[PA_SU_SC_MODE_CNTL], 16)) xo += window_x(r), yo += window_y(r);
    // The offset may carry D3D's half pixel: round to whole pixels.
    out = {(int)std::floor(xo - xs + 0.5f), (int)std::floor(yo - ys + 0.5f), (int)std::floor(xo + xs + 0.5f), (int)std::floor(yo + ys + 0.5f)};
    return !out.empty();
}

TilePass tile_pass(const uint32_t *r, uint64_t bin_select)
{
    if (!bits(r[RB_SURFACE_INFO], 16, 2)) return TilePass::None;
    if (window_x(r) || window_y(r)) return TilePass::Later;
    if (bin_select != ~0ull) return TilePass::First;
    Rect view;
    if (!viewport_rect(r, view)) return TilePass::None;
    const Rect s = window_scissor(r);
    const int pitch = (int)bits(r[RB_SURFACE_INFO], 0, 14);
    const bool below = s.x0 == 0 && s.y0 == 0 && s.x1 >= std::min(pitch, view.x1) && s.y1 < view.y1 && s.y1 % 32 == 0;
    const bool beside = s.x0 == 0 && s.y0 == 0 && s.x1 >= pitch && view.x1 > pitch;
    return below || beside ? TilePass::First : TilePass::None;
}

Rect first_tile_bounds(const uint32_t *r, const Rect &known)
{
    const Rect now = window_scissor(r);
    if (now.y1 > (int)std::min(colour_layout(r, 0).rows(), depth_layout(r).rows())) return known;
    return {0, 0, std::max(known.x1, now.x1), std::max(known.y1, now.y1)};
}

DrawArea draw_area(const uint32_t *r, TilePass pass, const Rect &tile, int known_width, int known_height, uint32_t edram_rows)
{
    DrawArea a;
    Rect view, clip = window_scissor(r);
    const bool has_view = viewport_rect(r, view);
    const int pitch = (int)bits(r[RB_SURFACE_INFO], 0, 14);
    if (pass == TilePass::First)
    {
        // A view wholly beyond the first tile has an empty scissor in it. The later tiles, which are not drawn, would show it.
        if (clip.empty() && has_view && (view.x0 >= tile.x1 || view.y0 >= tile.y1)) clip = view;
        if (clip.x1 >= tile.x1) clip.x1 = has_view ? std::max(clip.x1, view.x1) : std::max(clip.x1, known_width);
        if (clip.y1 >= tile.y1) clip.y1 = has_view ? std::max(clip.y1, view.y1) : std::max(clip.y1, known_height);
        if (!has_view && (tile.empty() || window_scissor(r).y1 > (int)edram_rows)) clip = intersect(clip, {0, 0, std::max(pitch, known_width), std::max((int)edram_rows, known_height)});      // an open clear
        clip = intersect(clip, {0, 0, std::max(pitch, 2560), 2560});
    }
    else
    {
        // A scissor left wide open says nothing about the size of the picture.
        if (!has_view && clip.y1 >= 4096) clip.y1 = known_height ? known_height : pitch;
        clip = intersect(clip, {0, 0, pitch, (int)edram_rows});
    }
    // The hardware lets geometry out of the viewport up to the scissor. Without tiles nothing else holds it back.
    if (has_view && bits(r[RB_SURFACE_INFO], 16, 2)) clip = intersect(clip, view);
    a.clip = clip;
    if (!clip.empty()) a.width = std::max(clip.x1, pass == TilePass::First ? 0 : pitch), a.height = (clip.y1 + 7) & ~7;
    return a;
}

Transform draw_transform(const uint32_t *r, int width, int height, int resolution_scale, bool first_sample_centred)
{
    const uint32_t vte = r[PA_CL_VTE_CNTL], mode = r[PA_SU_SC_MODE_CNTL];
    auto scale = [&](int enable, Register reg) { return bit(vte, enable) ? as_float(r[reg]) : 1.0f; };
    auto offset = [&](int enable, Register reg) { return bit(vte, enable) ? as_float(r[reg]) : 0.0f; };
    const float half = bit(r[PA_SU_VTX_CNTL], 0) ? 0.0f : 0.5f;          // D3D 9: pixel centres on whole numbers
    const float wx = bit(mode, 16) ? (float)window_x(r) : 0, wy = bit(mode, 16) ? (float)window_y(r) : 0;
    const float to_x = 2.0f / (float)width, to_y = -2.0f / (float)height;
    float x = offset(1, PA_CL_VPORT_XOFFSET), y = offset(3, PA_CL_VPORT_YOFFSET);
    if (first_sample_centred && bits(r[RB_SURFACE_INFO], 16, 2) == 1)     // exact: these numbers have few bits
    {
        const float moved_x = x - std::fabs(scale(0, PA_CL_VPORT_XSCALE)), moved_y = y - std::fabs(scale(2, PA_CL_VPORT_YSCALE));
        if (moved_x - std::floor(moved_x) == 0.75f && moved_y - std::floor(moved_y) == 0.25f) x += 0.25f, y -= 0.25f;
    }

    Transform t;
    t.scale[0] = scale(0, PA_CL_VPORT_XSCALE) * to_x;
    t.offset[0] = (x + wx + half) * to_x - 1;
    t.scale[1] = scale(2, PA_CL_VPORT_YSCALE) * to_y;
    t.offset[1] = (y + wy + half) * to_y + 1;
    t.scale[2] = scale(4, PA_CL_VPORT_ZSCALE);
    t.offset[2] = offset(5, PA_CL_VPORT_ZOFFSET);
    // Let the host clip where the console clips: at z = 0 and z = w, before the depth range is applied.
    const double z_near = t.offset[2], z_far = z_near + t.scale[2];
    float unit = 1;
    if (bit(vte, 4) && z_near >= 0 && z_near <= 1 && z_far >= 0 && z_far <= 1 && z_far != z_near)
    {
        t.z_near = z_near, t.z_far = z_far;
        unit = t.scale[2];
        t.scale[2] = 1, t.offset[2] = 0;
    }
    if (bit(mode, 11))                                                    // polygon offset of front faces
    {
        t.offset[2] += as_float(r[PA_SU_POLY_OFFSET_FRONT_OFFSET]) / unit;
        t.slope_bias = as_float(r[PA_SU_POLY_OFFSET_FRONT_SCALE]) / 16.0f * (float)resolution_scale;
    }
    return t;
}

bool uses_depth(const uint32_t *r) { return r[RB_DEPTHCONTROL] & 3; }

bool writes_z(const uint32_t *r) { return bit(r[RB_DEPTHCONTROL], 1) && bit(r[RB_DEPTHCONTROL], 2); }
bool writes_depth(const uint32_t *r) { return writes_z(r) || writes_stencil(r); }
bool writes_stencil(const uint32_t *r)
{
    if (!bit(r[RB_DEPTHCONTROL], 0)) return false;
    const DepthStencil d = depth_stencil(r);
    const bool front = bits(d.control, 11, 9) && bits(d.masks, 8, 8), back = bits(d.control, 23, 9) && bits(d.masks, 24, 8);
    return front || back;
}

DepthStencil depth_stencil(const uint32_t *r)
{
    const uint32_t c = r[RB_DEPTHCONTROL], front = r[RB_STENCILREFMASK], back = bit(c, 7) ? r[RB_STENCILREFMASK_BF] : front;
    DepthStencil d;
    d.control = bit(c, 1) ? c & 0x76 : 0x70;
    if (!bit(c, 0)) return d.control |= 0x700, d;
    const uint32_t front_ops = bits(c, 8, 12), back_ops = bit(c, 7) ? bits(c, 20, 12) : front_ops;
    d.control |= 1 | front_ops << 8 | back_ops << 20;
    d.masks = bits(front, 8, 8) | bits(front, 16, 8) << 8 | bits(back, 8, 8) << 16 | bits(back, 16, 8) << 24;
    return d;
}

uint32_t blend_control(const uint32_t *r, int target)
{
    uint32_t c = r[target ? RB_BLENDCONTROL1 + target - 1 : RB_BLENDCONTROL0] & 0x1FFF1FFF;
    // Minimum and maximum ignore the factors.
    if (bits(c, 5, 3) == 2 || bits(c, 5, 3) == 3) c = (c & ~0x1F1Fu) | 0x0101;
    if (bits(c, 21, 3) == 2 || bits(c, 21, 3) == 3) c = (c & ~0x1F1F0000u) | 0x01010000;
    return c;
}

bool culls_everything(const uint32_t *r, uint32_t primitive)
{
    const bool polygon = (primitive >= TRIANGLE_LIST && primitive <= TRIANGLE_STRIP) || (primitive >= QUAD_LIST && primitive <= POLYGON);
    return polygon && (r[PA_SU_SC_MODE_CNTL] & 3) == 3;
}

ResolveInfo resolve_info(const uint32_t *r, const float corners[6])
{
    ResolveInfo c;
    const uint32_t control = r[RB_COPY_CONTROL], info = r[RB_COPY_DEST_INFO], pitch = r[RB_COPY_DEST_PITCH];
    c.source = (uint8_t)bits(control, 0, 3), c.samples = (uint8_t)bits(control, 4, 3), c.command = (uint8_t)bits(control, 20, 2);
    c.clears_colour = bit(control, 8), c.clears_depth = bit(control, 9);
    c.depth = c.source == 4;
    c.copies = c.command != 3 && c.source <= 4;
    c.surface = c.depth ? depth_layout(r) : colour_layout(r, std::min<int>(c.source, 3));
    c.base = r[RB_COPY_DEST_BASE] & 0x1FFFFFFF;
    c.pitch = bits(pitch, 0, 14), c.height = bits(pitch, 16, 14);
    c.endian = (uint8_t)bits(info, 0, 3), c.array = bit(info, 3), c.slice = (uint8_t)bits(info, 4, 3);
    c.format = (uint8_t)plain_format(bits(info, 7, 6));
    c.is_signed = bits(info, 13, 3) == 1;                        // the number type: 0 unsigned fraction, 1 signed fraction
    c.exponent = signed_bits(info, 16, 6), c.swap_red_blue = bit(info, 24);
    if (c.depth) c.format = c.surface.format ? TF_24_8_FLOAT : TF_24_8, c.exponent = 0, c.swap_red_blue = false;
    c.clear_colour = r[RB_COLOR_CLEAR], c.clear_colour_low = r[RB_COLOR_CLEAR_LO], c.clear_depth = r[RB_DEPTH_CLEAR];

    // The hardware's rasteriser: 16.8 fixed point, then whole 8 x 8 blocks.
    const float half = bit(r[PA_SU_VTX_CNTL], 0) ? 0.0f : 0.5f;
    auto pixel = [&](float v) { return ((int)std::floor((std::clamp(v, -16384.0f, 16384.0f) + half) * 256.0f + 0.5f) + 127) >> 8; };
    Rect q{pixel(std::min({corners[0], corners[2], corners[4]})), pixel(std::min({corners[1], corners[3], corners[5]})),
           pixel(std::max({corners[0], corners[2], corners[4]})), pixel(std::max({corners[1], corners[3], corners[5]}))};
    c.offset_x = window_x(r), c.offset_y = window_y(r);
    if (bit(r[PA_SU_SC_MODE_CNTL], 16)) q.x0 += c.offset_x, q.x1 += c.offset_x, q.y0 += c.offset_y, q.y1 += c.offset_y;
    q = intersect(q, window_scissor(r));
    q = intersect({q.x0 & ~7, q.y0 & ~7, (q.x1 + 7) & ~7, (q.y1 + 7) & ~7}, {0, 0, c.surface.pitch, (int)c.surface.rows()});
    c.rect = q;
    // The destination counts from the tile's corner: D3D has already put the tile's place into the base (640 pixels = 20 pages).
    c.to_x = q.x0, c.to_y = q.y0;
    return c;
}

float unpack_7e3(uint32_t v)
{
    const uint32_t exponent = v >> 7 & 7, mantissa = v & 127;
    return exponent ? std::ldexp(1.0f + (float)mantissa / 128.0f, (int)exponent - 3) : std::ldexp((float)mantissa / 128.0f, -2);
}

static float half_to_float(uint32_t h)
{
    __fp16 f;
    const uint16_t v = (uint16_t)h;
    __builtin_memcpy(&f, &v, 2);
    return f;
}

Colour unpack_colour(uint32_t format, uint32_t v, uint32_t low)
{
    auto snorm = [](uint32_t x) { return std::max((float)(int16_t)x / 32767.0f, -1.0f) * 32.0f; };
    switch (format)
    {
    case CF_2_10_10_10: case CF_2_10_10_10_AS_16:
        return {{(float)bits(v, 0, 10) / 1023, (float)bits(v, 10, 10) / 1023, (float)bits(v, 20, 10) / 1023, (float)(v >> 30) / 3}};
    case CF_2_10_10_10_FLOAT: case CF_2_10_10_10_FLOAT_AS_16:
        return {{unpack_7e3(bits(v, 0, 10)), unpack_7e3(bits(v, 10, 10)), unpack_7e3(bits(v, 20, 10)), (float)(v >> 30) / 3}};
    case CF_16_16: return {{snorm(v), snorm(v >> 16), 0, 1}};
    case CF_16_16_16_16: return {{snorm(low), snorm(low >> 16), snorm(v), snorm(v >> 16)}};
    case CF_16_16_FLOAT: return {{half_to_float(v), half_to_float(v >> 16), 0, 1}};
    case CF_16_16_16_16_FLOAT: return {{half_to_float(low), half_to_float(low >> 16), half_to_float(v), half_to_float(v >> 16)}};
    case CF_32_FLOAT: return {{as_float(v), 0, 0, 1}};
    case CF_32_32_FLOAT: return {{as_float(low), as_float(v), 0, 1}};
    default: return {{(float)(v & 255) / 255, (float)(v >> 8 & 255) / 255, (float)(v >> 16 & 255) / 255, (float)(v >> 24) / 255}};
    }
}
} // namespace gpu
