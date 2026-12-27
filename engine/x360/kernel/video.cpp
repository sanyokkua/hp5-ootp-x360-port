// SPDX-License-Identifier: MIT
// Vd*: the display as the game sees it (1280x720, 60 Hz), and the way to our GPU.
#include "binding.h"
#include "../host/motion_log.h"

using namespace kernel;

namespace
{
constexpr uint32_t WIDTH = 1280, HEIGHT = 720;

void write_video_mode(uint8_t *mode)
{
    memset(mode, 0, 48);
    be32 *w = (be32 *)mode;
    w[0] = WIDTH;
    w[1] = HEIGHT;
    w[2] = 0;                                                    // progressive
    w[3] = 1;                                                    // wide screen
    w[4] = 1;                                                    // high definition
    *(bef32 *)(mode + 20) = 60.0f;
    w[6] = 1;                                                    // NTSC
    w[7] = 0x4A;
    w[8] = 1;
}
} // namespace

EXPORT(void, VdQueryVideoMode, uint8_t *mode) { write_video_mode(mode); }
EXPORT(void, XGetVideoMode, uint8_t *mode) { write_video_mode(mode); }
EXPORT(uint32_t, VdQueryVideoFlags) { return 3; }                // wide, high definition
EXPORT(uint32_t, VdSetDisplayMode, uint32_t) { return 0; }
EXPORT(uint32_t, VdSetDisplayModeOverride, uint32_t, uint32_t) { return 0; }     // our display has one mode
EXPORT(void, VdGetCurrentDisplayGamma, be32 *type, bef32 *power)
{
    static const bool computer = x360_env("DISPLAY_SRGB");         // debug: a computer's screen (1) in place of an HDTV (2), for pictures to compare
    *type = computer ? 1 : 2;
    *power = 2.22222233f;
}
EXPORT(void, VdGetCurrentDisplayInformation, uint8_t *info)
{
    memset(info, 0, 0x58);
    auto w16 = [&](int at, uint16_t v) { *(be16 *)(info + at) = v; };
    auto w32 = [&](int at, uint32_t v) { *(be32 *)(info + at) = v; };
    w16(0, WIDTH); w16(2, HEIGHT);
    w32(16, WIDTH); w32(20, HEIGHT); w32(24, WIDTH); w32(28, HEIGHT);
    w32(32, 1); w32(48, 1);
    w16(64, WIDTH / 4); w16(66, HEIGHT / 4); w16(68, WIDTH / 4); w16(70, HEIGHT / 4);
    w16(72, WIDTH); w16(74, HEIGHT);
    *(bef32 *)(info + 76) = 60.0f;
    w16(86, WIDTH);
}

EXPORT(uint32_t, VdInitializeEngines, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) { return 1; }
EXPORT(void, VdShutdownEngines) {}
EXPORT_FAST(uint32_t, VdGetGraphicsAsicID) { return 0x11; }
EXPORT(uint32_t, VdEnableDisableClockGating, uint32_t) { return 0; }
EXPORT(uint32_t, VdIsHSIOTrainingSucceeded) { return 1; }
EXPORT(uint32_t, VdInitializeEDRAM) { return 0; }
EXPORT(uint32_t, VdRetrainEDRAM, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) { return 0; }
EXPORT(uint32_t, VdRetrainEDRAMWorker, uint32_t) { return 0; }
EXPORT(uint32_t, VdCallGraphicsNotificationRoutines, uint32_t, uint32_t) { return 0; }
EXPORT(uint32_t, VdPersistDisplay, uint32_t, be32 *copy)
{
    if (copy) *copy = 0;
    return 0;
}

EXPORT(void, VdSetGraphicsInterruptCallback, uint32_t function, uint32_t argument)
{
    gpu_set_interrupt_callback(function, argument);
    if (function) gpu_start_vblank();
}
EXPORT(void, VdInitializeRingBuffer, uint32_t address, uint32_t size_log2) { gpu_set_ring(address & (X360_PHYSICAL_SIZE - 1), 1u << (size_log2 + 3)); }
EXPORT(void, VdEnableRingBufferRPtrWriteBack, uint32_t address, uint32_t block_log2)
{
    gpu_set_read_pointer_writeback(address & (X360_PHYSICAL_SIZE - 1), block_log2);
}

// The system's own command buffer: only its two identifiers are ever looked at.
EXPORT(void, VdGetSystemCommandBuffer, be32 *block, be32 *value)
{
    memset((void *)block, 0, 0x94);
    block[0] = 0xBEEF0000;
    block[1] = 0xBEEF0001;
    *value = 0xBEEF0001;
}
EXPORT(uint32_t, VdSetSystemCommandBuffer, uint32_t, uint32_t) { return 0; }
EXPORT(void, VdSetSystemCommandBufferGpuIdentifierAddress, uint32_t) {}
EXPORT(uint32_t, VdQuerySystemCommandBuffer, be32 *a, be32 *b)
{
    if (a) *a = 0;
    if (b) *b = 0;
    return 0;
}

// Commands that program the console's scaler, for the game to copy into its ring: none are needed (result: dwords written).
EXPORT(uint32_t, VdInitializeScalerCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t)
{
    return 0;
}

extern std::atomic<uint64_t> x360_input_read_at;                // xam.cpp

EXPORT(void, VdSwap, uint32_t *commands, const be32 *fetch, uint32_t, uint32_t, uint32_t, const be32 *front_buffer, const be32 *, const be32 *, const be32 *width,
       const be32 *height)
{
    if (motion_log_on()) motion_log.picture();
    uint32_t constant[6];
    for (int i = 0; i < 6; i++) constant[i] = fetch[i];
    static const bool log = x360_env("PICTURE_LOG");
    static uint64_t count;
    count++;
    if (log) x360_log("path", "picture %llu made %.2f input %.2f", count, (double)clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e6, (double)x360_input_read_at / 1e6);
    gpu_write_swap_packet(commands, to_physical(*front_buffer), constant, *width, *height);
}
