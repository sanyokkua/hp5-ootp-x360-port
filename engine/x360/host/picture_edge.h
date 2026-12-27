// SPDX-License-Identifier: MIT
// Copyright (c) 2026 sanyokkua and contributors
// Menus and gauges are drawn smaller in a picture of another shape, so what a game parks just outside its own 16:9 picture comes into
// view. This cuts one picture of theirs at the old edge, as the console's screen did. For a port's hook where the corners are made.
#pragma once
#include <algorithm>
#include <cmath>

// N values that run evenly over the picture: texture places, colours
template <int N> struct EdgeCorner { float x, y, value[N]; };
enum class EdgeCut { SAME, CHANGED, GONE };                 // GONE: nothing of it is inside; the corners are as they were

// The four corners in any order, around the middle of the screen; the edges are at -edge_x..edge_x and -edge_y..edge_y (0: no edge there).
// What reaches from edge to edge or beyond, in one direction or both, stays as it is: a fade, a background, or a black bar that hides
// what lies outside. `whole`: how far the game's picture reaches, also where it needs no cut.
// A turned picture cannot be cut with four corners: it stays while its middle is inside.
template <int N> EdgeCut cut_at_edge(EdgeCorner<N> (&c)[4], float edge_x, float edge_y, float whole_x, float whole_y)
{
    constexpr float NEAR = 1e-3f;
    float low[2] = {c[0].x, c[0].y}, high[2] = {c[0].x, c[0].y};
    for (const auto &p : c)
        low[0] = std::min(low[0], p.x), high[0] = std::max(high[0], p.x), low[1] = std::min(low[1], p.y), high[1] = std::max(high[1], p.y);
    const float edge[2] = {edge_x, edge_y}, whole_edge[2] = {whole_x, whole_y};
    for (int i = 0; i < 2; i++)
        if (low[i] <= -whole_edge[i] + NEAR && high[i] >= whole_edge[i] - NEAR) return EdgeCut::SAME;
    float to_low[2] = {low[0], low[1]}, to_high[2] = {high[0], high[1]};
    bool cut = false;
    for (int i = 0; i < 2; i++)
    {
        if (!(edge[i] > 0)) continue;
        if (low[i] >= edge[i] - NEAR || high[i] <= -edge[i] + NEAR) return EdgeCut::GONE;
        if (low[i] >= -edge[i] - NEAR && high[i] <= edge[i] + NEAR) continue;
        to_low[i] = std::max(low[i], -edge[i]), to_high[i] = std::min(high[i], edge[i]), cut = true;
    }
    if (!cut) return EdgeCut::SAME;

    int at[2][2] = {{-1, -1}, {-1, -1}};                    // [right][bottom]: which corner
    for (int i = 0; i < 4; i++)
    {
        const bool right = c[i].x - low[0] > high[0] - c[i].x, bottom = c[i].y - low[1] > high[1] - c[i].y;
        const float off = std::max(std::fabs(c[i].x - (right ? high[0] : low[0])), std::fabs(c[i].y - (bottom ? high[1] : low[1])));
        if (off < NEAR) at[right][bottom] = i;
    }
    if (std::min({at[0][0], at[0][1], at[1][0], at[1][1]}) < 0)
    {
        for (int i = 0; i < 2; i++)
            if (const float middle = (low[i] + high[i]) / 2; (to_low[i] != low[i] || to_high[i] != high[i]) && std::fabs(middle) > edge[i]) return EdgeCut::GONE;
        return EdgeCut::SAME;
    }
    const EdgeCorner<N> whole[4] = {c[at[0][0]], c[at[1][0]], c[at[0][1]], c[at[1][1]]};
    for (int right = 0; right < 2; right++)
        for (int bottom = 0; bottom < 2; bottom++)
        {
            EdgeCorner<N> &p = c[at[right][bottom]];
            p.x = right ? to_high[0] : to_low[0], p.y = bottom ? to_high[1] : to_low[1];
            const float s = high[0] > low[0] ? (p.x - low[0]) / (high[0] - low[0]) : 0, t = high[1] > low[1] ? (p.y - low[1]) / (high[1] - low[1]) : 0;
            for (int i = 0; i < N; i++) p.value[i] = std::lerp(std::lerp(whole[0].value[i], whole[1].value[i], s), std::lerp(whole[2].value[i], whole[3].value[i], s), t);
        }
    return EdgeCut::CHANGED;
}

// A plain cover (a fade, a backdrop of one colour or a run of colours; the caller knows that it shows no picture) that reaches from edge to
// edge in one direction at least: its sides at an old edge go out to picture_x, picture_y, the edge of the new picture (0: that direction has no
// more room). Else the scene behind shows beside a loading screen. For a picture (the ground of a map) give the first of its texture places
// as on_from: the values from there run on past the edge, where the sampler repeats the picture. true: changed.
template <int N> bool cover_to_edge(EdgeCorner<N> (&c)[4], float edge_x, float edge_y, float picture_x, float picture_y, int on_from = N)
{
    constexpr float NEAR = 1e-3f;
    const float edge[2] = {edge_x, edge_y}, picture[2] = {picture_x, picture_y};
    float low[2] = {c[0].x, c[0].y}, high[2] = {c[0].x, c[0].y};
    for (const auto &p : c)
        low[0] = std::min(low[0], p.x), high[0] = std::max(high[0], p.x), low[1] = std::min(low[1], p.y), high[1] = std::max(high[1], p.y);
    for (const auto &p : c)                                 // a turned one has other corners
        if (std::min(p.x - low[0], high[0] - p.x) > NEAR || std::min(p.y - low[1], high[1] - p.y) > NEAR) return false;
    const auto whole = [&](int i) { return low[i] <= -edge[i] + NEAR && high[i] >= edge[i] - NEAR; };
    if (!whole(0) && !whole(1)) return false;
    bool changed = false;
    for (int i = 0; i < 2; i++)
    {
        const bool below = low[i] <= -edge[i] + NEAR && low[i] > -picture[i] && high[i] > -edge[i] + NEAR;
        const bool above = high[i] >= edge[i] - NEAR && high[i] < picture[i] && low[i] < edge[i] - NEAR;
        const EdgeCorner<N> before[4] = {c[0], c[1], c[2], c[3]};
        for (int k = 0; k < 4; k++)
        {
            float &at = i ? c[k].y : c[k].x;
            const bool lower = at - low[i] <= NEAR;
            if (lower ? !below : !above) continue;
            const float from = at;
            at = lower ? -picture[i] : picture[i], changed = true;
            for (const auto &other : before)                // the corner across, in this direction only
                if (const float across = i ? other.y : other.x; std::fabs(across - from) > NEAR && std::fabs(i ? other.x - c[k].x : other.y - c[k].y) <= NEAR)
                    for (int v = on_from; v < N; v++) c[k].value[v] += (before[k].value[v] - other.value[v]) * (at - from) / (from - across);
        }
    }
    return changed;
}
