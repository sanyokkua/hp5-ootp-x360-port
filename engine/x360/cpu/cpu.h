// SPDX-License-Identifier: MIT
#pragma once
#include "../x360.h"

void cpu_set_context(PPCContext *context);   // of the thread that calls
void cpu_thread_setup();                     // each thread that runs guest code: its own stack for the fault handler
void cpu_report(const char *reason);         // registers, guest and host call stack of this thread, to the log
// Time that the game's clock leaves out (the app was asleep or stopped).
void cpu_pause_clock(bool paused);
struct FaultCounts { uint64_t unaligned, mmio, watch, shifted_window; };
FaultCounts cpu_fault_counts();
