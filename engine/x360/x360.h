// SPDX-License-Identifier: MIT
// The console as the rest of the runtime sees it: guest memory, calls from and into the game, and what each part
// (kernel, GPU, sound, input, the port) offers the others. Guest memory is big-endian.
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <string>

struct PPCContext;

// ---- memory (kernel/memory.cpp) -------------------------------------------------------------------------------------
// The whole 4 GB guest address space is one reservation at x360_base. Physical memory is 512 MB, seen at 0xA0000000 and
// 0xC0000000 (same bytes), and at 0xE0000000, which starts at physical 0x1000. That one cannot be mapped with the Mac's
// 16 KB pages, so the allocator never hands it out and an access there is finished by the fault handler.
extern uint8_t *x360_base;
constexpr uint32_t X360_PHYSICAL_SIZE = 0x20000000;

template <typename T> struct be   // a big-endian value in guest memory
{
    T raw;
    static T swap(T v)
    {
        if constexpr (sizeof(T) == 1) return v;
        else if constexpr (sizeof(T) == 2) { uint16_t t; __builtin_memcpy(&t, &v, 2); t = __builtin_bswap16(t); __builtin_memcpy(&v, &t, 2); return v; }
        else if constexpr (sizeof(T) == 4) { uint32_t t; __builtin_memcpy(&t, &v, 4); t = __builtin_bswap32(t); __builtin_memcpy(&v, &t, 4); return v; }
        else { uint64_t t; __builtin_memcpy(&t, &v, 8); t = __builtin_bswap64(t); __builtin_memcpy(&v, &t, 8); return v; }
    }
    operator T() const { return swap(raw); }
    be &operator=(T v) { raw = swap(v); return *this; }
    T get() const { return swap(raw); }
};
using be16 = be<uint16_t>;
using be32 = be<uint32_t>;
using be64 = be<uint64_t>;
using bef32 = be<float>;

template <typename T = uint8_t> static inline T *guest(uint32_t address) { return address ? (T *)(x360_base + address) : nullptr; }
static inline uint32_t guest_address(const void *p) { return p ? (uint32_t)((const uint8_t *)p - x360_base) : 0; }
static inline uint8_t *physical(uint32_t address) { return x360_base + 0xA0000000u + (address & (X360_PHYSICAL_SIZE - 1)); }

// Guest virtual (any window) to physical address. Virtual ranges that are not windows are not GPU memory.
static inline uint32_t to_physical(uint32_t address)
{
    return address >= 0xE0000000u ? (address & 0x1FFFFFFF) + 0x1000 : address & 0x1FFFFFFF;
}

bool memory_init(std::string &error);
uint32_t memory_alloc(uint32_t size, uint32_t align = 16);           // host-made guest memory, zeroed, 0 when full
void memory_free(uint32_t address);
uint32_t memory_alloc_physical(uint32_t size, uint32_t align);       // returns the 0xA0000000 address

// Write watch on physical memory, in 16 KB steps. memory_watch write-protects the range; the first CPU write to a page
// opens it again and calls the listener (on the writing thread, inside a signal handler: only atomics allowed).
// Kernel calls that write to guest memory for the game (file reads) call memory_will_write first.
using WatchListener = void (*)(uint32_t physical_start, uint32_t length, bool opened);   // false: about to be opened, may wait; true: opened now, must be quick
void memory_set_watch_listener(WatchListener listener);
void memory_watch(uint32_t physical_start, uint32_t length);
void memory_will_write(uint32_t guest_start, uint32_t length);

// ---- CPU (cpu/cpu.cpp) -----------------------------------------------------------------------------------------------
constexpr uint64_t X360_TIMEBASE_HZ = 49875000;
extern "C" uint64_t x360_timebase(void);
// Signal handler: finishes unaligned ordered accesses, accesses to device registers and to 0xE0000000, opens watched
// pages; anything else is a crash with a report.
void cpu_install_fault_handler();
using MmioRead = uint32_t (*)(uint32_t address);
using MmioWrite = void (*)(uint32_t address, uint32_t value);        // values as the game means them (not swapped)
void cpu_add_mmio(uint32_t first, uint32_t last, MmioRead read, MmioWrite write);

