// SPDX-License-Identifier: MIT
// Instructions of the console's CPU that the recompiler hands to us, for ARM64.
// Registers hold a vector with all 16 bytes reversed: guest byte 0 is host byte 15, guest word 0 is host lane 3.
#pragma once
#include <arm_neon.h>
#include <cmath>

using x360_v = PPCVRegister;

#define X360_OP3(name, type, lane, expression)                                                                       \
    static inline void x360_##name(x360_v &d, const x360_v &va, const x360_v &vb)                                    \
    {                                                                                                                \
        const type a = vld1q_##lane(va.lane), b = vld1q_##lane(vb.lane);                                             \
        x360_put(d, expression);                                                                                     \
    }

static inline void x360_put(x360_v &d, uint8x16_t v) { vst1q_u8(d.u8, v); }
static inline void x360_put(x360_v &d, int8x16_t v) { vst1q_s8(d.s8, v); }
static inline void x360_put(x360_v &d, uint16x8_t v) { vst1q_u16(d.u16, v); }
static inline void x360_put(x360_v &d, int16x8_t v) { vst1q_s16(d.s16, v); }
static inline void x360_put(x360_v &d, uint32x4_t v) { vst1q_u32(d.u32, v); }
static inline void x360_put(x360_v &d, int32x4_t v) { vst1q_s32(d.s32, v); }
static inline void x360_put(x360_v &d, float32x4_t v) { vst1q_f32(d.f32, v); }

// Shifts and rotates take the low bits of each lane of b.
#define X360_COUNT8 vreinterpretq_s8_u8(vandq_u8(b, vdupq_n_u8(7)))
#define X360_COUNT16 vreinterpretq_s16_u16(vandq_u16(b, vdupq_n_u16(15)))
#define X360_COUNT32 vreinterpretq_s32_u32(vandq_u32(b, vdupq_n_u32(31)))
X360_OP3(vslb, uint8x16_t, u8, vshlq_u8(a, X360_COUNT8))
X360_OP3(vslh, uint16x8_t, u16, vshlq_u16(a, X360_COUNT16))
X360_OP3(vslw, uint32x4_t, u32, vshlq_u32(a, X360_COUNT32))
X360_OP3(vsrb, uint8x16_t, u8, vshlq_u8(a, vnegq_s8(X360_COUNT8)))
X360_OP3(vsrh, uint16x8_t, u16, vshlq_u16(a, vnegq_s16(X360_COUNT16)))
X360_OP3(vsrw, uint32x4_t, u32, vshlq_u32(a, vnegq_s32(X360_COUNT32)))
X360_OP3(vsrab, uint8x16_t, u8, vshlq_s8(vreinterpretq_s8_u8(a), vnegq_s8(X360_COUNT8)))
X360_OP3(vsrah, uint16x8_t, u16, vshlq_s16(vreinterpretq_s16_u16(a), vnegq_s16(X360_COUNT16)))
X360_OP3(vsraw, uint32x4_t, u32, vshlq_s32(vreinterpretq_s32_u32(a), vnegq_s32(X360_COUNT32)))
X360_OP3(vrlb, uint8x16_t, u8, vorrq_u8(vshlq_u8(a, X360_COUNT8), vshlq_u8(a, vsubq_s8(X360_COUNT8, vdupq_n_s8(8)))))
X360_OP3(vrlh, uint16x8_t, u16, vorrq_u16(vshlq_u16(a, X360_COUNT16), vshlq_u16(a, vsubq_s16(X360_COUNT16, vdupq_n_s16(16)))))
X360_OP3(vrlw, uint32x4_t, u32, vorrq_u32(vshlq_u32(a, X360_COUNT32), vshlq_u32(a, vsubq_s32(X360_COUNT32, vdupq_n_s32(32)))))

