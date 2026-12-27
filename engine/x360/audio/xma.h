// SPDX-License-Identifier: MIT
// The console's XMA hardware: 320 decoder contexts of 64 bytes in physical memory, driven through the kernel's XMA* calls or the registers.
// Decoding happens inside the call that gives a context something to do, on the caller's thread, so a result is there
// when the call returns and a context never changes behind the game's back.
#pragma once
#include <cstdint>

constexpr int XMA_CONTEXTS = 320;
constexpr uint32_t XMA_PACKET = 2048, XMA_PACKET_BITS = XMA_PACKET * 8, XMA_HEADER_BITS = 32, XMA_BLOCK = 256;
constexpr int XMA_FRAME = 512;                                       // samples per channel

// The init block of XMAInitializeContext, big-endian in guest memory.
struct XmaInit
{
    uint32_t input0, input0_packets, input1, input1_packets, read_offset, output, output_blocks, work, subframe_count,
        channels_less_1, rate_id, loop_start, loop_end;
    uint8_t loop_count, loop_subframe_end, loop_subframe_skip, unused;
};
static_assert(sizeof(XmaInit) == 56);

// The registers, for games whose sound library drives the contexts without the kernel's calls.
constexpr uint32_t XMA_REGISTERS = 0x7FEA0000;
uint32_t xma_register_read(uint32_t address);
void xma_register_write(uint32_t address, uint32_t value);
void xma_init();                                                     // after memory_init

struct XmaStats { uint64_t frames, damaged, dropped, dry_breaks; };
XmaStats xma_stats();
