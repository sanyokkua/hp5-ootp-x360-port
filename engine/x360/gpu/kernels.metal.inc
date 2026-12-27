R"MSL(
// SPDX-License-Identifier: MIT
// Our own work on the console's memory: resolve, untile, the front buffer, clears. Arguments: kernel_arguments.h.
#include <metal_stdlib>
using namespace metal;

struct ResolveArguments
{
    uint from[2], to[2], size[2];
    uint base, pitch, rows, format, endian, log2_bytes, sample_mask, scale;
    float exponent;
    uint flags, slice, image_x, image_y;
};
constant uint RESOLVE_SWAP = 1, RESOLVE_IMAGE = 2, RESOLVE_GUEST_IMAGE = 4, RESOLVE_3D = 8, RESOLVE_SIGNED = 16, RESOLVE_FIXED = 32;
struct UntileArguments { uint base, pitch, rows, log2_bytes, endian, x, y, z, size[2], out_row_bytes, flags; };
constant uint UNTILE_3D = 1, UNTILE_DEPTH = 2, UNTILE_FLOAT_DEPTH = 4, UNTILE_LINEAR = 8;
struct PresentArguments { uint swizzle, use_ramp, size[2]; };
struct ClearArguments { float4 rect, colour; float depth, reserved[3]; };

// ---- addresses: texture_layout.cpp has the same ----------------------------------------------------------------------
static uint place(uint linear, uint y, uint pipe, uint bank)
{
    return (linear & 15) | (y & 1) << 4 | (linear >> 4 & 1) << 5 | pipe << 6 | (linear >> 5 & 7) << 8 | bank << 11 | linear >> 8 << 12;
}
static uint tiled_2d(uint x, uint y, uint pitch, uint b)
{
    uint tile = (y >> 5) * (pitch >> 5) + (x >> 5), inside = (x & 7) | (y >> 1 & 7) << 3;
    return place((tile * 64 + inside) << b, y, (x >> 3 & 3) ^ (y >> 3 & 1) << 1, y >> 4 & 1);
}
static uint tiled_3d(uint x, uint y, uint z, uint pitch, uint rows, uint b)
{
    uint tile = ((z >> 2) * (rows >> 4) + (y >> 4)) * (pitch >> 5) + (x >> 5);
    uint inside = (x & 7) | (y >> 1 & 3) << 3 | (z & 3) << 5, bank = (y >> 3 ^ z >> 2) & 1;
    return place((tile * 128 + inside) << b, y, (x >> 3 & 3) ^ bank << 1, bank);
}
static uint swap_word(uint v, uint mode)
{
    if (mode == 1 || mode == 2) v = (v & 0x00FF00FF) << 8 | (v >> 8 & 0x00FF00FF);
    if (mode == 2 || mode == 3) v = v << 16 | v >> 16;
    return v;
}
static uint4 swap_words(uint4 v, uint mode)
{
    if (mode == 4) return uint4(swap_word(v.y, 2), swap_word(v.x, 2), swap_word(v.w, 2), swap_word(v.z, 2));
    if (mode == 5) return uint4(swap_word(v.w, 2), swap_word(v.z, 2), swap_word(v.y, 2), swap_word(v.x, 2));
    return uint4(swap_word(v.x, mode), swap_word(v.y, mode), swap_word(v.z, mode), swap_word(v.w, mode));
}
// Bytes and halves move inside their word.
static uint swap_address(uint a, uint mode, uint b)
{
    if (b == 0) return a ^ (mode == 1 ? 1 : mode == 2 ? 3 : mode == 3 ? 2 : 0);
    if (b == 1) return a ^ (mode == 2 || mode == 3 ? 2 : 0);
    return a;
}
static void store_block(device uchar *memory, uint address, uint4 v, uint endian, uint b)
{
    address = swap_address(address, endian, b);
    if (b == 0) memory[address] = uchar(v.x);
    else if (b == 1) *(device ushort *)(memory + address) = ushort(endian == 1 || endian == 2 ? (v.x & 255) << 8 | (v.x >> 8 & 255) : v.x);
    else
    {
        v = swap_words(v, endian);
        device uint *out = (device uint *)(memory + address);
        for (uint i = 0; i < 1u << (b - 2); i++) out[i] = v[i];
    }
}
static uint4 load_block(const device uchar *memory, uint address, uint endian, uint b)
{
    address = swap_address(address, endian, b);
    if (b == 0) return uint4(memory[address], 0, 0, 0);
    if (b == 1)
    {
        uint v = *(const device ushort *)(memory + address);
        return uint4(endian == 1 || endian == 2 ? (v & 255) << 8 | v >> 8 : v, 0, 0, 0);
    }
    uint4 v = 0;
    const device uint *in = (const device uint *)(memory + address);
    for (uint i = 0; i < 1u << (b - 2); i++) v[i] = in[i];
    return swap_words(v, endian);
}

