// SPDX-License-Identifier: MIT
// Copyright (c) 2026 sanyokkua and contributors
// The game's pads: what the settings menu's input map makes of the player's pads and keyboard, as XINPUT_GAMEPAD.
#include <cstring>
#include <mutex>

#include "../x360.h"
#include "host.h"
#include "overlay.h"

using namespace ov;

// XINPUT_GAMEPAD's button bits
static constexpr struct { int control; uint16_t bit; } BUTTONS[] = {
    {X3_UP, 0x0001}, {X3_DOWN, 0x0002}, {X3_LEFT, 0x0004}, {X3_RIGHT, 0x0008}, {X3_START, 0x0010}, {X3_BACK, 0x0020}, {X3_LCLICK, 0x0040},
    {X3_RCLICK, 0x0080}, {X3_LB, 0x0100}, {X3_RB, 0x0200}, {X3_A, 0x1000}, {X3_B, 0x2000}, {X3_X, 0x4000}, {X3_Y, 0x8000}};

static std::mutex lock;
static PadState last[4];

bool input_read(int user, PadState &state)
{
    if (user < 0 || user >= 4 || (host_game.pads && user >= host_game.pads())) return false;
    PadState now = {};
    if (!pad_script(user, now))
    {
        ConsoleValue v[X3_COUNT];
        if (overlay_input_read_game(user, v) < 0) return false;
        for (const auto &b : BUTTONS)
            if (v[b.control].down) now.buttons |= b.bit;
        now.left_trigger = v[X3_LT].value, now.right_trigger = v[X3_RT].value;
        now.lx = v[X3_LSTICK_X].axis, now.ly = v[X3_LSTICK_Y].axis, now.rx = v[X3_RSTICK_X].axis, now.ry = v[X3_RSTICK_Y].axis;
    }
    // the packet number moves when anything else does
    std::lock_guard guard(lock);
    now.packet = last[user].packet;
    if (memcmp(&now, &last[user], sizeof now)) now.packet++;
    state = last[user] = now;
    return true;
}

void input_rumble(int user, uint16_t low, uint16_t high)
{
    if (!host_settings.rumble) low = high = 0;
    if (user >= 0 && user < 4) overlay_rumble(user, low, high);
}
