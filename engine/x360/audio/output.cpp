// SPDX-License-Identifier: MIT
#include "output.h"
#include <algorithm>
#include <cmath>

namespace
{
constexpr int DEVICE_LOST = 94;                         // frames without a pull: half a second
constexpr int MARGIN_MAX = 8 * SOUND_FRAME;
constexpr int TOO_LONG = 8 * SOUND_FRAME;               // this much over the target is skipped, not played down slowly
constexpr float LIMIT = 0.97f;
constexpr float LIMITER_RELEASE = 1.0f / (0.08f * SOUND_RATE);
constexpr float STEP_DECAY = 0.96f;                     // a jump is gone after about 2 ms
constexpr float HALF_POWER = 0.70710678f;

float clean(float v) { return v >= -1.0f && v <= 1.0f ? v : v > 1.0f ? 1.0f : v < -1.0f ? -1.0f : 0.0f; }   // also NaN
} // namespace

void SoundOutput::clear()
{
    read_ = written_;
    jump_ |= playing_;
    playing_ = false;
    level_ = 0;
}

void SoundOutput::set_speakers(int channels)
{
    std::lock_guard guard(lock_);
    if (channels == speakers_) return;
    speakers_ = channels;
    clear();
    std::fill_n(last_, 8, 0.0f);
    std::fill_n(step_, 8, 0.0f);
}

void SoundOutput::set_volume(float volume)
{
    std::lock_guard guard(lock_);
    wanted_volume_ = std::clamp(volume, 0.0f, 1.0f);
}

void SoundOutput::set_silent(bool silent)
{
    std::lock_guard guard(lock_);
    silent_ = silent;
}

void SoundOutput::push(const float in[SOUND_CHANNELS][SOUND_FRAME])
{
    std::lock_guard guard(lock_);
    stats_.pushed++;
    if (frames_since_pull_ < DEVICE_LOST) frames_since_pull_++;
    if (frames_since_pull_ >= DEVICE_LOST || queued() + SOUND_FRAME > RING)
    {
        clear();                                        // nobody listens: when the device comes back it gets new sound
        stats_.unheard++;
        return;
    }
    const float wanted = silent_ ? 0.0f : wanted_volume_, gain_step = (wanted - gain_) / SOUND_FRAME;
    for (int i = 0; i < SOUND_FRAME; i++, written_++)
    {
        float *out = &ring_[(written_ % RING) * 8];
        const float left = clean(in[0][i]), right = clean(in[1][i]), centre = clean(in[2][i]), lfe = clean(in[3][i]),
                    back_left = clean(in[4][i]), back_right = clean(in[5][i]);
        gain_ += gain_step;
        if (speakers_ == 2)
        {
            // The game's own level; only peaks above full scale are turned down, at once, and come back slowly.
            // The centre is not halved: measured in a recording of a console's stereo sound (Mirror's Edge), a voice from the centre lies
            // 2.2 dB under music that comes from the front and, 9 dB lower, from the back; so it is 1.9, with the usual 0.71 it was 4.9.
            const float l = left + centre + HALF_POWER * back_left, r = right + centre + HALF_POWER * back_right;
            const float peak = std::max(std::fabs(l), std::fabs(r));
            limiter_ = std::min(1.0f, limiter_ + LIMITER_RELEASE);
            if (peak * limiter_ > LIMIT) limiter_ = LIMIT / peak;
            out[0] = l * limiter_ * gain_;
            out[1] = r * limiter_ * gain_;
            continue;
        }
        const float surround = gain_ * (speakers_ == 8 ? HALF_POWER : 1.0f);
        out[0] = left * gain_;
        out[1] = right * gain_;
        out[2] = centre * gain_;
        out[3] = lfe * gain_;
        out[4] = out[6] = back_left * surround;
        out[5] = out[7] = back_right * surround;
    }
    gain_ = wanted;
}

// The queue is kept at the target by making frames a little faster or slower, never by a burst or a gap: the game's
// mixer changes its input between the frames and needs them evenly spaced.
double SoundOutput::period()
{
    std::lock_guard guard(lock_);
    if (frames_since_pull_ >= DEVICE_LOST || !playing_) return SOUND_FRAME_SECONDS * (1 + drift_);
    if (++frames_since_gap_ > 60 * SOUND_RATE / SOUND_FRAME && margin_ > 2 * SOUND_FRAME)
    {
        margin_ -= SOUND_FRAME / 4;                     // a quiet minute: try a shorter queue again
        frames_since_gap_ = 0;
    }
    const double target = std::max(margin_, 2 * piece_);
    level_ += (queued() - level_) * 0.05;
    const double error = std::clamp((level_ - target) / SOUND_FRAME, -4.0, 4.0);
    drift_ = std::clamp(drift_ + error * 1e-4, -0.08, 0.08);
    stats_.target = target;
    return SOUND_FRAME_SECONDS * (1 + std::clamp(drift_ + error * 0.02, -0.12, 0.12));
}

void SoundOutput::pull(float *out, int samples)
{
    std::lock_guard guard(lock_);
    frames_since_pull_ = 0;
    piece_ = std::clamp(samples, piece_ - 1, RING / 4);  // the largest piece of late
    const int target = std::max(margin_, 2 * piece_);
    if (!playing_ && queued() >= std::max(target, samples))
    {
        playing_ = jump_ = true;
        level_ = queued();
    }
    if (playing_ && queued() > target + TOO_LONG)
    {
        read_ = written_ - std::max(target, samples);
        level_ = queued();
        stats_.skipped++;
        jump_ = true;
    }
    for (int i = 0; i < samples; i++, out += speakers_)
    {
        if (playing_ && !queued())
        {
            playing_ = false;
            jump_ = true;
            stats_.gaps++;
            margin_ = std::min(margin_ + SOUND_FRAME / 2, MARGIN_MAX);
            frames_since_gap_ = 0;
        }
        const float *in = playing_ ? &ring_[(read_++ % RING) * 8] : nullptr;
        for (int c = 0; c < speakers_; c++)
        {
            const float value = in ? in[c] : 0.0f;
            if (jump_) step_[c] = last_[c] - value;
            out[c] = last_[c] = value + step_[c];
            step_[c] = std::fabs(step_[c]) < 1e-5f ? 0.0f : step_[c] * STEP_DECAY;
        }
        jump_ = false;
    }
}

SoundOutput::Stats SoundOutput::stats()
{
    std::lock_guard guard(lock_);
    stats_.level = level_;
    stats_.piece = piece_;
    return stats_;
}
