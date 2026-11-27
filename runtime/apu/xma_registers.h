// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// The XMA register file (Xenia: apu/xma_register_table.inc, xma_decoder.cc):
// 0x7FEA0000 + 4 * register. A store to a kick, lock or clear register
// names up to 32 contexts by bit (register n of the group: contexts 32n to
// 32n + 31); the guest writes the mask with stwbrx, so the value it stores
// (big-endian in memory) is the mask byte-swapped. Header only, for
// apu/xma.cpp and tests/xma_registers_test.cpp.
#pragma once
#include <cstdint>

namespace xma
{
    inline constexpr uint32_t kRegisterBase = 0x7FEA0000;
    inline constexpr uint32_t kContextArrayAddress = 0x600;  // physical address of the context array (read by XAudio)
    inline constexpr uint32_t kKick = 0x650;   // decode a pass
    inline constexpr uint32_t kLock = 0x690;   // disable, waiting out a pass in progress
    inline constexpr uint32_t kClear = 0x6A0;  // empty the buffers, fresh decoder
    inline constexpr uint32_t kContextGroups = 10;  // 320 contexts

    enum class Command { None, Kick, Lock, Clear };

    struct RegisterWrite
    {
        Command command = Command::None;
        uint32_t firstContext = 0;  // the context of bit 0
        uint32_t mask = 0;          // bit i: context firstContext + i
    };

    constexpr uint32_t RegisterAddress(uint32_t reg) { return kRegisterBase + reg * 4; }

    // A guest 32-bit store of `value` (as PPC_STORE_U32 takes it) to `address`.
    constexpr RegisterWrite DecodeWrite(uint32_t address, uint32_t value)
    {
        if ((address & 0xFFFF0000u) != kRegisterBase || (address & 3) != 0)
            return {};
        const uint32_t reg = (address & 0xFFFF) / 4;
        const uint32_t mask = (value >> 24) | ((value >> 8) & 0xFF00) | ((value << 8) & 0xFF0000) | (value << 24);
        if (reg >= kKick && reg < kKick + kContextGroups)
            return { Command::Kick, (reg - kKick) * 32, mask };
        if (reg >= kLock && reg < kLock + kContextGroups)
            return { Command::Lock, (reg - kLock) * 32, mask };
        if (reg >= kClear && reg < kClear + kContextGroups)
            return { Command::Clear, (reg - kClear) * 32, mask };
        return {};
    }
}
