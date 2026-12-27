// SPDX-License-Identifier: MIT
// Copyright (c) 2026 sanyokkua and contributors
#include "../picture_step.h"
#include <cstdio>
#include <initializer_list>

static int failed;
static void check(uint64_t got, uint64_t wanted, const char *what)
{
    if (got == wanted) return;
    printf("FAIL %s: %llX, not %llX\n", what, (unsigned long long)got, (unsigned long long)wanted), failed++;
}

int main()
{
    constexpr uint64_t TWO = 0x215555, ONE = 0x10AAAA;              // the game's own bits for two refreshes and for one, at 60 Hz
    {
        PictureStep p;
        for (int i = 0; i < 3; i++) check(p.at(TWO, 2, false), TWO, "30 leaves the game's step alone");
        check(p.at(TWO, 2, true), ONE, "60 is the game's own value for one refresh");
        check(p.at(ONE, 2, true), ONE, "60 stays");
        check(p.at(ONE, 2, false), TWO, "back to 30 gives the same bits");
        check(p.at(TWO, 2, false), TWO, "30 stays");
    }
    for (bool sixty : {false, true})
    {
        PictureStep p;
        p.at(p.at(TWO, 2, sixty), 2, sixty);
        check(p.at(ONE, 1, sixty), ONE, "a film's step is the film's");
        check(p.at(ONE, 1, !sixty), ONE, "a film's step is the film's, whatever is chosen meanwhile");
        check(p.at(TWO, 2, sixty), sixty ? ONE : TWO, "the level after a film");
    }
    {
        PictureStep p;                                              // a film that leaves "2 refreshes" standing
        p.at(TWO, 2, false);
        for (int i = 0; i < 3; i++) check(p.at(ONE, 2, false), ONE, "at 30 its step is not made longer");
        check(p.at(ONE, 2, true), ONE, "at 60 its step is not halved again");
    }
    if (!failed) puts("picture_step_test: ok");
    return failed != 0;
}
