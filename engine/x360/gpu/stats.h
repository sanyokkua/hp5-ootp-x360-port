// SPDX-License-Identifier: MIT
// Where the time of a frame goes: X360_GPU_STATS=N logs averages every N frames. Nothing is measured without it.
#pragma once
#ifdef __OBJC__
#import <Metal/Metal.h>
#endif
#include <atomic>
#include <cstdint>
#include <time.h>

namespace gpu::stats
{
enum Counter : int
{
    DRAWS, INDICES, SUBMITS, COPIES, COPIED_BYTES, LOADS_CPU, LOADS_GPU, LOADED_BYTES, WATCH_CALLS,         // numbers
    READER_WAITS, READER_MISSES, READER_NS, SWAP_WAIT_NS, IDLE_NS, POLL_NS, PIPELINE_WAIT_NS, COUNTERS
};
extern bool on;
extern std::atomic<uint64_t> counters[COUNTERS];

inline uint64_t now() { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
inline void add(Counter c, uint64_t n = 1) { if (on) counters[c].fetch_add(n, std::memory_order_relaxed); }

struct Timer                                                    // adds the life time of this object
{
    Counter counter;
    uint64_t start = on ? now() : 0;
    explicit Timer(Counter c) : counter(c) {}
    ~Timer() { if (start) add(counter, now() - start); }
};

void begin_frame(uint32_t frame);                               // logs when it is time

#ifdef __OBJC__
void start(id<MTLDevice> device, uint32_t every);
// Before an encoder is made: have the GPU note when its stages start and end. The label groups the encoders in the log.
void render_pass(MTLRenderPassDescriptor *pass);
void compute_pass(MTLComputePassDescriptor *pass, const char *what);
void blit_pass(MTLBlitPassDescriptor *pass);
void submitted(id<MTLCommandBuffer> main, id<MTLCommandBuffer> upload);     // before both are committed
#endif
} // namespace gpu::stats
