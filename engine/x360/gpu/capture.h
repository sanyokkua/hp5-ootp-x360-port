// SPDX-License-Identifier: MIT
// One frame's command stream in a file, with the registers at its start and the memory it reads: tests/gpu_play.mm plays it
// again without the game. The file holds game data. All of the command processor's thread.
#pragma once
#include <cstdint>
#include <functional>

namespace gpu::capture
{
bool active();
bool begin(const char *path, const uint32_t *registers, uint64_t bin_mask, uint64_t bin_select);
void touch(uint32_t start, uint32_t length);                    // memory about to be read: written when it is new
void packet(const uint32_t *dwords, uint32_t count);            // a packet that was run, without nested lists
void end();

struct Reader
{
    std::function<void(const uint32_t *registers, uint64_t bin_mask, uint64_t bin_select)> start;
    std::function<void(uint32_t address, const uint8_t *data, uint32_t bytes)> memory;
    std::function<void(const uint32_t *dwords, uint32_t count)> packet;
};
bool read(const char *path, const Reader &reader);
} // namespace gpu::capture
