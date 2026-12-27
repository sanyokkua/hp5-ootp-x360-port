// SPDX-License-Identifier: MIT
// The kernel's render driver for XAudio: asks the game for a frame of sound every 5.33 ms on a guest thread of its own,
// device or not (the game waits for its mixer, so a pause here would freeze it), and plays the frames through SDL.
#include "../x360.h"
#include "output.h"
#include "xma.h"
#include "../../../third_party/ffmpeg/xma_library.h"
#include "../cpu/x360_memory.h"
#include "ppc_config.h"
#include "ppc_context.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mach/mach_time.h>
#include <memory>
#include <thread>

namespace
{
constexpr uint32_t DRIVER_HANDLE = 0x41550000;          // plus the index
constexpr double LATE_LIMIT = 0.02;                     // seconds: a longer stop is forgotten, not made up for

// These objects are never destroyed: sound threads may still run while the program ends.
SoundOutput &output = *new SoundOutput;

// ---- the device ----------------------------------------------------------------------------------------------------------
// Opened and watched by a thread of its own, because opening one (Bluetooth) can take seconds. SDL moves the stream to a
// new default device by itself; this thread reopens it when there was none, when it stopped, or for other speakers.
std::thread &device_thread = *new std::thread;
std::mutex &device_lock = *new std::mutex;
std::condition_variable &device_wake = *new std::condition_variable;
bool device_stop;
SDL_AudioStream *stream;
std::atomic<uint64_t> pulls;

int speakers_of_device()
{
    SDL_AudioSpec spec = {};
    int frames = 0;
    if (!SDL_GetAudioDeviceFormat(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, &frames) || x360_env("AUDIO_STEREO")) return 2;
    return spec.channels == 6 || spec.channels == 8 ? spec.channels : 2;
}

void SDLCALL device_wants(void *user, SDL_AudioStream *to, int bytes, int)
{
    const int channels = int((intptr_t)user);
    const int sample_bytes = channels * int(sizeof(float));
    static float piece[4096 * 8];                        // one stream at a time, one callback at a time
    static FILE *const copy = [] { const char *name = getenv("X360_AUDIO_COPY"); return name ? fopen(name, "wb") : nullptr; }();   // for tests: 32-bit float, 48 kHz
    pulls.fetch_add(1, std::memory_order_relaxed);
    for (int samples = (bytes + sample_bytes - 1) / sample_bytes; samples > 0;)
    {
        const int now = std::min(samples, 4096);
        output.pull(piece, now);
        if (copy) fwrite(piece, size_t(sample_bytes), size_t(now), copy);
        SDL_PutAudioStreamData(to, piece, now * sample_bytes);
        samples -= now;
    }
}

void device_close()
{
    if (stream) SDL_DestroyAudioStream(stream);          // also closes its device; no callback runs after this
    stream = nullptr;
}

void device_open(int speakers)
{
    output.set_speakers(speakers);
    const SDL_AudioSpec spec = {SDL_AUDIO_F32, speakers, SOUND_RATE};
    stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, device_wants, (void *)(intptr_t)speakers);
    if (!stream || !SDL_ResumeAudioStreamDevice(stream))
    {
        X360_LOG_LIMIT("audio", 3, "no sound device: %s", SDL_GetError());
        device_close();
        return;
    }
    x360_log("audio", "sound device open, %d speakers", speakers);
}

void watch_device()
{
    pthread_setname_np("sound device");
    int open_speakers = 0, idle_seconds = 0;
    uint64_t seen = 0;
    std::unique_lock guard(device_lock);
    while (!device_stop)
    {
        guard.unlock();
        const int speakers = speakers_of_device();
        const uint64_t now = pulls.load(std::memory_order_relaxed);
        idle_seconds = now == seen ? idle_seconds + 1 : 0;
        seen = now;
        if (stream && (speakers != open_speakers || idle_seconds > 3)) device_close();
        if (!stream)
        {
            device_open(speakers);
            open_speakers = speakers;
            idle_seconds = 0;
        }
        guard.lock();
        device_wake.wait_for(guard, std::chrono::seconds(1), [] { return device_stop; });
    }
    guard.unlock();
    device_close();
}

