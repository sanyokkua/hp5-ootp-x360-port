R"MSL(
// SPDX-License-Identifier: MIT
// Compile with safe maths (NaN and infinity rules matter) and preserveInvariance = true (the position is [[invariant]]).
// Ask for language version 3.0: the texture classes of the newest one cost 0.6 s for every library (3.0: 0.06 s).
#include <metal_stdlib>
using namespace metal;

struct XeFlow { uint bools[8]; uint loops[32]; };

// Position: the renderer describes how a guest position becomes host clip space, per axis:
//     host clip.xyz = guest.xyz * position_scale.xyz + position_offset.xyz * w
// "guest" is clip space, or guest pixels where the viewport transform is off. For x with S, O = viewport scale and offset
// (1 and 0 when their VTE bits are off), D = window offset (if on) + 0.5 when PA_SU_VTX_CNTL bit 0 is 0, W = target width:
//     position_scale.x = 2 S / W        position_offset.x = 2 (O + D) / W - 1
// y is the same with the sign turned (guest rows go down):
//     position_scale.y = -2 S / H       position_offset.y = 1 - 2 (O + D) / H
// z: position_scale.z = S, position_offset.z = O. The w components are not used.
// VTE bits 8, 9 (already divided by w) and 10 (w is w, not 1/w) are handled in xe_position().
//
// Vertices: with index_mode 0 the vertex_id is the guest index (before index_offset): the host's own index buffer, with
// quads, fans and loops already expanded. With index_mode 1 or 2 the host draws vertex_id 0, 1, 2... and the indices come
// from `indices`; then `primitive` 5, 15 (fan: 3 host vertices a triangle), 12 (line loop: 2 a segment), 13 (quads: 6 a
// quad) and 14 (quad strip: 6 a quad) are expanded here.
// Rectangles (8) need ShaderVariant::rectangle: 6 host vertices for each 3 guest ones, in every index_mode.
// All buffers must be bound, even when unused.
struct XeDraw
{
    float4 position_scale;
    float4 position_offset;
    uint   vte_flags;           // PA_CL_VTE_CNTL
    uint   index_mode;          // 0: vertex_id is the guest index; 1: 16 bit; 2: 32 bit indices from `indices`
    uint   index_endian;
    int    index_offset;        // VGT_INDX_OFFSET, signed
    uint   index_first;         // first index in `indices`, counted in indices
    uint   primitive;           // guest primitive type, see above
    float  alpha_reference;
    uint   alpha_function;      // guest compare function, 7 = always
    float2 pixel_scale;         // host pixels per guest pixel
    float2 target_size;         // guest pixels
    uint   edge_fix;            // finer than the console, by scale or samples: move screen-space edges out by half a guest pixel
    uint   vertex_count;        // guest vertices of the draw (line loops)
    uint   small_float;         // bit mask: colour targets of 7e3 floats, which hold 0 to 31.875 and alpha 0 to 1
    uint   alpha_to_mask;       // 0: off, else 0x100 | the four 2 bit offsets of a 2x2 block of pixels
};

// `address` counts dwords; bit 31: in `copies` instead of `memory`. Reads at or past size_dwords give 0, so
// address + size_dwords must stay inside the buffer.
struct XeVertexFetch { uint address; uint size_dwords; uint endian; uint stride; };

// The shader applies the sign modes, the exponent and the swizzle to what the view returns. 128 bytes; `reserved` starts at 112.
struct XeTexture
{
    texture1d<float>       t1;
    texture2d_array<float> t2;  // plain 2D textures are arrays of one layer
    texture3d<float>       t3;
    texturecube<float>     tc;
    sampler samplers[4];
    float4 size;                // guest width, height, depth or layers, 1 when the picture is a depth texture
    float  lod_bias;            // the fetch constant's bias, in levels
    uint   swizzle;             // fetch constant dword 3 bits 1-12; 0x688 = nothing to do
    uint   signs;               // dword 0 bits 2-9: 0 unsigned, 1 signed, 2 biased, 3 gamma
    uint   flags;               // XE_TEXTURE_*
    float  exponent;            // 2^exp_adjust (times 2^bits - 1 for integer formats): 1 for most textures
    uint3  reserved;
};
constant uint XE_TEXTURE_STACKED = 1;       // the constant is a 2D array: 3D fetches use t2
constant uint XE_TEXTURE_POINT = 2;         // the constant's own mag filter is point
constant uint XE_TEXTURE_MIP_POINT = 4;     // the constant's own mip filter is point or base map
constant uint XE_TEXTURE_SIGNED_VIEW = 8;   // the view has a signed format. Else sign mode 1 expects 8 bit unsigned data
constant uint XE_TEXTURE_BORDER_X = 16;     // clamp mode 6 or 7; y and z are the next two bits

