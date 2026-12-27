// SPDX-License-Identifier: MIT
// Copyright (c) 2026 sanyokkua and contributors
// The old layout, below the player's folder:
//   save/<any name>/ + <any name>.xcontent (308 bytes: device, type, display name, file name at 264) + <any name>.thumbnail.png
//   profile_settings.bin   entries of id, length, bytes: as profile.bin without its first 8 bytes
//   settings.toml          [table], key = value; every option is written, also those the player never touched
#include "import_old.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <vector>

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

#include "../kernel/package_name.h"
#include "../x360.h"

namespace fs = std::filesystem;
namespace
{
constexpr size_t RECORD_SIZE = 308, TYPE_AT = 4, FILE_NAME_AT = 264, FILE_NAME_SIZE = 42, MOST_SETTINGS = 1 << 20;
constexpr char PROFILE_MAGIC[] = "X360PRF1";
using Values = std::map<std::string, std::string>;

bool read(const fs::path &path, std::string &bytes)                  // false: it could not be read, so what is in it is not known
{
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    bytes.assign(std::istreambuf_iterator<char>(f), {});
    return !f.bad();
}
bool write(const fs::path &path, const std::string &bytes)          // whole or not at all
{
    const fs::path part = path.string() + ".part";
    std::error_code error;
    {
        std::ofstream f(part, std::ios::binary | std::ios::trunc);
        f << bytes;
        f.close();
        if (!f) { fs::remove(part, error); return false; }
    }
    fs::rename(part, path, error);
    return !error;
}

// ---- saves ----
bool import_save(const fs::path &record_file, const fs::path &saves, int &taken)
{
    std::string record;
    if (!read(record_file, record)) return false;
    fs::path from = record_file;
    from.replace_extension();
    std::error_code error;
    const bool save = record.size() == RECORD_SIZE && !memcmp(&record[TYPE_AT], "\0\0\0\1", 4);
    const std::string name = save ? package_folder_name(&record[FILE_NAME_AT], FILE_NAME_SIZE) : "";
    if (name.empty() || !fs::is_directory(from, error))
    {
        x360_log("saves", "%s of the earlier version is not a whole save: left out", record_file.filename().c_str());
        return true;
    }
    const fs::path folder = saves / "00000001", to = folder / name, coming = saves / "importing";
    if (fs::exists(to, error)) return true;                          // newer, or from an import that was stopped later
    fs::create_directories(folder, error);
    fs::remove_all(coming, error);
    error.clear();
    fs::copy(from, coming, fs::copy_options::recursive, error);
    if (error || !write(folder / (name + ".record"), record)) return false;
    if (const fs::path picture = from.string() + ".thumbnail.png"; fs::is_regular_file(picture, error))
        fs::copy_file(picture, folder / (name + ".png"), fs::copy_options::overwrite_existing, error);
    error.clear();
    fs::rename(coming, to, error);                                   // last: the save is there now, whole
    if (!error) taken++;
    return !error;
}

bool import_profile(const fs::path &old, const fs::path &now)
{
    std::error_code error;
    if (!fs::is_regular_file(old, error) || fs::exists(now, error)) return true;
    std::string entries;
    return read(old, entries) && write(now, PROFILE_MAGIC + entries);   // its reader stops at the first damaged entry
}

// ---- settings ----
Values read_toml(const std::string &text)                            // "table.key" -> value, without quotes; only what the old program wrote
{
    Values out;
    if (text.size() > MOST_SETTINGS) return out;
    std::istringstream f(text);
    std::string table;
    const auto trim = [](std::string s) {
        const size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
        return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
    };
    for (std::string line; std::getline(f, line);)
    {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        if (line[0] == '[') { table = line.substr(1, line.find(']') - 1); continue; }
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string value = trim(line.substr(eq + 1));
        if (value.size() >= 2 && value.front() == '"') value = value.substr(1, value.find('"', 1) - 1);
        out[table + "." + trim(line.substr(0, eq))] = value;
    }
    return out;
}

std::string key_name(const std::string &old)                         // a scancode's name in lower case with _ -> as SDL names it, any case
{
    static const Values SIGNS = {{"minus", "-"}, {"equals", "="}, {"left_bracket", "["}, {"right_bracket", "]"}, {"backslash", "\\"}, {"semicolon", ";"},
        {"apostrophe", "'"}, {"grave", "`"}, {"comma", ","}, {"period", "."}, {"slash", "/"}, {"caps_lock", "CapsLock"}, {"print_screen", "PrintScreen"},
        {"scroll_lock", "ScrollLock"}, {"page_up", "PageUp"}, {"page_down", "PageDown"}, {"num_lock", "Numlock"}, {"keypad_divide", "Keypad /"},
        {"keypad_multiply", "Keypad *"}, {"keypad_minus", "Keypad -"}, {"keypad_plus", "Keypad +"}, {"keypad_period", "Keypad ."}, {"keypad_equals", "Keypad ="},
        {"keypad_comma", "Keypad ,"}};
    if (const auto sign = SIGNS.find(old); sign != SIGNS.end()) return sign->second;
    std::string name = old;
    bool first = true;
    for (char &c : name)
    {
        if (c == '_') c = ' ';
        else if (first) c = (char)std::toupper((unsigned char)c);
        first = c == ' ';
    }
    return name;
}

std::string settings_text(const Values &old, const std::string &prefix)
{
    std::string out;
    const auto put = [&](const char *key, const std::string &value) { out += prefix + "_" + key + "=" + value + "\n"; };
    const auto has = [&](const char *key) { return old.count(key) ? old.at(key) : std::string(); };
    // `usual`: the old default. A player who never chose gets this version's.
    const auto chosen = [&](const char *key, const char *usual) { const std::string v = has(key); return v == usual ? std::string() : v; };
    const auto on_off = [&](const char *key, const char *usual, const char *now) { if (const std::string v = chosen(key, usual); !v.empty()) put(now, v == "true" ? "1" : "0"); };

    if (const std::string v = has("video.fullscreen"); !v.empty()) put("FULLSCREEN", v == "true" ? "1" : "0");
    on_off("video.vsync", "true", "VSYNC");
    if (chosen("video.gameplay_frame_rate", "30") == "60") put("FRAME_RATE", "60");
    if (const std::string v = chosen("video.internal_resolution", "auto"); !v.empty()) put("SCALE", v == "1x" ? "1" : v == "3x" ? "3" : "2");
    // The old brightness was a curve, 0.935 to the power of the step, as this version's gamma is.
    if (const std::string v = chosen("video.brightness", "0"); !v.empty())
        if (const int step = std::clamp(atoi(v.c_str()), -5, 5)) put("GAMMA", std::to_string((int)std::lround(20 / std::pow(0.935, step)) * 5));
    // Not the same filter, but the player asked for a crisp picture. The old one did nothing with the scaling "linear".
    if (const std::string v = chosen("video.sharpening", "0.3"); !v.empty() && has("video.scaling") != "linear")
        if (const int step = std::clamp((int)std::lround(atof(v.c_str()) * 4), 0, 4)) put("SHARPENING", std::to_string(step * 25));
    if (const std::string v = chosen("video.anisotropic_filtering", "auto"); v == "2x" || v == "4x" || v == "8x" || v == "16x") put("ANISO", v.substr(0, v.size() - 1));
    on_off("advanced.performance_overlay", "false", "SHOW_FPS");
    // The old volume went by its square.
    const std::string volume = chosen("audio.master_volume", "100");
    on_off("audio.mute", "false", "MUTE");
    if (!volume.empty()) { const double part = atof(volume.c_str()) / 100; put("VOLUME", std::to_string(std::clamp((int)std::lround(part * part * 10), part > 0 ? 1 : 0, 10) * 10)); }
    on_off("audio.mute_in_background", "false", "MUTE_BACKGROUND");
    on_off("input.vibration", "true", "RUMBLE");
    if (const std::string v = chosen("input.stick_deadzone", "0.08"); !v.empty()) put("DEAD_ZONE", std::to_string(std::min(5, (int)std::lround(atof(v.c_str()) * 20)) * 5));

    if (const std::string v = chosen("input.trigger_deadzone", "0.02"); !v.empty()) put("TRIGGER_DEAD_ZONE", std::to_string(std::min(5, (int)std::lround(atof(v.c_str()) * 20)) * 5));

    // Keys: two for each control, "none" for no key. All of them once the player changed one: beside this version's keys a changed one could press two controls.
    struct Control { const char *old, *now, *first, *second; };
    static const Control CONTROLS[] = {
        {"a", "a", "space", "none"}, {"b", "b", "backspace", "none"}, {"x", "x", "left_shift", "none"}, {"y", "y", "left_ctrl", "none"},
        {"lb", "lb", "q", "none"}, {"rb", "rb", "e", "none"}, {"left_trigger", "lt", "s", "none"}, {"right_trigger", "rt", "w", "none"},
        {"back", "back", "escape", "none"}, {"start", "start", "return", "none"}, {"left_stick_click", "left_stick_click", "z", "none"},
        {"right_stick_click", "right_stick_click", "c", "none"}, {"dpad_up", "up", "up", "none"}, {"dpad_down", "down", "down", "none"},
        {"dpad_left", "left", "left", "none"}, {"dpad_right", "right", "right", "none"},
        {"left_stick_right", "left_stick_x", "d", "right"}, {"left_stick_left", "left_stick_x.negative", "a", "left"},
        {"left_stick_up", "left_stick_y", "up", "none"}, {"left_stick_down", "left_stick_y.negative", "down", "none"},
        {"right_stick_right", "right_stick_x", "semicolon", "none"}, {"right_stick_left", "right_stick_x.negative", "k", "none"},
        {"right_stick_up", "right_stick_y", "o", "none"}, {"right_stick_down", "right_stick_y.negative", "l", "none"}};
    std::string keys;
    bool changed = false;
    for (const Control &c : CONTROLS)
    {
        const auto key = [&](const std::string &name, const char *usual) { const auto at = old.find("keys." + name); return at == old.end() ? std::string(usual) : at->second; };
        const std::string first = key(c.old, c.first), second = key(std::string(c.old) + "_2", c.second);
        changed |= first != c.first || second != c.second;
        std::string both;
        for (const std::string &k : {first, second})
            if (k != "none" && !k.empty()) both += (both.empty() ? "" : "|") + key_name(k);
        keys += std::string("key.") + c.now + "=" + both + "\n";
    }
    return changed ? out + keys : out;
}
struct FolderLock                                                    // two starts at once: the second waits, then finds everything done
{
    const int folder;
    explicit FolderLock(const std::string &path) : folder(open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)) { held = folder >= 0 && !flock(folder, LOCK_EX); }
    ~FolderLock() { if (folder >= 0) close(folder); }                // this, or the end of the program, gives it back
    FolderLock(const FolderLock &) = delete;
    FolderLock &operator=(const FolderLock &) = delete;
    bool held;
};
}   // namespace

