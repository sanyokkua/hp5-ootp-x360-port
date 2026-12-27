// SPDX-License-Identifier: MIT
// Checks the instruction helpers against values worked out by hand from the PowerPC AltiVec manual.
#include "x360_memory.h"
#define PPC_CONFIG_H_INCLUDED
#define PPC_IMAGE_BASE 0x82000000ull
#define PPC_IMAGE_SIZE 0x1000ull
#define PPC_CODE_BASE 0x82000000ull
#define PPC_CODE_SIZE 0x1000ull
#include "ppc_context.h"
#include "x360_ops.h"
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <limits>

extern "C" uint64_t x360_timebase() { return 0; }
extern "C" void x360_bad_call(PPCContext &, uint8_t *, uint32_t) {}
extern "C" void x360_mmio_store(uint8_t *, uint32_t, uint32_t) {}

static int failures, checks;
using V = PPCVRegister;
// All of these take and give elements in the console's order.
static V words(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { V v; v.u32[3] = a; v.u32[2] = b; v.u32[1] = c; v.u32[0] = d; return v; }
static V floats(float a, float b, float c, float d) { V v; v.f32[3] = a; v.f32[2] = b; v.f32[1] = c; v.f32[0] = d; return v; }
static V counting(int first) { V v; for (int i = 0; i < 16; i++) v.u8[15 - i] = uint8_t(first + i); return v; }

static void same(const char *name, const V &got, const V &want)
{
    checks++;
    if (!memcmp(&got, &want, 16)) return;
    failures++;
    printf("FAIL %s: %08x %08x %08x %08x, want %08x %08x %08x %08x\n", name, got.u32[3], got.u32[2], got.u32[1], got.u32[0],
           want.u32[3], want.u32[2], want.u32[1], want.u32[0]);
}
static void equal(const char *name, uint64_t got, uint64_t want)
{
    checks++;
    if (got == want) return;
    failures++;
    printf("FAIL %s: %llx, want %llx\n", name, (unsigned long long)got, (unsigned long long)want);
}
#define OP(name, a, b, want) do { V d; x360_##name(d, a, b); same(#name, d, want); } while (0)

int main()
{
    const float inf = std::numeric_limits<float>::infinity(), nan = std::numeric_limits<float>::quiet_NaN();
    const V a = words(0x00010203, 0x04050607, 0x08090A0B, 0x0C0D0E0F), n = words(0x80000001, 0x7FFFFFFF, 0xFFFFFFFF, 0x00000010);

    OP(vslw, n, words(1, 1, 32, 28), words(0x00000002, 0xFFFFFFFE, 0xFFFFFFFF, 0x00000000));
    OP(vsrw, n, words(1, 1, 32, 4), words(0x40000000, 0x3FFFFFFF, 0xFFFFFFFF, 1));
    OP(vsraw, n, words(1, 1, 31, 4), words(0xC0000000, 0x3FFFFFFF, 0xFFFFFFFF, 1));
    OP(vrlw, n, words(1, 4, 0, 28), words(0x00000003, 0xFFFFFFF7, 0xFFFFFFFF, 1));
    OP(vslh, words(0x00018001, 0, 0, 0), words(0x00040001, 0, 0, 0), words(0x00100002, 0, 0, 0));
    OP(vrlh, words(0x80011234, 0, 0, 0), words(0x00010004, 0, 0, 0), words(0x00032341, 0, 0, 0));
    OP(vsrab, words(0x80400000, 0, 0, 0), words(0x01020000, 0, 0, 0), words(0xC0100000, 0, 0, 0));
    OP(vsl, a, words(0x04040404, 0x04040404, 0x04040404, 0x04040404), words(0x00102030, 0x40506070, 0x8090A0B0, 0xC0D0E0F0));
    OP(vsr, a, words(0x04040404, 0x04040404, 0x04040404, 0x04040404), words(0x00001020, 0x30405060, 0x708090A0, 0xB0C0D0E0));
    OP(vslo, a, words(0, 0, 0, 0x00000018), words(0x03040506, 0x0708090A, 0x0B0C0D0E, 0x0F000000));
    OP(vsro, a, words(0, 0, 0, 0x00000018), words(0x00000000, 0x01020304, 0x05060708, 0x090A0B0C));

    OP(vaddsws, n, n, words(0x80000000, 0x7FFFFFFF, 0xFFFFFFFE, 0x20));
    OP(vadduws, n, n, words(0xFFFFFFFF, 0xFFFFFFFE, 0xFFFFFFFF, 0x20));
    OP(vsubuws, words(1, 5, 0, 9), words(2, 3, 0, 9), words(0, 2, 0, 0));
    OP(vsubuwm, words(1, 5, 0, 9), words(2, 3, 0, 9), words(0xFFFFFFFF, 2, 0, 0));
    OP(vavgub, words(0x01FF0000, 0, 0, 0), words(0x02FF0100, 0, 0, 0), words(0x02FF0100, 0, 0, 0));
    OP(vmaxsw, n, words(0, 0, 0, 0), words(0, 0x7FFFFFFF, 0, 0x10));
    OP(vandc, n, words(0x80000000, 0xFF, 0xFFFF0000, 0), words(1, 0x7FFFFF00, 0xFFFF, 0x10));

    { V d; x360_vperm(d, counting(0), counting(16), words(0x00101F0F, 0x01111E0E, 0x20304050, 0x0F0E0D0C)); same("vperm", d, words(0x00101F0F, 0x01111E0E, 0x00100010, 0x0F0E0D0C)); }
    { V d; x360_vsel(d, words(1, 2, 3, 4), words(5, 6, 7, 8), words(~0u, 0, 0xF, 0)); same("vsel", d, words(5, 2, 7, 4)); }
    { V d = a; x360_vperm(d, d, d, counting(1)); same("vperm in place", d, words(0x01020304, 0x05060708, 0x090A0B0C, 0x0D0E0F00)); }

    OP(vpkuwum, words(0x00011111, 0x00022222, 0x00033333, 0x00044444), words(5, 6, 7, 8), words(0x11112222, 0x33334444, 0x00050006, 0x00070008));
    OP(vpkswss, words(0x00011111, 0xFFFF0000, 3, 4), words(5, 6, 7, 0xFFFFFFFF), words(0x7FFF8000, 0x00030004, 0x00050006, 0x0007FFFF));
    OP(vpkshus, words(0x01000010, 0xFFFF0001, 0, 0), words(0x007F0080, 0, 0, 0x00000009), words(0xFF100001, 0, 0x7F800000, 0x00000009));

    OP(vcmpgtsw, n, words(0, 0, 0, 0x10), words(0, ~0u, 0, 0));
    OP(vcmpbfp, floats(1, -3, 3, nan), floats(2, 2, 2, 2), words(0, 0x40000000, 0x80000000, 0xC0000000));
    PPCCRRegister cr{};
    x360_vector_cr(cr, words(~0u, ~0u, ~0u, ~0u), false); equal("cr all", cr.lt * 8 + cr.gt * 4 + cr.eq * 2 + cr.so, 8);
    x360_vector_cr(cr, words(0, 0, 0, 0), false); equal("cr none", cr.lt * 8 + cr.gt * 4 + cr.eq * 2 + cr.so, 2);
    x360_vector_cr(cr, words(0, 0, 0, 0), true); equal("cr inside", cr.lt * 8 + cr.gt * 4 + cr.eq * 2 + cr.so, 2);
    x360_vector_cr(cr, words(0, 0, 1u << 31, 0), true); equal("cr outside", cr.lt * 8 + cr.gt * 4 + cr.eq * 2 + cr.so, 0);

    { V d; x360_vctsxs(d, floats(1.75f, -1.75f, 1e20f, nan), 1); same("vctsxs", d, words(3, uint32_t(-3), 0x7FFFFFFF, 0)); }
    { V d; x360_vctuxs(d, floats(1.75f, -1.75f, 1e20f, nan), 0); same("vctuxs", d, words(1, 0, 0xFFFFFFFF, 0)); }

    equal("fctiwz nan", uint32_t(x360_fctiwz(nan)), 0x80000000u);
    equal("fctiwz big", uint32_t(x360_fctiwz(1e20)), 0x7FFFFFFFu);
    equal("fctiwz small", uint32_t(x360_fctiwz(-inf)), 0x80000000u);
    equal("fctiwz", uint32_t(x360_fctiwz(-2.9)), uint32_t(-2));
    equal("fctiw", uint32_t(x360_fctiw(2.5)), 2);
    equal("fctidz", x360_fctidz(-1e30), 0x8000000000000000ull);

    // Direct3D packing: 3.0 + n / 2^22 carries n.
    auto n16 = [](int v) { return 3.0f + v / 4194304.0f; };
    { V d = words(9, 9, 9, 9); x360_vpkd3d(d, floats(n16(255), n16(1), n16(2), n16(128)), 0, 1, 0); same("pack colour", d, words(9, 9, 9, 0x80FF0102)); }
    { V d = words(9, 9, 9, 9); x360_vpkd3d(d, floats(n16(5), n16(-5), 0, 0), 1, 1, 2); same("pack short2", d, words(9, 0x0005FFFB, 9, 9)); }
    { V d = words(9, 9, 9, 9); x360_vpkd3d(d, floats(1, -2, 0.5f, 0), 5, 2, 0); same("pack half4", d, words(9, 9, 0x3C00C000, 0x38000000)); }
    { V d; x360_vupkd3d(d, words(0, 0, 0, 0x80FF0102), 0); same("unpack colour", d, words(0x3F8000FF, 0x3F800001, 0x3F800002, 0x3F800080)); }
    { V d; x360_vupkd3d(d, words(0, 0, 0, 0x0005FFFB), 1); same("unpack short2", d, words(0x40400005, 0x403FFFFB, 0, 0x3F800000)); }
    { V d; x360_vupkd3d(d, words(0, 0, 0, 0x3C00C000), 3); same("unpack half2", d, floats(1, -2, 0, 1)); }

    alignas(8) uint8_t memory[16] = { 0x11, 0x22, 0x33, 0x44 };
    PPCRegister reserved{};
    equal("lwarx", x360_load_reserved32(memory, 0, reserved), 0x11223344);
    equal("stwcx", x360_store_conditional32(memory, 0, reserved, 0x55667788), 1);
    equal("stwcx lost", x360_store_conditional32(memory, 0, reserved, 1), 0);
    uint8_t *base = memory;
    equal("load", PPC_LOAD_U16(1), 0x6677);
    PPC_STORE_U32(4, 0xA1B2C3D4); equal("store", memory[4], 0xA1);

    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