// ---- vertices ---------------------------------------------------------------------------------------------------------
// Host vertex to position in the guest's index list.
static inline uint xe_guest_vertex(uint id, constant XeDraw &draw)
{
    if (draw.index_mode == 0) return id;
    switch (draw.primitive)
    {
    case 5: case 15: return id % 3 == 0 ? 0 : id / 3 + id % 3;
    case 12: { uint n = id / 2 + (id & 1); return n >= draw.vertex_count ? 0 : n; }
    case 13: return id / 6 * 4 + ((0x320210u >> (id % 6 * 4)) & 7);
    case 14: return id / 6 * 2 + ((0x230310u >> (id % 6 * 4)) & 7);
    default: return id;
    }
}

static inline uint4 xe_swap(uint4 w, uint endian)
{
    if (endian == 1 || endian == 2) w = ((w >> 8) & 0x00FF00FFu) | ((w & 0x00FF00FFu) << 8);
    if (endian >= 2) w = rotate(w, uint4(16));
    return w;
}

static inline uint xe_index(uint n, const device uint *indices, constant XeDraw &draw)
{
    if (draw.index_mode == 1)
    {
        n += draw.index_first;
        if (draw.index_endian == 3) n ^= 1;
        uint half_word = (indices[n >> 1] >> ((n & 1) * 16)) & 0xFFFF;
        n = draw.index_endian == 1 || draw.index_endian == 2 ? (half_word >> 8) | ((half_word & 0xFF) << 8) : half_word;
    }
    else if (draw.index_mode == 2) n = xe_swap(uint4(indices[n + draw.index_first]), draw.index_endian).x;
    return (n + uint(draw.index_offset)) & 0xFFFFFF;
}

static inline float4 xe_position(float4 p, constant XeDraw &draw)
{
    if (!(draw.vte_flags & 0x400)) p.w = 1.0f / p.w;
    if (draw.vte_flags & 0x100) p.xy *= p.w;
    if (draw.vte_flags & 0x200) p.z *= p.w;
    p.xyz = p.xyz * draw.position_scale.xyz + draw.position_offset.xyz * p.w;
    if (draw.edge_fix && p.w == 1.0f)
    {
        // Guest pixels, half pixel included: the target's left and top edge arrive as 0.5.
        float2 pixel = float2(p.x + 1.0f, 1.0f - p.y) * 0.5f * draw.target_size;
        if (abs(pixel.x - 0.5f) < 1.0f / 64) p.x = -1.0f;
        if (abs(pixel.y - 0.5f) < 1.0f / 64) p.y = 1.0f;
    }
    return p;
}

// Rectangle list: which of the three vertices has the right angle (it is opposite the longest edge).
static inline uint xe_rectangle_corner(float4 a, float4 b, float4 c, constant XeDraw &draw)
{
    float2 pa = a.xy / a.w * draw.target_size, pb = b.xy / b.w * draw.target_size, pc = c.xy / c.w * draw.target_size;
    float opposite_a = distance_squared(pb, pc), opposite_b = distance_squared(pa, pc), opposite_c = distance_squared(pa, pb);
    if (opposite_b > opposite_a && opposite_b >= opposite_c) return 1;
    return opposite_c > opposite_a && opposite_c > opposite_b ? 2 : 0;
}

