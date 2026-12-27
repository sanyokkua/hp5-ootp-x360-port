// SPDX-License-Identifier: MIT
// Everything a game can draw with, compiled before it starts: at install, or before the menu when macOS, the graphics driver or the
// port has changed since. The shaders, their pairs and vertex layouts are read from the player's own disc files; which blend
// modes and the like come up is known from the game (its DrawRecipe). The result is a folder of Metal binary archives.
#pragma once
#include "disc_shaders.h"
#include <functional>
#include <string>
#include <vector>

namespace gpu
{
// Which states a pair is drawn in. Everything by default; a port with very many shaders says less, by the kind of shader.
struct DrawStates
{
    uint8_t samples = 1 | 2 | 4;            // sum of the sample counts
    uint8_t depth = 1 | 2;                  // 1: without a depth surface, 2: with one
    uint8_t masks = 1 | 2;                  // 1: colour without alpha, 2: both; only where asked for, 4: alpha alone
    uint8_t formats = 1 | 2 | 8;            // 1: 8 bits a channel, 2: 16 bits (the float scene, 16_16_16_16), 8: 10 bits a channel; only where asked for, 4: two 16 bit floats (shadow maps)
    bool alpha_test = true;                 // with the fixed alpha test, too
    bool depth_only = true;                 // the vertex shader alone, and the pixel shader without colours
    bool points = false;                    // the vertex shader alone also draws single points: a flare asks whether its light can be seen
    bool any_texture = false;               // the general shader, which reads every kind of texture; else the faster one for plain ones only
};
// The states of one pass, where the game's files name them all.
struct DrawPass
{
    uint32_t blend;                         // RB_BLENDCONTROL
    uint8_t write_mask;                     // 4 bits; 0: only depth is written
    bool alpha_test;
    bool operator==(const DrawPass &) const = default;
};
struct DrawPair
{
    std::vector<uint32_t> vertex, pixel;    // host order; vertex: with_layout() or normal_form()
    bool rectangle = false;                 // drawn as rectangle lists only: Direct3D's own clears and copies
    std::vector<uint32_t> blends;           // RB_BLENDCONTROL values of this pair, where the game's files name them; empty: the recipe's
    std::vector<uint32_t> second_blends;    // of the second target, where there is one; empty: NO_BLEND
    int generated = -1;                     // DiscShader::generated of the pixel shader
    DrawStates states = {};
    std::vector<DrawPass> passes = {};      // not empty: only these, with a depth surface; of `states`, samples, formats and any_texture still count
};
struct DrawRecipe
{
    std::vector<DrawPair> pairs;
    std::vector<DiscShader> originals;      // vertex shaders as on the disc: find_original()
    std::vector<uint32_t> blends;           // RB_BLENDCONTROL values the game uses, NO_BLEND too
    bool float_scene = false;               // the game also draws on surfaces of 2_10_10_10_FLOAT (7e3) or 16_16_16_16
    bool ten_bit = false;                   // and on ones of 2_10_10_10
    uint8_t clip_planes = 0;                // pairs with `passes` and vertex shaders alone are also drawn cut by so many planes (a mirror), with 4 samples
    uint32_t archive_pipelines = 200;       // in one file: Metal's time to open one grows with the square of this (2,800: 7 s, 200: 0.03 s)
};

// Of the port (games/<id>/): fills the recipe from the game's files. The engine's own answers false: nothing is prepared.
bool port_draw_recipe(const std::string &game_dir, const std::string &image_dir, DrawRecipe &recipe, std::string &error);

using Progress = std::function<bool(int percent)>;      // any thread, one at a time; false: stop
bool prepared(void *metal_device, const std::string &cache_dir);        // present, and made by this program on this macOS and GPU
// Replaces <cache_dir>/prepared when all of it worked; else what was there stays.
bool prepare(void *metal_device, const DrawRecipe &recipe, const std::string &cache_dir, const Progress &progress, std::string &error);
// While the game runs, for shaders that it compiles itself when it starts: the port hands them over as soon as they are made (a hook), and
// they are compiled behind the game, in the recipe's order. What a draw needs before that goes first. Any thread.
void prepare_now(DrawRecipe recipe);
} // namespace gpu
