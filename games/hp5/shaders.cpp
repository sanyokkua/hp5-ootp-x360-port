// SPDX-License-Identifier: MIT
// Copyright (c) 2026 sanyokkua and contributors
// What this game draws with, for gpu/prepare.h. All its shaders lie inside the program: a few vertex shaders for every kind of model and about
// two hundred pixel shaders, one for each mix of light, bumps, reflection and mask. Which of them go together the program decides while it runs,
// so every pair that fits by its inputs is prepared.
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>

#include "gpu/prepare.h"
#include "x360.h"

namespace
{
// The engine's own table of ways to blend, as RB_BLENDCONTROL and the colours written; read in the function that builds it at the start
// (823F8770, 26 entries; those that differ in nothing we see are named once). A material picks one by its number.
struct Way { uint32_t blend; uint8_t write_mask; };
constexpr Way WAYS[] = {
    {0x00010001, 15}, {0x00010001, 8}, {0x00010001, 7},         // no blending; alpha alone, colour alone
    {0x07060706, 15}, {0x07060706, 7},                          // the usual mix by the picture's alpha
    {0x07060B0A, 15}, {0x07060B0A, 7},                          // by the alpha already there
    {0x07060106, 15}, {0x07060106, 7},                          // added, by the picture's alpha
    {0x0706010A, 15}, {0x0706010A, 7},                          // added, by the alpha already there
    {0x07060186, 7}, {0x0706008A, 7},                           // subtracted
    {0x07060001, 15},
    {0x07060607, 15}, {0x07060607, 7}, {0x07060A0B, 15}, {0x07060A0B, 7},
    {0x07060408, 15}, {0x07060408, 7},                          // multiplied
    {0x07060601, 15}, {0x07060601, 7}, {0x07060100, 0},
    {0x07060121, 15}, {0x07060181, 15}, {0x07060101, 15},       // combinations of whole pictures: difference, least, sum
};
constexpr size_t FEW_WORDS = 60;                                // the plain shaders: 2 vertex shaders (36 and 45; those of models 255 and 270), 9 pixel shaders
// Direct3D's own shaders for clearing a target lie in the program without a container.
struct Raw { uint32_t address, words; };
constexpr uint32_t IMAGE = 0x82000000;
constexpr Raw CLEAR_VERTEX = {0x8200D140, 27}, CLEAR_PIXEL = {0x8200D118, 9};
std::vector<uint32_t> read_raw(const std::vector<uint8_t> &image, Raw raw)
{
    std::vector<uint32_t> code;
    for (size_t at = raw.address - IMAGE; code.size() < raw.words; at += 4)
        code.push_back((uint32_t)image[at] << 24 | (uint32_t)image[at + 1] << 16 | (uint32_t)image[at + 2] << 8 | image[at + 3]);
    return code;
}
constexpr size_t FEWEST_SHADERS = 200;                          // 215 in the program of the USA disc
}

bool gpu::port_draw_recipe(const std::string &, const std::string &image_dir, DrawRecipe &recipe, std::string &error)
{
    std::ifstream program(image_dir + "/image.bin", std::ios::binary);
    const std::vector<uint8_t> image{std::istreambuf_iterator<char>(program), {}};
    std::vector<DiscShader> vertex, pixel;
    for (DiscShader &shader : find_containers(image.data(), image.size()))
        (shader.pixel ? pixel : vertex).push_back(std::move(shader));
    if (vertex.size() + pixel.size() < FEWEST_SHADERS) return error = "the unpacked program has not the shaders it should have", false;

    std::vector<gpu::DrawPass> passes;                          // a material asks for the alpha test beside its way to blend
    for (const Way &way : WAYS)
        for (bool alpha_test : {false, true}) passes.push_back({way.blend, way.write_mask, alpha_test});
    std::vector<gpu::DrawPass> model_passes;
    for (uint32_t blend : {0x00010001u, 0x07060706u})
        for (uint8_t written : {7, 15})                         // Hogwarts writes the alpha too
            for (bool alpha_test : {false, true}) model_passes.push_back({blend, written, alpha_test});
    std::vector<uint32_t> blends;
    for (const Way &way : WAYS)
        if (std::find(blends.begin(), blends.end(), way.blend) == blends.end()) blends.push_back(way.blend);

    size_t closed = 0;
    for (const DiscShader &v : vertex)
    {
        recipe.originals.push_back(v);
        for (const DiscShader &p : pixel)
        {
            const DiscShader drawn = linked(v, p);              // no code: this pixel shader wants what the vertex shader does not give
            if (drawn.code.empty()) continue;
            const std::vector<uint32_t> code = drawn.inputs.empty() ? normal_form(drawn.code) : open_form(drawn);
            if (code.empty()) { closed++; continue; }
            recipe.pairs.push_back({code, p.code});
            recipe.pairs.back().generated = p.generated;
            recipe.pairs.back().passes = passes;
            DrawStates &states = recipe.pairs.back().states;
            states.formats = 1, states.samples = 1;             // every target seen has 8 bits a channel; the scene is drawn with one sample
            DrawPair smooth = recipe.pairs.back();              // more with the row Anti-Aliasing: the ways that models use, every way for flat pictures
            smooth.passes = p.code.size() > FEW_WORDS ? model_passes : passes, smooth.states.samples = 2 | 4;
            recipe.pairs.push_back(std::move(smooth));
            if (v.code.size() > FEW_WORDS && p.code.size() > FEW_WORDS) continue;
            // Flat pictures: films, text and the whole screen, also with the models' vertex shaders and on targets without a depth surface.
            DrawPair flat = recipe.pairs.back();
            flat.passes.clear(), flat.blends = blends, flat.states.samples = 1 | 2 | 4;
            flat.states.alpha_test = flat.states.depth_only = false;
            recipe.pairs.push_back(flat);
            DrawPair alpha_alone = flat;                        // between two scenes: only the alpha of a target without a depth surface
            alpha_alone.blends = {WAYS[0].blend}, alpha_alone.states.depth = 1, alpha_alone.states.masks = 4;
            recipe.pairs.push_back(std::move(alpha_alone));
        }
    }
    DrawPair clear;
    clear.vertex = normal_form(read_raw(image, CLEAR_VERTEX)), clear.pixel = read_raw(image, CLEAR_PIXEL);
    clear.rectangle = true, clear.blends = {WAYS[0].blend};
    clear.states.formats = 1, clear.states.samples = 1 | 2 | 4, clear.states.alpha_test = false;
    recipe.pairs.push_back(std::move(clear));
    if (closed) x360_log("game", "%zu pairs without an open form: compiled when they come", closed);
    x360_log("game", "%zu vertex and %zu pixel shaders, %zu pairs", vertex.size(), pixel.size(), recipe.pairs.size());
    return true;
}