// `words` dwords of a vertex, endian swapped; what lies outside the stream reads 0.
template <int words>
static inline uint4 xe_words(const device uint *memory, const device uint *copies, constant XeVertexFetch &stream, int offset)
{
    const device uint *data = (stream.address >> 31 ? copies : memory) + (stream.address & 0x7FFFFFFF);
    const uint first = uint(offset), size = stream.size_dwords;
    uint4 w = 0;
    if (first < size && size - first >= uint(words))
    {
        if (words == 1) w.x = data[first];
        else if (words == 2) w.xy = uint2(*(const device packed_uint2 *)(data + first));
        else if (words == 3) w.xyz = uint3(*(const device packed_uint3 *)(data + first));
        else w = uint4(*(const device packed_uint4 *)(data + first));
    }
    else for (uint i = 0; i < uint(words); i++) if (first + i < size) w[i] = data[first + i];
    return xe_swap(w, stream.endian);
}
// Bit fields: `left` moves the field to the top, `right` down to bit 0.
static inline float4 xe_unsigned(uint4 w, uint4 left, uint4 right) { return float4((w << left) >> right); }
static inline float4 xe_signed(uint4 w, uint4 left, uint4 right) { return float4(as_type<int4>(w << left) >> as_type<int4>(right)); }
// Half floats of the console: exponent 31 is a normal large number.
static inline float4 xe_half(uint4 h)
{
    uint4 bits = h & 0x7FFF;
    float4 f = select(as_type<float4>((bits << 13) + (112u << 23)), float4(bits) * 0x1p-24f, bits < 0x400);
    return select(f, -f, (h & 0x8000) != 0);
}

// A fetch whose layout comes with the draw: FetchRow of disc_shaders.h. The same values as the code for one known layout, bit by bit.
struct XeFetchRow { uint stream; int offset; uint words, kind; uint4 word, left, right; float4 scale; float exponent; uint reserved[3]; };
static inline float4 xe_fetch(const device uint *memory, const device uint *copies, constant XeVertexFetch *streams, constant XeFetchRow &row, int index)
{
    constant XeVertexFetch &stream = streams[row.stream];
    const device uint *data = (stream.address >> 31 ? copies : memory) + (stream.address & 0x7FFFFFFF);
    const uint first = uint(index * int(stream.stride) + row.offset);
    uint4 w = 0;
    for (uint i = 0; i < 4; i++) if (i < row.words && first + i < stream.size_dwords) w[i] = data[first + i];
    w = xe_swap(w, stream.endian);
    float4 v;
    if ((row.kind & 3) == 0) v = as_type<float4>(w);
    else if ((row.kind & 3) == 1) v = xe_half(uint4(w.x & 0xFFFF, w.x >> 16, w.y & 0xFFFF, w.y >> 16));
    else if (row.kind & 16) v = unpack_unorm4x8_to_float(w.x);
    else
    {
        const uint4 parts = uint4(w[row.word.x], w[row.word.y], w[row.word.z], w[row.word.w]);
        v = (row.kind & 3) == 2 ? xe_unsigned(parts, row.left, row.right) : xe_signed(parts, row.left, row.right);
        if (row.kind & 4) v = 2.0f * v + 1.0f;
        v *= row.scale;
        if (row.kind & 8) v = max(v, -1.0f);
    }
    if (row.exponent != 1.0f) v *= row.exponent;
    const uint4 from = uint4(row.kind >> 8, row.kind >> 11, row.kind >> 14, row.kind >> 17) & 7;
    float4 r;
    for (uint i = 0; i < 4; i++) r[i] = from[i] < 4 ? v[from[i]] : from[i] == 5 ? 1.0f : 0.0f;
    return r;
}

// ---- arithmetic -------------------------------------------------------------------------------------------------------
// 0 times anything is +0, also infinity and NaN: the partner of a zero is made zero too.
template <typename T> static inline T xe_mad(T a, T b, T c) { return fma(select(a, T(0), b == T(0)), select(b, T(0), a == T(0)), c); }
template <typename T> static inline T xe_mul(T a, T b) { return xe_mad(a, b, T(0)); }
static inline float xe_dp2(float2 a, float2 b, float c)
{
    float2 x = select(a, float2(0), b == 0.0f), y = select(b, float2(0), a == 0.0f);
    return fma(x.y, y.y, fma(x.x, y.x, 0.0f)) + c;
}
static inline float xe_dp3(float3 a, float3 b)
{
    float3 x = select(a, float3(0), b == 0.0f), y = select(b, float3(0), a == 0.0f);
    return fma(x.z, y.z, fma(x.y, y.y, fma(x.x, y.x, 0.0f)));
}
static inline float xe_dp4(float4 a, float4 b)
{
    float4 x = select(a, float4(0), b == 0.0f), y = select(b, float4(0), a == 0.0f);
    return fma(x.w, y.w, fma(x.z, y.z, fma(x.y, y.y, fma(x.x, y.x, 0.0f))));
}
// A NaN in either gives b.
template <typename T> static inline T xe_max(T a, T b) { return select(b, a, a >= b); }
template <typename T> static inline T xe_min(T a, T b) { return select(b, a, a < b); }
template <typename T> static inline T xe_seq(T a, T b) { return select(T(0), T(1), a == b); }
template <typename T> static inline T xe_sne(T a, T b) { return select(T(0), T(1), a != b); }
template <typename T> static inline T xe_sgt(T a, T b) { return select(T(0), T(1), a > b); }
template <typename T> static inline T xe_sge(T a, T b) { return select(T(0), T(1), a >= b); }
template <typename T> static inline T xe_frc(T a) { return a - floor(a); }
static inline float xe_max4(float4 a) { return xe_max(xe_max(a.x, a.y), xe_max(a.z, a.w)); }

