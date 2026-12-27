// SPDX-License-Identifier: MIT
// Copyright (c) 2026 sanyokkua and contributors
// Harry Potter and the Order of the Phoenix: what the shared host and settings menu (engine/x360/host/host.h, overlay/overlay_options.h) ask of the game.
// TODO(port): prove each settings row in docs/settings-audit-hp5.md, and give the controls the names of what they do, seen in the game.
#include <cstring>
#include "host/host.h"
#include "hp5.h"
#include "overlay.h"
#include "x360.h"

// The game's own picture. TODO(port): measured in the running game; the best smooth Resolution Scale: 0 until it is measured.
static constexpr int WIDTH = 1280, HEIGHT = 720, SMOOTH_SCALE = 0;

// The game draws its scene without multisampling, 1280 wide in memory: the Anti-Aliasing row adds samples there.
static const bool scene_named = (gpu_options.scene_pitch = 1280, true);

const HostGame host_game = {"Harry Potter and the Order of the Phoenix", nullptr};

static const OverlayControl CONTROLS[] = {
    {ov::X3_A, "A", "Space|Return|Keypad Enter", nullptr},
    {ov::X3_B, "B", "Escape|Backspace", nullptr},
    {ov::X3_X, "X", "Left Shift", nullptr},
    {ov::X3_Y, "Y", "F", nullptr},
    {ov::X3_LB, "Left bumper", "Q", nullptr},
    {ov::X3_RB, "Right bumper", "E", nullptr},
    {ov::X3_LT, "Left trigger", "R", nullptr},
    {ov::X3_RT, "Right trigger", "T", nullptr},
    {ov::X3_START, "Start", "P", nullptr},
    {ov::X3_BACK, "Back", "Tab", nullptr},
    {ov::X3_LCLICK, "Left stick click", "Z", nullptr},
    {ov::X3_RCLICK, "Right stick click", "C", nullptr},
    {ov::X3_UP, "D-pad up", "Up", nullptr},
    {ov::X3_DOWN, "D-pad down", "Down", nullptr},
    {ov::X3_LEFT, "D-pad left", "Left", nullptr},
    {ov::X3_RIGHT, "D-pad right", "Right", nullptr},
    {ov::X3_LSTICK_X, "Left stick", "D|Right", "A|Left"},
    {ov::X3_LSTICK_Y, "Left stick", "W|Up", "S|Down"},
    {ov::X3_RSTICK_X, "Right stick", "L", "J"},
    {ov::X3_RSTICK_Y, "Right stick", "I", "K"},
};

static void paths(OverlayPaths *out)
{
    out->game = player().game.c_str(), out->saves = player().saves.c_str(), out->logs = player().logs.c_str();
}
static const OverlayGameInfo INFO = {"Harry Potter and the Order of the Phoenix", "Xbox 360", OV_PAD_X360, paths, 0};

static const char *const ABOUT[] = {
    "Translated with XenonRecomp (hedge-dev, MIT). Full credits: the README.",
    "Not affiliated with the game's developers or publishers or with Microsoft.",
    nullptr,
};

static const char *const RATES[] = {"30 (Original)", "60"}, *const RATE_VALUES[] = {"30", "60"};
std::atomic<int> hp5_level_refreshes{2};     // here, not in hooks.cpp: tests/host_test.py builds the port without the hooks
static void set_rate(int choice, int) { hp5_level_refreshes = choice ? 1 : 2; }      // hooks.cpp tells the host, movies have a rate of their own
static const OverlayRow FRAME_RATE = {
    OV_GRAPHICS, "Frame rate", "Frame Rate", "Sets how many pictures the game draws each second in levels and menus. The game runs at the same speed; movies stay as they are.",
    "60: twice as many pictures, smoother walking and camera.", "60 needs about twice the graphics power.", RATES, 2, 0, 0, 0,
    OVERLAY_PREFIX "_FRAME_RATE", RATE_VALUES, set_rate, 0, 0, 0, 0, 0};

extern "C" {
const OverlayRow *overlay_game_rows(int *count)
{
    static const std::vector<OverlayRow> rows = [] {
        std::vector<OverlayRow> r = host_rows(WIDTH, HEIGHT, SMOOTH_SCALE);
        for (OverlayRow &row : r)
            if (!strcmp(row.label, "Resolution Scale")) row.def = 2;        // 3x holds 60 pictures a second (docs/settings-audit-hp5.md)
            else if (!strcmp(row.label, "Anti-Aliasing"))        // this game's scene has no samples of its own to fall back on
            {
                row.what = "Smooths the stair steps on the edges of people and things. The console has none.";
                row.see = "Calmer fences, hair and roof edges.";
                row.risk = "4x costs much graphics power and memory at high scales. Needs a restart.";
            }
        for (size_t i = 0; i < r.size(); i++)
            if (r[i].group && !strcmp(r[i].group, "Frame rate"))
            {
                r[i].group = nullptr;
                r.insert(r.begin() + (long)i, FRAME_RATE);
                break;
            }
        return r;
    }();
    *count = (int)rows.size();
    return rows.data();
}
const OverlayGameInfo *overlay_game_info(void) { return &INFO; }
const OverlayControl *overlay_game_controls(int *count) { *count = sizeof CONTROLS / sizeof CONTROLS[0]; return CONTROLS; }
const char *const *overlay_game_about(void) { return ABOUT; }
}
