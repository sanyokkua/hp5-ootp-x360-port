// SPDX-License-Identifier: MIT
// Copyright (c) 2026 sanyokkua and contributors
// The program: a window on the main thread, as macOS wants it; the game runs on the kernel's threads, the picture on its own.
#import <AppKit/AppKit.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_metal.h>

#include <csignal>
#include <cstring>
#include <sstream>
#include <thread>
#include <unistd.h>

#include "../gpu/prepare.h"
#include "../x360.h"
#include "core/overlay_core.h"
#include "host.h"
#include "overlay.h"

namespace
{
SDL_Window *window;
std::atomic<bool> quit_asked{false}, running{false}, threads_asked{false};
std::atomic<int> display_width{0}, display_height{0};
bool in_front = true;

const OverlayRow *fullscreen_row()
{
    int n = 0;
    const OverlayRow *rows = overlay_game_rows(&n);
    for (int i = 0; i < n; i++)
        if (rows[i].key && !strcmp(rows[i].key, OVERLAY_PREFIX "_FULLSCREEN")) return &rows[i];
    return nullptr;
}

void choose_fullscreen(bool on)             // the row keeps it; its apply asks for the window's change
{
    if (const OverlayRow *row = fullscreen_row())
        if (ov::row_value(row) != on) ov::row_choose(row, on);
}

void measure()
{
    int w = 0, h = 0;
    static const bool shots = getenv(OVERLAY_PREFIX "_OVERLAY_SHOT");       // a test that takes pictures of the window: also of a covered one
    if (shots || !(SDL_GetWindowFlags(window) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_OCCLUDED))) SDL_GetWindowSizeInPixels(window, &w, &h);
    picture_size(w, h);
}

void measure_display(SDL_DisplayID display)
{
    if (const SDL_DisplayMode *mode = SDL_GetDesktopDisplayMode(display))
    {
        const float density = mode->pixel_density > 0 ? mode->pixel_density : 1;
        display_width = (int)((float)mode->w * density + 0.5f), display_height = (int)((float)mode->h * density + 0.5f);
        picture_refresh(mode->refresh_rate);
    }
}

void follow_front()
{
    static bool silent = false;
    const bool want = !in_front && host_settings.mute_in_background;
    if (want != silent) audio_set_suspended(silent = want);
}

void handle(const SDL_Event &e)
{
    switch (e.type)
    {
    case SDL_EVENT_QUIT:
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED: quit_asked = true; break;
    case SDL_EVENT_KEY_DOWN:
        if (e.key.mod & SDL_KMOD_GUI && !e.key.repeat && (e.key.scancode == SDL_SCANCODE_RETURN || e.key.scancode == SDL_SCANCODE_F))
            choose_fullscreen(!(SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN));
        break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED: in_front = true; break;
    case SDL_EVENT_WINDOW_FOCUS_LOST: in_front = false; break;
    case SDL_EVENT_WINDOW_ENTER_FULLSCREEN: choose_fullscreen(true); measure(); break;      // also by the window's green button
    case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN: choose_fullscreen(false); measure(); break;
    case SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED:            // another rate or size of the same screen
    case SDL_EVENT_WINDOW_DISPLAY_CHANGED: measure_display(SDL_GetDisplayForWindow(window)); measure(); break;
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
    case SDL_EVENT_WINDOW_MINIMIZED:
    case SDL_EVENT_WINDOW_RESTORED:
    case SDL_EVENT_WINDOW_OCCLUDED:
    case SDL_EVENT_WINDOW_EXPOSED:
        if (x360_env("PICTURE_LOG")) x360_log("picture", "the window is %s", e.type == SDL_EVENT_WINDOW_OCCLUDED ? "covered: nothing is drawn" : "seen");
        measure();
        break;
    }
}

// ---- the graphics, made ready before the game starts (gpu/prepare.h) ----
bool make_ready(const std::string &folder, const gpu::Progress &progress, std::string &error)
{
    const Player &p = player();
    gpu::DrawRecipe recipe;
    return gpu::port_draw_recipe(p.game, p.image, recipe, error) && gpu::prepare(picture_device(), recipe, folder, progress, error);
}

