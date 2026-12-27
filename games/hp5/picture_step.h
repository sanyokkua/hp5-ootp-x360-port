// SPDX-License-Identifier: MIT
// Copyright (c) 2026 sanyokkua and contributors
// How far the game's picture clock goes from one picture to the next, in milliseconds with 16 bits behind the point. The world has a clock of
// its own (50 ms a step, 20 a second) and the game draws each picture between two world steps, so only this step says how many pictures there are.
#pragma once
#include <cstdint>

class PictureStep
{
    static constexpr uint64_t ONE_REFRESH_AT_MOST = 25 << 16;       // 16.7 ms for one refresh, 33.3 ms for two
    uint64_t own = 0, halved = 0;       // the game's step and what was put in its place; 0: it stands as the game wrote it
public:
    // step: the value now; refreshes: how long the game means a picture to stay (2 in levels, 1 in films). The step to use.
    // Some films leave `refreshes` at 2 and only set a step of one refresh: that step is never touched.
    uint64_t at(uint64_t step, uint32_t refreshes, bool every_refresh)
    {
        if (refreshes != 2 || step != halved) halved = 0;           // the game has set it anew
        if (refreshes != 2) return step;
        if (every_refresh && step > ONE_REFRESH_AT_MOST) own = step, halved = step / 2;
        else if (!every_refresh && halved) return halved = 0, own;
        return halved ? halved : step;
    }
};