// ---- values -------------------------------------------------------------------------------------------------------------
static uint unorm(float v, float most) { return uint(saturate(v) * most + 0.5f); }
static uint depth_unorm24(float d) { return min(uint(rint(saturate(d) * 16777215.0f)), 0xFFFFFFu); }
static uint depth_float24(float d)
{
    if (!(d > 0)) return 0;
    uint v = as_type<uint>(d);
    if (v >= 0x3FFFFFF8) return 0xFFFFFF;
    if (v < 0x38800000) return uint(d * 17179869184.0f + 0.5f);
    return min((v - 0x38000000 + 4) >> 3, 0xFFFFFFu);
}
static float float24_depth(uint v)
{
    uint e = v >> 20 & 15, m = v & 0xFFFFF;
    return e ? as_type<float>((e + 112) << 23 | m << 3) : float(m) * (1.0f / 17179869184.0f);
}
static uint fixed16(float v, bool is_signed) { return is_signed ? uint(int(round(clamp(v, -1.0f, 1.0f) * 32767.0f))) & 0xFFFF : unorm(v, 65535); }
static uint small_float(float v, uint mantissa)                 // 5 exponent bits, no sign
{
    uint h = as_type<ushort>(half(clamp(v, 0.0f, 65504.0f)));
    return h >> (10 - mantissa);
}
static uint4 pack(uint format, float4 c, bool is_signed)
{
    switch (format)
    {
    case 2: case 8: case 9: return uint4(unorm(c.x, 255), 0, 0, 0);
    case 3: return uint4(unorm(c.x, 31) | unorm(c.y, 31) << 5 | unorm(c.z, 31) << 10 | unorm(c.w, 1) << 15, 0, 0, 0);
    case 4: return uint4(unorm(c.x, 31) | unorm(c.y, 63) << 5 | unorm(c.z, 31) << 11, 0, 0, 0);
    case 7: return uint4(unorm(c.x, 1023) | unorm(c.y, 1023) << 10 | unorm(c.z, 1023) << 20 | unorm(c.w, 3) << 30, 0, 0, 0);
    case 10: return uint4(unorm(c.x, 255) | unorm(c.y, 255) << 8, 0, 0, 0);
    case 15: return uint4(unorm(c.x, 15) | unorm(c.y, 15) << 4 | unorm(c.z, 15) << 8 | unorm(c.w, 15) << 12, 0, 0, 0);
    case 16: return uint4(small_float(c.x, 6) | small_float(c.y, 6) << 11 | small_float(c.z, 5) << 22, 0, 0, 0);
    case 17: return uint4(small_float(c.x, 5) | small_float(c.y, 6) << 10 | small_float(c.z, 6) << 21, 0, 0, 0);
    case 24: return uint4(fixed16(c.x, is_signed), 0, 0, 0);
    case 25: return uint4(fixed16(c.x, is_signed) | fixed16(c.y, is_signed) << 16, 0, 0, 0);
    case 26: return uint4(fixed16(c.x, is_signed) | fixed16(c.y, is_signed) << 16, fixed16(c.z, is_signed) | fixed16(c.w, is_signed) << 16, 0, 0);
    case 30: return uint4(as_type<ushort>(half(c.x)), 0, 0, 0);
    case 31: return uint4(as_type<uint>(half2(c.xy)), 0, 0, 0);
    case 32: return uint4(as_type<uint>(half2(c.xy)), as_type<uint>(half2(c.zw)), 0, 0);
    case 36: return uint4(as_type<uint>(c.x), 0, 0, 0);
    case 37: return uint4(as_type<uint2>(c.xy), 0, 0);
    case 38: return as_type<uint4>(c);
    default: return uint4(unorm(c.x, 255) | unorm(c.y, 255) << 8 | unorm(c.z, 255) << 16 | unorm(c.w, 255) << 24, 0, 0, 0);
    }
}