// The installer did it already, unless macOS, the graphics driver or the program is another since. False: the player quit meanwhile.
bool ready_before_menu()
{
    if (gpu::prepared(picture_device(), player().cache + "/gpu")) return true;
    if (x360_env("NO_PREPARE")) return true;                    // for tests: everything is compiled when it comes up
    NSView *view = ((__bridge NSWindow *)SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr)).contentView;
    NSBox *box = [NSBox new];
    box.boxType = NSBoxCustom, box.borderWidth = 0, box.fillColor = NSColor.blackColor;
    box.frame = view.bounds, box.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    NSTextField *text = [NSTextField labelWithString:@"Preparing the graphics for this Mac. This is done once, and again after an update of macOS or the game."];
    text.textColor = NSColor.whiteColor, text.font = [NSFont systemFontOfSize:15];
    NSProgressIndicator *bar = [NSProgressIndicator new];
    bar.style = NSProgressIndicatorStyleBar, bar.indeterminate = NO, bar.maxValue = 100;
    bar.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    NSStackView *stack = [NSStackView stackViewWithViews:@[text, bar]];
    stack.orientation = NSUserInterfaceLayoutOrientationVertical, stack.spacing = 16, stack.translatesAutoresizingMaskIntoConstraints = NO;
    [view addSubview:box], [box.contentView addSubview:stack];
    [NSLayoutConstraint activateConstraints:@[[stack.centerXAnchor constraintEqualToAnchor:box.centerXAnchor], [stack.centerYAnchor constraintEqualToAnchor:box.centerYAnchor],
                                              [bar.widthAnchor constraintEqualToConstant:420]]];
    std::atomic<int> done{0};
    std::atomic<bool> finished{false};
    std::string error;
    bool made = false;
    std::thread worker([&] { made = make_ready(player().cache + "/gpu", [&](int percent) { return done = percent, !quit_asked; }, error), finished = true; });
    while (!finished)
        @autoreleasepool
        {
            SDL_Event e;
            for (bool any = SDL_WaitEventTimeout(&e, 30); any; any = SDL_PollEvent(&e)) handle(e);
            bar.doubleValue = done;
        }
    worker.join();
    [box removeFromSuperview];
    if (!made && !quit_asked) x360_log("host", "the graphics are not prepared (%s): they are compiled when they come up", error.c_str());
    return !quit_asked;
}

// <program> --prepare <game folder> <folder>: what the installer runs. Makes <folder>/prepared, and speaks the installer's lines.
int prepare_only(const char *game, const char *folder)
{
    setenv("X360_GAME_DIR", game, 1);
    for (int s : {SIGINT, SIGTERM, SIGHUP}) signal(s, [](int) { quit_asked = true; });
    std::string error;
    int last = -1;
    const bool good = picture_device() && make_ready(folder, [&](int percent) {
        if (percent != last) printf("PROGRESS %d Preparing the graphics\n", last = percent), fflush(stdout);
        return !quit_asked;
    }, error);
    if (!good) x360_log("host", "the graphics are not prepared: %s", picture_device() ? error.c_str() : "this Mac has no Metal graphics");
    return good ? 0 : quit_asked ? 143 : 1;
}

bool start(std::string &error)
{
    const Player &p = player();
    KernelConfig config;
    config.game_dir = p.game, config.save_dir = p.saves, config.cache_dir = p.cache + "/game";
    config.image_path = p.image + "/image.bin", config.xex_header_path = p.image + "/xex_header.bin";
    config.title_id = x360_program.title_id, config.entry_point = x360_program.entry_point;
    config.image_base = x360_program.image_base, config.image_size = x360_program.image_size, config.stack_size = x360_program.stack_size;
    config.tls_slots = x360_program.tls_slots, config.tls_data = x360_program.tls_data;
    config.tls_data_size = x360_program.tls_data_size, config.tls_raw_size = x360_program.tls_raw_size;
    if (!memory_init(error)) return false;
    cpu_install_fault_handler();
    if (!gpu_init(picture_device(), p.cache + "/gpu", error)) return false;
    if (!audio_init(error))                                 // a Mac without a sound device still plays
    {
        x360_log("host", "no sound: %s", error.c_str());
        error.clear();
    }
    audio_set_volume(host_volume());
    if (!kernel_init(config, error)) return false;
    if (!picture_start(SDL_Metal_GetLayer(SDL_Metal_CreateView(window)), error)) return false;
    measure();
    kernel_run();
    running = true;
    return true;
}

[[noreturn]] void fail(const std::string &why)
{
    host_tell(host_game.window_title, why.c_str());
    fflush(nullptr);
    _exit(1);
}
}   // namespace