// Whole register: 0-7 bits, or 0-15 bytes, from guest byte 15 of b.
static inline unsigned __int128 x360_whole(const x360_v &v) { return ((unsigned __int128)v.u64[1] << 64) | v.u64[0]; }
static inline void x360_put_whole(x360_v &d, unsigned __int128 v) { d.u64[0] = (uint64_t)v; d.u64[1] = (uint64_t)(v >> 64); }
static inline void x360_vsl(x360_v &d, const x360_v &a, const x360_v &b) { x360_put_whole(d, x360_whole(a) << (b.u8[0] & 7)); }
static inline void x360_vsr(x360_v &d, const x360_v &a, const x360_v &b) { x360_put_whole(d, x360_whole(a) >> (b.u8[0] & 7)); }
static inline void x360_vslo(x360_v &d, const x360_v &a, const x360_v &b) { x360_put_whole(d, x360_whole(a) << (b.u8[0] & 0x78)); }
static inline void x360_vsro(x360_v &d, const x360_v &a, const x360_v &b) { x360_put_whole(d, x360_whole(a) >> (b.u8[0] & 0x78)); }

X360_OP3(vaddsbs, int8x16_t, s8, vqaddq_s8(a, b))
X360_OP3(vaddshs, int16x8_t, s16, vqaddq_s16(a, b))
X360_OP3(vaddsws, int32x4_t, s32, vqaddq_s32(a, b))
X360_OP3(vadduhs, uint16x8_t, u16, vqaddq_u16(a, b))
X360_OP3(vadduws, uint32x4_t, u32, vqaddq_u32(a, b))
X360_OP3(vsubsbs, int8x16_t, s8, vqsubq_s8(a, b))
X360_OP3(vsubshs, int16x8_t, s16, vqsubq_s16(a, b))
X360_OP3(vsubsws, int32x4_t, s32, vqsubq_s32(a, b))
X360_OP3(vsububm, uint8x16_t, u8, vsubq_u8(a, b))
X360_OP3(vsubuhm, uint16x8_t, u16, vsubq_u16(a, b))
X360_OP3(vsubuwm, uint32x4_t, u32, vsubq_u32(a, b))
X360_OP3(vsubuhs, uint16x8_t, u16, vqsubq_u16(a, b))
X360_OP3(vsubuws, uint32x4_t, u32, vqsubq_u32(a, b))

X360_OP3(vmaxsb, int8x16_t, s8, vmaxq_s8(a, b))
X360_OP3(vmaxsh, int16x8_t, s16, vmaxq_s16(a, b))
X360_OP3(vmaxsw, int32x4_t, s32, vmaxq_s32(a, b))
X360_OP3(vmaxub, uint8x16_t, u8, vmaxq_u8(a, b))
X360_OP3(vmaxuh, uint16x8_t, u16, vmaxq_u16(a, b))
X360_OP3(vmaxuw, uint32x4_t, u32, vmaxq_u32(a, b))
X360_OP3(vminsb, int8x16_t, s8, vminq_s8(a, b))
X360_OP3(vminsh, int16x8_t, s16, vminq_s16(a, b))
X360_OP3(vminsw, int32x4_t, s32, vminq_s32(a, b))
X360_OP3(vminub, uint8x16_t, u8, vminq_u8(a, b))
X360_OP3(vminuh, uint16x8_t, u16, vminq_u16(a, b))
X360_OP3(vminuw, uint32x4_t, u32, vminq_u32(a, b))

X360_OP3(vavgsb, int8x16_t, s8, vrhaddq_s8(a, b))
X360_OP3(vavgsh, int16x8_t, s16, vrhaddq_s16(a, b))
X360_OP3(vavgsw, int32x4_t, s32, vrhaddq_s32(a, b))
X360_OP3(vavgub, uint8x16_t, u8, vrhaddq_u8(a, b))
X360_OP3(vavguh, uint16x8_t, u16, vrhaddq_u16(a, b))
X360_OP3(vavguw, uint32x4_t, u32, vrhaddq_u32(a, b))

X360_OP3(vandc, uint8x16_t, u8, vbicq_u8(a, b))
X360_OP3(vnor, uint8x16_t, u8, vmvnq_u8(vorrq_u8(a, b)))

static inline void x360_vsel(x360_v &d, const x360_v &a, const x360_v &b, const x360_v &c)
{
    x360_put(d, vbslq_u8(vld1q_u8(c.u8), vld1q_u8(b.u8), vld1q_u8(a.u8)));
}

