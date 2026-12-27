// SPDX-License-Identifier: MIT
// Copyright (c) 2026 sanyokkua and contributors
// Ambient Occlusion, not of the console: corners and the ground below cars get darker, found from the scene's depth. It goes into the
// scene's picture before the game takes it for its own last passes, so gauges and menus stay as they are.
#pragma once
#include "draw_state.h"

namespace gpu::occlusion
{
void start();                                                   // with the option on: everything is compiled now
void stop();
// Before a copy out of a multisampled scene, or of its depth (SceneView::at_depth_copy): once a frame, when the option is on and the port has said how the scene is seen.
void forget_all();                              // the picture is drawn anew: the shading has not been added yet
void before_resolve(const uint32_t *r, const ResolveInfo &info, TilePass pass, uint32_t frame);
} // namespace gpu::occlusion
