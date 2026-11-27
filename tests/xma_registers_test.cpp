// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// xma_registers_test: XAudio's XMA register writes (DH1, XDK 11775), as the
// recompiled code makes them, reach the decoder as Xenia reads them.
//   1. apu/xma_registers.h: a stwbrx of context bit masks to the kick (0x650),
//      lock (0x690) and clear (0x6A0) registers names the right contexts:
//      the bytes in memory are the little-endian mask, register n of a group
//      is contexts 32n..32n+31. 0x601 (written around XAudio's read-back
//      pass), the context array register and addresses outside the register
//      file are no command.
//   2. cpu/guest_mmio.h: PPC_MM_STORE_U32 stores to guest memory as before
//      (big-endian), and calls XmaWriteRegister only for 0x7FEA0000-0x7FEAFFFF.
// Build by hand: c++ -std=c++20 -O2 -I runtime tests/xma_registers_test.cpp -o /tmp/xma_registers_test
#include <apu/xma_registers.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#define PPC_STORE_U32(x, y) *(uint32_t*)(base + (x)) = __builtin_bswap32(y)
#include <cpu/guest_mmio.h>

namespace
{
    int s_failures = 0;

    void Check(bool ok, const char* what)
    {
        if (!ok)
        {
            fprintf(stderr, "FAIL: %s\n", what);
            s_failures++;
        }
    }

    struct Call
    {
        uint32_t address, value;
    };
    std::vector<Call> s_calls;
}

void XmaWriteRegister(uint32_t address, uint32_t value) { s_calls.push_back({ address, value }); }

int main()
{
    using namespace xma;
    // 1. Decoding. sub_8236D8B0 kicks context 37 with stwbrx of 1 << 5 to 0x7FEA1944:
    // PPC_MM_STORE_U32(address, bswap32(mask)).
    {
        RegisterWrite w = DecodeWrite(0x7FEA1944, __builtin_bswap32(1u << 5));
        Check(w.command == Command::Kick && w.firstContext == 32 && w.mask == (1u << 5), "kick of context 37");
        w = DecodeWrite(0x7FEA1940, __builtin_bswap32(0x80000001u));
        Check(w.command == Command::Kick && w.firstContext == 0 && w.mask == 0x80000001u, "kick of contexts 0 and 31");
        w = DecodeWrite(0x7FEA1A40 + 9 * 4, __builtin_bswap32(1u));
        Check(w.command == Command::Lock && w.firstContext == 288 && w.mask == 1, "lock of context 288");
        w = DecodeWrite(0x7FEA1A80, __builtin_bswap32(1u << 2));
        Check(w.command == Command::Clear && w.firstContext == 0 && w.mask == 4, "clear of context 2");
        Check(RegisterAddress(kKick) == 0x7FEA1940 && RegisterAddress(kLock) == 0x7FEA1A40 &&
            RegisterAddress(kClear) == 0x7FEA1A80 && RegisterAddress(kContextArrayAddress) == 0x7FEA1800,
            "register addresses");
        Check(DecodeWrite(0x7FEA1804, 0x02000000).command == Command::None, "0x601 is no command");
        Check(DecodeWrite(0x7FEA1800, 0x12345678).command == Command::None, "context array register is no command");
        Check(DecodeWrite(0x7FEA1940 + 10 * 4, 1).command == Command::None, "past the kick group");
        Check(DecodeWrite(0x7FEA1A40 - 4, 1).command == Command::None, "before the lock group");
        Check(DecodeWrite(0x7FC81940, 1).command == Command::None, "the GPU's registers");
        Check(DecodeWrite(0x7FEA1942, 1).command == Command::None, "unaligned");
    }

    // 2. The MMIO store macro.
    {
        static uint8_t memory[0x20000];
        uint8_t* base = memory - 0x7FEA0000;  // guest 0x7FEA0000 at memory[0]
        PPC_MM_STORE_U32(0x7FEA1944u, __builtin_bswap32(1u << 5));
        Check(memcmp(memory + 0x1944, "\x20\x00\x00\x00", 4) == 0, "stwbrx bytes in memory (little-endian mask)");
        Check(s_calls.size() == 1 && s_calls[0].address == 0x7FEA1944 && s_calls[0].value == __builtin_bswap32(1u << 5),
            "XmaWriteRegister called with the stored value");
        // Outside the register file (guest 0x7FEB0000): stored, no call.
        PPC_MM_STORE_U32(0x7FEB0010u, 0x11223344u);
        Check(memcmp(memory + 0x10010, "\x11\x22\x33\x44", 4) == 0, "store outside the register file");
        Check(s_calls.size() == 1, "no call outside the register file");
        // Arguments with side effects are evaluated once.
        uint32_t reg = 0x7FEA1804, n = 0;
        PPC_MM_STORE_U32(reg + 0 * n++, 0x03000000u);
        Check(n == 1 && s_calls.size() == 2 && s_calls[1].address == 0x7FEA1804, "arguments evaluated once");
    }

    if (s_failures)
        return EXIT_FAILURE;
    printf("xma_registers_test: OK\n");
    return EXIT_SUCCESS;
}
