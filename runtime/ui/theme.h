// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// The UI's accent colour: the one place the settings menu, the toasts, the
// notices, the installer and every other screen of ours take it from
// (ui/ui.cpp's ApplyStyle and PushAccentText). Header only.
//
// Harry Potter and the Order of the Phoenix: gold #F5C542 for the strokes
// (check marks, slider grabs, the selection's cursor, the tab's overline,
// titles) and purple #8A5CF5 for the translucent fills behind a hovered or
// selected row, a button and a tab.
//
// Contrast (tests/ui_theme_test.cpp checks it; WCAG ratios on the menu's
// panel colour, 0.055 0.065 0.085): the strokes against the panel 11.7:1;
// the menu's text over the fills (at most 0.35 of the fill over the panel)
// 10.8:1, over a pressed button (0.55) 7.7:1.
#pragma once

namespace ui::theme
{
    struct Rgb
    {
        float r, g, b;
    };

    // From 0xRRGGBB.
    constexpr Rgb FromHex(unsigned rgb)
    {
        return { float((rgb >> 16) & 0xFF) / 255.0f, float((rgb >> 8) & 0xFF) / 255.0f, float(rgb & 0xFF) / 255.0f };
    }

    // Hogwarts gold for the strokes, a deep purple for the fills.
    constexpr Rgb kAccent = FromHex(0xF5C542);
    constexpr Rgb kAccentFill = FromHex(0x8A5CF5);
}
