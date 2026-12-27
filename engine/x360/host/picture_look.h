// SPDX-License-Identifier: MIT
// Copyright (c) 2026 sanyokkua and contributors
// What the settings do with the finished picture: its shape in the window, and its colours. Numbers only; picture.mm draws.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

// ---- shape ----------------------------------------------------------------------------------------------------------------
// A game keeps drawing pictures of its own size. For another shape it must see more: its projection and its front end's matrix are
// multiplied by x and y (1 or less), and the finished picture is stretched to `aspect`. So the world gains at the sides (wide) or above
// and below (tall), and menus and gauges keep their form in the middle.
struct PictureShape
{
    float aspect = 0, x = 1, y = 1;
    bool original() const { return x == 1 && y == 1; }
};

// own: the shape the game is made for; wanted: width / height, 0 for its own. Shapes no game can use are cut off.
inline PictureShape picture_shape(float own, float wanted)
{
    if (!(wanted > 0) || std::fabs(wanted / own - 1) < 0.002f) return {own, 1, 1};
    const float aspect = std::clamp(wanted, 1.0f, 4.0f);
    return {aspect, std::min(1.0f, own / aspect), std::min(1.0f, aspect / own)};
}

struct PictureBox { int x, y, w, h; };
// The largest box of that shape in the middle of a window.
inline PictureBox picture_box(int w, int h, float aspect)
{
    int bw = (int)std::lround((float)h * aspect), bh = (int)std::lround((float)w / aspect);
    if (bw >= w - 1) bw = w; else bh = h;
    if (bh >= h - 1) bh = h;
    return {(w - bw) / 2, (h - bh) / 2, bw, bh};
}

// ---- colours --------------------------------------------------------------------------------------------------------------
struct PictureLook                          // as the shader takes it (picture.mm)
{
    float brightness = 0;                   // added, 0 = as it is
    float contrast = 1, gamma = 1, saturation = 1;
    float warmth = 0;                       // -1 cold .. 1 warm
    bool operator==(const PictureLook &) const = default;
};
struct NamedLook { const char *name, *value; PictureLook look; };
constexpr NamedLook PICTURE_LOOKS[] = {
    {"Original", "original", {}},
    {"Warm", "warm", {0, 1, 1, 1.05f, 0.35f}},
    {"Cool", "cool", {0, 1.03f, 1, 1, -0.3f}},
    {"Classic", "classic", {0.02f, 0.9f, 1.05f, 0.8f, 0.2f}},
    {"Vivid", "vivid", {0, 1.1f, 1, 1.3f, 0}},
    {"Black and White", "mono", {0, 1.05f, 1, 0, 0}},
};
// A ready look with the player's own values on top.
constexpr PictureLook operator+(const PictureLook &a, const PictureLook &b)
{
    return {a.brightness + b.brightness, a.contrast * b.contrast, a.gamma * b.gamma, a.saturation * b.saturation, a.warmth + b.warmth};
}
