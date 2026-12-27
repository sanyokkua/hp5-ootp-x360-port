// SPDX-License-Identifier: MIT
// Draws and resolves. The command processor calls it; everything on its thread.
#pragma once
#include "registers.h"
#include <cstdint>
#include <functional>
#include <string>

namespace gpu
{
enum Dirty : uint32_t { DIRTY_LOW_CONSTANTS = 1, DIRTY_HIGH_CONSTANTS = 2, DIRTY_FETCH = 4, DIRTY_FLOW = 8, DIRTY_ALL = 15 };

struct State                                    // of the command processor
{
    uint32_t r[REGISTER_COUNT];                 // host order
    uint32_t dirty = DIRTY_ALL;
    uint64_t bin_mask = ~0ull, bin_select = ~0ull;
};

struct GammaRamp { bool ready = false; uint32_t version = 0; uint32_t entry[256]; };        // blue 0-9, green 10-19, red 20-29

namespace renderer
{
bool start(void *device, const std::string &cache_dir, std::string &error);
void stop();
void load_shader(bool pixel, const uint8_t *guest, uint32_t dwords);
void draw(State &state);                        // VGT_DRAW_INITIATOR, DMA_BASE and DMA_SIZE are in the registers
void sample_report(uint32_t address);           // EVENT_WRITE_ZPD
void fence();                                   // memory may be reused by the CPU from here on
// Calls picture_ready when the GPU has finished the picture; false: there is none, and no call.
bool swap(const uint32_t fetch_constant[6], uint32_t width, uint32_t height, const GammaRamp &ramp, uint32_t frame);
void submit();
void finish();                                  // submits and waits for the GPU
void check_requests();                          // cheap; between packets
void forget_all();                              // reads everything from guest memory again
// The newest finished picture (id<MTLTexture>), kept until the next call. Any thread.
void *picture(uint32_t &width, uint32_t &height, uint64_t &frame);
} // namespace renderer
} // namespace gpu
