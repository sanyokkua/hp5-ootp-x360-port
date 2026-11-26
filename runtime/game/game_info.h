// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Which game this build runs (SB_GAME, top-level CMakeLists.txt), as the
// player reads it: in crash, hang and bug reports and the installer.
// Literals, so they join others at compile time (the crash report's header
// is written from a signal handler).
#pragma once

// SB_GAME_RELEASE names the one release the build was recompiled from (the
// installer's manifest, runtime/install/manifest*.inc).
// SB_GAME_AUTO_RESOLUTION is what Settings > Graphics > Internal Resolution
// says Auto picks (gpu/renderer.cpp WantedRenderScale; Carbon's budget is
// smaller: video/scale_budget.h CarbonScaleBudget).
// SB_GAME_GAMMA_OFF ends Settings > Display > Xbox 360 Display Gamma's help:
// what Off shows (Carbon has no release from before the ramp to name).
// SB_GAME_UNSUPPORTED ends the installer's "not the version this build
// supports" message, and SB_GAME_SUPPORTED_DISC is the installer's line
// naming the one disc it takes (none for Most Wanted, which has one).
//
// The app as the player sees it, per game: SB_APP_NAME (the window's and the
// installer's title, the Quit prompt, Settings > Advanced, Check for Updates),
// SB_GITHUB_REPO (its releases, for Check for Updates, and its issues),
// SB_FILE_PREFIX (files it saves where both games' may meet: bug reports on
// the Desktop) and SB_IOS_APP_NAME (the iPhone and iPad app's name: its
// CFBundleDisplayName, scripts/ios/SpeedBreaker/Info*.plist, under its icon
// and as its folder in the Files app, where the installer looks for the disc
// image; the two games' apps install side by side). Most Wanted's are
// SpeedBreaker's, as before.
// SB_WINDOWS_EXE is the Windows program's file name (runtime/CMakeLists.txt
// names the exe and its .pdb after it; the installer's Command Prompt hint
// and scripts/windows/make_zip.py name it), so the two games' downloads
// never both hold a SpeedBreaker.exe: Most Wanted's stays SpeedBreaker.exe.
// SB_WINDOWS_LOGS is where Windows' message boxes say the log is (the data
// folder of user/paths.h kUserFolderName, as %LOCALAPPDATA% shows it).
// SB_GAME=hp5 (the only game of this repository): Harry Potter and the
// Order of the Phoenix, the USA Xbox 360 release (title 45410819). No
// published releases yet: Check for Updates stays hidden (SB_HAS_RELEASES 0).
#define SB_HAS_RELEASES 0
#define SB_GAME_TITLE "HP: Order of the Phoenix"
#define SB_GAME_NAME "Harry Potter and the Order of the Phoenix"
#define SB_GAME_RELEASE "the USA Xbox 360 release"
#define SB_GAME_AUTO_RESOLUTION "Auto: from the screen and the GPU (1440p: 1.5x on an integrated GPU such as a Mac's, 2x on a dedicated one)."
#define SB_GAME_GAMMA_OFF "Off: the flatter picture, without the ramp."
#define SB_GAME_UNSUPPORTED " Other editions of the game (other regions) aren't supported yet."
#define SB_GAME_SUPPORTED_DISC "This port supports the USA Xbox 360 release of Harry Potter and the Order of the Phoenix. Other editions aren't supported yet."
#define SB_APP_NAME "Harry Potter and the Order of the Phoenix"
#define SB_GITHUB_REPO "sanyokkua/hp5-ootp-x360-port"
#define SB_FILE_PREFIX "hp5-ootp"
#define SB_WINDOWS_EXE "HP5-OotP.exe"
#define SB_WINDOWS_LOGS "%LOCALAPPDATA%\\Harry Potter and the Order of the Phoenix\\logs"
#define SB_IOS_APP_NAME "Harry Potter and the Order of the Phoenix"

#ifndef SB_HAS_RELEASES
#define SB_HAS_RELEASES 1  // Check for Updates asks SB_GITHUB_REPO's releases
#endif