// The picture has the size the game samples; a resolve works in whole 8 x 8 blocks and may reach past it.
static void put(texture2d_array<float, access::write> t, float4 v, uint2 at)
{
    if (at.x < t.get_width() && at.y < t.get_height()) t.write(v, at, 0);
}

// ---- resolve: one thread a guest pixel ------------------------------------------------------------------------------------
static uint destination(constant ResolveArguments &a, uint2 at)
{
    return a.base + (a.flags & RESOLVE_3D ? tiled_3d(at.x, at.y, a.slice, a.pitch, a.rows, a.log2_bytes) : tiled_2d(at.x, at.y, a.pitch, a.log2_bytes));
}

struct OneSample
{
    texture2d<float> t;
    float4 read(uint2 at) const { return t.read(at); }
};
struct Samples
{
    texture2d_ms<float> t;
    uint mask;
    float4 read(uint2 at) const
    {
        float4 sum = 0;
        for (uint s = 0; s < t.get_num_samples(); s++)
            if (mask >> s & 1) sum += t.read(at, s);
        return sum / float(popcount(mask));
    }
};

// What the guest's surface holds of a colour: fixed point of 16 bits reaches from -32 to 32 in steps, the float surface here has finer ones.
static float4 held(float4 v, uint flags) { return flags & RESOLVE_FIXED ? round(clamp(v, -32.0f, 32.0f) * (32767.0f / 32.0f)) * (32.0f / 32767.0f) : v; }

// Above 1x the picture was written before (picture_colour_1, drawn). A loop of known length is much faster than one that asks for the scale.
template <uint SCALE, typename Source>
static float4 sum_of(uint2 from, float exponent, uint flags, Source source)
{
    float4 sum = 0;
    for (uint i = 0; i < SCALE * SCALE; i++) sum += held(source.read(from + uint2(i % SCALE, i / SCALE)), flags) * exponent;
    return sum;
}
template <typename Source>
static void resolve_colour(constant ResolveArguments &a, uint2 p, device uchar *memory, texture2d_array<float, access::write> image,
                           texture2d_array<float, access::write> guest_image, Source source)
{
    uint2 from = (p + uint2(a.from[0], a.from[1])) * a.scale, to = p + uint2(a.to[0], a.to[1]), picture = to + uint2(a.image_x, a.image_y);
    float4 sum = 0;
    switch (a.scale)
    {
    case 1: sum = sum_of<1>(from, a.exponent, a.flags, source); break;
    case 2: sum = sum_of<2>(from, a.exponent, a.flags, source); break;
    case 3: sum = sum_of<3>(from, a.exponent, a.flags, source); break;
    case 4: sum = sum_of<4>(from, a.exponent, a.flags, source); break;
    case 5: sum = sum_of<5>(from, a.exponent, a.flags, source); break;
    default:
        for (uint i = 0; i < a.scale * a.scale; i++) sum += held(source.read(from + uint2(i % a.scale, i / a.scale)), a.flags) * a.exponent;
    }
    sum /= float(a.scale * a.scale);
    if (a.flags & RESOLVE_SWAP) sum = sum.zyxw;
    if (a.flags & RESOLVE_IMAGE) put(image, sum, picture);
    if (a.flags & RESOLVE_GUEST_IMAGE) put(guest_image, sum, picture);
    store_block(memory, destination(a, to), pack(a.format, sum, a.flags & RESOLVE_SIGNED), a.endian, a.log2_bytes);
}

kernel void resolve_colour_1(constant ResolveArguments &a [[buffer(0)]], device uchar *memory [[buffer(1)]], texture2d<float> source [[texture(0)]],
                             texture2d_array<float, access::write> image [[texture(1)]], texture2d_array<float, access::write> guest_image [[texture(2)]],
                             uint2 p [[thread_position_in_grid]])
{
    resolve_colour(a, p, memory, image, guest_image, OneSample{source});
}