// ---- the game's side -------------------------------------------------------------------------------------------------------
struct Client
{
    uint32_t callback, argument_word;                    // the callback gets the address of a word that holds the argument
    std::atomic<bool> stop{false}, done{false};
    std::atomic<pthread_t> thread{nullptr};
};
std::mutex &client_lock = *new std::mutex;
std::shared_ptr<Client> &client = *new std::shared_ptr<Client>;                          // the console has places for more; games use one

double seconds_now()
{
    static const double unit = [] { mach_timebase_info_data_t t; mach_timebase_info(&t); return 1e-9 * t.numer / t.denom; }();
    return double(mach_absolute_time()) * unit;
}

void sleep_until(double when)
{
    static const double ticks = [] { mach_timebase_info_data_t t; mach_timebase_info(&t); return 1e9 * t.denom / t.numer; }();
    mach_wait_until(uint64_t(when * ticks));
}

void drive(const std::shared_ptr<Client> &c)
{
    c->thread = pthread_self();
    double next = seconds_now();
    while (!c->stop && kernel_running())
    {
        guest_call(c->callback, {c->argument_word});
        const double period = output.period(), now = seconds_now();
        next += period;
        if (now - next > LATE_LIMIT) next = now;
        if (!c->stop) sleep_until(std::max(next, now + period / 2));   // after a small delay: a little faster, no burst
    }
    c->done = true;
}
} // namespace

bool audio_init(std::string &)
{
    xma_init();
    if (x360_env("NOAUDIO")) return true;
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "256");
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_STREAM_ROLE, "Game");
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
    {
        x360_log("audio", "no sound: %s", SDL_GetError());   // the game runs without
        return true;
    }
    const uint64_t from = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    xma_library_close(xma_library_open(44100, 2));              // the decoder makes its tables on its first use: now, not at the first sound
    x360_log("audio", "decoder ready in %llu us", (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - from) / 1000);
    device_stop = false;
    device_thread = std::thread(watch_device);
    return true;
}

void audio_shutdown()
{
    {
        std::lock_guard guard(client_lock);
        if (client) client->stop = true;
    }
    if (!device_thread.joinable()) return;
    {
        std::lock_guard guard(device_lock);
        device_stop = true;
    }
    device_wake.notify_all();
    device_thread.join();
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    const SoundOutput::Stats s = output.stats();
    x360_log("audio", "%llu frames, %llu gaps, %llu skips, %llu unheard, queue %.1f of %.1f ms", s.pushed, s.gaps, s.skipped,
             s.unheard, s.level * 1000 / SOUND_RATE, s.target * 1000 / SOUND_RATE);
}

int audio_register_client(uint32_t callback, uint32_t argument)
{
    std::lock_guard guard(client_lock);
    if (client || !callback) return -1;
    auto c = std::make_shared<Client>();
    c->callback = callback;
    c->argument_word = memory_alloc(4);
    if (!c->argument_word) return -1;
    *guest<be32>(c->argument_word) = argument;
    client = c;
    guest_thread_create("XAudio driver", 0, true, [c] { drive(c); });
    return 0;
}

