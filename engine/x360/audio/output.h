// SPDX-License-Identifier: MIT
// Between the game, which makes one frame of 256 samples every 5.33 ms, and the sound device, which takes samples in its
// own pieces and by its own clock: mixing to the speakers there are, a short queue, and the pace that keeps it short.
#pragma once
#include <cstdint>
#include <mutex>
#include <vector>

constexpr int SOUND_RATE = 48000, SOUND_FRAME = 256, SOUND_CHANNELS = 6;
constexpr double SOUND_FRAME_SECONDS = double(SOUND_FRAME) / SOUND_RATE;

class SoundOutput
{
public:
    // Speakers: 2, 6 (left, right, centre, LFE, two surrounds) or 8 (the surrounds go to the back and the side pair).
    void set_speakers(int channels);

    // The game's side. `samples`: 6 channels one after the other, native byte order.
    void push(const float samples[SOUND_CHANNELS][SOUND_FRAME]);
    double period();                                    // seconds until the next frame is wanted; ask once per frame
    void set_volume(float volume);
    void set_silent(bool silent);

    // The device's side: always fills `out`.
    void pull(float *out, int samples);

    struct Stats { uint64_t pushed, gaps, skipped, unheard; double level, target; int piece; };   // level, target: samples
    Stats stats();

private:
    void clear();
    int queued() const { return int(written_ - read_); }

    std::mutex lock_;
    int speakers_ = 2;
    std::vector<float> ring_ = std::vector<float>(size_t(RING) * 8);
    uint64_t written_ = 0, read_ = 0;                   // in samples
    bool jump_ = false;                                 // the next sample does not follow the last one
    bool playing_ = false;                              // false: collects samples up to the target first
    float last_[8] = {}, step_[8] = {};                 // hides a jump: what was heard last, and what is left of the jump

    float gain_ = 0, wanted_volume_ = 1, limiter_ = 1;
    bool silent_ = false;

    double level_ = 0, drift_ = 0;                      // averaged queue length; the part of the pace that stays
    int margin_ = 2 * SOUND_FRAME, piece_ = SOUND_FRAME;
    int frames_since_pull_ = 1 << 20;                   // a device that takes nothing is as good as none
    int frames_since_gap_ = 0;
    Stats stats_ = {};

    static constexpr int RING = 1 << 14;                // a third of a second
};
