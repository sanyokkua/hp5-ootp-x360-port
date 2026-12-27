// SPDX-License-Identifier: MIT
// Plays a frame captured with X360_GPU_CAPTURE again, without the game: a repeatable measurement and a picture to compare.
//   gpu_play <file.gpu> <output folder> [repeats]      SCALE=1..5, AA=1..4, SCENE=<scene_pitch>, SHADOW=<shadow_pitch>, FIRST=1 (first_sample_centred), ANISO=2..16, AO=0..1 with
//   VIEW=<distance at depth 0>,<at 1>,<tangent x>,<tangent y>[,<reach>] (SceneView); X360_GPU_TRACE, X360_GPU_DUMP_TARGETS, X360_GPU_STATS...
// work as in the game, frames count from 0. The picture of the last repeat goes to the output folder, a hash of guest
// memory at the end is printed. EXACT=1: pictures to compare, slow; without it times to compare, and a picture may show
// memory of the next repeat.
#include "gpu_support.h"
#include "../engine/x360/gpu/capture.h"
#include "../engine/x360/gpu/command_processor.h"
#include "../engine/x360/gpu/debug.h"
#include "../engine/x360/gpu/guest_pages.h"
#include "../engine/x360/gpu/renderer.h"
#import <Metal/Metal.h>
#include <algorithm>
#include <cstring>
#include <vector>

void install_fault_handler();

struct Step { uint32_t address = 0; std::vector<uint8_t> memory; std::vector<uint32_t> packets; };     // memory, or packets

int main(int argc, char **argv)
{
    if (argc < 3) return printf("usage: gpu_play <file.gpu> <output folder> [repeats]\n"), 2;
    const int repeats = argc > 3 ? std::max(1, atoi(argv[3])) : 1;
    setenv("X360_DUMP_DIR", argv[2], 1), setenv("VERBOSE", "1", 0);
    if (const char *scale = getenv("SCALE")) gpu_options.resolution_scale = atoi(scale);
    if (const char *ratio = getenv("ANISO")) gpu_options.anisotropy = atoi(ratio);
    if (const char *least = getenv("AA")) gpu_options.least_samples = atoi(least);
    gpu_options.first_sample_centred = getenv("FIRST") != nullptr;
    gpu_options.large_copies_unread = getenv("UNREAD") != nullptr;
    if (const char *pitch = getenv("SCENE")) gpu_options.scene_pitch = (uint32_t)atoi(pitch);
    if (const char *pitch = getenv("SHADOW")) gpu_options.shadow_pitch = (uint32_t)atoi(pitch);
    if (const char *strength = getenv("AO")) gpu_options.ambient_occlusion = (float)atof(strength);
    if (float v[5] = {0, 0, 0, 0, 1}; sscanf(getenv("VIEW") ?: "", "%f,%f,%f,%f,%f", &v[0], &v[1], &v[2], &v[3], &v[4]) >= 4)
        gpu_scene_view.at_zero = v[0], gpu_scene_view.at_one = v[1], gpu_scene_view.tangent_x = v[2], gpu_scene_view.tangent_y = v[3], gpu_scene_view.reach = v[4];
    else if (gpu_options.ambient_occlusion > 0) printf("AO needs VIEW: nothing is shaded without it\n");
    gpu_scene_view.at_depth_copy = getenv("DEPTH_COPY") != nullptr;
    const bool exact = getenv("EXACT");
    std::string error;
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    if (!memory_init(error)) return printf("%s\n", error.c_str()), 2;
    install_fault_handler();
    if (!gpu::start_without_ring((__bridge void *)device, error)) return printf("%s\n", error.c_str()), 2;

    std::vector<uint32_t> registers;
    uint64_t mask = 0, select = 0;
    std::vector<Step> steps;
    gpu::capture::Reader reader;
    reader.start = [&](const uint32_t *r, uint64_t m, uint64_t s) { registers.assign(r, r + gpu::REGISTER_COUNT), mask = m, select = s; };
    reader.memory = [&](uint32_t address, const uint8_t *data, uint32_t bytes) { steps.push_back({address, {data, data + bytes}, {}}); };
    reader.packet = [&](const uint32_t *d, uint32_t n) {
        if (steps.empty() || !steps.back().memory.empty()) steps.push_back({});
        steps.back().packets.insert(steps.back().packets.end(), d, d + n);
    };
    if (!gpu::capture::read(argv[1], reader)) return printf("%s cannot be read\n", argv[1]), 1;

    std::vector<double> times;
    for (int i = 0; i < repeats; i++)
    {
        if (i == repeats - 1) gpu::renderer::finish(), gpu::debug::switches.dump_every = 1;
        gpu::set_registers(registers.data(), mask, select);
        uint64_t spent = 0;
        for (const Step &s : steps)
            @autoreleasepool
            {
                if (!s.memory.empty())
                {
                    if (!memcmp(physical(s.address), s.memory.data(), s.memory.size())) continue;
                    if (exact) gpu::renderer::finish();         // this thread is never held back while the GPU still reads
                    memory_will_write(0xA0000000u + s.address, (uint32_t)s.memory.size());
                    memcpy(physical(s.address), s.memory.data(), s.memory.size());
                    continue;
                }
                const uint64_t start = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
                gpu::execute(s.packets.data(), (uint32_t)s.packets.size());
                spent += clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - start;
            }
        times.push_back((double)spent / 1e6);
    }
    gpu::renderer::finish();
    std::vector<double> steady(times.begin() + (repeats > 4 ? repeats / 2 : 0), times.end());
    std::sort(steady.begin(), steady.end());
    printf("command thread: first %.2f ms, later %.2f ms (median, waits included)\nguest memory %016llx\n", times[0], steady[steady.size() / 2], gpu::pages::content_hash(physical(0), X360_PHYSICAL_SIZE));
    gpu::stop_without_ring();
    return 0;
}
