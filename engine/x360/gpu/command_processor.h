// SPDX-License-Identifier: MIT
// Reads the command stream (PM4) and keeps the register file. The public side is the "GPU" block of x360.h; this header is
// for the tests and the capture player, which feed packets without a ring and without the game.
#pragma once
#include "renderer.h"

namespace gpu
{
State &state();
uint64_t swap_count();
void picture_ready();                            // tells the window; any thread

// Runs packets on the calling thread, which must be the only one that does. Dwords in host order.
void execute(const uint32_t *dwords, uint32_t count);
// Without the ring thread: for the player. Memory polls never block.
bool start_without_ring(void *metal_device, std::string &error, const std::string &cache_dir = "");
void stop_without_ring();
void set_registers(const uint32_t *registers, uint64_t bin_mask, uint64_t bin_select);
} // namespace gpu