// Calls a guest function on the current guest thread. Result: r3.
uint64_t guest_call(uint32_t address, std::initializer_list<uint64_t> arguments = {});
PPCContext *guest_context();                                         // of the current thread, null on a host thread

// ---- kernel (kernel/) -------------------------------------------------------------------------------------------------
struct KernelConfig
{
    std::string game_dir;       // holds default.xex's data as unpacked: image.bin and the disc's files
    std::string image_path;
    std::string save_dir;       // saves and profile
    std::string cache_dir;
    uint32_t title_id = 0, entry_point = 0, image_base = 0, image_size = 0, stack_size = 0x40000;
    uint32_t language = 1;      // XGetLanguage
    uint32_t tls_slots = 0, tls_data = 0, tls_data_size = 0, tls_raw_size = 0;
    std::string xex_header_path; // the raw XEX header, for RtlImageXexHeaderField and XamGetExecutionId
};
bool kernel_init(const KernelConfig &config, std::string &error);   // maps the image, fills imports and the function table
void kernel_run();                                                   // starts the main guest thread, returns at once
bool kernel_running();
std::string kernel_describe_threads();                                   // a line for each: what it waits for, who called
void kernel_stop();                                                  // the port quits: wakes waiters, no new threads

// A thread of our own that may call guest code (interrupts, sound callbacks). `processor` is the number the game sees.
void guest_thread_create(const char *name, int processor, bool realtime, std::function<void()> body);
void kernel_set_processor(int processor);
void port_title_exit();                                              // of the port: the game ends or restarts itself (on a guest thread)
void kernel_notify(uint32_t id, uint32_t value);                     // XNotify broadcast (sign-in, devices, pad)

// Import table: kernel functions the game calls are plain symbols __imp__<Name>(ctx, base).
struct X360Import { uint32_t address; const char *name; void *function; };  // function null: a kernel variable
extern const X360Import x360_imports[];                              // written by the port's build
extern const size_t x360_import_count;

// ---- GPU (gpu/) -------------------------------------------------------------------------------------------------------
bool gpu_init(void *metal_device, const std::string &cache_dir, std::string &error);
void gpu_shutdown();
void gpu_set_ring(uint32_t physical_address, uint32_t size_bytes);
void gpu_set_read_pointer_writeback(uint32_t physical_address, uint32_t block_size_log2);
void gpu_set_interrupt_callback(uint32_t function, uint32_t argument);   // called with (source, argument)
uint32_t gpu_mmio_read(uint32_t address);                            // 0x7FC80000 up
void gpu_mmio_write(uint32_t address, uint32_t value);
// Fills the 64 dwords VdSwap reserves in the ring: hands the front buffer over.
void gpu_write_swap_packet(uint32_t *guest_dwords, uint32_t front_buffer_physical, const uint32_t fetch_constant[6], uint32_t width, uint32_t height);
void gpu_start_vblank();                                             // the 60 Hz interrupt, once the callback is known
uint64_t gpu_vblank_count();
uint64_t gpu_wait_vblank(uint64_t count);                            // until that many have passed (at most 0.2 s); returns the count

// The newest finished picture, for the window: an id<MTLTexture> (BGRA8 or RGBA8), retained by the GPU part until the next
// call. Null before the first one. `frame` counts guest swaps.
struct GpuPicture { void *texture; uint32_t width, height; uint64_t frame; };
GpuPicture gpu_picture();
// Called for each swap, when gpu_picture() gives its picture. On any thread, so it must be short.
void gpu_set_swap_listener(std::function<void()> listener);

