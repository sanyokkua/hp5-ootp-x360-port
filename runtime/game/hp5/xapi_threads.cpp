// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Harry Potter and the Order of the Phoenix's GetExitCodeThread (XAPI, linked
// into the game at sub_8258AEB0, 0x74 bytes): ObReferenceObjectByHandle, then
// it reads the KTHREAD itself, SignalState (+4, low byte) and the exit status
// at +0x140, STILL_ACTIVE (259) until signalled, as NFS ProStreet's. The
// runtime's thread handles are host objects, so those bytes never change:
// the thread looked alive forever and, when the attract movie was skipped,
// the main thread spun in SwitchToThread (sub_824F8A88 polling the movie
// thread through sub_824611C8) with no new frame. Answered from the
// runtime's own thread state instead.
//
// GetExitCodeThread(HANDLE hThread, LPDWORD lpExitCode): TRUE and the exit
// code (259 while running); FALSE for a handle that isn't a thread's.
#include <stdafx.h>
#include <cpu/guest_thread.h>
#include <kernel/dispatcher.h>
#include <kernel/xdm.h>

PPC_FUNC(sub_8258AEB0)
{
    constexpr uint32_t kStillActive = 259;
    constexpr uint32_t kErrorInvalidHandle = 6;
    const uint32_t handle = ctx.r3.u32;
    const uint32_t out = ctx.r4.u32;

    uint32_t code = kStillActive;
    if (handle != CURRENT_THREAD_HANDLE)
    {
        auto* thread = IsKernelObject(handle) ? dynamic_cast<GuestThreadHandle*>(GetKernelObject(handle)) : nullptr;
        if (!thread)
        {
            GuestThread::SetLastError(kErrorInvalidHandle);
            ctx.r3.u64 = 0;
            return;
        }
        std::lock_guard lock(dispatcher::Lock());
        if (thread->finished)
            code = thread->exitCode;
    }
    PPC_STORE_U32(out, code);
    ctx.r3.u64 = 1;
}