void audio_unregister_client(int index)
{
    std::shared_ptr<Client> c;
    {
        std::lock_guard guard(client_lock);
        if (index != 0 || !client) return;
        c = std::move(client);
        client = nullptr;
    }
    c->stop = true;
    if (c->thread.load() == pthread_self()) return;      // called by the callback itself: it is the last one
    for (int i = 0; !c->done && kernel_running(); i++)
    {
        if (i == 2000) { x360_log("audio", "the sound callback does not come back"); return; }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    memory_free(c->argument_word);
}

// X360_AUDIO_LOG=1: once a second the loudest value of each speaker, as the game's mixer made it, and how many were no number.
static void log_speakers(const float samples[SOUND_CHANNELS][SOUND_FRAME])
{
    static FILE *const raw = [] { const char *name = getenv("X360_AUDIO_SPEAKERS"); return name ? fopen(name, "wb") : nullptr; }();   // all six, one frame after the other
    if (raw) fwrite(samples, sizeof(float), SOUND_CHANNELS * SOUND_FRAME, raw);
    static float peak[SOUND_CHANNELS];
    static int broken, frames;
    for (int c = 0; c < SOUND_CHANNELS; c++)
        for (int i = 0; i < SOUND_FRAME; i++)
            if (const float v = std::fabs(samples[c][i]); v >= 0) peak[c] = std::max(peak[c], v); else broken++;
    if (++frames < SOUND_RATE / SOUND_FRAME) return;
    x360_log("audio", "speakers: left %.3f right %.3f centre %.3f low %.3f back %.3f %.3f, no number %d", peak[0], peak[1], peak[2], peak[3], peak[4], peak[5], broken);
    std::fill_n(peak, SOUND_CHANNELS, 0.0f), broken = frames = 0;
}

void audio_submit_frame(int index, uint32_t samples_address)
{
    if (index != 0 || !samples_address) return;
    const be32 *from = guest<be32>(samples_address);
    float samples[SOUND_CHANNELS][SOUND_FRAME];
    for (int i = 0; i < SOUND_CHANNELS * SOUND_FRAME; i++)
    {
        const uint32_t bits = from[i];
        __builtin_memcpy(&samples[0][0] + i, &bits, 4);
    }
    static const bool log = x360_env("AUDIO_LOG");
    if (log) log_speakers(samples);
    output.push(samples);
}

void audio_set_volume(float volume) { output.set_volume(volume); }
void audio_set_suspended(bool suspended) { output.set_silent(suspended); }

// ---- kernel calls ------------------------------------------------------------------------------------------------------------
#define XAUDIO_EXPORT(name) extern "C" __attribute__((visibility("default"))) void __imp__##name(PPCContext &__restrict ctx, uint8_t *)
constexpr uint32_t INVALID_ARGUMENT = 0x80070057;

XAUDIO_EXPORT(XAudioRegisterRenderDriverClient)
{
    const be32 *entry = guest<be32>(ctx.r3.u32);         // {function, argument}
    be32 *handle = guest<be32>(ctx.r4.u32);
    *handle = DRIVER_HANDLE;                             // index 0, before the first callback uses it
    const int index = audio_register_client(entry[0], entry[1]);
    if (index < 0) *handle = 0;
    ctx.r3.u64 = index >= 0 ? 0 : INVALID_ARGUMENT;
}

XAUDIO_EXPORT(XAudioUnregisterRenderDriverClient)
{
    audio_unregister_client(int(ctx.r3.u32 ^ DRIVER_HANDLE));
    ctx.r3.u64 = 0;
}

XAUDIO_EXPORT(XAudioSubmitRenderDriverFrame)
{
    audio_submit_frame(int(ctx.r3.u32 ^ DRIVER_HANDLE), ctx.r4.u32);
    ctx.r3.u64 = 0;
}

XAUDIO_EXPORT(XAudioGetVoiceCategoryVolumeChangeMask)    // (driver, mask*): nobody changes the console's volumes
{
    if (be32 *mask = guest<be32>(ctx.r4.u32)) *mask = 0;
    ctx.r3.u64 = 0;
}

XAUDIO_EXPORT(XAudioGetVoiceCategoryVolume)              // (category, volume*)
{
    if (bef32 *volume = guest<bef32>(ctx.r4.u32)) *volume = 1.0f;
    ctx.r3.u64 = 0;
}

XAUDIO_EXPORT(XAudioQueryDriverPerformance)
{
    X360_LOG_ONCE("audio", "XAudioQueryDriverPerformance: no answer");
    ctx.r3.u64 = 0;
}