int import_old_player(const std::string &top, const std::string &saves, const std::string &prefix)
{
    const fs::path base = top, old_saves = base / "save", old_settings = base / "settings.toml", old_profile = base / "profile_settings.bin";
    const fs::path mark = base / "imported-0.1";                     // not in player/: the installer's Remove may delete that while the old saves stay
    std::error_code error;
    const FolderLock lock(top);
    if (!lock.held && fs::is_directory(base, error))
    {
        x360_log("saves", "the earlier version's files were not copied: the folder cannot be locked; the next start tries again");
        return -1;
    }
    if (fs::exists(mark, error) || !(fs::is_directory(old_saves, error) || fs::exists(old_settings, error) || fs::exists(old_profile, error))) return -1;
    bool whole = true;
    int taken = 0;
    if (fs::is_directory(old_saves, error))
    {
        fs::directory_iterator entry(old_saves, error);
        for (; !error && entry != fs::directory_iterator(); entry.increment(error))
            if (entry->path().extension() == ".xcontent" && !import_save(entry->path(), saves, taken)) whole = false;
        if (error) whole = false;
    }
    whole &= import_profile(old_profile, fs::path(saves) / "profile.bin");
    if (const fs::path now = base / "player/settings.ini"; fs::exists(old_settings, error) && !fs::exists(now, error))
    {
        std::string toml;
        if (!read(old_settings, toml)) whole = false;
        else if (const std::string text = settings_text(read_toml(toml), prefix); !text.empty()) whole &= write(now, text);
    }
    if (whole) write(mark, "Saves and settings of the version before 0.2 were copied. The old files are no longer used.\n");
    x360_log("saves", "from the earlier version: %d saves%s", taken, whole ? "" : "; not everything could be copied, the next start tries again");
    return taken;
}
