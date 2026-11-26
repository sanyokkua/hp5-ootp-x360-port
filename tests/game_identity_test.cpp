// Tests for the game's identity as the player sees it (runtime/game/game_info.h,
// user/paths.h, install/placement.h): its name, its player folder, its bug
// reports' names, its version and its changelog. Given the repository root
// (ctest passes it), it reads the sources that must take these from
// game_info.h, CMakeLists.txt's version and the changelog's entry, and the
// Windows program's names (runtime/CMakeLists.txt, speedbreaker.rc).
#include <game/game_info.h>
#include <install/placement.h>
#include <update/check.h>
#include <user/paths.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>
#include <string_view>

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

namespace
{
    std::string Read(const std::string& path)
    {
        std::ifstream in(path, std::ios::binary);
        std::stringstream ss;
        ss << in.rdbuf();
        return ss.str();
    }

    bool Has(const std::string& text, std::string_view what)
    {
        return text.find(what) != std::string::npos;
    }

    // Markdown's wrapped lines as one: runs of spaces and line breaks -> one space.
    std::string Flat(const std::string& text)
    {
        std::string out;
        for (char c : text)
        {
            const bool space = c == ' ' || c == '\n';
            if (!space || (!out.empty() && out.back() != ' '))
                out += space ? ' ' : c;
        }
        return out;
    }

    void Names()
    {
        CHECK(std::string_view(SB_APP_NAME) == "Harry Potter and the Order of the Phoenix", "%s", SB_APP_NAME);
        CHECK(std::string_view(SB_GAME_NAME) == "Harry Potter and the Order of the Phoenix", "%s", SB_GAME_NAME);
        CHECK(SB_HAS_RELEASES == 1, "Check for Updates asks the GitHub releases");
        CHECK(std::string_view(SB_FILE_PREFIX) == "hp5-ootp", "%s", SB_FILE_PREFIX);
        CHECK(std::string_view(install::kPickedSubfolder) == "Order of the Phoenix Game", "%s", install::kPickedSubfolder);
        CHECK(std::string_view(SB_GAME_SUPPORTED_DISC).find("USA Xbox 360 release") != std::string_view::npos, "%s",
            SB_GAME_SUPPORTED_DISC);
        CHECK(std::string_view(SB_GAME_UNSUPPORTED).find("aren't supported yet") != std::string_view::npos, "%s", SB_GAME_UNSUPPORTED);
        CHECK(std::string_view(SB_WINDOWS_EXE) == "HP5-OotP.exe", "%s", SB_WINDOWS_EXE);
        // The player folder: ~/Library/Application Support/<it>/ on a Mac.
#if defined(__APPLE__) || defined(_WIN32)
        CHECK(std::string_view(kUserFolderName) == "Harry Potter and the Order of the Phoenix", "%s", kUserFolderName);
        CHECK(std::string(SB_WINDOWS_LOGS) == std::string("%LOCALAPPDATA%\\") + kUserFolderName + "\\logs", "%s vs %s",
            SB_WINDOWS_LOGS, kUserFolderName);
#else
        CHECK(std::string_view(kUserFolderName) == "hp5-ootp", "%s", kUserFolderName);
#endif
#if defined(__APPLE__) && !TARGET_OS_IOS
        const char* home = std::getenv("HOME");
        if (home && !std::getenv("XDG_DATA_HOME"))
            CHECK(UserDataBase() / DataFolderName() ==
                      std::filesystem::path(home) / "Library/Application Support/Harry Potter and the Order of the Phoenix",
                "the Mac player folder: %s", (UserDataBase() / DataFolderName()).string().c_str());
#endif
    }

