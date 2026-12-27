// SPDX-License-Identifier: MIT
// What the CPU did to physical memory since the GPU part last looked, by the write watch (16 KB pages).
// All functions belong to the command processor's thread, except gpu_progress().
#pragma once
#include <atomic>
#include <cstdint>

namespace gpu::pages
{
constexpr uint32_t SHIFT = 14, SIZE = 1u << SHIFT, COUNT = 0x20000000u >> SHIFT;

void start();                                                   // installs the listener; the caller becomes the owner
void own_this_thread();                                         // the command processor's thread, which must never wait for itself
void stop();

// Counts CPU writes that opened a page. Only pages that are watched are counted.
uint32_t generation(uint32_t page);
uint64_t epoch();                                               // changes with every opened page
// Watch first, then read the generation, then the memory: a later write is then always noticed.
void watch(uint32_t start, uint32_t length);

// For data the host GPU would read straight from guest memory. True: the pages were left alone for a while, are watched, and
// a CPU write will wait for work item `serial`. False: copy the data now.
bool settled(uint32_t start, uint32_t length, uint32_t frame, uint64_t serial);
void reads(uint32_t start, uint32_t length, uint64_t serial);    // work item `serial` reads these in place: a CPU write waits for it

// Work items are command buffers, counted from 1.
struct Progress { std::atomic<uint64_t> recording{1}, committed{0}, completed{0}; std::atomic<bool> submit_wanted{false}; };
extern Progress progress;

uint64_t content_hash(const void *data, size_t bytes);          // fast, not for security
} // namespace gpu::pages