// (t, s, 2 x major axis, face) of a direction.
static inline float4 xe_cube(float3 d)
{
    float3 a = abs(d);
    if (a.z >= a.x && a.z >= a.y) return float4(-d.y, d.z < 0 ? -d.x : d.x, 2 * d.z, d.z < 0 ? 5 : 4);
    if (a.y >= a.x) return float4(d.y < 0 ? -d.z : d.z, d.x, 2 * d.y, d.y < 0 ? 3 : 2);
    return float4(-d.y, d.x < 0 ? d.z : -d.z, 2 * d.x, d.x < 0 ? 1 : 0);
}

// Suffix c: infinity becomes the largest float; suffix f: zero.
static inline float xe_limit(float a) { return isinf(a) ? copysign(FLT_MAX, a) : a; }
static inline float xe_flush(float a) { return isinf(a) ? copysign(0.0f, a) : a; }
static inline float xe_rsq(float a) { return rsqrt(a); }
static inline float xe_muls_prev2(float a, float b, float ps)
{
    return ps == -FLT_MAX || !isfinite(ps) || !isfinite(b) || b <= 0 ? -FLT_MAX : xe_mul(a, ps);
}
static inline int xe_address(float a, float round) { return int(floor(clamp(a, -256.0f, 255.0f) + round)); }

// Predicate instructions: `match` is the comparison with 0.
static inline float xe_setp(bool match, thread bool &p0) { p0 = match; return match ? 0.0f : 1.0f; }
static inline float xe_setp_push(float2 a_xw, bool2 match_xw, thread bool &p0)
{
    p0 = a_xw.y == 0 && match_xw.y;
    return a_xw.x == 0 && match_xw.x ? 0.0f : a_xw.x + 1.0f;
}
static inline float xe_setp_inv(float a, thread bool &p0) { p0 = a == 1; return p0 ? 0.0f : a == 0 ? 1.0f : a; }
static inline float xe_setp_pop(float a, thread bool &p0) { a -= 1; p0 = a <= 0; return p0 ? 0.0f : a; }
static inline float xe_setp_rstr(float a, thread bool &p0) { p0 = a == 0; return p0 ? 0.0f : a; }

static inline float4 xe_constant(constant float4 *constants, int index)
{
    float4 value = constants[clamp(index, 0, 255)];
    return index < 0 || index > 255 ? float4(0) : value;
}
static inline bool xe_bool(constant XeFlow &flow, uint index) { return (flow.bools[index >> 5] >> (index & 31)) & 1; }
static inline int xe_loop_count(uint loop) { return loop & 0xFF; }
static inline int xe_loop_start(uint loop) { return (loop >> 8) & 0xFF; }
static inline int xe_loop_address(int start, uint loop, int iteration)
{
    return clamp(start + iteration * (int(loop << 8) >> 24), -256, 256);
}

