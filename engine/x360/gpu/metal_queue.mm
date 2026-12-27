// SPDX-License-Identifier: MIT
#import "metal_queue.h"
#include "../x360.h"
#include "guest_pages.h"
#import "stats.h"
#include <condition_variable>
#include <memory>
#include <mutex>
#include <vector>

namespace gpu::queue
{
namespace
{
constexpr size_t BLOCK = 8 << 20;
struct Block { id<MTLBuffer> buffer; size_t size; };

id<MTLDevice> dev;
id<MTLCommandQueue> commands;
id<MTLBuffer> memory;
id<MTLResidencySet> residency;
id<MTLFence> chain, uploaded;
id<MTLCommandBuffer> main_buffer, upload_buffer;
id<MTLRenderCommandEncoder> render_encoder;
id<MTLComputeCommandEncoder> compute_encoder;
id<MTLBlitCommandEncoder> blit_encoder, upload_encoder;
bool vertices_wait, pass_waits, residency_changed;            // pass_waits: the open render pass was opened with vertices_wait

std::vector<Block> used;                            // blocks of the current work item; the last one is being filled
size_t filled;
std::vector<std::function<void()>> actions;
struct Dying { uint64_t serial; id<MTLAllocation> resource; };
std::vector<Dying> dying;

std::mutex lock;                                    // free blocks and the completion signal
std::condition_variable done;
std::vector<Block> free_blocks;
size_t block_bytes;                                  // of all blocks

Block take_block(size_t bytes)
{
    const size_t size = bytes <= BLOCK ? BLOCK : (bytes + BLOCK - 1) & ~(BLOCK - 1);
    {
        std::lock_guard guard(lock);
        for (size_t i = 0; i < free_blocks.size(); i++)
            if (free_blocks[i].size >= size && free_blocks[i].size <= size * 2)
            {
                Block b = free_blocks[i];
                free_blocks.erase(free_blocks.begin() + (ptrdiff_t)i);
                return b;
            }
    }
    Block b{[dev newBufferWithLength:size options:MTLResourceStorageModeShared | MTLResourceHazardTrackingModeUntracked], size};
    if (!b.buffer) x360_fatal("gpu", "no memory for a buffer of %zu bytes", size);
    add(b.buffer);
    block_bytes += size;
    return b;
}

void ensure_main()
{
    if (main_buffer) return;
    main_buffer = [commands commandBufferWithUnretainedReferences];
}
} // namespace

bool start(id<MTLDevice> device, std::string &error)
{
    dev = device;
    if (![dev supportsFamily:MTLGPUFamilyApple7] || dev.argumentBuffersSupport != MTLArgumentBuffersTier2) return error = "this Mac's GPU is not supported", false;
    commands = [dev newCommandQueueWithMaxCommandBufferCount:64];
    memory_will_write(0xA0000000u, X360_PHYSICAL_SIZE);         // pages still write-protected now would stay so for the GPU
    memory = [dev newBufferWithBytesNoCopy:physical(0) length:X360_PHYSICAL_SIZE options:MTLResourceStorageModeShared | MTLResourceHazardTrackingModeUntracked deallocator:nil];
    if (!commands || !memory) return error = "Metal cannot use the console's memory", false;
    memory.label = @"guest memory";
    NSError *e = nil;
    MTLResidencySetDescriptor *d = [MTLResidencySetDescriptor new];
    d.initialCapacity = 4096;
    residency = [dev newResidencySetWithDescriptor:d error:&e];
    if (!residency) return error = e.localizedDescription.UTF8String, false;
    [commands addResidencySet:residency];
    add(memory);
    chain = [dev newFence], uploaded = [dev newFence];
    pages::progress.recording = 1, pages::progress.committed = 0, pages::progress.completed = 0;
    vertices_wait = false;
    return true;
}

void stop()
{
    if (!commands) return;
    wait(serial());
    main_buffer = nil, upload_buffer = nil, used.clear(), dying.clear(), actions.clear(), filled = 0;
    { std::lock_guard guard(lock); free_blocks.clear(); }
    [commands removeResidencySet:residency];
    residency = nil, memory = nil, commands = nil, chain = nil, uploaded = nil;
}

id<MTLDevice> device() { return dev; }
id<MTLBuffer> guest_memory() { return memory; }
size_t held_bytes() { return block_bytes; }

Slice allocate(size_t bytes, size_t align)
{
    size_t at = used.empty() ? 0 : (filled + align - 1) & ~(align - 1);
    if (used.empty() || at + bytes > used.back().size) used.push_back(take_block(bytes)), at = 0;
    filled = at + bytes;
    const Block &b = used.back();
    return {b.buffer, at, (uint8_t *)b.buffer.contents + at};
}

void end_encoder()
{
    if (render_encoder)
    {
        [render_encoder updateFence:chain afterStages:MTLRenderStageFragment];
        [render_encoder endEncoding];
        render_encoder = nil;
    }
    if (compute_encoder)
    {
        [compute_encoder updateFence:chain];
        [compute_encoder endEncoding];
        compute_encoder = nil;
    }
    if (blit_encoder)
    {
        [blit_encoder updateFence:chain];
        [blit_encoder endEncoding];
        blit_encoder = nil;
    }
}

bool rendering() { return render_encoder != nil; }
void order_vertices(bool on)
{
    vertices_wait = on;
    if (on && render_encoder && !pass_waits) end_encoder();
}

id<MTLRenderCommandEncoder> render(MTLRenderPassDescriptor *pass)
{
    end_encoder();
    ensure_main();
    stats::render_pass(pass);
    render_encoder = [main_buffer renderCommandEncoderWithDescriptor:pass];
    [render_encoder waitForFence:uploaded beforeStages:MTLRenderStageVertex];
    [render_encoder waitForFence:chain beforeStages:vertices_wait ? MTLRenderStageVertex | MTLRenderStageFragment : MTLRenderStageFragment];
    pass_waits = vertices_wait;
    return render_encoder;
}

id<MTLComputeCommandEncoder> compute(const char *what)
{
    static const char *current;
    if (compute_encoder && (!stats::on || current == what)) return compute_encoder;     // measured: one for each kind of work
    current = what;
    end_encoder();
    ensure_main();
    MTLComputePassDescriptor *pass = [MTLComputePassDescriptor computePassDescriptor];
    stats::compute_pass(pass, what);
    compute_encoder = [main_buffer computeCommandEncoderWithDescriptor:pass];
    [compute_encoder waitForFence:uploaded];
    [compute_encoder waitForFence:chain];
    return compute_encoder;
}

id<MTLBlitCommandEncoder> blit()
{
    if (blit_encoder) return blit_encoder;
    end_encoder();
    ensure_main();
    MTLBlitPassDescriptor *pass = [MTLBlitPassDescriptor blitPassDescriptor];
    stats::blit_pass(pass);
    blit_encoder = [main_buffer blitCommandEncoderWithDescriptor:pass];
    [blit_encoder waitForFence:uploaded];
    [blit_encoder waitForFence:chain];
    return blit_encoder;
}

id<MTLBlitCommandEncoder> upload()
{
    if (upload_encoder) return upload_encoder;
    upload_buffer = [commands commandBufferWithUnretainedReferences];
    upload_encoder = [upload_buffer blitCommandEncoder];
    return upload_encoder;
}

uint64_t serial() { return pages::progress.recording.load(std::memory_order_relaxed); }
uint64_t completed() { return pages::progress.completed.load(std::memory_order_acquire); }

void (*before_submit)();

void submit()
{
    if (before_submit) before_submit();
    end_encoder();
    if (!main_buffer && !upload_buffer && actions.empty()) return;
    ensure_main();
    if (residency_changed) [residency commit], residency_changed = false;
    stats::submitted(main_buffer, upload_buffer);
    if (upload_encoder)
    {
        [upload_encoder updateFence:uploaded];
        [upload_encoder endEncoding];
        [upload_buffer commit];
        upload_encoder = nil, upload_buffer = nil;
    }
    const uint64_t n = serial();
    auto after = std::make_shared<std::vector<std::function<void()>>>(std::move(actions));
    auto blocks = std::make_shared<std::vector<Block>>(std::move(used));
    actions.clear(), used.clear(), filled = 0;
    [main_buffer addCompletedHandler:^(id<MTLCommandBuffer> b) {
        if (b.status == MTLCommandBufferStatusError) X360_LOG_LIMIT("gpu", 20, "work item %llu failed: %s", n, b.error.localizedDescription.UTF8String);
        for (auto &action : *after) action();
        {
            std::lock_guard guard(lock);
            for (Block &block : *blocks) free_blocks.push_back(block);
            pages::progress.completed.store(n, std::memory_order_release);
        }
        done.notify_all();
    }];
    [main_buffer commit];
    main_buffer = nil;
    pages::progress.recording.store(n + 1, std::memory_order_release);
    pages::progress.committed.store(n, std::memory_order_release);

    const uint64_t finished = completed();
    size_t keep = 0;
    for (Dying &d : dying)
        if (d.serial <= finished) [residency removeAllocation:d.resource], residency_changed = true;
        else dying[keep++] = d;
    dying.resize(keep);
}

void wait(uint64_t n)
{
    if (n >= serial()) submit(), n = serial() - 1;
    std::unique_lock guard(lock);
    done.wait(guard, [&] { return completed() >= n; });
}

void when_done(std::function<void()> action) { actions.push_back(std::move(action)); }

void add(id<MTLAllocation> resource)
{
    [residency addAllocation:resource];
    residency_changed = true;
}

void release(id<MTLAllocation> resource)
{
    if (resource) dying.push_back({serial(), resource});
}
} // namespace gpu::queue
