// SPDX-License-Identifier: MIT
// Copyright (c) 2026 sanyokkua and contributors
// The Mac side of every Xbox 360 port: the window, its picture, the pads and keys, the player's folder, the settings menu.
// What a port gives it, and what the files here share. The runtime's side is x360.h; the menu's is overlay/overlay.h.
#pragma once
#include <atomic>
#include <string>
#include <vector>

#include "../x360.h"
#include "overlay_options.h"
#include "picture_look.h"

// ---- the port gives (games/<id>/) ----
struct HostGame
{
    const char *window_title;
    int (*pads)();              // how many pads the game may see now, asked at each read; null: all four
};
extern const HostGame host_game;
// Also there: overlay_game_rows and its three sisters (overlay_options.h). OverlayGameInfo.title names the player's folder.

// ---- the build gives (mac/make_program.py): what default.xex says about the program, and x360_imports ----
struct X360Program
{
    uint32_t title_id, entry_point, image_base, image_size, stack_size, tls_slots, tls_data, tls_data_size, tls_raw_size;
};
extern const X360Program x360_program;

// ---- the menu's rows (rows.cpp): the standard ones, for a port's table ----
struct HostSettings
{
    std::atomic<int> picture_vblanks{1};        // how many 1/60 s the game means each picture to stay; a port with a frame rate row sets it
    std::atomic<bool> vsync{true}, show_fps{false}, mute{false}, mute_in_background{false}, rumble{true};
    std::atomic<int> fps_corner{0}, fps_size{1}, volume{100};
    std::atomic<float> aspect{0};               // of the picture: 0 the game's own, -1 the window's, else width / height
    std::atomic<bool> own_shape{false};         // a port sets it while a film or a flat menu fills the picture: its own shape with bars, whatever `aspect` says
    std::atomic<int> look{0};                   // PICTURE_LOOKS
    std::atomic<float> brightness{0}, contrast{1}, gamma{1}, saturation{1}, warmth{0};      // on top of it, as in PictureLook
    std::atomic<float> sharpening{0};           // 0 to 1
    // Of the game's own: a port's hooks multiply by them, or leave the blur out
    std::atomic<float> bloom{1}, detail_distance{1};
    std::atomic<bool> motion_blur{true};
};
extern HostSettings host_settings;
inline float host_volume() { return host_settings.mute ? 0.0f : (float)host_settings.volume / 100.0f; }
// width, height: the game's own picture; smooth_scale: the highest Resolution Scale measured at the game's full rate, 0: not measured.
// hooks: the rows this port's hooks make work. ROW_ASPECT: the game's projection and front-end matrix are multiplied by
// host_picture_shape(). ROW_OCCLUSION: it tells gpu_scene_view. The others: the value of the same name above.
enum : unsigned { ROW_ASPECT = 1, ROW_BLOOM = 2, ROW_MOTION_BLUR = 4, ROW_DETAIL_DISTANCE = 8, ROW_OCCLUSION = 16 };
std::vector<OverlayRow> host_rows(int width, int height, int smooth_scale, unsigned hooks = 0);
PictureShape host_picture_shape();                          // the picture's shape now, for the port's hooks; any thread

// ---- the player's folder (player.cpp) ----
struct Player { std::string top, game, image, saves, logs, cache; };
const Player &player();                                 // from paths.ini, X360_GAME_DIR, X360_IMAGE_DIR
void player_setup();                                    // makes the folders; the log goes to logs/ when nobody watches it
std::string player_problem();                           // why the game cannot start; empty: it can

// ---- the window's picture (picture.mm), on a thread of its own ----
bool picture_start(void *metal_layer, std::string &error);
void picture_size(int width, int height);               // of the window in pixels; 0, 0: not seen now
void picture_refresh(double hz);                        // of the screen the window is on; 0: unknown
void picture_stop();
bool picture_seen();                                    // the game has handed over a first picture
void *picture_device();                                 // id<MTLDevice>, for gpu_init

// ---- the pads (input.cpp) ----
bool pad_script(int user, PadState &state);             // X360_PAD, X360_PAD_FILE (pad_script.cpp); false: no script for this pad

// ---- the rest of the host ----
[[noreturn]] void host_quit(int code);                  // any thread: everything stopped in order, settings kept
void host_tell(const char *title, const char *text);    // a message for the player, any thread; X360_NO_DIALOG: only the log
