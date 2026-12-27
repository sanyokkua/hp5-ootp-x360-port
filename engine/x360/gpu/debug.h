// SPDX-License-Identifier: MIT
// Debug switches of the GPU part:
//   X360_GPU_TRACE=N or N-M     one log line for each draw and resolve of these frames
//   X360_GPU_SKIP=A-B          leaves out draws A to B of every frame (the trace numbers them): which draw makes what is seen?
//   X360_GPU_CONSTANTS=hash    every 30th frame: the pixel constants c0 to c31 of the draws with this pixel shader
//   X360_GPU_DUMP=N             saves the picture of every Nth swap
//   X360_GPU_DUMP_TARGETS=N     saves every resolved picture of frame N
//   X360_GPU_CAPTURE=N          writes frame N to a file for tests/gpu_play (holds game data: never publish)
//   X360_GPU_STATS=N            logs every N frames where the time went (stats.h)
//   X360_DUMP_DIR=folder        where the files go
//   X360_GPU_NULL=1             reads the command stream, draws nothing
//   X360_GPU_TILES=1            draws every tile of a tiled scene as the console does
//   X360_GPU_ASYNC=1            leaves draws out until their pipeline is compiled
#pragma once
#ifdef __OBJC__
#import <Metal/Metal.h>
#endif
#include <cstdint>
#include <string>

namespace gpu::debug
{
struct Switches { uint32_t trace_first = 1, trace_last = 0, skip_first = 1, skip_last = 0, dump_every = 0, stats = 0, dump_targets = ~0u, capture = ~0u, capture_step = 0; uint64_t constants_of = 0; bool null = false, tiles = false, async = false; std::string dir; };
extern Switches switches;
void read_switches();
void begin_frame(uint32_t frame);
uint32_t next_draw();                           // its number in this frame
bool skips(uint32_t draw);
bool tracing();                                 // this frame
bool dumping();
bool write_png(const char *path, uint32_t width, uint32_t height, const uint8_t *rgba, size_t row_bytes, bool with_alpha = false);
#ifdef __OBJC__
// Saves the texture's content at this point of the main stream, when the work item is done.
void dump_texture(id<MTLTexture> texture, const char *what, uint32_t number, bool depth);
#endif
} // namespace gpu::debug
