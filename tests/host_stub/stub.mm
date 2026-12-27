// SPDX-License-Identifier: MIT
// Copyright (c) 2026 sanyokkua and contributors
// A stand-in for the console (x360.h), to run the host and the settings menu without a game (tests/host_test.py): a test picture in the
// console's size, 30 a second, with a bar that moves by the pad; a tone that does not sound but logs what is asked of it.
#import <Metal/Metal.h>
#include <sys/mman.h>

#include <atomic>
#include <mutex>
#include <thread>
#include <time.h>

#include "gpu/prepare.h"
#include "x360.h"
#include "host/host.h"

const X360Program x360_program = {0x45410000, 0x82010000, 0x82000000, 0x1000, 0x40000, 0, 0, 0, 0};
const X360Import x360_imports[] = {{0x82000000, "Nothing", nullptr}};
const size_t x360_import_count = 1;
GpuOptions gpu_options;

static id<MTLDevice> device;
static id<MTLTexture> pictures[3];
static std::mutex lock;
static uint64_t frame;
static std::function<void()> listener;
static std::atomic<bool> running{false};
static std::thread worker;

uint8_t *x360_base;
bool memory_init(std::string &)                             // all zero: a game that looks finds nothing yet
{
    x360_base = (uint8_t *)mmap(nullptr, 1ull << 32, PROT_READ, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
    return x360_base != MAP_FAILED;
}
void cpu_install_fault_handler() {}
bool audio_init(std::string &) { return true; }
void audio_shutdown() { x360_log("stub", "sound stopped"); }
void audio_set_volume(float v) { x360_log("stub", "volume %.1f", v); }
void audio_set_suspended(bool on) { x360_log("stub", "sound %s", on ? "off" : "on"); }

extern "C" uint64_t x360_timebase(void) { return (uint64_t)((unsigned __int128)clock_gettime_nsec_np(CLOCK_UPTIME_RAW) * X360_TIMEBASE_HZ / 1000000000); }
namespace gpu
{
bool port_draw_recipe(const std::string &, const std::string &, DrawRecipe &, std::string &) { return true; }
bool prepared(void *, const std::string &) { return !getenv("STUB_PREPARE"); }
bool prepare(void *, const DrawRecipe &, const std::string &, const Progress &progress, std::string &error)
{
    for (int i = 0; i <= 100; i += 10, usleep(50'000)) if (!progress(i)) return error = "stopped", false;
    x360_log("stub", "graphics prepared");
    return true;
}
}
bool gpu_init(void *metal, const std::string &, std::string &)
{
    device = (__bridge id<MTLDevice>)metal;
    const int scale = gpu_options.resolution_scale;
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:1280 * scale height:720 * scale mipmapped:NO];
    for (auto &t : pictures) t = [device newTextureWithDescriptor:d];
    x360_log("stub", "resolution %dx, anisotropy %d", scale, gpu_options.anisotropy);
    return true;
}
void gpu_shutdown() { x360_log("stub", "graphics stopped"); }
void gpu_set_swap_listener(std::function<void()> f) { listener = std::move(f); }
uint64_t gpu_vblank_count() { return 0; }
GpuPicture gpu_picture()
{
    std::lock_guard guard(lock);
    return {frame ? (__bridge void *)pictures[frame % 3] : nullptr, 1280, 720, frame};
}

// Eight bars, a white frame of one dot at the picture's edge, and a white block at the left stick's place
static void draw(id<MTLTexture> t, float x, bool pressed)
{
    static const uint32_t BARS[8] = {0xFFC0C0C0, 0xFFC0C000, 0xFF00C0C0, 0xFF00C000, 0xFFC000C0, 0xFFC00000, 0xFF0000C0, 0xFF202020};
    const int w = (int)t.width, h = (int)t.height, at = (int)((float)w * (0.5f + 0.4f * x));
    std::vector<uint32_t> dots((size_t)w * h);
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++)
        {
            uint32_t c = BARS[i * 8 / w];
            if (!i || !j || i == w - 1 || j == h - 1) c = 0xFFFFFFFF;
            if (j > h * 3 / 4 && abs(i - at) < h / 20) c = pressed ? 0xFFFF0000 : 0xFFFFFFFF;
            dots[(size_t)j * w + i] = c;
        }
    [t replaceRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:0 withBytes:dots.data() bytesPerRow:(NSUInteger)w * 4];
}

bool kernel_init(const KernelConfig &c, std::string &error)
{
    x360_log("stub", "title %08X, image %s", c.title_id, c.image_path.c_str());
    if (c.title_id != x360_program.title_id) error = "wrong title";
    return error.empty();
}
void kernel_run()
{
    running = true;
    worker = std::thread([] {
        uint16_t before = 0;
        const char *end = getenv("STUB_END_AFTER");         // pictures, then the game ends by itself
        for (uint64_t n = 1; running && (!end || n < strtoull(end, nullptr, 10)); n++)
        {
            PadState pad = {};
            const bool there = input_read(0, pad);
            if (there && pad.buttons != before) x360_log("stub", "pad buttons %04X", before = pad.buttons);
            if (there && pad.buttons & 0x1000) input_rumble(0, 0x4000, 0x4000);
            draw(pictures[n % 3], (float)pad.lx / 32768.0f, pad.buttons);
            { std::lock_guard guard(lock); frame = n; }
            if (listener) listener();
            std::this_thread::sleep_for(std::chrono::microseconds(33333));
        }
        running = false;
    });
}
bool kernel_running() { return running; }
std::string kernel_describe_threads() { return "one\ntwo"; }
void kernel_stop() { running = false; worker.join(); x360_log("stub", "game stopped"); }
