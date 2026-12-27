// SPDX-License-Identifier: MIT
// Copyright (c) 2026 sanyokkua and contributors
// X360_MOTION_LOG=1: how far the world moved in each picture. Even times on the screen say nothing about that: a picture without a world
// step beside one with two looks like a stutter at "60". The port calls step() after each world step, the display calls picture() when the
// game hands one over, and the window logs when it was seen. A game that draws on a thread of its own hands a picture over while the world is
// one or two frames ahead: such a port also calls frame() at the end of each frame of the world, and the pictures take the frames in their order. tools/motion_report.py puts the lines together.
#pragma once
#include <deque>
#include <mutex>

bool x360_env(const char *name);
void x360_log(const char *part, const char *format, ...) __attribute__((format(printf, 2, 3)));

inline bool motion_log_on() { static const bool on = x360_env("MOTION_LOG"); return on; }

class MotionLog
{
public:
    void step(float distance)                           // of the player's car or whatever the camera follows, in this step
    {
        std::lock_guard guard(lock);
        steps++, moved += distance;
    }
    void frame()
    {
        std::lock_guard guard(lock);
        frames.push_back({steps, moved}), framed = true;
        steps = 0, moved = 0;
    }
    void picture()                                      // numbers from 1, as GpuPicture::frame
    {
        std::lock_guard guard(lock);
        if (framed)
        {
            Frame shown;
            for (bool first = true; !frames.empty() && (first || frames.size() > AHEAD); first = false)      // more are waiting: some were never drawn
                shown.steps += frames.front().steps, shown.moved += frames.front().moved, frames.pop_front();
            x360_log("motion", "picture %llu: %d steps, moved %.4f", ++count, shown.steps, shown.moved);
            return;
        }
        x360_log("motion", "picture %llu: %d steps, moved %.4f", ++count, steps, moved);
        steps = 0, moved = 0;
    }

private:
    struct Frame { int steps = 0; float moved = 0; };
    static constexpr size_t AHEAD = 3;                  // frames that a game keeps waiting for its drawing at most
    std::deque<Frame> frames;
    bool framed = false;
    std::mutex lock;
    unsigned long long count = 0;
    int steps = 0;
    float moved = 0;
};
inline MotionLog motion_log;
