// SPDX-License-Identifier: MIT
#include "guest_pages.h"
#include "../x360.h"
#include "stats.h"
#include <algorithm>
#include <cstring>
#include <memory>
#include <pthread.h>
#include <time.h>

namespace gpu::pages
{
Progress progress;

namespace
{
struct Shared                       // touched inside the fault handler: atomics only
{
    std::atomic<uint32_t> generation[COUNT];
    std::atomic<uint8_t> watched[COUNT];
    std::atomic<uint64_t> last_reader[COUNT];
};
struct Private
{
    uint32_t generation[COUNT], since[COUNT];                   // frame of the last change, or of the watch that followed it
    uint8_t strikes[COUNT];
};
Shared shared;
std::unique_ptr<Private> own;
std::atomic<uint64_t> changes{1};
std::atomic<pthread_t> own_thread{nullptr};

// The game believes the GPU is done with this memory (fences are stored early). When a queued draw still reads it, hold the
// writer back until that draw is done. Bounded: the writer may be the one everybody waits for.
void wait_for_reader(uint64_t serial)
{
    if (progress.completed.load(std::memory_order_acquire) >= serial || pthread_self() == own_thread.load(std::memory_order_relaxed)) return;
    stats::add(stats::READER_WAITS);
    const stats::Timer timer(stats::READER_NS);
    if (progress.committed.load(std::memory_order_acquire) < serial) progress.submit_wanted.store(true, std::memory_order_release);
    for (int i = 0; i < 400 && progress.completed.load(std::memory_order_acquire) < serial; i++)       // about 20 ms
    {
        if (i == 80 && progress.committed.load(std::memory_order_acquire) < serial) return stats::add(stats::READER_MISSES);
        timespec t{0, 50000};
        nanosleep(&t, nullptr);
    }
}

void opened(uint32_t start, uint32_t length, bool now)
{
    if (!now)
    {
        for (uint32_t p = start >> SHIFT; p < std::min(COUNT, (start + length + SIZE - 1) >> SHIFT); p++)
            if (const uint64_t serial = shared.last_reader[p].load(std::memory_order_acquire)) wait_for_reader(serial);
        return;
    }
    for (uint32_t p = start >> SHIFT; p < std::min(COUNT, (start + length + SIZE - 1) >> SHIFT); p++)
    {
        shared.generation[p].fetch_add(1, std::memory_order_release);
        shared.watched[p].store(0, std::memory_order_release);
    }
    changes.fetch_add(1, std::memory_order_release);
}
} // namespace

void start()
{
    own = std::make_unique<Private>();
    own_this_thread();
    memory_set_watch_listener(opened);
    // Pages opened while nobody listened: forget what was watched, a second memory_watch does no harm.
    for (uint32_t p = 0; p < COUNT; p++) shared.last_reader[p] = 0, shared.watched[p] = 0;
}
void own_this_thread() { own_thread = pthread_self(); }
void stop() { memory_set_watch_listener(nullptr); }

uint32_t generation(uint32_t page) { return shared.generation[page].load(std::memory_order_acquire); }
uint64_t epoch() { return changes.load(std::memory_order_acquire); }

void watch(uint32_t start, uint32_t length)
{
    const uint32_t end = std::min(COUNT, (start + length + SIZE - 1) >> SHIFT);
    for (uint32_t p = start >> SHIFT; p < end; p++)
    {
        if (shared.watched[p].load(std::memory_order_acquire)) continue;
        const uint32_t first = p;                               // in runs: each call costs a system call
        while (p < end && !shared.watched[p].load(std::memory_order_acquire)) shared.watched[p++].store(1, std::memory_order_release);
        stats::add(stats::WATCH_CALLS);
        memory_watch(first << SHIFT, (p - first) << SHIFT);
    }
}

void reads(uint32_t start, uint32_t length, uint64_t serial)
{
    for (uint32_t p = start >> SHIFT; p < std::min(COUNT, (start + length + SIZE - 1) >> SHIFT); p++) shared.last_reader[p].store(serial, std::memory_order_release);
}

// A page the CPU writes often is copied. Now and then it is watched for a while, to see whether it has come to rest; each
// time it had not, the pause and the watch get twice as long. Only a page that rested all that time is read in place: a
// write to one makes the game wait for the GPU.
bool settled(uint32_t start, uint32_t length, uint32_t frame, uint64_t serial)
{
    constexpr uint8_t MOST = 10;
    const uint32_t first = start >> SHIFT, end = std::min(COUNT, (start + length + SIZE - 1) >> SHIFT);
    bool direct = true;
    for (uint32_t p = first; p < end; p++)
    {
        const uint32_t now = generation(p);
        if (now != own->generation[p])
        {
            own->generation[p] = now, own->since[p] = frame;
            if (own->strikes[p] < MOST) own->strikes[p]++;
        }
        const bool rested = frame - own->since[p] >= 1u << own->strikes[p];
        if (shared.watched[p].load(std::memory_order_acquire)) { direct &= rested; continue; }
        direct = false;
        if (rested || !own->strikes[p]) watch(p << SHIFT, SIZE), own->since[p] = frame;
    }
    if (!direct) return false;
    reads(start, length, serial);
    // A write that came in between was let through without a wait.
    for (uint32_t p = first; p < end; p++)
        if (!shared.watched[p].load(std::memory_order_acquire)) return false;
    return true;
}

uint64_t content_hash(const void *data, size_t bytes)
{
    constexpr uint64_t K = 0x9E3779B97F4A7C15ull;
    const uint8_t *p = (const uint8_t *)data;
    uint64_t lane[4] = {K, K * 3, K * 5, K * 7};
    auto word = [&](size_t at) { uint64_t v; memcpy(&v, p + at, 8); return v; };
    size_t i = 0;
    for (; i + 32 <= bytes; i += 32)
        for (int k = 0; k < 4; k++) lane[k] = (lane[k] ^ word(i + (size_t)k * 8)) * K, lane[k] ^= lane[k] >> 29;
    for (; i + 8 <= bytes; i += 8) lane[0] = (lane[0] ^ word(i)) * K, lane[0] ^= lane[0] >> 32;
    if (i < bytes)
    {
        uint64_t v = 0;
        memcpy(&v, p + i, bytes - i);
        lane[1] = (lane[1] ^ v) * K, lane[1] ^= lane[1] >> 32;
    }
    uint64_t h = bytes;
    for (uint64_t l : lane) h = (h ^ l) * K, h ^= h >> 31;
    return h;
}
} // namespace gpu::pages
