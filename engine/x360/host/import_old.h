// SPDX-License-Identifier: MIT
// Copyright (c) 2026 sanyokkua and contributors
#pragma once
#include <string>

// The Harry Potter ports up to 0.1.x ran on another runtime with its own folder layout. Takes a player's saves, game profile and settings over
// into this one's, once: by copying, so the old files stay as they are, and never over something that is there already. What cannot be read is
// left out and logged; what cannot be written is tried again at the next start. top: the player's folder; prefix: of the settings' names.
// Returns how many saves came over, -1: there was nothing to do.
int import_old_player(const std::string &top, const std::string &saves, const std::string &prefix);