// ---- textures ---------------------------------------------------------------------------------------------------------
static inline float4 xe_texture_signs(float4 v, uint signs, uint flags)
{
    uint4 mode = (uint4(signs) >> uint4(0, 2, 4, 6)) & 3;
    float4 gamma = select(select(select(2 * v - 1, v - 0.25f, v < 0.75f), v * 0.5f - 0.0625f, v < 0.375f), v * 0.25f, v < 0.25f);
    float4 two_complement = (v * 255.0f - select(float4(0), float4(256), v >= 0.5f)) * (1.0f / 127);
    if (flags & XE_TEXTURE_SIGNED_VIEW) two_complement = v;
    v = select(v, max(two_complement, -1.0f), mode == 1);
    v = select(v, 2 * v - 1, mode == 2);
    return select(v, gamma, mode == 3);
}
// XE_PLAIN_TEXTURES: the renderer compiled this for draws whose textures need none of it (PipelineKey::plain_textures).
static inline float4 xe_texel(float4 v, constant XeTexture &t)
{
#ifdef XE_PLAIN_TEXTURES
    return v;
#endif
    if (t.signs) v = xe_texture_signs(v, t.signs, t.flags);
    v *= t.exponent;
    if (t.swizzle != 0x688)
    {
        uint4 code = (uint4(t.swizzle) >> uint4(0, 3, 6, 9)) & 7;
        bool4 odd = (code & 1) != 0;
        v = select(select(v.xxxx, v.yyyy, odd), select(v.zzzz, v.wwww, odd), (code & 2) != 0);
        v = select(v, float4(code & 1), (code & 4) != 0);
    }
    return v;
}
// Layer of a stacked texture from the normalised coordinate (nearest; 1/512 absorbs the rounding of n / layers).
static inline uint xe_layer(float z, constant XeTexture &t) { return uint(clamp(floor(z * t.size.z + 1.0f / 512), 0.0f, max(t.size.z - 1, 0.0f))); }
// The cube instruction's s and t (1..2) and face number, back to a direction.
static inline float3 xe_cube_direction(float2 st, float face)
{
    float s = 2 * st.x - 3, t = 2 * st.y - 3;
    switch (int(clamp(face + 0.5f, 0.0f, 5.0f)))
    {
    case 0: return float3(1, -t, -s);
    case 1: return float3(-1, -t, s);
    case 2: return float3(s, 1, t);
    case 3: return float3(s, -1, -t);
    case 4: return float3(s, -t, 1);
    default: return float3(-s, -t, -1);
    }
}

// Three ways to choose the level: a bias on the screen derivatives (pixel shaders), a given level, given gradients.
static inline float4 xe_sample_1d(constant XeTexture &t, uint s, float u) { return xe_texel(t.t1.sample(t.samplers[s], u), t); }

static inline float4 xe_sample_2d(constant XeTexture &t, uint s, float2 uv, bias lod) { return xe_texel(t.t2.sample(t.samplers[s], uv, 0, lod), t); }
static inline float4 xe_sample_2d(constant XeTexture &t, uint s, float2 uv, level lod) { return xe_texel(t.t2.sample(t.samplers[s], uv, 0, lod), t); }
static inline float4 xe_sample_2d(constant XeTexture &t, uint s, float2 uv, float3 h, float3 v, float scale)
{
    return xe_texel(t.t2.sample(t.samplers[s], uv, 0, gradient2d(h.xy * scale, v.xy * scale)), t);
}
template <typename L> static inline float4 xe_sample_3d(constant XeTexture &t, uint s, float3 uvw, L lod)
{
    if (t.flags & XE_TEXTURE_STACKED) return xe_texel(t.t2.sample(t.samplers[s], uvw.xy, xe_layer(uvw.z, t), lod), t);
    return xe_texel(t.t3.sample(t.samplers[s], uvw, lod), t);
}
static inline float4 xe_sample_3d(constant XeTexture &t, uint s, float3 uvw, float3 h, float3 v, float scale)
{
    if (t.flags & XE_TEXTURE_STACKED)
        return xe_texel(t.t2.sample(t.samplers[s], uvw.xy, xe_layer(uvw.z, t), gradient2d(h.xy * scale, v.xy * scale)), t);
    return xe_texel(t.t3.sample(t.samplers[s], uvw, gradient3d(h * scale, v * scale)), t);
}
template <typename L> static inline float4 xe_sample_cube(constant XeTexture &t, uint s, float3 direction, L lod)
{
    return xe_texel(t.tc.sample(t.samplers[s], direction, lod), t);
}
static inline float4 xe_sample_cube(constant XeTexture &t, uint s, float3 direction, float3 h, float3 v, float scale)
{
    return xe_texel(t.tc.sample(t.samplers[s], direction, gradientcube(h * scale, v * scale)), t);
}

// Computed LOD without limits (pixel shaders only).
static inline float xe_lod_2d(constant XeTexture &t, uint s, float2 uv) { return t.t2.calculate_unclamped_lod(t.samplers[s], uv); }
static inline float xe_lod_3d(constant XeTexture &t, uint s, float3 uvw)
{
    if (t.flags & XE_TEXTURE_STACKED) return t.t2.calculate_unclamped_lod(t.samplers[s], uvw.xy);
    return t.t3.calculate_unclamped_lod(t.samplers[s], uvw);
}
static inline float xe_lod_cube(constant XeTexture &t, uint s, float3 direction) { return t.tc.calculate_unclamped_lod(t.samplers[s], direction); }