// Guest byte k of a:b is byte 31 - k of the pair { b, a }.
static inline void x360_vperm(x360_v &d, const x360_v &a, const x360_v &b, const x360_v &c)
{
    const uint8x16x2_t pair = { { vld1q_u8(b.u8), vld1q_u8(a.u8) } };
    x360_put(d, vqtbl2q_u8(pair, veorq_u8(vandq_u8(vld1q_u8(c.u8), vdupq_n_u8(31)), vdupq_n_u8(31))));
}

// Packs: a gives the guest's first half, which is the host's high half.
X360_OP3(vpkshss, int16x8_t, s16, vcombine_s8(vqmovn_s16(b), vqmovn_s16(a)))
X360_OP3(vpkshus, int16x8_t, s16, vcombine_u8(vqmovun_s16(b), vqmovun_s16(a)))
X360_OP3(vpkswss, int32x4_t, s32, vcombine_s16(vqmovn_s32(b), vqmovn_s32(a)))
X360_OP3(vpkswus, int32x4_t, s32, vcombine_u16(vqmovun_s32(b), vqmovun_s32(a)))
X360_OP3(vpkuhum, uint16x8_t, u16, vcombine_u8(vmovn_u16(b), vmovn_u16(a)))
X360_OP3(vpkuhus, uint16x8_t, u16, vcombine_u8(vqmovn_u16(b), vqmovn_u16(a)))
X360_OP3(vpkuwum, uint32x4_t, u32, vcombine_u16(vmovn_u32(b), vmovn_u32(a)))
X360_OP3(vpkuwus, uint32x4_t, u32, vcombine_u16(vqmovn_u32(b), vqmovn_u32(a)))

X360_OP3(vcmpequb, uint8x16_t, u8, vceqq_u8(a, b))
X360_OP3(vcmpequh, uint16x8_t, u16, vceqq_u16(a, b))
X360_OP3(vcmpequw, uint32x4_t, u32, vceqq_u32(a, b))
X360_OP3(vcmpgtsb, int8x16_t, s8, vcgtq_s8(a, b))
X360_OP3(vcmpgtsh, int16x8_t, s16, vcgtq_s16(a, b))
X360_OP3(vcmpgtsw, int32x4_t, s32, vcgtq_s32(a, b))
X360_OP3(vcmpgtub, uint8x16_t, u8, vcgtq_u8(a, b))
X360_OP3(vcmpgtuh, uint16x8_t, u16, vcgtq_u16(a, b))
X360_OP3(vcmpgtuw, uint32x4_t, u32, vcgtq_u32(a, b))

// Bit 0: a > b (or no number). Bit 1: a < -b (or no number).
X360_OP3(vcmpbfp, float32x4_t, f32,
         vorrq_u32(vbicq_u32(vdupq_n_u32(0x80000000u), vcleq_f32(a, b)),
                   vbicq_u32(vdupq_n_u32(0x40000000u), vcgeq_f32(a, vnegq_f32(b)))))

// CR6 of the comparing forms: lt = every lane true, eq = no lane true. The bounds compare sets eq when all are inside.
static inline void x360_vector_cr(PPCCRRegister &cr, const x360_v &v, bool bounds)
{
    cr.lt = !bounds && (v.u64[0] & v.u64[1]) == ~0ull;
    cr.gt = 0;
    cr.eq = (v.u64[0] | v.u64[1]) == 0;
    cr.so = 0;
}

static inline void x360_vspltish(x360_v &d, int value) { x360_put(d, vdupq_n_s16((int16_t)value)); }

X360_OP3(vmaxfp, float32x4_t, f32, vmaxq_f32(a, b))
X360_OP3(vminfp, float32x4_t, f32, vminq_f32(a, b))

// d = a * c + b and d = -(a * c - b), rounded once. The recompiler gives the operands as a, c, b.
static inline void x360_vmaddfp(x360_v &d, const x360_v &a, const x360_v &c, const x360_v &b)
{
    x360_put(d, vfmaq_f32(vld1q_f32(b.f32), vld1q_f32(a.f32), vld1q_f32(c.f32)));
}
static inline void x360_vnmsubfp(x360_v &d, const x360_v &a, const x360_v &c, const x360_v &b)
{
    x360_put(d, vfmsq_f32(vld1q_f32(b.f32), vld1q_f32(a.f32), vld1q_f32(c.f32)));
}

