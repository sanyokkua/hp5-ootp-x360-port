// SPDX-License-Identifier: MIT
// Copyright (c) 2026 sanyokkua and contributors
// What the recompiler writes for single instructions that once came out wrong or not at all.
#include "recompiler.h"
#include <cstdio>

static int failed;
static void check(const char *name, std::vector<uint32_t> code, const char *wanted, bool there = true)
{
    constexpr uint32_t BASE = 0x82001000;
    code.push_back(0x4E800020);                                     // blr
    std::vector<uint32_t> bytes;
    for (uint32_t w : code) bytes.push_back(__builtin_bswap32(w));
    Recompiler r;
    r.image.Map(".text", BASE, uint32_t(bytes.size() * 4), SectionFlags_Code, (uint8_t *)bytes.data());
    r.image.symbols.emplace("sub_82001000", BASE, bytes.size() * 4, Symbol_Function);
    const bool whole = r.Recompile(Function(BASE, bytes.size() * 4));
    const bool ok = whole && (r.out.find(wanted) != std::string::npos) == there;
    printf("%s: %s\n", ok ? "ok" : "FAILED", name);
    if (!ok) failed++, printf("%s\n", r.out.c_str());
}

int main()
{
    check("vsldoi128 that looks like a 405's mullhwu.", {0x116BD311}, "_mm_alignr_epi8");
    check("dcbst does nothing", {0x7C0B486C}, "PPC_CALL", false);
    check("blrl calls the address in the link register", {0x4E800021}, "PPC_CALL_INDIRECT_FUNC(target)");
    check("blrl takes the address before it is overwritten", {0x4E800021}, "target = uint32_t(ctx.lr);\n\t\tctx.lr = 0x82001004;");
    check("frsqrte", {0xFC201034}, "ctx.f1.f64 = 1.0 / sqrt(ctx.f2.f64);");
    check("blr returns", {0x60000000}, "PPC_CALL", false);
    printf(failed ? "%d failed\n" : "recompiler: all passed\n", failed);
    return failed != 0;
}
