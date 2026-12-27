// SPDX-License-Identifier: MIT
// The kernel's run-time library: strings, calendar, status codes, printf.
#include "binding.h"
#include <algorithm>

using namespace kernel;

// ---- strings ---------------------------------------------------------------------------------------------------------------------
struct CountedString { be16 length, maximum; be32 pointer; };

EXPORT(void, RtlInitAnsiString, CountedString *out, uint32_t text)
{
    const size_t length = text ? strnlen(guest<char>(text), 0xFFFE) : 0;
    out->length = (uint16_t)length;
    out->maximum = (uint16_t)(text ? length + 1 : 0);
    out->pointer = text;
}
EXPORT(void, RtlInitUnicodeString, CountedString *out, uint32_t text)
{
    size_t length = 0;
    if (text) while (length < 0x7FFE && guest<be16>(text)[length]) length++;
    out->length = (uint16_t)(2 * length);
    out->maximum = (uint16_t)(text ? 2 * length + 2 : 0);
    out->pointer = text;
}
EXPORT(uint32_t, RtlUnicodeToMultiByteN, char *out, uint32_t room, be32 *written, const be16 *text, uint32_t bytes)
{
    const uint32_t n = std::min(room, bytes / 2);
    for (uint32_t i = 0; i < n; i++) out[i] = text[i] < 256 ? (char)text[i].get() : '?';
    if (written) *written = n;
    return bytes / 2 > room ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS;
}
EXPORT(uint32_t, RtlUnicodeStringToAnsiString, CountedString *out, const CountedString *from, uint32_t allocate)
{
    const uint32_t length = from->length / 2;
    if (allocate & 0xFF)
    {
        out->pointer = memory_alloc(length + 1, 16), out->maximum = (uint16_t)(length + 1);
        if (!out->pointer) return STATUS_NO_MEMORY;
    }
    else if (!out->maximum) return STATUS_BUFFER_OVERFLOW;
    const uint32_t n = std::min<uint32_t>(length, out->maximum - 1);
    char *to = guest<char>(out->pointer);
    const be16 *text = guest<be16>(from->pointer);
    for (uint32_t i = 0; i < n; i++) to[i] = text[i] < 256 ? (char)text[i].get() : '?';
    to[n] = 0, out->length = (uint16_t)n;
    return n < length ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS;
}
EXPORT(void, RtlFreeAnsiString, CountedString *text)
{
    if (text->pointer) memory_free(text->pointer);
    *text = {};
}
EXPORT(uint32_t, RtlMultiByteToUnicodeN, be16 *out, uint32_t room, be32 *written, const uint8_t *text, uint32_t bytes)
{
    const uint32_t n = std::min(room / 2, bytes);
    for (uint32_t i = 0; i < n; i++) out[i] = text[i];
    if (written) *written = 2 * n;
    return bytes > room / 2 ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS;
}
EXPORT(uint32_t, RtlUpcaseUnicodeChar, uint16_t c)
{
    const bool lower = (c >= 'a' && c <= 'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7);          // Latin-1, all a game's names use
    return c == 0xFF ? 0x178u : lower ? c - 32u : c;
}
EXPORT(int32_t, RtlCompareStringN, const char *a, uint32_t a_length, const char *b, uint32_t b_length, uint32_t no_case)
{
    if (a_length == ~0u) a_length = (uint32_t)strlen(a);
    if (b_length == ~0u) b_length = (uint32_t)strlen(b);
    for (uint32_t i = 0; i < std::min(a_length, b_length); i++)
    {
        int x = (uint8_t)a[i], y = (uint8_t)b[i];
        if ((uint8_t)no_case) x = toupper(x), y = toupper(y);
        if (x != y) return x - y;
    }
    return (int32_t)(a_length - b_length);
}

// ---- memory ----------------------------------------------------------------------------------------------------------------------
EXPORT(uint32_t, RtlCompareMemory, const uint8_t *a, const uint8_t *b, uint32_t length)
{
    return (uint32_t)(std::mismatch(a, a + length, b).first - a);
}
EXPORT(uint32_t, RtlCompareMemoryUlong, const be32 *p, uint32_t length, uint32_t pattern)
{
    uint32_t i = 0;
    while (i < length / 4 && p[i] == pattern) i++;
    return i * 4;
}
EXPORT(void, RtlFillMemoryUlong, be32 *p, uint32_t length, uint32_t pattern) { std::fill_n(&p->raw, length / 4, __builtin_bswap32(pattern)); }
EXPORT(uint32_t, RtlComputeCrc32, uint32_t crc, const uint8_t *data, uint32_t length)
{
    crc = ~crc;
    for (uint32_t i = 0; i < length; i++)
    {
        crc ^= data[i];
        for (int bit = 0; bit < 8; bit++) crc = (crc >> 1) ^ (0xEDB88320 & (0 - (crc & 1)));
    }
    return ~crc;
}

// ---- calendar --------------------------------------------------------------------------------------------------------------------
static constexpr int64_t SECONDS_1601_TO_1970 = 11644473600;

EXPORT(void, RtlTimeToTimeFields, const be64 *time, be16 *fields)
{
    const uint64_t t = *time;
    const time_t seconds = (time_t)(t / 10000000) - SECONDS_1601_TO_1970;
    tm d;
    gmtime_r(&seconds, &d);
    int i = 0;
    for (int v : {d.tm_year + 1900, d.tm_mon + 1, d.tm_mday, d.tm_hour, d.tm_min, d.tm_sec, (int)(t / 10000 % 1000), d.tm_wday}) fields[i++] = (uint16_t)v;
}
EXPORT(uint32_t, RtlTimeFieldsToTime, const be16 *fields, be64 *time)
{
    tm d = {};
    d.tm_year = fields[0] - 1900;
    d.tm_mon = fields[1] - 1;
    d.tm_mday = fields[2];
    d.tm_hour = fields[3];
    d.tm_min = fields[4];
    d.tm_sec = fields[5];
    const tm asked = d;
    if (fields[0] < 1601 || fields[6] > 999) return 0;
    const time_t seconds = timegm(&d);
    if (d.tm_mon != asked.tm_mon || d.tm_mday != asked.tm_mday || d.tm_hour != asked.tm_hour || d.tm_min != asked.tm_min) return 0;
    *time = (uint64_t)(seconds + SECONDS_1601_TO_1970) * 10000000 + fields[6] * 10000ull;
    return 1;
}

// ---- status codes ----------------------------------------------------------------------------------------------------------------
EXPORT(uint32_t, RtlNtStatusToDosError, uint32_t status)
{
    static constexpr struct { uint32_t status, error; } table[] = {
        {0, 0}, {0x102, 258}, {0x103, 997}, {0x40000025, 0}, {0x80000005, 234}, {0x80000006, 18}, {0x8000001A, 259}, {0x80000002, 998},
        {0xC0000001, 31}, {0xC0000002, 1}, {0xC0000003, 87}, {0xC0000004, 24}, {0xC0000005, 998}, {0xC0000008, 6}, {0xC000000D, 87},
        {0xC000000E, 2}, {0xC000000F, 2}, {0xC0000010, 1}, {0xC0000011, 38}, {0xC0000013, 21}, {0xC0000017, 8}, {0xC0000018, 487},
        {0xC0000022, 5}, {0xC0000023, 122}, {0xC0000024, 6}, {0xC0000033, 123}, {0xC0000034, 2}, {0xC0000035, 183}, {0xC0000039, 161},
        {0xC000003A, 3}, {0xC000003B, 161}, {0xC0000043, 32}, {0xC0000046, 288}, {0xC0000047, 298}, {0xC0000056, 5}, {0xC000007F, 112},
        {0xC000009A, 1450}, {0xC00000A0, 487}, {0xC00000A3, 21}, {0xC00000B5, 121}, {0xC00000BA, 5}, {0xC00000BB, 50}, {0xC0000101, 145},
        {0xC0000103, 267}, {0xC0000120, 995}, {0xC0000121, 5}, {0xC0000185, 1117}, {0xC0000194, 1131}, {0xC0000225, 1168},
    };
    if (status >> 16 == 0x8007 || status >> 16 == 0xC001) return status & 0xFFFF;
    if (status >> 28 == 0xD) status = 0xC0000000 | (status & 0x0FFFFFFF);
    for (const auto &entry : table)
        if (entry.status == status) return entry.error;
    return 317;                                                  // ERROR_MR_MID_NOT_FOUND
}

// ---- printf ----------------------------------------------------------------------------------------------------------------------
std::string kernel::format_guest(const char *format, const std::function<uint64_t()> &next)
{
    std::string out;
    for (const char *p = format; *p; p++)
    {
        if (*p != '%') { out += *p; continue; }
        std::string spec = "%";
        for (p++; *p && strchr("-+ #0123456789.*", *p); p++) spec += *p == '*' ? std::to_string((int32_t)next()) : std::string(1, *p);
        int bits = 32;
        bool wide = false;
        for (; *p && strchr("hlLwI", *p); p++)
        {
            if (*p == 'l' || *p == 'w') { if (wide) bits = 64; wide = true; }
            if (*p == 'h') bits = 16;
            if (*p == 'I' && !strncmp(p, "I64", 3)) { bits = 64; p += 2; }
        }
        if (!*p) break;
        char text[512] = "";
        switch (*p)
        {
        case '%': out += '%'; continue;
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': case 'p':
        {
            uint64_t v = next();
            const bool is_signed = *p == 'd' || *p == 'i';
            if (bits == 32) v = is_signed ? (uint64_t)(int64_t)(int32_t)v : (uint32_t)v;
            if (bits == 16) v = is_signed ? (uint64_t)(int64_t)(int16_t)v : (uint16_t)v;
            spec += *p == 'p' ? "08llX" : std::string("ll") + *p;
            snprintf(text, sizeof text, spec.c_str(), v);
            break;
        }
        case 'e': case 'E': case 'f': case 'g': case 'G':
        {
            const uint64_t bits_of = next();
            double v;
            memcpy(&v, &bits_of, 8);
            snprintf(text, sizeof text, (spec + *p).c_str(), v);
            break;
        }
        case 'c': snprintf(text, sizeof text, (spec + 'c').c_str(), (int)next()); break;
        case 's': case 'S':
        {
            const uint32_t address = (uint32_t)next();
            std::string value = address ? "" : "(null)";
            if (address && (wide || *p == 'S')) for (const be16 *w = guest<be16>(address); *w; w++) value += *w < 256 ? (char)w->get() : '?';
            else if (address) value = guest<char>(address);
            char *made = nullptr;                                // may be longer than the buffer
            if (asprintf(&made, (spec + 's').c_str(), value.c_str()) >= 0) out += made;
            free(made);
            continue;
        }
        default: next(); continue;
        }
        out += text;
    }
    return out;
}

static std::function<uint64_t()> variadic(const PPCContext &ctx, const uint8_t *base, int first)
{
    return [&ctx, base, index = first]() mutable { return argument_word(ctx, base, index++); };
}
static std::function<uint64_t()> variadic_list(uint32_t list)
{
    return [list]() mutable { list += 8; return guest<be64>(list - 8)->get(); };
}

#define PRINT_EXPORT(name) extern "C" __attribute__((visibility("default"))) void __imp__##name(PPCContext &__restrict ctx, uint8_t *base)
PRINT_EXPORT(sprintf)
{
    const std::string text = format_guest(guest<char>(ctx.r4.u32), variadic(ctx, base, 2));
    memcpy(base + ctx.r3.u32, text.c_str(), text.size() + 1);
    ctx.r3.u64 = text.size();
}
PRINT_EXPORT(vsprintf)
{
    const std::string text = format_guest(guest<char>(ctx.r4.u32), variadic_list(ctx.r5.u32));
    memcpy(base + ctx.r3.u32, text.c_str(), text.size() + 1);
    ctx.r3.u64 = text.size();
}
static void print_into_room(PPCContext &ctx, uint8_t *base, const std::string &text)
{
    const uint32_t room = ctx.r4.u32;
    memcpy(base + ctx.r3.u32, text.c_str(), std::min<size_t>(room, text.size() + 1));   // as Microsoft's: no end mark when full
    ctx.r3.u64 = text.size() <= room ? text.size() : ~0ull;
}
PRINT_EXPORT(_vsnprintf) { print_into_room(ctx, base, format_guest(guest<char>(ctx.r5.u32), variadic_list(ctx.r6.u32))); }
PRINT_EXPORT(_snprintf) { print_into_room(ctx, base, format_guest(guest<char>(ctx.r5.u32), variadic(ctx, base, 3))); }
PRINT_EXPORT(DbgPrint)
{
    std::string text = format_guest(guest<char>(ctx.r3.u32), variadic(ctx, base, 1));
    while (!text.empty() && text.back() == '\n') text.pop_back();
    x360_log("game", "%s", text.c_str());
    ctx.r3.u64 = 0;
}

// ---- the end of the program --------------------------------------------------------------------------------------------------------
EXPORT(void, KeBugCheck, uint32_t code) { x360_fatal("kernel", "KeBugCheck %08X", code); }
EXPORT(void, KeBugCheckEx, uint32_t code, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    x360_fatal("kernel", "KeBugCheckEx %08X (%08X %08X %08X %08X)", code, a, b, c, d);
}
EXPORT(void, DbgBreakPoint)
{
    x360_log("kernel", "debug break in the game");
    cpu_report("debug break");
}
EXPORT(void, RtlRaiseException, const be32 *record)
{
    constexpr uint32_t SET_THREAD_NAME = 0x406D1388;
    if (record[0] != SET_THREAD_NAME) x360_fatal("kernel", "the game raises exception %08X", record[0].get());
    if (record[4] >= 3)                                          // {0x1000, name, thread or -1}
        x360_log("kernel", "thread %u is called \"%s\"", record[7] == ~0u ? current_thread()->id : record[7].get(), guest<char>(record[6]));
}
EXPORT(void, RtlUnwind, uint32_t, uint32_t, uint32_t, uint32_t) { x360_fatal("kernel", "the game unwinds its stack after an exception"); }
EXPORT_ANSWER(__C_specific_handler, 1)
EXPORT_ANSWER(RtlCaptureContext, 0)
