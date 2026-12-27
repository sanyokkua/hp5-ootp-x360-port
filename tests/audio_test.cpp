// SPDX-License-Identifier: MIT
// Checks the sound part without a game: XMA contexts driven through the kernel calls the way a game does it, against a
// straight decode of the whole stream; the output queue against made-up devices; the render driver on the real device.
//   audio_test [folder of .xma streams]    streams: raw 2048-byte packets, named <anything>_<channels>.xma
#include "x360.h"
#include "cpu/x360_memory.h"
#include "ppc_config.h"
#include "ppc_context.h"
#include "audio/output.h"
#include "audio/xma.h"
#include "xma_library.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <sys/mman.h>
#include <thread>
#include <unistd.h>
#include <vector>

// ---- the rest of the console ------------------------------------------------------------------------------------------
uint8_t *x360_base;
static uint32_t physical_top = 0xA0010000;
static std::atomic<bool> running{true};
uint32_t memory_alloc_physical(uint32_t size, uint32_t align) { physical_top = (physical_top + align - 1) & ~(align - 1); const uint32_t a = physical_top; physical_top += size; return a; }
uint32_t memory_alloc(uint32_t size, uint32_t align) { return memory_alloc_physical(size, align); }
void memory_free(uint32_t) {}
void cpu_add_mmio(uint32_t, uint32_t, MmioRead, MmioWrite) {}
bool kernel_running() { return running; }
bool x360_env(const char *name) { return getenv((std::string("X360_") + name).c_str()) != nullptr; }
extern "C" uint64_t x360_timebase() { return uint64_t(std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count() * X360_TIMEBASE_HZ); }
void x360_log(const char *part, const char *format, ...) { va_list a; va_start(a, format); printf("  [%s] ", part); vprintf(format, a); printf("\n"); va_end(a); }
static std::function<void(uint32_t)> on_callback;
uint64_t guest_call(uint32_t, std::initializer_list<uint64_t> arguments) { on_callback((uint32_t)*arguments.begin()); return 0; }
void guest_thread_create(const char *, int, bool realtime, std::function<void()> body)
{
    std::thread([=] {
        mach_timebase_info_data_t t;
        mach_timebase_info(&t);
        const auto ticks = [&](double ms) { return uint32_t(ms * 1e6 * t.denom / t.numer); };
        thread_time_constraint_policy_data_t policy = {ticks(5.3), ticks(1), ticks(3), 1};
        if (realtime) thread_policy_set(mach_thread_self(), THREAD_TIME_CONSTRAINT_POLICY, (thread_policy_t)&policy, THREAD_TIME_CONSTRAINT_POLICY_COUNT);
        body();
    }).detach();
}

static int failures;
static bool check(bool ok, const char *what)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    failures += !ok;
    return ok;
}