    // The places the player reads the name take it from game_info.h.
    void Sources(const std::string& root)
    {
        const std::string rt = root + "/runtime/";
        const std::string menu = Read(rt + "ui/settings_menu.cpp");
        CHECK(Has(menu, "\"Quit \" SB_APP_NAME \"? Progress since your last save will be lost.\""), "settings_menu.cpp's Quit prompt");
        CHECK(!Has(menu, "Quit SpeedBreaker?"), "settings_menu.cpp: no fixed Quit prompt");
        CHECK(Has(menu, "ImGui::TextWrapped(SB_APP_NAME \" %s\", report::BuildString());"), "settings_menu.cpp's version line");
        CHECK(Has(Read(rt + "video/presenter.cpp"), "SDL_CreateWindow(SB_APP_NAME,"), "presenter.cpp's window title");
        CHECK(Has(Read(rt + "ui/installer_screen.cpp"), "TitleText(SB_APP_NAME);"), "installer_screen.cpp's title");
        CHECK(Has(Read(rt + "report/bug_report.cpp"), "std::format(SB_FILE_PREFIX \"-bug-report-v{}-{}{}.zip\""), "bug_report.cpp's name");
        const std::string check = Read(rt + "update/check.cpp");
        CHECK(Has(check, "\"This is the newest release of \" SB_APP_NAME \".\""), "check.cpp's newest line");
        CHECK(!Has(check, "release of SpeedBreaker"), "check.cpp: no fixed name");
        CHECK(Has(Read(rt + "ui/update_dialog.cpp"), "\"Asks GitHub whether a newer \" SB_APP_NAME \" is out."), "update_dialog.cpp");
    }

    // The Windows program's names: its exe (runtime/CMakeLists.txt) and its
    // version strings (speedbreaker.rc), and the message boxes' log folder.
    void Windows(const std::string& root)
    {
        const std::string rcmake = Read(root + "/runtime/CMakeLists.txt");
        CHECK(Has(rcmake, "set(SB_WINDOWS_EXE_NAME HP5-OotP)\n    set_target_properties(SpeedBreaker PROPERTIES OUTPUT_NAME ${SB_WINDOWS_EXE_NAME})"),
            "runtime/CMakeLists.txt names the exe HP5-OotP");
        CHECK(Has(rcmake, "/PDBALTPATH:${SB_WINDOWS_EXE_NAME}.pdb"), "the debug record names the game's .pdb");
        const std::string rc = Read(root + "/runtime/platform/win32/speedbreaker.rc");
        CHECK(Has(rc, "#define SB_RC_FILE \"HP5-OotP.exe\""), "speedbreaker.rc: the file name");
        CHECK(Has(rc, "1 ICON SB_RC_ICON") && Has(rc, "1 24 SB_RC_MANIFEST"), "speedbreaker.rc uses them");
        for (const char* file : { "main.cpp", "gpu/renderer.cpp" })
        {
            const std::string text = Read(root + "/runtime/" + file);
            CHECK(Has(text, "\" SB_WINDOWS_LOGS \".\",\n") && !Has(text, "%LOCALAPPDATA%\\\\SpeedBreaker\\\\logs"),
                "%s's message box: the game's log folder", file);
        }
    }

    // The version (the VERSION file, read by CMakeLists.txt) and its
    // changelog's entry, which the build turns into the "What's new" note.
    void Versions(const std::string& root)
    {
        const std::string cmake = Read(root + "/CMakeLists.txt");
        std::string version = Read(root + "/VERSION");
        while (!version.empty() && (version.back() == '\n' || version.back() == '\r' || version.back() == ' '))
            version.pop_back();
        CHECK(!version.empty() && version.find_first_not_of("0123456789.") == std::string::npos, "VERSION holds x.y.z");
        CHECK(Has(cmake, "file(STRINGS \"${CMAKE_CURRENT_SOURCE_DIR}/VERSION\" SB_VERSION_HP5 LIMIT_COUNT 1)"),
            "CMakeLists.txt reads VERSION");
        CHECK(Has(cmake, "project(SpeedBreaker VERSION ${SB_VERSION} LANGUAGES C CXX)"), "project() takes the game's version");
        const std::string log = Read(root + "/CHANGELOG.md");
        CHECK(Has(log, "\n## v" + version), "CHANGELOG.md has v%s", version.c_str());
        CHECK(!Has(Flat(log), "Need for Speed"), "CHANGELOG.md is this game's own");
        CHECK(Has(Read(root + "/runtime/CMakeLists.txt"), "set(SB_CHANGELOG ${CMAKE_SOURCE_DIR}/CHANGELOG.md)"),
            "the build reads CHANGELOG.md");
    }
}

int main(int argc, char** argv)
{
    Names();
    if (argc > 1)
    {
        Sources(argv[1]);
        Versions(argv[1]);
        Windows(argv[1]);
    }
    else
        CHECK(false, "usage: game_identity_test <repository root>");
    if (g_failures)
    {
        printf("%d failure(s)\n", g_failures);
        return 1;
    }
    printf("game_identity_test (%s): all checks passed\n", SB_APP_NAME);
    return 0;
}