// One sample to 8 bits a colour: the scene's copies of a frame. A loop of known length is much faster than one that asks for the scale.
template <uint SCALE>
static float4 copy_pixels(constant ResolveArguments &a, uint2 from, uint2 picture, texture2d<float> source, texture2d_array<half, access::write> image)
{
    float4 sum = 0;
    const bool swap = a.flags & RESOLVE_SWAP, writes = a.flags & RESOLVE_IMAGE;
    const uint2 size = uint2(image.get_width(), image.get_height());
    for (uint i = 0; i < SCALE * SCALE; i++)
    {
        const uint2 at = uint2(i % SCALE, i / SCALE), to = picture + at;
        float4 c = source.read(from + at);
        if (swap) c = c.zyxw;
        if (writes && all(to < size)) image.write(half4(c), to, 0);
        sum += c;
    }
    return sum / float(SCALE * SCALE);
}
kernel void resolve_colour_8(constant ResolveArguments &a [[buffer(0)]], device uchar *memory [[buffer(1)]], texture2d<float> source [[texture(0)]],
                             texture2d_array<half, access::write> image [[texture(1)]], texture2d_array<float, access::write> guest_image [[texture(2)]],
                             uint2 p [[thread_position_in_grid]])
{
    const uint2 from = (p + uint2(a.from[0], a.from[1])) * a.scale, to = p + uint2(a.to[0], a.to[1]), place = to + uint2(a.image_x, a.image_y), picture = place * a.scale;
    float4 c;
    switch (a.scale)
    {
    case 1: c = copy_pixels<1>(a, from, picture, source, image); break;
    case 2: c = copy_pixels<2>(a, from, picture, source, image); break;
    case 3: c = copy_pixels<3>(a, from, picture, source, image); break;
    case 4: c = copy_pixels<4>(a, from, picture, source, image); break;
    default: c = copy_pixels<5>(a, from, picture, source, image); break;
    }
    if (a.flags & RESOLVE_GUEST_IMAGE) put(guest_image, c, place);
    store_block(memory, destination(a, to), pack(6, c, false), a.endian, 2);
}

kernel void resolve_colour_ms(constant ResolveArguments &a [[buffer(0)]], device uchar *memory [[buffer(1)]], texture2d_ms<float> source [[texture(0)]],
                              texture2d_array<float, access::write> image [[texture(1)]], texture2d_array<float, access::write> guest_image [[texture(2)]],
                              uint2 p [[thread_position_in_grid]])
{
    resolve_colour(a, p, memory, image, guest_image, Samples{source, a.sample_mask});
}

static void resolve_depth(constant ResolveArguments &a, uint2 p, device uchar *memory, texture2d_array<float, access::write> image,
                          texture2d_array<float, access::write> guest_image, float d, uint stencil)
{
    uint2 to = p + uint2(a.to[0], a.to[1]);
    uint v = a.format == 23 ? depth_float24(d) : depth_unorm24(d);
    if (a.flags & RESOLVE_GUEST_IMAGE) put(guest_image, float4(a.format == 23 ? d : float(v) / 16777215.0f), to + uint2(a.image_x, a.image_y));
    store_block(memory, destination(a, to), uint4(v << 8 | stencil, 0, 0, 0), a.endian, 2);
}
static float image_depth(uint format, float d) { return format == 23 ? d : float(depth_unorm24(d)) / 16777215.0f; }

kernel void resolve_depth_1(constant ResolveArguments &a [[buffer(0)]], device uchar *memory [[buffer(1)]], depth2d<float> source [[texture(0)]],
                            texture2d_array<float, access::write> image [[texture(1)]], texture2d_array<float, access::write> guest_image [[texture(2)]],
                            texture2d<uint> stencil [[texture(3)]], uint2 p [[thread_position_in_grid]])
{
    uint2 from = (p + uint2(a.from[0], a.from[1])) * a.scale, to = (p + uint2(a.to[0] + a.image_x, a.to[1] + a.image_y)) * a.scale;
    if (a.flags & RESOLVE_IMAGE)
        for (uint y = 0; y < a.scale; y++)
            for (uint x = 0; x < a.scale; x++) put(image, float4(image_depth(a.format, source.read(from + uint2(x, y)))), to + uint2(x, y));
    resolve_depth(a, p, memory, image, guest_image, source.read(from), stencil.read(from).x);
}

