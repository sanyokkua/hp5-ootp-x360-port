// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Small kernel/XAM imports with nothing to emulate, answered as Xenia does.
// Until these existed they were logging stubs that end the game (the base
// set inherited from NFS, which never called them). HP: Order of the
// Phoenix called XNotifyPositionUI when it first saved in Grimmauld Place.
#include <stdafx.h>
#include <cpu/ppc_context.h>
#include <kernel/function.h>

// XNotifyPositionUI(DWORD position): where the console's notification toasts
// show. No toasts here.
PPC_FUNC(__imp__XNotifyPositionUI) { (void)base; ctx.r3.u64 = 0; }

// Debug output and breakpoints a retail console ignores (no debugger).
PPC_FUNC(__imp__DbgPrint) { (void)base; ctx.r3.u64 = 0; }
PPC_FUNC(__imp__DbgBreakPoint) { (void)base; }

// KeEnableFpuExceptions(BOOL): host floating point never traps.
PPC_FUNC(__imp__KeEnableFpuExceptions) { (void)base; }

// KeQueryBasePriorityThread(thread): priorities are host-scheduled; 0 = normal.
PPC_FUNC(__imp__KeQueryBasePriorityThread) { (void)base; ctx.r3.u64 = 0; }

// KeSetDisableBoostThread(thread, disable): the previous setting (never set).
PPC_FUNC(__imp__KeSetDisableBoostThread) { (void)base; ctx.r3.u64 = 0; }

// KeLockL2 / KeUnlockL2: L2 cache locking, a performance hint.
PPC_FUNC(__imp__KeLockL2) { (void)base; ctx.r3.u64 = 0; }
PPC_FUNC(__imp__KeUnlockL2) { (void)base; }
