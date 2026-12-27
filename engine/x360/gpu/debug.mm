// SPDX-License-Identifier: MIT
#import "debug.h"
#include "../x360.h"
#include <algorithm>
#include <cmath>
#import "metal_queue.h"
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace gpu::debug
{
Switches switches;
static uint32_t frame, dumped, draws;

void read_switches()
{
    auto number = [](const char *name, uint32_t otherwise) { const char *v = getenv(name); return v && *v ? (uint32_t)strtoul(v, nullptr, 10) : otherwise; };
    Switches s;
    auto range = [](const char *name, uint32_t &first, uint32_t &last) {
        const char *v = getenv(name);
        if (!v || !*v) return;
        const char *dash = strchr(v, '-');
        first = (uint32_t)strtoul(v, nullptr, 10), last = dash ? (uint32_t)strtoul(dash + 1, nullptr, 10) : first;
    };
    range("X360_GPU_TRACE", s.trace_first, s.trace_last), range("X360_GPU_SKIP", s.skip_first, s.skip_last);
    s.dump_every = number("X360_GPU_DUMP", 0), s.stats = number("X360_GPU_STATS", 0), s.dump_targets = number("X360_GPU_DUMP_TARGETS", ~0u), s.capture = number("X360_GPU_CAPTURE", ~0u);
    if (const char *v = getenv("X360_GPU_CAPTURE"); v && strchr(v, '/')) s.capture_step = (uint32_t)strtoul(strchr(v, '/') + 1, nullptr, 10);     // first/step
    if (const char *v = getenv("X360_GPU_CONSTANTS"); v && *v) s.constants_of = strtoull(v, nullptr, 16);
    s.null = x360_env("GPU_NULL"), s.tiles = x360_env("GPU_TILES"), s.async = x360_env("GPU_ASYNC");
    if (const char *v = getenv("X360_DUMP_DIR")) s.dir = v;
    switches = s;
}

void begin_frame(uint32_t now) { frame = now, dumped = draws = 0; }
uint32_t next_draw() { return draws++; }
bool skips(uint32_t draw) { return draw >= switches.skip_first && draw <= switches.skip_last; }
bool tracing() { return frame >= switches.trace_first && frame <= switches.trace_last; }
bool dumping() { return frame == switches.dump_targets && !switches.dir.empty(); }

// A PNG with stored (not compressed) data: no library needed.
bool write_png(const char *path, uint32_t width, uint32_t height, const uint8_t *rgba, size_t row_bytes, bool with_alpha)
{
    static uint32_t table[256];
    if (!table[1])
        for (uint32_t n = 0; n < 256; n++)
        {
            uint32_t c = n;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320 ^ c >> 1 : c >> 1;
            table[n] = c;
        }
    std::vector<uint8_t> out = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
    auto word = [](std::vector<uint8_t> &to, uint32_t v) { for (int s = 24; s >= 0; s -= 8) to.push_back((uint8_t)(v >> s)); };
    auto chunk = [&](const char *name, const std::vector<uint8_t> &data) {
        word(out, (uint32_t)data.size());
        const size_t start = out.size();
        out.insert(out.end(), name, name + 4);
        out.insert(out.end(), data.begin(), data.end());
        uint32_t c = ~0u;
        for (size_t i = start; i < out.size(); i++) c = table[(c ^ out[i]) & 255] ^ c >> 8;
        word(out, ~c);
    };
    std::vector<uint8_t> head;
    word(head, width), word(head, height);
    head.insert(head.end(), {8, (uint8_t)(with_alpha ? 6 : 2), 0, 0, 0});
    chunk("IHDR", head);

    std::vector<uint8_t> raw;
    raw.reserve((size_t)height * (width * 4 + 1));
    for (uint32_t y = 0; y < height; y++)
    {
        raw.push_back(0);
        const uint8_t *p = rgba + y * row_bytes;
        for (uint32_t x = 0; x < width; x++, p += 4) raw.insert(raw.end(), p, p + (with_alpha ? 4 : 3));
    }
    std::vector<uint8_t> data = {0x78, 0x01};
    uint32_t a = 1, b = 0;
    for (size_t at = 0; at < raw.size();)
    {
        const size_t n = std::min<size_t>(raw.size() - at, 65535);
        data.push_back(at + n == raw.size());
        for (size_t v : {n, ~n}) data.push_back((uint8_t)v), data.push_back((uint8_t)(v >> 8));
        data.insert(data.end(), raw.begin() + (ptrdiff_t)at, raw.begin() + (ptrdiff_t)(at + n));
        for (size_t i = at; i < at + n; i++) a = (a + raw[i]) % 65521, b = (b + a) % 65521;
        at += n;
    }
    word(data, b << 16 | a);
    chunk("IDAT", data);
    chunk("IEND", {});
    FILE *f = fopen(path, "wb");
    if (!f) return x360_log("gpu", "cannot write %s", path), false;
    const bool good = fwrite(out.data(), 1, out.size(), f) == out.size();
    fclose(f);
    return good;
}

void dump_texture(id<MTLTexture> t, const char *what, uint32_t number, bool depth)
{
    if (switches.dir.empty()) return;
    int bytes, kind;                            // kind 0: RGBA8, 1: one float, 2: 2101010, 3: four halves
    switch (t.pixelFormat)
    {
    case MTLPixelFormatRGBA8Unorm: bytes = 4, kind = 0; break;
    case MTLPixelFormatR32Float: bytes = 4, kind = 1; break;
    case MTLPixelFormatRGB10A2Unorm: bytes = 4, kind = 2; break;
    case MTLPixelFormatRGBA16Float: bytes = 8, kind = 3; break;
    default: X360_LOG_LIMIT("gpu", 5, "no dump of pixel format %lu", (unsigned long)t.pixelFormat); return;
    }
    char path[1024];
    snprintf(path, sizeof path, "%s/%06u_%03u_%s_%08X.png", switches.dir.c_str(), frame, dumped++, what, number);
    const NSUInteger w = t.width, h = t.height, row = (w * (NSUInteger)bytes + 255) & ~(NSUInteger)255;
    id<MTLBuffer> buffer = [queue::device() newBufferWithLength:row * h options:MTLResourceStorageModeShared];
    queue::add(buffer);
    [queue::blit() copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(w, h, 1)
                          toBuffer:buffer destinationOffset:0 destinationBytesPerRow:row destinationBytesPerImage:row * h];
    queue::release(buffer);
    const std::string name = path;
    const bool swapped = t.swizzle.red == MTLTextureSwizzleBlue;    // a blit copies what lies in memory
    queue::when_done([=] {
        std::vector<uint8_t> rgba(w * h * 4);
        for (NSUInteger y = 0; y < h; y++)
            for (NSUInteger x = 0; x < w; x++)
            {
                const uint8_t *p = (const uint8_t *)buffer.contents + y * row + x * (NSUInteger)bytes;
                uint8_t *o = &rgba[(y * w + x) * 4];
                uint32_t v;
                memcpy(&v, p, 4);
                if (kind == 0) memcpy(o, p, 4);
                else if (kind == 1)
                {
                    float d;
                    memcpy(&d, p, 4);
                    d = std::clamp(d, 0.0f, 1.0f);
                    if (depth) d = d < 0.5f ? std::pow(d, 0.25f) : std::pow(d, 32.0f);      // most of a scene lies close to 1, or to 0 where near is 1
                    o[0] = o[1] = o[2] = (uint8_t)(std::clamp(d, 0.0f, 1.0f) * 255);
                }
                else if (kind == 2) for (int k = 0; k < 3; k++) o[k] = (uint8_t)(v >> (k * 10 + 2));
                else
                {
                    __fp16 c[4];
                    memcpy(c, p, 8);
                    for (int k = 0; k < 3; k++) o[k] = (uint8_t)(std::clamp((float)c[k], 0.0f, 1.0f) * 255);
                }
                if (swapped) std::swap(o[0], o[2]);
                o[3] = 255;
            }
        write_png(name.c_str(), (uint32_t)w, (uint32_t)h, rgba.data(), w * 4);
    });
}
} // namespace gpu::debug
