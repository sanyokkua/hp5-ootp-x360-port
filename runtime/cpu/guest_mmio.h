// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Guest MMIO stores (force-included into the recompiled code by
// recomp/CMakeLists.txt). XenonRecomp emits PPC_MM_STORE_U32 for a store
// followed by eieio, which is how the 360's code writes device registers.
// ppc_context.h makes it a plain store; here it is a plain store too (so a
// load of the register still sees the value), and a store to the audio
// block's register file (0x7FEA0000-0x7FEAFFFF, Xenia's XMA registers) also
// goes to the XMA decoder (apu/xma.cpp): XAudio in some XDKs programs its
// XMA contexts through these registers, never through the XMA* imports.
#pragma once
#include <cstdint>

// value: the guest register as stored (the bytes in memory are its big-endian form).
void XmaWriteRegister(uint32_t address, uint32_t value);

#define PPC_MM_STORE_U32(x, y)                                  \
    do                                                          \
    {                                                           \
        const uint32_t sbMmioAddress = uint32_t(x);             \
        const uint32_t sbMmioValue = uint32_t(y);               \
        PPC_STORE_U32(sbMmioAddress, sbMmioValue);              \
        if ((sbMmioAddress & 0xFFFF0000u) == 0x7FEA0000u)       \
            XmaWriteRegister(sbMmioAddress, sbMmioValue);       \
    } while (0)