void host_quit(int code)
{
    static std::atomic<bool> once{false};
    if (once.exchange(true)) for (;;) pause();              // another thread is at it
    x360_log("host", "quit (%d)", code);
    std::thread([code] {                                    // what is stuck does not keep the program
        sleep(3);
        x360_log("host", "a part did not stop in 3 s");
        fflush(nullptr);
        _exit(code);
    }).detach();
    ov::settings_save();
    if (running)
    {
        kernel_stop();
        picture_stop();
        audio_shutdown();
        gpu_shutdown();
    }
    x360_log("host", "stopped");
    fflush(nullptr);
    _exit(code);                                            // guest threads may still be in the middle of something: no destructors
}

void port_title_exit()                                      // the game ends or restarts itself: the program ends
{
    x360_log("host", "the game asks to end");
    quit_asked = true;
}

// ---- what the settings menu asks (overlay.h) ----
void overlay_host_fullscreen(int on) { SDL_SetWindowFullscreen(window, on != 0); }
void overlay_host_quit() { quit_asked = true; }
void overlay_host_cursor(int shown) { if (!shown) [NSCursor setHiddenUntilMouseMoves:YES]; }
int overlay_host_display_pixels(int *w, int *h)
{
    *w = display_width, *h = display_height;
    return *w > 0 && *h > 0;
}

void log_threads()
{
    std::istringstream lines(kernel_describe_threads());
    for (std::string line; std::getline(lines, line);) x360_log("threads", "%s", line.c_str());
}

int main(int count, char **arguments)
{
    if (count == 4 && !strcmp(arguments[1], "--prepare")) return prepare_only(arguments[2], arguments[3]);
    player_setup();
    x360_log("host", "%s %s, macOS %s", host_game.window_title, OVERLAY_PORT_VERSION, NSProcessInfo.processInfo.operatingSystemVersionString.UTF8String);
    x360_log("host", "game %s, saves %s", player().game.c_str(), player().saves.c_str());
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    SDL_SetHint(SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES, "1");
    for (int s : {SIGINT, SIGTERM, SIGHUP}) signal(s, [](int) { quit_asked = true; });
    signal(SIGUSR1, [](int) { threads_asked = true; });     // a look at a game that hangs: what each of its threads waits for
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) fail(std::string("The window system could not be used: ") + SDL_GetError());
    const std::string problem = player_problem();
    if (!problem.empty()) fail(problem);
    measure_display(SDL_GetPrimaryDisplay());               // before the settings: their help names the display's size
    overlay_settings_load();
    window = SDL_CreateWindow(host_game.window_title, 1280, 720, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_METAL |
                              (x360_env("ON_TOP") ? SDL_WINDOW_ALWAYS_ON_TOP : 0));     // for measurements: no other window covers it
    if (!window) fail(std::string("No window could be opened: ") + SDL_GetError());
    SDL_SetWindowMinimumSize(window, 640, 360);
    overlay_init(window);
    if (const OverlayRow *row = fullscreen_row(); row && ov::row_value(row)) SDL_SetWindowFullscreen(window, true);
    std::string error;
    // A covered window must not make macOS slow the preparing, the game or its sound down (App Nap).
    static const id<NSObject> awake = [NSProcessInfo.processInfo beginActivityWithOptions:NSActivityUserInitiatedAllowingIdleSystemSleep | NSActivityLatencyCritical
                                                                                   reason:@"the game runs"];
    (void)awake;
    if (!ready_before_menu()) host_quit(0);
    if (!start(error)) fail("The game could not start: " + error);

    constexpr int WAIT = 4;                                 // milliseconds: so often the pads are read
    constexpr Uint64 LATE = 15000;                          // milliseconds: a start this long without a picture is a fault
    const Uint64 begun = SDL_GetTicks();
    bool look = true;                                       // for the first picture
    while (!quit_asked)
    {
        @autoreleasepool
        {
            SDL_Event e;
            for (bool any = SDL_WaitEventTimeout(&e, WAIT); any; any = SDL_PollEvent(&e))
                if (!overlay_sdl_event(&e)) handle(e);
            if (threads_asked.exchange(false)) log_threads();
            if (look && picture_seen()) look = false;
            if (look && SDL_GetTicks() - begun > LATE)
            {
                look = false;
                x360_log("host", "no picture %d s after the start, %llu screen interrupts; the game's threads:", int(LATE / 1000), (unsigned long long)gpu_vblank_count());
                log_threads();
            }
            overlay_main_tick();
            follow_front();
            if (!kernel_running())
            {
                x360_log("host", "the game ended by itself");
                quit_asked = true;
            }
        }
    }
    for (int i = 0; i < 4; i++) overlay_rumble(i, 0, 0);
    overlay_main_tick();                                    // the motors stop
    host_quit(0);
}
