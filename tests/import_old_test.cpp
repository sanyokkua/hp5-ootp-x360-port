// SPDX-License-Identifier: MIT
// Copyright (c) 2026 sanyokkua and contributors
// host/import_old.cpp with a made-up player folder of the earlier version: import_old_test <empty folder>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "host/import_old.h"

namespace fs = std::filesystem;
void x360_log(const char *, const char *, ...) {}

static int failed;
#define CHECK(what) do { if (!(what)) failed++, printf("FAILED line %d: %s\n", __LINE__, #what); } while (0)
static void put(const fs::path &p, const std::string &s) { fs::create_directories(p.parent_path()); std::ofstream(p, std::ios::binary) << s; }
static std::string get(const fs::path &p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }
static std::string record(const char *name, char type = 1)
{
    std::string r(308, '\0');
    r[3] = 1, r[7] = type, r[9] = 'S';
    memcpy(&r[264], name, strlen(name));
    return r;
}

int main(int, char **argv)
{
    const fs::path all = argv[1];
    fs::remove_all(all);
    {   // nothing old: nothing done, nothing made
        fs::create_directories(all / "new/player");
        CHECK(import_old_player(all / "new", all / "new/saves", "T") == -1 && !fs::exists(all / "new/imported-0.1"));
    }
    const fs::path top = all / "a", saves = all / "elsewhere/saves", games = saves / "00000001";      // the player may keep saves in another place
    fs::create_directories(top / "player"), fs::create_directories(saves);
    put(top / "save/HP_5/slot.dat", "old one"), put(top / "save/HP_5.xcontent", record("HP:5")), put(top / "save/HP_5.thumbnail.png", "png");
    put(top / "save/two/deep/file", "two"), put(top / "save/two.xcontent", record("two"));
    put(top / "save/newer/x", "old"), put(top / "save/newer.xcontent", record("newer")), put(games / "newer/x", "new");
    put(top / "save/cut/x", "x"), put(top / "save/cut.xcontent", "short");
    put(top / "save/other/x", "x"), put(top / "save/other.xcontent", record("other", 2));
    put(top / "save/gone.xcontent", record("gone"));
    put(top / "profile_settings.bin", std::string("\x01\x02\x03\x04\x02\0\0\0ab", 10));
    put(top / "settings.toml", "# old\n[video]\n# a word\nfullscreen = false\nvsync = true\ngameplay_frame_rate = \"60\"\ninternal_resolution = \"3x\"\nbrightness = 2\nsharpening = 0.75\nanisotropic_filtering = \"16x\"\n"
                               "[audio]\nmaster_volume = 70\nmute = true\n[input]\nstick_deadzone = 0.08\ntrigger_deadzone = 0.11\nvibration = false\n"
                               "[keys]\na = \"space\"\na_2 = \"none\"\nx = \"left_bracket\"\nx_2 = \"keypad_enter\"\nleft_stick_left = \"none\"\nleft_stick_left_2 = \"none\"\n[broken\n = \n");
    CHECK(import_old_player(top, saves, "T") == 2);
    CHECK(get(games / "HP%3A5/slot.dat") == "old one" && get(games / "HP%3A5.record") == record("HP:5") && get(games / "HP%3A5.png") == "png");
    CHECK(get(games / "two/deep/file") == "two");
    CHECK(get(games / "newer/x") == "new" && !fs::exists(games / "newer.record"));
    CHECK(!fs::exists(games / "cut") && !fs::exists(games / "other") && !fs::exists(games / "gone") && !fs::exists(saves / "importing"));
    CHECK(get(saves / "profile.bin") == std::string("X360PRF1\x01\x02\x03\x04\x02\0\0\0ab", 18));
    const std::string ini = get(top / "player/settings.ini");
    CHECK(ini.find("T_FULLSCREEN=0\nT_FRAME_RATE=60\nT_SCALE=3\nT_GAMMA=115\nT_SHARPENING=75\nT_ANISO=16\nT_MUTE=1\nT_VOLUME=50\nT_RUMBLE=0\nT_TRIGGER_DEAD_ZONE=10\nkey.a=Space\n") == 0);
    CHECK(ini.find("\nkey.x=[|Keypad Enter\n") != std::string::npos && ini.find("\nkey.left_stick_x.negative=\n") != std::string::npos);
    CHECK(get(top / "save/HP_5/slot.dat") == "old one" && fs::exists(top / "settings.toml"));      // the old files stay
    put(games / "two/deep/file", "played on"), fs::remove_all(games / "HP%3A5");
    CHECK(import_old_player(top, saves, "T") == -1);                 // once only: a save deleted since does not come back
    CHECK(get(games / "two/deep/file") == "played on" && !fs::exists(games / "HP%3A5"));

    fs::remove_all(saves), fs::remove_all(top / "player");           // the installer's Remove, saves too; then installed again
    fs::create_directories(saves), fs::create_directories(top / "player");
    CHECK(import_old_player(top, saves, "T") == -1 && fs::is_empty(saves));

    const fs::path full = all / "b";                                 // no room or no right to write: tried again, and what was half copied goes
    fs::create_directories(full / "player"), fs::create_directories(full / "saves/00000001");
    put(full / "save/one/x", "1"), put(full / "save/one.xcontent", record("one")), put(full / "saves/importing/half", "h");
    chmod((full / "saves/00000001").c_str(), 0500);
    CHECK(import_old_player(full, full / "saves", "T") == 0 && !fs::exists(full / "imported-0.1"));
    chmod((full / "saves/00000001").c_str(), 0700);
    CHECK(import_old_player(full, full / "saves", "T") == 1 && get(full / "saves/00000001/one/x") == "1" && !fs::exists(full / "saves/00000001/one/half"));
    CHECK(fs::exists(full / "imported-0.1"));

    for (const char *locked : {"save", "save/one.xcontent", "save/one/x", "profile_settings.bin", "settings.toml"})      // there but not to be read: nothing is
    {                                                                // given up, the next start tries again
        const fs::path shut = all / "c";
        fs::remove_all(shut);
        fs::create_directories(shut / "player"), fs::create_directories(shut / "saves");
        put(shut / "save/one/x", "1"), put(shut / "save/one.xcontent", record("one"));
        put(shut / "profile_settings.bin", "abcd"), put(shut / "settings.toml", "[video]\nvsync = false\n");
        chmod((shut / locked).c_str(), 0);
        import_old_player(shut, shut / "saves", "T");
        if (fs::exists(shut / "imported-0.1") || fs::exists(shut / "saves/00000001/one") > (locked[0] != 's' || locked[1] == 'e')) failed++, printf("FAILED: %s was locked\n", locked);
        chmod((shut / locked).c_str(), 0700);
        import_old_player(shut, shut / "saves", "T");
        CHECK(fs::exists(shut / "imported-0.1") && get(shut / "saves/00000001/one/x") == "1" && get(shut / "saves/profile.bin") == "X360PRF1abcd");
        CHECK(get(shut / "player/settings.ini") == "T_VSYNC=0\n");
    }
    const fs::path keys = all / "d";                                 // one key changed: all come over, or R would press A and this version's left trigger
    fs::create_directories(keys / "player"), fs::create_directories(keys / "saves");
    put(keys / "settings.toml", "[audio]\nmaster_volume = 10\n[keys]\na = \"r\"\n");
    import_old_player(keys, keys / "saves", "T");
    const std::string both = get(keys / "player/settings.ini");
    CHECK(both.find("T_VOLUME=10\n") == 0);                          // quiet, not silent
    CHECK(both.find("key.a=R\n") != std::string::npos && both.find("key.lt=S\n") != std::string::npos && both.find("key.left_stick_x=D|Right\n") != std::string::npos);
    for (int i = 0; i < 60 && !failed; i++)                          // two first starts at once: one copies, the other waits, and the save is whole
    {
        const fs::path twice = all / "e";
        fs::remove_all(twice);
        fs::create_directories(twice / "player"), fs::create_directories(twice / "saves");
        for (int n = 0; n < 40; n++) put(twice / "save/one" / std::to_string(n), std::string(20000, 'x'));
        put(twice / "save/one.xcontent", record("one"));
        int start[2], taken = 0;
        pipe(start);
        pid_t both_of[2];
        for (pid_t &child : both_of)
            if (!(child = fork()))
            {
                char go;
                close(start[1]), ::read(start[0], &go, 1);           // both go when the pipe closes
                _exit(import_old_player(twice, twice / "saves", "T") + 1);
            }
        close(start[0]), close(start[1]);
        for (const pid_t child : both_of)
        {
            int status = 0;
            waitpid(child, &status, 0);
            taken += WIFEXITED(status) ? WEXITSTATUS(status) : 100;
        }
        CHECK(taken == 2);                                           // one took the save, the other found it done
        for (int n = 0; n < 40; n++) CHECK(get(twice / "saves/00000001/one" / std::to_string(n)).size() == 20000);
        CHECK(!fs::exists(twice / "saves/importing") && fs::exists(twice / "imported-0.1"));
    }
    puts(failed ? "import_old: FAILED" : "import_old: ok");
    return failed != 0;
}
