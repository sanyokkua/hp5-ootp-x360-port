// SPDX-License-Identifier: MIT
// Copyright (c) 2026 sanyokkua and contributors
// A pad that plays by a script, for tests:  X360_PAD="3:START,5-9/0.5:A,12~40:RT"
//   <seconds>:<control>             pressed once (0.15 s)
//   <from>-<to>/<step>:<control>    pressed again and again
//   <from>~<to>:<control>           held
// Controls: the BUTTONS below, LT, RT, LSUP, LSDOWN, LSLEFT, LSRIGHT, RSUP, RSDOWN, RSLEFT, RSRIGHT; between the parts a comma, a space or a new line.
// X360_PAD_LOG=1: the log names each press as the game first reads it, and how late that is.
//   2.<control>                     on the second pad, which is there once a script uses it
// Seconds count from the first read; a gap of more than 5 s without a read does not count. X360_PAD_FILE=<file>: the same text, read again when the file changes, seconds from then.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <vector>

#include "../x360.h"
#include "host.h"

namespace
{
struct Press { double from, to; std::string control; int user; bool told = false; };
std::vector<Press> script;
bool second;
std::mutex lock;
uint64_t origin;
double changed;

constexpr struct { const char *name; uint16_t bit; } BUTTONS[] = {
    {"UP", 0x0001}, {"DOWN", 0x0002}, {"LEFT", 0x0004}, {"RIGHT", 0x0008}, {"START", 0x0010}, {"BACK", 0x0020}, {"L3", 0x0040}, {"R3", 0x0080},
    {"LB", 0x0100}, {"RB", 0x0200}, {"A", 0x1000}, {"B", 0x2000}, {"X", 0x4000}, {"Y", 0x8000}};

void parse(const std::string &text)
{
    script.clear();
    for (size_t at = 0; at < text.size();)
    {
        const size_t end = std::min(text.find_first_of(",\n ", at), text.size());
        const std::string item = text.substr(at, end - at);
        at = end + 1;
        const size_t colon = item.find(':');
        if (colon == std::string::npos) continue;
        std::string control = item.substr(colon + 1);
        const int user = control.starts_with("2.");
        if (user) control.erase(0, 2), second = true;
        double from = 0, to = 0, step = 0;
        if (sscanf(item.c_str(), "%lf-%lf/%lf", &from, &to, &step) == 3 && step > 0)
            for (; from <= to; from += step) script.push_back({from, from + 0.15, control, user});
        else if (sscanf(item.c_str(), "%lf~%lf", &from, &to) == 2) script.push_back({from, to, control, user});
        else script.push_back({atof(item.c_str()), atof(item.c_str()) + 0.15, control, user});
    }
}

void read_file(const char *path)
{
    struct stat s;
    if (stat(path, &s)) return;
    const double when = (double)s.st_mtimespec.tv_sec + (double)s.st_mtimespec.tv_nsec * 1e-9;
    if (when == changed) return;
    changed = when, origin = x360_timebase();
    std::string text;
    if (FILE *f = fopen(path, "r"))
    {
        char part[4096];
        for (size_t n; (n = fread(part, 1, sizeof part, f)) > 0;) text.append(part, n);
        fclose(f);
    }
    parse(text);
}
}   // namespace

bool pad_script(int user, PadState &state)
{
    static const char *const text = getenv("X360_PAD"), *const file = getenv("X360_PAD_FILE");
    if (user > 1 || (!text && !file)) return false;
    std::lock_guard guard(lock);
    if (!origin)
    {
        origin = x360_timebase();
        if (text) parse(text);
    }
    static uint64_t last;                                   // a program that was stopped (mac_slot.py pauses runs) did not play meanwhile
    const uint64_t read = x360_timebase();
    if (last && read - last > 5ull * X360_TIMEBASE_HZ) origin += read - last;
    last = read;
    if (file) read_file(file);
    const double now = (double)(x360_timebase() - origin) / (double)X360_TIMEBASE_HZ;
    if (user && !second) return false;
    state = {};
    static const bool log = getenv("X360_PAD_LOG");
    for (Press &p : script)
    {
        if (p.user != user || now < p.from || now >= p.to) continue;
        if (log && !p.told) x360_log("pad", "%s down, %.1f ms after its time", p.control.c_str(), (now - p.from) * 1000);
        p.told = true;
        for (const auto &b : BUTTONS) if (p.control == b.name) state.buttons |= b.bit;
        if (p.control == "RT") state.right_trigger = 255;
        if (p.control == "LT") state.left_trigger = 255;
        if (p.control == "LSLEFT") state.lx = -32768;
        if (p.control == "LSRIGHT") state.lx = 32767;
        if (p.control == "LSUP") state.ly = 32767;
        if (p.control == "LSDOWN") state.ly = -32768;
        if (p.control == "RSLEFT") state.rx = -32768;
        if (p.control == "RSRIGHT") state.rx = 32767;
        if (p.control == "RSUP") state.ry = 32767;
        if (p.control == "RSDOWN") state.ry = -32768;
    }
    return true;
}