constexpr int X360_MOST_SCALE = 5;
struct GpuOptions
{
    int resolution_scale = 1;   // 1..X360_MOST_SCALE
    int least_samples = 1;      // 1, 2, 4: a multisampled picture has at least so many for each of our pixels; both are read at the start
    bool first_sample_centred = false;  // the port's: the game moves its 2x picture by a quarter pixel, so that the console's first sample lies where its
                                // later passes without multisampling draw (viewport 639.75, 360.25). Sample 0 is put into the pixel's centre and the move left out
    uint32_t scene_pitch = 0;   // the port's: the game draws its scene this wide in memory and without multisampling: least_samples counts for it too
    uint32_t shadow_pitch = 0;  // the port's: a depth target this wide in memory is a shadow map, drawn at most most_shadow_scale times larger
    int most_shadow_scale = 2;  // a large map costs a copy of all its pixels each frame, and its edges are blurred anyway
    bool large_copies_unread = false;   // the port's: the program never reads its full-size pictures (from 640 x 360 on) in memory, nor does a later frame
                                // in another form. What is copied there stays in graphics memory: at 3x this saves 2.3 of 27.7 ms in Mirror's Edge on an M1 Pro
    bool only_chosen_samples = false;   // the port's: its recipe (gpu/prepare.h) names only the samples of the chosen least_samples, so another choice prepares again
    int anisotropy = 0;         // 0 as the game asks, else 2..16
    std::atomic<float> ambient_occlusion{0};    // 0 none .. 1; needs gpu_scene_view
    bool wide_fence_wait = false; // debug: finish all GPU work at every fence
};
extern GpuOptions gpu_options;
// How the main scene is seen, told by the port with each frame's projection. at_zero, at_one: how far away depth 0 and 1 are; 0: not known, no
// ambient occlusion then. tangent: of half the angle of view. reach: a metre in the game's units. at_depth_copy: the shading is added when the
// game copies the whole scene's depth, before smoke and glass; else at the first copy of the multisampled scene.
struct SceneView
{
    std::atomic<float> at_zero{0}, at_one{0}, tangent_x{1}, tangent_y{1}, reach{1};
    std::atomic<uint32_t> width{1280}, height{720};
    std::atomic<bool> at_depth_copy{false};
};
extern SceneView gpu_scene_view;

// ---- sound (audio/) ---------------------------------------------------------------------------------------------------
bool audio_init(std::string &error);
void audio_shutdown();
// The kernel's render driver: 256-sample frames of 6 channels, big-endian float, channel after channel, 48 kHz.
int audio_register_client(uint32_t callback, uint32_t argument);     // driver index or -1
void audio_unregister_client(int index);
void audio_submit_frame(int index, uint32_t samples_address);
void audio_set_volume(float volume);
void audio_set_suspended(bool suspended);                            // window in the background: silent, still consuming

// ---- input (input.h of the port or input/input_sdl.cpp) -----------------------------------------------------------------
struct PadState { uint32_t packet; uint16_t buttons; uint8_t left_trigger, right_trigger; int16_t lx, ly, rx, ry; };   // XINPUT_GAMEPAD
bool input_read(int user, PadState &state);                          // false: not connected
void input_rumble(int user, uint16_t low, uint16_t high);

// ---- log ---------------------------------------------------------------------------------------------------------------
void x360_log(const char *part, const char *format, ...) __attribute__((format(printf, 2, 3)));
// Only the first `limit` messages of one place: X360_LOG_ONCE("gpu", "...").
#define X360_LOG_LIMIT(part, limit, ...) do { static std::atomic<int> n_{0}; if (n_.fetch_add(1) < (limit)) x360_log(part, __VA_ARGS__); } while (0)
#define X360_LOG_ONCE(part, ...) X360_LOG_LIMIT(part, 1, __VA_ARGS__)
[[noreturn]] void x360_fatal(const char *part, const char *format, ...) __attribute__((format(printf, 2, 3)));
bool x360_env(const char *name);                                     // X360_<NAME>=1: a debug switch