// To whole numbers times 2^scale: toward zero, held at the ends of the range, no number gives 0.
static inline void x360_vctsxs(x360_v &d, const x360_v &b, int scale)
{
    x360_put(d, vcvtq_s32_f32(vmulq_n_f32(vld1q_f32(b.f32), (float)(1u << scale))));
}
static inline void x360_vctuxs(x360_v &d, const x360_v &b, int scale)
{
    x360_put(d, vcvtq_u32_f32(vmulq_n_f32(vld1q_f32(b.f32), (float)(1u << scale))));
}

// Float to whole number in the FPU. No number gives the smallest value.
static inline int64_t x360_fctidz(double v) { return v != v ? INT64_MIN : vcvtd_s64_f64(v); }
static inline int64_t x360_fctid(double v) { return x360_fctidz(__builtin_rint(v)); }
static inline int64_t x360_fctiwz(double v) { return v != v ? INT32_MIN : (int64_t)vqmovnd_s64(vcvtd_s64_f64(v)); }
static inline int64_t x360_fctiw(double v) { return x360_fctiwz(__builtin_rint(v)); }

// The console's 16-bit float has no infinity: exponent 31 is one more step of normal numbers.
static inline uint32_t x360_to_half(uint32_t bits)
{
    const uint32_t sign = (bits >> 16) & 0x8000, size = bits & 0x7FFFFFFF;
    if (size >= 0x47FFE000) return sign | 0x7FFF;
    if (size < 0x38800000) return sign;
    return sign | ((size - 0x38000000) >> 13);
}
static inline uint32_t x360_from_half(uint32_t half)
{
    const uint32_t sign = (half & 0x8000) << 16, size = half & 0x7FFF;
    return size < 0x400 ? sign : sign | ((size << 13) + 0x38000000);
}

static inline uint32_t x360_clamp_bits(const x360_v &v, int guest_word, uint32_t low, uint32_t high)
{
    float lo, hi, f = v.f32[3 - guest_word];
    __builtin_memcpy(&lo, &low, 4);
    __builtin_memcpy(&hi, &high, 4);
    f = f > lo ? (f < hi ? f : hi) : lo;
    uint32_t bits;
    __builtin_memcpy(&bits, &f, 4);
    return bits;
}

// Direct3D's packed vertex formats. Values come in as 3.0 + n / 2^22, so the low bits are the number.
static inline void x360_vpkd3d(x360_v &d, const x360_v &b, int type, int pack, int shift)
{
    uint32_t w2 = 0, w3 = 0;
    auto s16 = [&](int i) { return x360_clamp_bits(b, i, 0x403F8001, 0x40407FFF) & 0xFFFF; };
    auto half = [&](int i) { return x360_to_half(b.u32[3 - i]); };
    switch (type)
    {
    case 0: // colour: x red, y green, z blue, w alpha
        w3 = ((x360_clamp_bits(b, 3, 0x40400000, 0x404000FF) & 0xFF) << 24) | ((x360_clamp_bits(b, 0, 0x40400000, 0x404000FF) & 0xFF) << 16) |
             ((x360_clamp_bits(b, 1, 0x40400000, 0x404000FF) & 0xFF) << 8) | (x360_clamp_bits(b, 2, 0x40400000, 0x404000FF) & 0xFF);
        break;
    case 1: w3 = (s16(0) << 16) | s16(1); break;
    case 2: // 10 10 10 2
        for (int i = 0; i < 3; i++) w3 |= (x360_clamp_bits(b, i, 0x403FFE01, 0x404001FF) & 0x3FF) << (10 * i);
        w3 |= (x360_clamp_bits(b, 3, 0x40400000, 0x40400003) & 3) << 30;
        break;
    case 3: w3 = (half(0) << 16) | half(1); break;
    case 4: w2 = (s16(0) << 16) | s16(1); w3 = (s16(2) << 16) | s16(3); break;
    case 5: w2 = (half(0) << 16) | half(1); w3 = (half(2) << 16) | half(3); break;
    case 6: // 20 20 20 4
    {
        uint64_t v = 0;
        for (int i = 0; i < 3; i++) v |= (uint64_t)(x360_clamp_bits(b, i, 0x40380001, 0x4047FFFF) & 0xFFFFF) << (20 * i);
        v |= (uint64_t)(x360_clamp_bits(b, 3, 0x40400000, 0x4040000F) & 0xF) << 60;
        w2 = (uint32_t)(v >> 32); w3 = (uint32_t)v;
        break;
    }
    }
    // The packed words land `shift` words left of the end; what falls off the front is lost.
    if (pack == 1) d.u32[shift] = w3;
    else if (pack >= 2)
    {
        if (shift < 3) { d.u32[shift] = w3; d.u32[shift + 1] = w2; }
        else if (pack == 2) d.u32[3] = w3;
        else d.u32[0] = w2;
    }
    else { d.u32[0] = w3; d.u32[1] = w2; }
}

