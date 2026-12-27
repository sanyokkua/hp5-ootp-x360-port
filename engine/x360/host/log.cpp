// SPDX-License-Identifier: MIT
// Copyright (c) 2026 sanyokkua and contributors
// The log: one line a message, "seconds part: text", on stderr (player_setup sends that to logs/<id>.log). The console's own x360_log,
// x360_fatal and x360_env (cpu/cpu.cpp) are taken when it is linked; the weak ones here serve the stand-in of tests/host_stub.
#include <CoreFoundation/CoreFoundation.h>
#include <unistd.h>

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "../x360.h"
#include "host.h"

static const auto started = std::chrono::steady_clock::now();

static void write_line(const char *part, const char *format, va_list arguments)
{
    char line[2048];
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    int n = snprintf(line, sizeof line, "%9.3f %s: ", now, part);
    n += vsnprintf(line + n, sizeof line - (size_t)n - 1, format, arguments);
    n = n < (int)sizeof line - 2 ? n : (int)sizeof line - 2;
    if (line[n - 1] != '\n') line[n++] = '\n';
    fwrite(line, 1, (size_t)n, stderr);                 // one call: lines of two threads do not mix
}

__attribute__((weak)) void x360_log(const char *part, const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    write_line(part, format, arguments);
    va_end(arguments);
}

void host_tell(const char *title, const char *text)
{
    x360_log("host", "told the player: %s", text);
    if (x360_env("NO_DIALOG")) return;
    CFStringRef head = CFStringCreateWithCString(nullptr, title, kCFStringEncodingUTF8);
    CFStringRef body = CFStringCreateWithCString(nullptr, text, kCFStringEncodingUTF8);
    CFOptionFlags answer = 0;
    CFUserNotificationDisplayAlert(0, kCFUserNotificationStopAlertLevel, nullptr, nullptr, nullptr, head, body, nullptr, nullptr, nullptr, &answer);
    CFRelease(head);
    CFRelease(body);
}

__attribute__((weak)) void x360_fatal(const char *part, const char *format, ...)
{
    char text[1024];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(text, sizeof text, format, arguments);
    va_end(arguments);
    x360_log(part, "FATAL: %s", text);
    fflush(nullptr);
    host_tell(host_game.window_title, ("The game had to stop: " + std::string(text) + "\n\nThe log is in " + player().logs + ".").c_str());
    _exit(1);
}

__attribute__((weak)) bool x360_env(const char *name)
{
    const char *value = getenv(("X360_" + std::string(name)).c_str());
    return value && *value && strcmp(value, "0") != 0;
}