#define IMPORT(name) extern "C" void __imp__##name(PPCContext &__restrict ctx, uint8_t *base); \
    static uint32_t name(uint32_t r3, uint32_t r4 = 0, uint32_t r5 = 0) { static PPCContext c; c.r3.u64 = r3; c.r4.u64 = r4; c.r5.u64 = r5; __imp__##name(c, x360_base); return c.r3.u32; }
IMPORT(XMACreateContext) IMPORT(XMAReleaseContext) IMPORT(XMAInitializeContext) IMPORT(XMAEnableContext) IMPORT(XMADisableContext)
IMPORT(XMAGetOutputBufferWriteOffset) IMPORT(XMAGetOutputBufferReadOffset) IMPORT(XMASetOutputBufferReadOffset) IMPORT(XMASetOutputBufferValid)
IMPORT(XMAIsOutputBufferValid) IMPORT(XMAIsInputBuffer0Valid) IMPORT(XMAIsInputBuffer1Valid) IMPORT(XMASetInputBuffer0Valid) IMPORT(XMASetInputBuffer1Valid)
IMPORT(XMASetInputBuffer0) IMPORT(XMASetInputBuffer1) IMPORT(XMASetLoopData) IMPORT(XMASetInputBufferReadOffset) IMPORT(XMAGetInputBufferReadOffset) IMPORT(XMABlockWhileInUse)
IMPORT(XAudioRegisterRenderDriverClient) IMPORT(XAudioUnregisterRenderDriverClient) IMPORT(XAudioSubmitRenderDriverFrame)

// ---- XMA ------------------------------------------------------------------------------------------------------------------
using Bytes = std::vector<uint8_t>;
using Samples = std::vector<int16_t>;
struct Stream { std::string name; int channels; Bytes data; };       // whole packets

static uint32_t bits(const Bytes &d, size_t at, int n) { uint32_t v = 0; for (int i = 0; i < n; i++, at++) v = v << 1 | (d[at >> 3] >> (7 - (at & 7)) & 1); return v; }
static uint32_t first_frame(const Bytes &d, size_t packet) { return bits(d, packet * 16384 + 6, 15); }

// The library's own way: whole packets in a row.
static Samples straight(const Stream &s)
{
    XmaLibrary *x = xma_library_open(48000, s.channels);
    std::vector<float> l(65536), r(65536);
    float *out[2] = {l.data(), r.data()};
    Samples all;
    for (size_t p = 0; p < s.data.size(); p += 2048)
    {
        const int n = xma_library_decode(x, &s.data[p], 2048, out, 65536);
        for (int i = 0; i < n; i++)
            for (int c = 0; c < s.channels; c++) all.push_back((int16_t)lrintf(std::clamp(out[c][i], -1.0f, 1.0f) * 32767.0f));
    }
    xma_library_close(x);
    return all;
}

struct Voice
{
    uint32_t context = 0, input[2], output, blocks, init;
    int channels;
    uint32_t read = 0;
    Voice(int channels, uint32_t blocks, uint32_t packets_per_buffer) : blocks(blocks), channels(channels)
    {
        const uint32_t word = memory_alloc_physical(4, 4);
        if (XMACreateContext(word)) check(false, "context");
        context = *guest<be32>(word);
        for (uint32_t &i : input) i = memory_alloc_physical(packets_per_buffer * 2048, 2048);
        output = memory_alloc_physical(blocks * 256, 256);
        init = memory_alloc_physical(sizeof(XmaInit), 16);
    }
    ~Voice() { XMAReleaseContext(context); }
    void start(uint32_t offset = 32)
    {
        be32 *w = guest<be32>(init);
        const uint32_t values[13] = {input[0], 1, input[1], 1, offset, output, blocks, 0, 4, uint32_t(channels - 1), 3, 0, 0};
        for (int i = 0; i < 13; i++) w[i] = values[i];
        w[13] = 0;
        XMADisableContext(context, 1);
        XMAInitializeContext(context, init);
        XMASetOutputBufferValid(context);
        read = 0;
    }
    // Takes at most `most` blocks out of the ring.
    bool take(Samples &to, uint32_t most)
    {
        const uint32_t write = XMAGetOutputBufferWriteOffset(context);
        uint32_t n = (write + blocks - read) % blocks;
        if (!n && !XMAIsOutputBufferValid(context)) n = blocks;
        n = std::min(n, most);
        if (!n) return false;
        for (uint32_t i = 0; i < n; i++, read = (read + 1) % blocks)
            for (int k = 0; k < 128; k++) to.push_back((int16_t)guest<be16>(output + read * 256)[k].get());
        XMADisableContext(context, 1);
        XMASetOutputBufferReadOffset(context, read);
        XMASetOutputBufferValid(context);
        XMAEnableContext(context);
        return true;
    }
};

// Feeds a stream in pieces of `packets` into the two buffers in turn, as EA's library does (one packet each).
static Samples through_context(const Stream &s, uint32_t blocks, uint32_t packets, uint32_t most, bool &all_used)
{
    Voice v(s.channels, blocks, packets);
    v.start();
    Samples out;
    size_t at = 0;
    const size_t piece = packets * 2048;
    int buffer = 0;
    for (;;)
    {
        while (at < s.data.size() && !(buffer ? XMAIsInputBuffer1Valid(v.context) : XMAIsInputBuffer0Valid(v.context)))
        {
            const size_t n = std::min(piece, s.data.size() - at);
            memcpy(guest(v.input[buffer]), &s.data[at], n);
            XMADisableContext(v.context, 1);
            (buffer ? XMASetInputBuffer1 : XMASetInputBuffer0)(v.context, v.input[buffer], uint32_t(n / 2048));
            (buffer ? XMASetInputBuffer1Valid : XMASetInputBuffer0Valid)(v.context, 0, 0);
            XMAEnableContext(v.context);
            at += n;
            buffer ^= 1;
        }
        if (!v.take(out, most) && at >= s.data.size()) break;
    }
    all_used = !XMAIsInputBuffer0Valid(v.context) && !XMAIsInputBuffer1Valid(v.context);
    return out;
}

// Where every frame of a stream starts, in bits.
static std::vector<uint32_t> frame_starts(const Bytes &d)
{
    std::vector<uint32_t> starts;
    const size_t packets = d.size() / 2048;
    for (size_t p = 0; p < packets; p++)
        for (size_t at = first_frame(d, p); at < 16352;)
        {
            const size_t position = p * 16384 + 32 + at, left = 16352 - at;
            uint32_t length = bits(d, position, (int)std::min<size_t>(left, 15));
            if (left < 15) length = p + 1 < packets ? length << (15 - left) | bits(d, (p + 1) * 16384 + 32, int(15 - left)) : 0;
            if (length < 16 || length == 0x7FFF) break;
            starts.push_back((uint32_t)position);
            if (at + length > 16352 || !bits(d, position + length - 1, 1)) break;
            at += length;
        }
    return starts;
}

static void test_streams(const std::vector<Stream> &streams)
{
    int same = 0, runs = 0, frames_right = 0, used = 0;
    double seconds = 0, spent = 0;
    for (const Stream &s : streams)
    {
        const Samples want = straight(s);
        frames_right += want.size() == frame_starts(s.data).size() * 512 * s.channels;
        // Ring of 24 blocks as in Most Wanted, of 32 and of sizes that a frame does not divide; inputs of 1 to 5 packets.
        const uint32_t setups[][3] = {{24, 1, 99}, {24, 1, 3}, {31, 1, 5}, {5, 2, 2}, {32, 3, 99}, {13, 5, 7}};
        for (const auto &setup : setups)
        {
            bool all_used;
            const auto t = std::chrono::steady_clock::now();
            const Samples got = through_context(s, setup[0], setup[1], setup[2], all_used);
            spent += std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count();
            seconds += double(got.size()) / s.channels / 48000;
            runs++;
            used += all_used;
            if (got == want) same++;
            else if (runs - same < 5) printf("  %s, ring %u, input %u: %zu samples, want %zu\n", s.name.c_str(), setup[0], setup[1], got.size(), want.size());
        }
    }
    printf("%zu streams, %d runs, %.0f s of sound in %.2f s: one voice needs %.2f %% of a core\n", streams.size(), runs, seconds, spent, spent / seconds * 100);
    check(frames_right == (int)streams.size(), "every frame gives 512 samples, the first one too");
    check(same == runs, "context output is the straight decode, sample for sample");
    check(used == runs, "used up input goes back to the game");
}

// Two streams in one, as games store more than two channels: every other packet belongs to somebody else.
static void test_packet_skip(const Stream &s)
{
    Stream mixed{s.name, s.channels, {}};
    for (size_t p = 0; p < s.data.size(); p += 2048)
    {
        mixed.data.insert(mixed.data.end(), &s.data[p], &s.data[p] + 2048);
        mixed.data[mixed.data.size() - 2048 + 3] = 1;
        mixed.data.insert(mixed.data.end(), 2048, 0xAA);
    }
    const Samples want = straight(s);
    bool all_used, same = true;
    for (uint32_t packets : {2u, 3u, 4u, 7u}) same &= through_context(mixed, 24, packets, 99, all_used) == want;
    check(same, "packets of other streams are skipped, over the ends of buffers too");
}

static void test_loop(const Stream &s)
{
    const std::vector<uint32_t> starts = frame_starts(s.data);
    const uint32_t packets = uint32_t(s.data.size() / 2048);
    if (starts.size() < 12) return;
    // Loop from frame 3 to frame 8, whose first 2 subframes still sound; go in again after 1 subframe; twice.
    const uint32_t from = 3, to = 8, end = 1, skip = 1, count = 2;
    Voice v(s.channels, 24, packets);
    v.start();
    memcpy(guest(v.input[0]), s.data.data(), s.data.size());
    const uint32_t loop_block = memory_alloc_physical(12, 4);
    be32 *loop = guest<be32>(loop_block);
    loop[0] = starts[from];
    loop[1] = starts[to];
    const uint8_t rest[4] = {count, end, skip, 0};
    memcpy(loop + 2, rest, 4);
    XMASetLoopData(v.context, loop_block);
    XMASetInputBuffer0(v.context, v.input[0], packets);
    XMASetInputBuffer0Valid(v.context);
    XMAEnableContext(v.context);
    Samples got;
    while (v.take(got, 5)) {}

    // The same by hand: frames as they come from the straight decode, but the first frame after a jump overlaps with the
    // end frame, so its first subframes differ; it is compared after that overlap.
    const Samples plain = straight(s);
    const size_t c = s.channels, frame = 512 * c, sub = 128 * c;
    std::vector<std::pair<size_t, size_t>> parts = {{0, to * frame + (end + 1) * sub}};
    for (uint32_t i = 1; i < count; i++) parts.push_back({from * frame + skip * sub, to * frame + (end + 1) * sub});
    parts.push_back({from * frame + skip * sub, plain.size()});
    size_t at = 0, wrong = 0, total = 0;
    for (size_t p = 0; p < parts.size(); p++)
    {
        const size_t n = parts[p].second - parts[p].first, overlap = p ? 3 * sub : 0;
        for (size_t i = overlap; i < n && at + i < got.size(); i++) wrong += got[at + i] != plain[parts[p].first + i];
        at += n;
        total = at;
    }
    if (got.size() != total || wrong) printf("  %s: %zu samples, want %zu, %zu differ\n", s.name.c_str(), got.size(), total, wrong);
    check(got.size() == total && !wrong, (s.name + ": hardware loop, right length and samples").c_str());

    // For ever: still going after ten times the stream.
    ((uint8_t *)(loop + 2))[0] = 255;
    v.start();
    XMASetInputBuffer0(v.context, v.input[0], packets);
    XMASetLoopData(v.context, loop_block);
    XMASetInputBuffer0Valid(v.context);
    XMAEnableContext(v.context);
    Samples endless;
    while (endless.size() < plain.size() * 10 && v.take(endless, 24)) {}
    check(endless.size() >= plain.size() * 10 && XMAIsInputBuffer0Valid(v.context), "endless loop keeps its input");
}

static void test_seek(const Stream &s)
{
    const std::vector<uint32_t> starts = frame_starts(s.data);
    const uint32_t packets = uint32_t(s.data.size() / 2048), frame = uint32_t(starts.size() / 2);
    Voice v(s.channels, 24, packets);
    v.start();
    memcpy(guest(v.input[0]), s.data.data(), s.data.size());
    XMASetInputBuffer0(v.context, v.input[0], packets);
    XMASetInputBuffer0Valid(v.context);
    XMADisableContext(v.context, 0);
    XMABlockWhileInUse(v.context);
    XMASetInputBufferReadOffset(v.context, starts[frame]);
    check(XMAGetInputBufferReadOffset(v.context) == starts[frame], "input offset comes back");
    XMAEnableContext(v.context);
    Samples got, want = straight(s);
    while (v.take(got, 99)) {}
    check(XMAGetOutputBufferReadOffset(v.context) == v.read, "read offset comes back");
    want.erase(want.begin(), want.begin() + frame * 512 * s.channels);
    const size_t settled = 512 * s.channels;             // the first frame has nothing before it to overlap with
    check(got.size() == want.size() && std::equal(got.begin() + settled, got.end(), want.begin() + settled), "start in the middle of a stream");
}

static void test_waiting(const Stream &s)
{
    bool stays_valid = true;
    // Input that comes late in the middle of a frame, and a stream that never gets its rest.
    const Samples want = straight(s);
    Voice v(s.channels, 32, 1);
    v.start();
    Samples got;
    const size_t packets = s.data.size() / 2048;
    for (size_t p = 0; p < packets; p++)
    {
        const int b = p & 1;
        memcpy(guest(v.input[b]), &s.data[p * 2048], 2048);
        (b ? XMASetInputBuffer1 : XMASetInputBuffer0)(v.context, v.input[b], 1);
        (b ? XMASetInputBuffer1Valid : XMASetInputBuffer0Valid)(v.context, 0, 0);
        XMAEnableContext(v.context);
        while (v.take(got, 99)) {}
        stays_valid &= v.read == XMAGetOutputBufferWriteOffset(v.context) && XMAIsOutputBufferValid(v.context) == 1;
        if (p == 3) break;
    }
    check(stays_valid, "an empty ring stays valid");
    check(got.size() <= want.size() && std::equal(got.begin(), got.end(), want.begin()), "late input: nothing lost, nothing twice");
    int polls = 0;
    while (XMAIsOutputBufferValid(v.context) && polls < 1000000) { XMAGetOutputBufferWriteOffset(v.context); polls++; }
    check(xma_stats().dry_breaks == 1, "a game that waits for samples that cannot come is let go");
}

// A context driven by the registers: the same samples as a straight decode, and nothing without a kick.
static void test_registers(const Stream &s)
{
    const Samples want = straight(s);
    Voice v(s.channels, 16, 1);
    const uint32_t index = (v.context - 0xA0000000u - __builtin_bswap32(xma_register_read(XMA_REGISTERS + 0x1800))) / 64;
    const auto tell = [&](uint32_t group) { xma_register_write(XMA_REGISTERS + group + index / 32 * 4, __builtin_bswap32(1u << index % 32)); };
    v.start(first_frame(s.data, 0) + 32);
    memcpy(guest(v.input[0]), s.data.data(), 2048);
    XMASetInputBuffer0Valid(v.context);
    check(index < 320 && XMAGetOutputBufferWriteOffset(v.context) == 0, "a context waits for its kick");
    tell(0x1940);
    const uint32_t blocks = XMAIsOutputBufferValid(v.context) ? XMAGetOutputBufferWriteOffset(v.context) : v.blocks;
    Samples got;
    for (uint32_t i = 0; i < blocks * 128; i++) got.push_back((int16_t)guest<be16>(v.output)[i].get());
    check(blocks && got.size() <= want.size() && std::equal(got.begin(), got.end(), want.begin()), "a kick decodes what the call decodes");
    // Each context has its own bit; an address between two registers is none.
    xma_register_write(XMA_REGISTERS + 0x1A80 + index / 32 * 4 + 1, 0xFFFFFFFF);
    xma_register_write(XMA_REGISTERS + 0x1A80 + 9 * 4, __builtin_bswap32(1u << 31));
    check(XMAIsOutputBufferValid(v.context) || XMAGetOutputBufferWriteOffset(v.context) != 0 || blocks == v.blocks, "clearing others leaves this one");
    tell(0x1A80);
    check(!XMAIsOutputBufferValid(v.context) && !XMAIsInputBuffer0Valid(v.context), "a cleared context has no buffers");
}

static void test_contexts()
{
    const uint32_t word = memory_alloc_physical(4, 4);
    std::vector<uint32_t> all;
    while (XMACreateContext(word) == 0 && all.size() < 1000) all.push_back(*guest<be32>(word));
    check(all.size() == 320 && *guest<be32>(word) == 0, "320 contexts, then an error and a null");
    for (uint32_t c : all) XMAReleaseContext(c);
    check(XMACreateContext(word) == 0 && *guest<be32>(word) == all[0], "a released context can be had again");
    XMAReleaseContext(all[0]);
}

// ---- output ---------------------------------------------------------------------------------------------------------------
// A made-up device that takes `piece` samples at a time, `speed` times as fast as the game's clock, and stops for a while.
static void test_device(const char *what, double speed, int piece, double seconds, double stop_at, double stop_for)
{
    SoundOutput out;
    float frame[SOUND_CHANNELS][SOUND_FRAME] = {};
    std::vector<float> taken(piece * 2);
    double next_push = 0, next_pull = 0.001, phase = 0, worst_step = 0, level_sum = 0, back = 0;
    uint64_t count = 0, late_gaps = 0;
    float before = 0;
    for (double now = 0; now < seconds; now = std::min(next_push, next_pull))
    {
        if (next_push <= next_pull)
        {
            for (int i = 0; i < SOUND_FRAME; i++, phase += 440.0 / SOUND_RATE) frame[0][i] = frame[1][i] = 0.5f * (float)sin(2 * M_PI * phase);
            out.push(frame);
            next_push += out.period();
            continue;
        }
        if (stop_for && now >= stop_at && !back) { back = next_pull = now + stop_for; continue; }
        out.pull(taken.data(), piece);
        for (int i = 0; i < piece; i++) { worst_step = std::max(worst_step, (double)std::fabs(taken[i * 2] - before)); before = taken[i * 2]; }
        if (now > 10) { level_sum += out.stats().level; count++; }
        if (now < 2 || (back && now < back + 1)) late_gaps = out.stats().gaps + out.stats().skipped;
        next_pull += piece / (SOUND_RATE * speed);
    }
    const SoundOutput::Stats s = out.stats();
    printf("  %s: %llu frames, queue %.1f ms, %llu gaps, %llu skips, %llu unheard, largest step %.3f\n", what, s.pushed, level_sum / std::max<uint64_t>(1, count) / 48,
           s.gaps, s.skipped, s.unheard, worst_step);
    check(s.gaps + s.skipped == late_gaps, "no gap or skip once it runs");
    check(worst_step < 0.09, "no click (a 440 Hz tone moves 0.03 a sample)");
    if (!stop_for) check(s.unheard == 1, "every frame is heard once the device has started");
}

static void test_mix()
{
    float frame[SOUND_CHANNELS][SOUND_FRAME] = {}, stereo[512], seven[256 * 8];
    for (int i = 0; i < SOUND_FRAME; i++) { frame[0][i] = 0.25f; frame[2][i] = 0.2f; frame[4][i] = 0.1f; frame[5][i] = NAN; }
    auto settle = [&](SoundOutput &out, float *to) { for (int i = 0; i < 40; i++) { out.push(frame); out.pull(to, 256); } };
    SoundOutput two, eight;
    settle(two, stereo);
    check(std::fabs(stereo[510] - (0.25f + 0.2f + 0.1f * 0.70710678f)) < 1e-4f && std::fabs(stereo[511] - 0.2f) < 1e-4f, "stereo keeps the game's level, voices (centre) in full");
    for (auto &c : frame) for (float &v : c) v = 0.9f;
    settle(two, stereo);
    check(std::fabs(stereo[510]) < 0.98f && std::fabs(stereo[510]) > 0.9f, "peaks over full scale are limited");
    two.set_silent(true);
    settle(two, stereo);
    check(stereo[0] == 0 && stereo[511] == 0 && two.stats().unheard == 1, "suspended: silent, still consuming");
    eight.set_speakers(8);
    settle(eight, seven);
    check(seven[2040 + 4] == seven[2040 + 6] && seven[2040 + 4] > 0.6f && std::fabs(seven[2040 + 2] - 0.9f) < 1e-5f, "7.1: surrounds in the back and at the sides");
}

static void test_driver(const char *what, double seconds, bool device)
{
    std::string error;
    if (device) audio_init(error);
    audio_set_volume(0);
    const uint32_t entry = memory_alloc_physical(8, 8), handle = memory_alloc_physical(4, 4), samples = memory_alloc_physical(6144, 16);
    guest<be32>(entry)[0] = 0x82000000;
    guest<be32>(entry)[1] = 0x12345678;
    std::vector<double> times;
    times.reserve(100000);
    std::atomic<int> calls{0};
    bool right_argument = true;
    on_callback = [&](uint32_t word) {
        right_argument &= *guest<be32>(word) == 0x12345678;
        times.push_back(std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count());
        XAudioSubmitRenderDriverFrame(*guest<be32>(handle), samples);
        calls++;
    };
    check(XAudioRegisterRenderDriverClient(entry, handle) == 0, "driver registered");
    std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
    XAudioUnregisterRenderDriverClient(*guest<be32>(handle));
    const int at_end = calls;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    check(calls == at_end, "no callback after unregistering");
    check(right_argument, "the callback gets a pointer to its argument");
    double longest = 0, shortest = 1;
    for (size_t i = 100; i < times.size(); i++) { longest = std::max(longest, times[i] - times[i - 1]); shortest = std::min(shortest, times[i] - times[i - 1]); }
    const double rate = (times.size() - 1) / (times.back() - times.front());
    printf("  %s: %.2f calls a second (187.50 wanted), %.2f to %.2f ms apart\n", what, rate, shortest * 1000, longest * 1000);
    check(std::fabs(rate - 187.5) < 2.5, "even pace");
    if (device) audio_shutdown();
}

int main(int argc, char **argv)
{
    x360_base = (uint8_t *)mmap(nullptr, 0x100000000ull, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
    std::vector<Stream> streams;
    if (argc > 1)
        for (const auto &f : std::filesystem::directory_iterator(argv[1]))
        {
            const std::string name = f.path().stem();
            if (f.path().extension() != ".xma") continue;
            std::ifstream in(f.path(), std::ios::binary);
            Bytes data((std::istreambuf_iterator<char>(in)), {});
            data.resize((data.size() + 2047) / 2048 * 2048);
            streams.push_back({name, name.back() == '2' ? 2 : 1, data});
        }
    std::sort(streams.begin(), streams.end(), [](auto &a, auto &b) { return a.name < b.name; });
    test_contexts();
    if (streams.empty()) printf("skip the decoder tests: no streams\n");
    else
    {
        test_streams(streams);
        int mono = 0, stereo = 0;
        for (const Stream &s : streams)
            if (int &n = s.channels == 2 ? stereo : mono; n < 2 && s.data.size() >= 4 * 2048 && s.data.size() < 64 * 2048) { n++; test_loop(s); }
        const auto longer = std::find_if(streams.begin(), streams.end(), [](auto &s) { return s.data.size() >= 6 * 2048; });
        if (longer != streams.end()) { test_packet_skip(*longer); test_seek(*longer); test_registers(*longer); test_waiting(*longer); }
        const XmaStats s = xma_stats();
        printf("  %llu frames, %llu damaged, %llu dropped\n", s.frames, s.damaged, s.dropped);
        check(!s.damaged && !s.dropped, "no damaged frame");
    }
    test_mix();
    test_device("same clock", 1, 256, 60, 0, 0);
    test_device("5 % fast, 10 minutes", 1.05, 256, 600, 0, 0);
    test_device("5 % slow, 10 minutes", 0.95, 512, 600, 0, 0);
    test_device("large pieces", 1.0001, 2048, 120, 0, 0);
    test_device("stops for 2 s", 1, 512, 30, 12, 2);
    test_driver("no device", 3, false);
    if (!getenv("NO_DEVICE")) test_driver("real device, volume 0", 12, true);
    printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    fflush(stdout);
    _exit(failures != 0);
}