kernel void resolve_depth_ms(constant ResolveArguments &a [[buffer(0)]], device uchar *memory [[buffer(1)]], depth2d_ms<float> source [[texture(0)]],
                             texture2d_array<float, access::write> image [[texture(1)]], texture2d_array<float, access::write> guest_image [[texture(2)]],
                             texture2d_ms<uint> stencil [[texture(3)]], uint2 p [[thread_position_in_grid]])
{
    uint2 from = (p + uint2(a.from[0], a.from[1])) * a.scale, to = (p + uint2(a.to[0] + a.image_x, a.to[1] + a.image_y)) * a.scale;
    uint s = ctz(a.sample_mask);                                // depth is never averaged
    if (a.flags & RESOLVE_IMAGE)
        for (uint y = 0; y < a.scale; y++)
            for (uint x = 0; x < a.scale; x++) put(image, float4(image_depth(a.format, source.read(from + uint2(x, y), s))), to + uint2(x, y));
    resolve_depth(a, p, memory, image, guest_image, source.read(from, s), stencil.read(from, s).x);
}

// The picture of a copy above 1x: one thread a host pixel; the kernels above then write only the guest's.
template <typename Source>
static void copy_colour(constant ResolveArguments &a, uint2 p, texture2d_array<float, access::write> image, Source source)
{
    const float4 c = held(source.read(p + uint2(a.from[0], a.from[1]) * a.scale), a.flags) * a.exponent;
    put(image, a.flags & RESOLVE_SWAP ? c.zyxw : c, p + uint2(a.to[0] + a.image_x, a.to[1] + a.image_y) * a.scale);
}
kernel void picture_colour_1(constant ResolveArguments &a [[buffer(0)]], texture2d<float> source [[texture(0)]], texture2d_array<float, access::write> image [[texture(1)]],
                             uint2 p [[thread_position_in_grid]])
{
    copy_colour(a, p, image, OneSample{source});
}
kernel void picture_colour_ms(constant ResolveArguments &a [[buffer(0)]], texture2d_ms<float> source [[texture(0)]], texture2d_array<float, access::write> image [[texture(1)]],
                              uint2 p [[thread_position_in_grid]])
{
    copy_colour(a, p, image, Samples{source, a.sample_mask});
}
kernel void picture_depth_1(constant ResolveArguments &a [[buffer(0)]], depth2d<float> source [[texture(0)]], texture2d_array<float, access::write> image [[texture(1)]],
                            uint2 p [[thread_position_in_grid]])
{
    put(image, float4(image_depth(a.format, source.read(p + uint2(a.from[0], a.from[1]) * a.scale))), p + uint2(a.to[0] + a.image_x, a.to[1] + a.image_y) * a.scale);
}
kernel void picture_depth_ms(constant ResolveArguments &a [[buffer(0)]], depth2d_ms<float> source [[texture(0)]], texture2d_array<float, access::write> image [[texture(1)]],
                             uint2 p [[thread_position_in_grid]])
{
    put(image, float4(image_depth(a.format, source.read(p + uint2(a.from[0], a.from[1]) * a.scale, ctz(a.sample_mask)))), p + uint2(a.to[0] + a.image_x, a.to[1] + a.image_y) * a.scale);
}

// The full picture of a depth surface, made when something samples it.
kernel void depth_picture(constant uint &format [[buffer(0)]], depth2d<float> source [[texture(0)]], texture2d_array<float, access::write> image [[texture(1)]],
                          uint2 p [[thread_position_in_grid]])
{
    image.write(float4(image_depth(format, source.read(p))), p, 0);
}

kernel void copy_picture(constant uint2 &at [[buffer(0)]], texture2d_array<float> source [[texture(0)]], texture2d_array<float, access::write> image [[texture(1)]],
                         uint2 p [[thread_position_in_grid]])
{
    image.write(source.read(p + at, 0), p + at, 0);
}

// A part of the console's memory, read as a texture, into a picture of higher resolution.
struct FillArguments { uint2 at; uint scale; float factor; };
kernel void fill_picture(constant FillArguments &a [[buffer(0)]], texture2d_array<float> source [[texture(0)]], texture2d_array<float, access::write> image [[texture(1)]],
                         uint2 p [[thread_position_in_grid]])
{
    image.write(source.read((p + a.at) / a.scale, 0) * a.factor, p + a.at, 0);
}