static inline void x360_vupkd3d(x360_v &d, const x360_v &b, int type)
{
    const uint32_t w2 = b.u32[1], w3 = b.u32[0];
    uint32_t x = 0, y = 0, z = 0, w = 0x3F800000;
    auto s16 = [](uint32_t v) { return 0x40400000 + (uint32_t)(int32_t)(int16_t)v; };
    auto s10 = [](uint32_t v) { return 0x40400000 + (uint32_t)((int32_t)(v << 22) >> 22); };
    switch (type)
    {
    case 0:
        x = 0x3F800000 | ((w3 >> 16) & 0xFF); y = 0x3F800000 | ((w3 >> 8) & 0xFF);
        z = 0x3F800000 | (w3 & 0xFF); w = 0x3F800000 | (w3 >> 24);
        break;
    case 1: x = s16(w3 >> 16); y = s16(w3); break;
    case 2: x = s10(w3); y = s10(w3 >> 10); z = s10(w3 >> 20); w = 0x3F800000 | (w3 >> 30); break;
    case 3: x = x360_from_half(w3 >> 16); y = x360_from_half(w3 & 0xFFFF); break;
    case 4: x = s16(w2 >> 16); y = s16(w2); z = s16(w3 >> 16); w = s16(w3); break;
    case 5: x = x360_from_half(w2 >> 16); y = x360_from_half(w2 & 0xFFFF); z = x360_from_half(w3 >> 16); w = x360_from_half(w3 & 0xFFFF); break;
    case 6:
    {
        const uint64_t v = ((uint64_t)w2 << 32) | w3;
        auto s20 = [&](int at) { return 0x40400000 + (uint32_t)((int32_t)((uint32_t)(v >> at) << 12) >> 12); };
        x = s20(0); y = s20(20); z = s20(40); w = 0x3F800000 | (uint32_t)(v >> 60);
        break;
    }
    }
    d.u32[3] = x; d.u32[2] = y; d.u32[1] = z; d.u32[0] = w;
}

// Load with reservation and conditional store: the store happens when memory still holds the value that was loaded.
static inline uint32_t x360_load_reserved32(uint8_t *base, uint32_t address, PPCRegister &reserved)
{
    reserved.u32 = __atomic_load_n((uint32_t *)(base + address), __ATOMIC_ACQUIRE);
    return __builtin_bswap32(reserved.u32);
}
static inline uint64_t x360_load_reserved64(uint8_t *base, uint32_t address, PPCRegister &reserved)
{
    reserved.u64 = __atomic_load_n((uint64_t *)(base + address), __ATOMIC_ACQUIRE);
    return __builtin_bswap64(reserved.u64);
}
static inline bool x360_store_conditional32(uint8_t *base, uint32_t address, PPCRegister &reserved, uint32_t value)
{
    uint32_t expected = reserved.u32;
    return __atomic_compare_exchange_n((uint32_t *)(base + address), &expected, __builtin_bswap32(value), false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}
static inline bool x360_store_conditional64(uint8_t *base, uint32_t address, PPCRegister &reserved, uint64_t value)
{
    uint64_t expected = reserved.u64;
    return __atomic_compare_exchange_n((uint64_t *)(base + address), &expected, __builtin_bswap64(value), false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}
