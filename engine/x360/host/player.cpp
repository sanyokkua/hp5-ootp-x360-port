// SPDX-License-Identifier: MIT
// Copyright (c) 2026 sanyokkua and contributors
// The player's folder, ~/Library/Application Support/<title> (or <PREFIX>_PLAYER_DIR, as for the menu): paths.ini there, written by the
// installer, says where the game's files, the saves and the logs are; without it they are beside it.
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

#include "../x360.h"
#include "host.h"
#include "import_old.h"

namespace fs = std::filesystem;

static Player find()
{
    const char *forced = getenv(OVERLAY_PREFIX "_PLAYER_DIR"), *home = getenv("HOME");
    Player p;
    p.top = forced ? forced : std::string(home ? home : ".") + "/Library/Application Support/" + overlay_game_info()->title;
    p.game = p.top + "/game", p.saves = p.top + "/saves", p.logs = p.top + "/logs", p.cache = p.top + "/cache";
    std::ifstream f(p.top + "/paths.ini");
    for (std::string line; std::getline(f, line);)
    {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t eq = line.find('=');
        if (eq == std::string::npos || eq + 1 >= line.size() || line[eq + 1] != '/') continue;      // only whole paths
        const std::string key = line.substr(0, eq), value = line.substr(eq + 1);
        if (key == "game") p.game = value;
        else if (key == "saves") p.saves = value;
        else if (key == "logs") p.logs = value;
    }
    if (const char *dir = getenv("X360_GAME_DIR")) p.game = dir;            // a developer's copy of the disc (tools/play.sh)
    const char *image = getenv("X360_IMAGE_DIR");
    p.image = image ? image : p.game;                                       // where image.bin and xex_header.bin are
    return p;
}

const Player &player()
{
    static const Player p = find();
    return p;
}

static void open_log(const Player &p)
{
    if (isatty(2) || x360_env("LOG_STDERR")) return;
    // <program>.log, the earlier runs' as .1 to .5
    const std::string log = p.logs + "/" + getprogname() + ".log";
    for (int i = 4; i >= 1; i--) rename((log + "." + std::to_string(i)).c_str(), (log + "." + std::to_string(i + 1)).c_str());
    rename(log.c_str(), (log + ".1").c_str());
    if (freopen(log.c_str(), "w", stderr)) setvbuf(stderr, nullptr, _IOLBF, 0);
}

void player_setup()
{
    const Player &p = player();
    std::error_code ec;
    for (const std::string &dir : {p.top + "/player", p.saves, p.logs, p.cache + "/game", p.cache + "/gpu"}) fs::create_directories(dir, ec);
    open_log(p);
    import_old_player(p.top, p.saves, OVERLAY_PREFIX);
}

std::string player_problem()
{
    const Player &p = player();
    std::error_code ec;
    for (const std::string &file : {p.game + "/default.xex", p.image + "/image.bin", p.image + "/xex_header.bin"})
        if (!fs::is_regular_file(file, ec))
        {
            x360_log("host", "missing: %s", file.c_str());
            return "The game's files are not installed.\n\nOpen the installer from the download's disk image and choose your disc image, or Rebuild.";
        }
    return "";
}
