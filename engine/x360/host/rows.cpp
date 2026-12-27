// SPDX-License-Identifier: MIT
// Copyright (c) 2026 sanyokkua and contributors
// The settings every Xbox 360 port has, because they act only on the runtime and this host. Original or off comes first.
#include <cstdio>
#include <cstdlib>

#include "../x360.h"
#include "core/resolution_scale.h"
#include "host.h"
#include "overlay.h"

using namespace ov;

HostSettings host_settings;

#define KEY(name) OVERLAY_PREFIX "_" name
#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

namespace
{
const char *const OFF_ON[] = {"Off", "On"};
const char *const ZERO_ONE[] = {"0", "1"};

const char *const DISPLAY[] = {"Window", "Full Screen"};
void set_display(int c, int at_start) { if (!at_start) overlay_request(c ? OVERLAY_REQ_FULLSCREEN_ON : OVERLAY_REQ_FULLSCREEN_OFF, ""); }
void set_vsync(int c, int) { host_settings.vsync = c != 0; }

const char *const ASPECTS[] = {"16:9 (Original)", "Screen", "16:10", "21:9", "32:9"};
const char *const ASPECT_VALUES[] = {"16:9", "screen", "16:10", "21:9", "32:9"};
void set_aspect(int c, int) { static const float VALUES[] = {0, -1, 1.6f, 64 / 27.0f, 32 / 9.0f}; host_settings.aspect = VALUES[c]; }

const char *const DETAIL[] = {"Original", "1.5x", "2x", "3x"}, *const DETAIL_VALUES[] = {"100", "150", "200", "300"};
void set_detail(int c, int) { host_settings.detail_distance = (float)atoi(DETAIL_VALUES[c]) / 100; }
const char *const BLOOM[] = {"Off", "50%", "100% (Original)", "150%", "200%"}, *const BLOOM_VALUES[] = {"0", "50", "100", "150", "200"};
void set_bloom(int c, int) { host_settings.bloom = (float)(c * 50) / 100; }
const char *const OCCLUSION[] = {"Off", "Light", "Strong"}, *const OCCLUSION_VALUES[] = {"0", "1", "2"};
void set_occlusion(int c, int) { gpu_options.ambient_occlusion = 0.5f * (float)c; }
const char *const BLUR[] = {"Off", "On (Original)"};
void set_blur(int c, int) { host_settings.motion_blur = c != 0; }

// A row of even steps: its names and values, made once
struct Steps
{
    std::vector<std::string> names, kept;
    std::vector<const char *> name, value;
    Steps(int first, int last, int step, const char *format)
    {
        for (int v = first; v <= last; v += step)
        {
            char text[16];
            snprintf(text, sizeof text, format, v);
            names.push_back(text), kept.push_back(std::to_string(v));
        }
        for (size_t i = 0; i < names.size(); i++) name.push_back(names[i].c_str()), value.push_back(kept[i].c_str());
    }
};
const Steps BRIGHTNESS(-50, 50, 5, "%+d"), CONTRAST(50, 150, 5, "%d%%"), GAMMA(50, 200, 5, "%d%%"), SATURATION(0, 200, 10, "%d%%"), WARMTH(-100, 100, 10, "%+d");
void set_brightness(int c, int) { host_settings.brightness = (float)(c * 5 - 50) / 100; }
void set_contrast(int c, int) { host_settings.contrast = (float)(c * 5 + 50) / 100; }
void set_gamma(int c, int) { host_settings.gamma = (float)(c * 5 + 50) / 100; }
void set_saturation(int c, int) { host_settings.saturation = (float)(c * 10) / 100; }
void set_warmth(int c, int) { host_settings.warmth = (float)(c * 10 - 100) / 100; }

const char *look_names[COUNT(PICTURE_LOOKS)], *look_values[COUNT(PICTURE_LOOKS)];
const char *const SHARP[] = {"Off (Original)", "25%", "50%", "75%", "100%"}, *const SHARP_VALUES[] = {"0", "25", "50", "75", "100"};
void set_sharpening(int c, int) { host_settings.sharpening = (float)c / 4; }
void set_look(int c, int) { host_settings.look = c; }

// Resolution Scale: the size of each step in its name, and what it means on this display in the help
enum { SCALES = X360_MOST_SCALE };
const char *scale_names[SCALES];
const char *const SCALE_VALUES[SCALES] = {"1", "2", "3", "4", "5"};
int scale_now, base_width, base_height, scale_cap;
char scale_see[512];                                      // one place: the table points at it
void set_scale(int c, int at_start) { scale_now = c; if (at_start) gpu_options.resolution_scale = c + 1; }
int scale_shown()
{
    int w = 0, h = 0;
    if (!overlay_host_display_pixels(&w, &h)) w = h = 0;
    snprintf(scale_see, sizeof scale_see, "%s", scale_help(base_width, base_height, scale_now + 1, SCALES, w, h, base_width, base_height, scale_cap).c_str());
    return 1;
}

const char *const SAMPLES[] = {"Original", "2x", "4x"}, *const SAMPLE_VALUES[] = {"1", "2", "4"};
void set_samples(int c, int at_start) { if (at_start) gpu_options.least_samples = 1 << c; }

const char *const ANISO[] = {"Original", "2x", "4x", "8x", "16x"};
const char *const ANISO_VALUES[] = {"0", "2", "4", "8", "16"};
void set_aniso(int c, int) { gpu_options.anisotropy = atoi(ANISO_VALUES[c]); }

void set_fps(int c, int) { host_settings.show_fps = c != 0; }
int fps_shown() { return host_settings.show_fps; }
const char *const CORNERS[] = {"Top left", "Top right", "Bottom left", "Bottom right"};
const char *const CORNER_VALUES[] = {"top_left", "top_right", "bottom_left", "bottom_right"};
void set_corner(int c, int) { host_settings.fps_corner = c; }
const char *const SIZES[] = {"Small", "Medium", "Large"};
const char *const SIZE_VALUES[] = {"small", "medium", "large"};
void set_size(int c, int) { host_settings.fps_size = c; }

const char *const PERCENT[] = {"0%", "10%", "20%", "30%", "40%", "50%", "60%", "70%", "80%", "90%", "100%"};
const char *const PERCENT_VALUES[] = {"0", "10", "20", "30", "40", "50", "60", "70", "80", "90", "100"};
void set_volume(int c, int at_start)
{
    host_settings.volume = c * 10;
    if (!at_start) audio_set_volume(host_volume());                 // at the start the host does it, once there is sound
}
void set_mute(int c, int at_start)
{
    host_settings.mute = c != 0;
    if (!at_start) audio_set_volume(host_volume());
}
void set_mute_background(int c, int) { host_settings.mute_in_background = c != 0; }

const char *const DEAD[] = {"Original", "5%", "10%", "15%", "20%", "25%"};
const char *const DEAD_VALUES[] = {"0", "5", "10", "15", "20", "25"};
void set_dead(int c, int) { overlay_set_dead_zone(0.05f * (float)c); }
void set_trigger_dead(int c, int) { overlay_set_trigger_zone(0.05f * (float)c); }
void set_rumble(int c, int) { host_settings.rumble = c != 0; if (!c) for (int i = 0; i < 4; i++) overlay_rumble(i, 0, 0); }
const char *const KEYS[] = {"Off", "Without a controller", "With the first controller", "As one more controller"};
const char *const KEY_VALUES[] = {"0", "1", "3", "2"};               // ov::KeysMode
void set_keys(int c, int) { overlay_set_keys_mode(KEY_VALUES[c][0] - '0'); }
}   // namespace

