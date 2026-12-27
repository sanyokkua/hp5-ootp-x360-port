// SPDX-License-Identifier: MIT
// Copyright (c) 2026 sanyokkua and contributors
// When each of the game's pictures goes on the screen, so that they stay equally long although they are ready a little earlier or later.
// A screen takes a picture at its next possible time after the planned one: every 8.3 ms on one of 120 Hz, or every 4.2 ms when its rate is
// free. A plan that lies close to such a time goes to either side by chance (8 ms, then 25 ms). So the plan runs perfectly even, and when single
// pictures slip, it moves a quarter of a refresh away: that is safe on both kinds.
#pragma once
#include <algorithm>
#include <cmath>
#include <mutex>

class PicturePace
{
public:
    // A picture is ready at `now` and stands for `stay` seconds; the screen refreshes every `refresh` seconds (0: unknown).
    // Returns its time on the screen.
    double next(double now, double stay, double refresh = 0)
    {
        const double before = at;
        at += stay;                                         // the game left one out, or this one is late: a new plan, below
        const double early = at - now;
        const bool fits = refresh > 0 && std::fabs(stay / refresh - std::round(stay / refresh)) < 0.02 && stay > refresh * 0.9;
        if (early < LEAST || early > stay + MARGIN) at = now + MARGIN, start_window(true);         // too late, or a whole picture behind: a new plan
        else if (!fits) at -= (early - MARGIN) * 0.01;      // waits less, too slowly to see
        else if (spare = std::min(spare, early); ++pictures >= WINDOW)
        {
            const double by = correction(refresh);
            at += by, start_window(by != 0);
        }
        if (before > now) at = std::max(at, before);        // the one before still waits: never ahead of it. At the same time: it is left out
        return at;
    }

    void seen(double planned, double glass)                 // a picture came on the screen at `glass`; any thread
    {
        std::lock_guard guard(lock);
        const double wait = glass - planned, off = wait - usual;
        if (settle > 0 || std::fabs(off) > 0.05) { settle -= settle > 0; usual = wait; return; }        // after a new or moved plan
        else usual += std::clamp(off, -0.0003, 0.0003);     // nearly the middle one of the last: single ones do not count
        late += off > 0.0015, soon += off < -0.0015;
    }

private:
    void start_window(bool moved_now)
    {
        std::lock_guard guard(lock);
        spare = 1, pictures = late = soon = 0;
        if (moved_now) settle = 5;                          // those under way still follow the old plan
    }
    double correction(double refresh)
    {
        int l, s;
        { std::lock_guard guard(lock); l = late, s = soon; }
        if (spare > MARGIN + refresh) return -refresh;      // all of the last ones could have been on the screen a refresh earlier
        if (rest > 0) { rest--; return 0; }
        const double undo = -moved;
        const bool worse = moved != 0 && l + s >= slipped;
        moved = 0, slipped = l + s;
        if (worse) { rest = 20; return undo; }              // it is not the plan's place: the Mac is busy
        if (l + s < 3) return 0;
        moved = (s > l || spare < LEAST + refresh / 2 ? 1 : -1) * refresh / 4;
        return moved;
    }

    static constexpr double MARGIN = 0.004, LEAST = 0.001;  // from a picture to its plan: a new plan's, and the least for the window's drawing
    static constexpr int WINDOW = 60;                       // pictures between two looks at the plan
    double at = 0, spare = 1, moved = 0;
    int pictures = 0, slipped = 0, rest = 0;
    std::mutex lock;
    double usual = 0;                                       // under lock, with the two below
    int late = 0, soon = 0, settle = 0;
};