// ---- untile: guest memory the GPU wrote, to rows of blocks ------------------------------------------------------------------
kernel void untile(constant UntileArguments &a [[buffer(0)]], const device uchar *memory [[buffer(1)]], device uchar *out [[buffer(2)]], uint2 p [[thread_position_in_grid]])
{
    uint x = p.x + a.x, y = p.y + a.y;
    uint offset = a.flags & UNTILE_LINEAR ? ((a.z * a.rows + y) * a.pitch + x) << a.log2_bytes
                : a.flags & UNTILE_3D     ? tiled_3d(x, y, a.z, a.pitch, a.rows, a.log2_bytes)
                                          : tiled_2d(x, y, a.pitch, a.log2_bytes);
    uint4 v = load_block(memory, a.base + offset, a.endian, a.log2_bytes);
    if (a.flags & UNTILE_DEPTH) v.x = as_type<uint>(float(v.x >> 8) / 16777215.0f);
    if (a.flags & UNTILE_FLOAT_DEPTH) v.x = as_type<uint>(float24_depth(v.x >> 8));
    store_block(out, p.y * a.out_row_bytes + (p.x << a.log2_bytes), v, 0, a.log2_bytes);
}

// ---- the front buffer: fetch swizzle and the display's gamma ramp ------------------------------------------------------------
kernel void present(constant PresentArguments &a [[buffer(0)]], constant float4 *ramp [[buffer(1)]], texture2d_array<float> source [[texture(0)]],
                    texture2d<float, access::write> out [[texture(1)]], uint2 p [[thread_position_in_grid]])
{
    float4 c = source.read(p, 0);
    float from[8] = {c.x, c.y, c.z, c.w, 0, 1, 0, 0};
    float3 v = float3(from[a.swizzle & 7], from[a.swizzle >> 3 & 7], from[a.swizzle >> 6 & 7]);
    if (a.use_ramp)
    {
        uint3 i = uint3(saturate(v) * 255.0f + 0.5f);
        v = float3(ramp[i.x].x, ramp[i.y].y, ramp[i.z].z);
    }
    out.write(float4(v, 1), p);
}

// ---- clears of a part of a surface --------------------------------------------------------------------------------------------
struct ClearVertex { float4 position [[position]]; };
vertex ClearVertex clear_vertex(uint i [[vertex_id]], constant ClearArguments &a [[buffer(0)]])
{
    return {float4(i & 1 ? a.rect.z : a.rect.x, i & 2 ? a.rect.w : a.rect.y, a.depth, 1)};
}
fragment float4 clear_pixel(constant ClearArguments &a [[buffer(0)]]) { return a.colour; }

// ---- what another layout drew ---------------------------------------------------------------------------------------------------
// The samples of a multisampled surface lie in EDRAM like the pixels of one twice as high, with 4 samples also twice as wide.
struct CarryArguments { float4 rect; float2 step; uint samples; uint reserved; };
vertex ClearVertex carry_vertex(uint i [[vertex_id]], constant CarryArguments &a [[buffer(0)]])
{
    return {float4(i & 1 ? a.rect.z : a.rect.x, i & 2 ? a.rect.w : a.rect.y, 0, 1)};
}
static uint carried_sample(constant CarryArguments &a, uint2 p) { return a.samples == 4 ? (p.x & 1) + (p.y & 1) * 2 : a.samples == 2 ? p.y & 1 : 0; }
fragment float4 carry_colour_1(ClearVertex v [[stage_in]], constant CarryArguments &a [[buffer(0)]], texture2d<float> from [[texture(0)]])
{
    return from.read(uint2(v.position.xy * a.step));
}
fragment float4 carry_colour_ms(ClearVertex v [[stage_in]], constant CarryArguments &a [[buffer(0)]], texture2d_ms<float> from [[texture(0)]])
{
    return from.read(uint2(v.position.xy * a.step), carried_sample(a, uint2(v.position.xy)));
}
struct CarriedDepth { float depth [[depth(any)]]; uint stencil [[stencil]]; };
fragment CarriedDepth carry_depth_1(ClearVertex v [[stage_in]], constant CarryArguments &a [[buffer(0)]], depth2d<float> from [[texture(0)]], texture2d<uint> stencil [[texture(1)]])
{
    uint2 p = uint2(v.position.xy * a.step);
    return {from.read(p), stencil.read(p).x};
}
fragment CarriedDepth carry_depth_ms(ClearVertex v [[stage_in]], constant CarryArguments &a [[buffer(0)]], depth2d_ms<float> from [[texture(0)]], texture2d_ms<uint> stencil [[texture(1)]])
{
    uint2 p = uint2(v.position.xy * a.step);
    uint s = carried_sample(a, uint2(v.position.xy));
    return {from.read(p, s), stencil.read(p, s).x};
}
)MSL"
