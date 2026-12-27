// SPDX-License-Identifier: MIT
// The Metal device, the stream of command buffers ("work items") and their short-lived memory.
//
// One work item is two command buffers: uploads (textures the CPU wrote; runs first) and the main one. Shaders reach most
// resources through handles Metal cannot see, so order is kept by one fence that every encoder of the main stream waits for
// and updates. All functions belong to the command processor's thread.
#pragma once
#import <Metal/Metal.h>
#include <cstdint>
#include <functional>
#include <string>

namespace gpu::queue
{
bool start(id<MTLDevice> device, std::string &error);
void stop();                                                    // waits for the GPU
id<MTLDevice> device();
id<MTLBuffer> guest_memory();                                   // the 512 MB of physical memory, no copy

struct Slice { __unsafe_unretained id<MTLBuffer> buffer; NSUInteger offset; uint8_t *data; };
Slice allocate(size_t bytes, size_t align = 256);               // valid until this work item is done

// Encoders. Opening one ends the one before it.
id<MTLRenderCommandEncoder> render(MTLRenderPassDescriptor *pass);
id<MTLComputeCommandEncoder> compute(const char *what);                         // stays open over several calls
id<MTLBlitCommandEncoder> blit();                               // in the main stream, stays open as well
id<MTLBlitCommandEncoder> upload();                             // runs before everything of this work item
void end_encoder();
bool rendering();
// On: the vertex shaders of the next draw read what earlier work of the main stream wrote, so their pass waits for that work
// before its vertices, not only before its pixels. Off: vertices may run while the passes before still work on pixels.
void order_vertices(bool on);

uint64_t serial();                                              // of the work item being recorded
uint64_t completed();
size_t held_bytes();                                            // in the buffers allocate() cuts from
extern void (*before_submit)();                                 // may still record
void submit();                                                  // ends the encoder; does nothing when nothing was recorded
void wait(uint64_t serial);                                     // submits first when needed
void when_done(std::function<void()> action);                   // on a thread of Metal's, in order, when this work item is done

void add(id<MTLAllocation> resource);                           // makes it visible to every shader
void release(id<MTLAllocation> resource);                       // forgets it once no work item can use it
} // namespace gpu::queue
