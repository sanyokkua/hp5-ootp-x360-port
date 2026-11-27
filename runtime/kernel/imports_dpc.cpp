// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Deferred procedure calls. Deathly Hallows - Part 1 initialises two DPCs at boot
// (lr 8229E7CC, routine 8229D4E0) for the worker threads it starts next.
// KeInitializeDpc only fills in the guest's KDPC, as Xenia's does
// (xboxkrnl_threading.cc): type 19, both processor numbers 0, routine, context.
// KeInsertQueueDpc stays unimplemented until a game is seen calling it.
//
// KDPC: +0 type (u16), +2 selected processor (u8), +3 desired processor (u8),
// +4 list entry (8 bytes), +0xC routine, +0x10 context, +0x14 / +0x18 system arguments.
#include <stdafx.h>
#include <ppc_config.h>
#include <ppc_context.h>

PPC_FUNC(__imp__KeInitializeDpc)
{
    const uint32_t dpc = ctx.r3.u32;
    PPC_STORE_U16(dpc + 0x00, 19);
    PPC_STORE_U8(dpc + 0x02, 0);
    PPC_STORE_U8(dpc + 0x03, 0);
    PPC_STORE_U32(dpc + 0x04, 0);
    PPC_STORE_U32(dpc + 0x08, 0);
    PPC_STORE_U32(dpc + 0x0C, ctx.r4.u32);
    PPC_STORE_U32(dpc + 0x10, ctx.r5.u32);
    PPC_STORE_U32(dpc + 0x14, 0);
    PPC_STORE_U32(dpc + 0x18, 0);
}