std::vector<OverlayRow> host_rows(int width, int height, int smooth_scale, unsigned hooks)
{
    static std::string names[SCALES];
    base_width = width, base_height = height, scale_cap = smooth_scale;
    for (int i = 0; i < SCALES; i++) scale_names[i] = (names[i] = scale_choice_label(width, height, i + 1, width, height)).c_str();
    scale_shown();
    for (int i = 0; i < COUNT(PICTURE_LOOKS); i++) look_names[i] = PICTURE_LOOKS[i].name, look_values[i] = PICTURE_LOOKS[i].value;
    const auto steps = [](const char *group, const char *label, const char *what, const char *see, const char *risk, const Steps &s, int start,
                          const char *key, void (*apply)(int, int)) {
        return OverlayRow{OV_GRAPHICS, group, label, what, see, risk, s.name.data(), (int)s.name.size(), start, 0, 0, key, s.value.data(), apply, 0, 0, 0, 0, 0};
    };
    std::vector<OverlayRow> rows = {
        {OV_GRAPHICS, "Display", "Display mode", "Shows the game in a window or on the whole screen.", "Full Screen covers the whole display.",
         "None. Cmd+F also switches.", DISPLAY, COUNT(DISPLAY), 1, 0, 0, KEY("FULLSCREEN"), ZERO_ONE, set_display, 0, 0, 0, 0, 0},
        {OV_GRAPHICS, 0, "VSync", "Shows each picture only when the screen is ready for it.", "On: no torn pictures. Off: a line may run across the picture in fast turns.",
         "Off answers the controls a little sooner.", OFF_ON, 2, 1, 0, 0, KEY("VSYNC"), ZERO_ONE, set_vsync, 0, 0, 0, 0, 0},
        {OV_GRAPHICS, 0, "Aspect Ratio", "The shape of the picture. Screen fills your screen, or the window, whatever its shape.",
         "A wider picture shows more at the sides, a taller one more above and below. Nothing is stretched; menus and gauges stay in the middle.",
         "Another shape than your screen's has black bars.", ASPECTS, COUNT(ASPECTS), 0, 0, 0, KEY("ASPECT"), ASPECT_VALUES, set_aspect, 0, 0, 0, 0, 0},
        {OV_GRAPHICS, "Picture", "Resolution Scale", "Draws the game at a multiple of the Xbox 360's own size: real extra detail, not a stretched picture.",
         scale_see, "Each step costs much more graphics power. Needs a restart.", scale_names, SCALES, 0, 1, 0, KEY("SCALE"), SCALE_VALUES, set_scale,
         0, 0, 0, 0, scale_shown},
        {OV_GRAPHICS, 0, "Anti-Aliasing", "Smooths the stair steps on edges when Resolution Scale is above 1x. At 1x the picture always has the console's 4x.",
         "Calmer wires, fences and roof edges. Original: 2x at a scale of 2x, none above, where the finer picture does part of it.",
         "4x costs much graphics power and memory at high scales. Needs a restart.", SAMPLES, COUNT(SAMPLES), 0, 1, 0, KEY("AA"), SAMPLE_VALUES, set_samples,
         0, 0, 0, 0, 0},
        {OV_GRAPHICS, 0, "Anisotropic Filtering", "Keeps floors, roads and walls sharp when you see them at a slant.", "Clearer ground far ahead. Original: as the game asks.",
         "16x costs a little speed on older Macs.", ANISO, COUNT(ANISO), 0, 0, 0, KEY("ANISO"), ANISO_VALUES, set_aniso, 0, 0, 0, 0, 0},
        {OV_GRAPHICS, 0, "Sharpening", "Makes soft edges in the finished picture crisper.", "Clearer outlines and small text, most at a low Resolution Scale. No bright rims.",
         "High values show stair steps and film grain more.", SHARP, COUNT(SHARP), 0, 0, 0, KEY("SHARPENING"), SHARP_VALUES, set_sharpening, 0, 0, 0, 0, 0},
        {OV_GRAPHICS, 0, "Ambient Occlusion", "Darkens corners and the ground under things. The console did not have it.", "Things stand more firmly on the ground.",
         "Costs graphics power. Smoke near the ground may get a little darker.", OCCLUSION, COUNT(OCCLUSION), 0, 0, 0, KEY("AO"), OCCLUSION_VALUES, set_occlusion, 0, 0, 0, 0, 0},
        {OV_GRAPHICS, 0, "Detail Distance", "How far away the game still shows its detailed models.", "Higher: things far away keep their full shape.",
         "Costs graphics power, the more the higher.", DETAIL, COUNT(DETAIL), 0, 0, 0, KEY("DETAIL"), DETAIL_VALUES, set_detail, 0, 0, 0, 0, 0},
        {OV_GRAPHICS, 0, "Motion Blur", "Smears the picture at speed, as on the console.", "Off: the picture stays sharp at any speed.", "None.",
         BLUR, 2, 1, 0, 0, KEY("MOTION_BLUR"), ZERO_ONE, set_blur, 0, 0, 0, 0, 0},
        {OV_GRAPHICS, 0, "Bloom", "How strongly bright lights and a bright sky glow.", "Off: no glow around them. 100% is the game's own.", "High values wash out the sky.",
         BLOOM, COUNT(BLOOM), 2, 0, 0, KEY("BLOOM"), BLOOM_VALUES, set_bloom, 0, 0, 0, 0, 0},
        {OV_GRAPHICS, "Colors", "Picture Look", "Ready-made colors for the whole picture. The rows below change it further.", "Original: exactly the game's colors.",
         "None.", look_names, COUNT(PICTURE_LOOKS), 0, 0, 0, KEY("LOOK"), look_values, set_look, 0, 0, 0, 0, 0},
        steps(0, "Brightness", "Makes the picture lighter or darker, all over.", "The whole picture, at once. +0 is the game's own.", "Far from +0, light or dark detail is lost.",
              BRIGHTNESS, 10, KEY("BRIGHTNESS"), set_brightness),
        steps(0, "Contrast", "The difference between light and dark.", "The whole picture, at once. 100% is the game's own.", "Far from 100%, light and dark detail is lost.",
              CONTRAST, 10, KEY("CONTRAST"), set_contrast),
        steps(0, "Gamma", "The brightness of the middle tones.", "Above 100% the dark parts get lighter; black and white stay.", "High values look washed out.",
              GAMMA, 10, KEY("GAMMA"), set_gamma),
        steps(0, "Saturation", "How strong the colors are.", "0% is black and white, 100% the game's own.", "High values lose detail in strong colors.",
              SATURATION, 10, KEY("SATURATION"), set_saturation),
        steps(0, "Warmth", "Moves the colors towards orange or blue.", "Above +0 warmer, like evening light; below +0 colder.", "None.",
              WARMTH, 10, KEY("WARMTH"), set_warmth),
        {OV_GRAPHICS, "Frame rate", "Show FPS", "Shows two numbers in a corner: the game's pictures each second, and the slowest of that second in milliseconds.",
         "Small numbers with a dark outline.", "None.", OFF_ON, 2, 0, 0, 0, KEY("SHOW_FPS"), ZERO_ONE, set_fps, 0, 0, 0, 0, 0},
        {OV_GRAPHICS, 0, "FPS Corner", "Chooses the corner for the two numbers.", "The numbers move there.", "None.", CORNERS, COUNT(CORNERS), 0, 0, 0,
         KEY("FPS_CORNER"), CORNER_VALUES, set_corner, 0, 0, 0, 0, fps_shown},
        {OV_GRAPHICS, 0, "FPS Size", "Chooses how big the two numbers are.", "Small is the least in the way. Large is easy to read from a distance.", "None.",
         SIZES, COUNT(SIZES), 1, 0, 0, KEY("FPS_SIZE"), SIZE_VALUES, set_size, 0, 0, 0, 0, fps_shown},
        {OV_SOUND, 0, "Master Volume", "Sets how loud the whole game is.", "Music, effects and voices all change together.", "None. The game's own volume options work on top.",
         PERCENT, COUNT(PERCENT), 10, 0, 0, KEY("VOLUME"), PERCENT_VALUES, set_volume, 0, 0, 0, 0, 0},
        {OV_SOUND, 0, "Mute", "Turns the sound off and keeps the volume you chose.", "Off again: the sound is back as loud as before.", "None.",
         OFF_ON, 2, 0, 0, 0, KEY("MUTE"), ZERO_ONE, set_mute, 0, 0, 0, 0, 0},
        {OV_SOUND, 0, "Mute in Background", "Turns the sound off while another app is in front.", "Silence when you switch away; the sound is back when you return.",
         "The game itself goes on: pause it first.", OFF_ON, 2, 0, 0, 0, KEY("MUTE_BACKGROUND"), ZERO_ONE, set_mute_background, 0, 0, 0, 0, 0},
        {OV_CONTROLS, 0, "Vibration", "Lets the game rumble your controller.", "You feel the pad shake when the game asks for it, as on the console.",
         "Uses more battery on wireless pads.", OFF_ON, 2, 1, 0, 0, KEY("RUMBLE"), ZERO_ONE, set_rumble, 0, 0, 0, 0, 0},
        {OV_CONTROLS, 0, "Stick Dead Zone", "Ignores small stick movements around the middle, before the game's own dead zone.", "Higher stops drift from a worn stick.",
         "Too high makes steering feel slow.", DEAD, COUNT(DEAD), 0, 0, 0, KEY("DEAD_ZONE"), DEAD_VALUES, set_dead, 0, 0, 0, 0, 0},
        {OV_CONTROLS, 0, "Trigger Dead Zone", "Ignores the first bit of the way of both triggers.", "Higher helps with a trigger that never comes fully to rest.",
         "Too high: a light press does nothing.", DEAD, COUNT(DEAD), 0, 0, 0, KEY("TRIGGER_DEAD_ZONE"), DEAD_VALUES, set_trigger_dead, 0, 0, 0, 0, 0},
        {OV_CONTROLS, 0, "Keyboard as Controller", "Lets the keyboard play the game like a controller.",
         "With the first controller: both work at once for player 1. As one more controller: the keyboard is the next player.", "The keys are listed above.", KEYS, COUNT(KEYS), 1, 0, 0, KEY("KEYBOARD"), KEY_VALUES, set_keys, 0, 0, 0, 0, 0},
    };
    // The rows only a port's hooks can make work
    std::erase_if(rows, [hooks](const OverlayRow &r) {
        return (r.apply == set_aspect && !(hooks & ROW_ASPECT)) || (r.apply == set_bloom && !(hooks & ROW_BLOOM))
            || (r.apply == set_occlusion && !(hooks & ROW_OCCLUSION)) || (r.apply == set_blur && !(hooks & ROW_MOTION_BLUR)) || (r.apply == set_detail && !(hooks & ROW_DETAIL_DISTANCE));
    });
    return rows;
}