// Filter codes of the instruction: 0 point, 1 linear, 2 base map, 3 from the constant.
static inline bool xe_is_point(uint filter, constant XeTexture &t, uint flag) { return filter == 3 ? (t.flags & flag) != 0 : filter != 1; }
// Interpolation factors the bilinear filter would use; w is the one between two levels. `axes`: 1 for each coordinate used.
static inline float4 xe_weights(constant XeTexture &t, float3 uvw, float3 axes, float lod, uint filter, uint mip)
{
    if (t.flags & XE_TEXTURE_STACKED) axes.z = 0;
    float3 w = xe_is_point(filter, t, XE_TEXTURE_POINT) ? float3(0) : xe_frc(uvw * t.size.xyz - 0.5f) * axes;
    return float4(w, xe_is_point(mip, t, XE_TEXTURE_MIP_POINT) ? 0.0f : xe_frc(max(lod, 0.0f)));
}
// How much of the filtered result is border colour.
static inline float xe_border_fraction(constant XeTexture &t, float3 uvw, uint filter)
{
    float3 position = uvw * t.size.xyz;
    const bool point = xe_is_point(filter, t, XE_TEXTURE_POINT);
    float3 first = floor(point ? position : position - 0.5f), part = point ? float3(0) : position - 0.5f - first;
    float3 inside = select(float3(0), 1 - part, first >= 0 && first < t.size.xyz)
                  + select(float3(0), part, first + 1 >= 0 && first + 1 < t.size.xyz);
    inside = select(float3(1), inside, (uint3(t.flags) & (uint3(XE_TEXTURE_BORDER_X) << uint3(0, 1, 2))) != 0);
    return 1 - inside.x * inside.y * inside.z;
}

// What a pixel writes. The host's target for 7e3 floats holds more than the console's: without this an alpha above 1 blends to
// negative colours.
static inline float4 xe_colour(float4 c, bool small_float) { return small_float ? clamp(c, 0.0f, float4(31.875f, 31.875f, 31.875f, 1.0f)) : c; }

// ---- pixels -----------------------------------------------------------------------------------------------------------
// The compare function's bits are: 1 less, 2 equal, 4 greater.
static inline bool xe_alpha_passes(float alpha, constant XeDraw &draw)
{
    const uint f = draw.alpha_function;
    return f == 7 || ((f & 1) && alpha < draw.alpha_reference) || ((f & 2) && alpha == draw.alpha_reference)
        || ((f & 4) && alpha > draw.alpha_reference);
}
// The samples to draw after the alpha test. With alpha to mask, alpha says how many of the console's 4 samples are drawn, and the offsets
// vary that over 2x2 pixels. Where the picture has fewer samples, neighbouring pixels stand for the missing ones.
static inline uint xe_alpha_mask(float alpha, float2 position, constant XeDraw &draw)
{
    if (!xe_alpha_passes(alpha, draw)) return 0;
    if (!draw.alpha_to_mask) return ~0u;
    const uint2 at = uint2(position);
    const uint samples = get_num_samples(), offset = draw.alpha_to_mask >> ((at.x & 1) * 2 + (at.y & 1) * 4) & 3, block = (at.x >> 1 & 1) * 2 + (at.y >> 1 & 1);
    const uint missing = 4 / samples;                           // console samples that one of ours stands for
    uint mask = 0;
    for (uint i = 0; i < samples; i++)
        if (alpha * 16 > float((i * missing + block % missing) * 4 + offset) + 0.5f) mask |= 1u << i;
    return mask;
}
// Pixel position with signs: x back face, y point, z line. Host front faces must be the guest's front faces.
static inline float4 xe_param_gen(float4 position, bool front, constant XeDraw &draw)
{
    float2 pixel = floor(position.xy / draw.pixel_scale);
    const bool line = draw.primitive == 2 || draw.primitive == 3 || draw.primitive == 12;
    return float4(copysign(pixel.x, front ? 1.0f : -1.0f), copysign(pixel.y, draw.primitive == 1 ? -1.0f : 1.0f), line ? -0.0f : 0.0f, 0);
}
)MSL"
