// SPDX-License-Identifier: MIT
#include "capture.h"
#include "../x360.h"
#include "guest_pages.h"
#include "registers.h"
#include <algorithm>
#include <cstdio>
#include <unordered_map>
#include <vector>

namespace gpu::capture
{
namespace
{
constexpr uint32_t MAGIC = 0x58474650, PAGE = 4096;             // "XGFP"
enum : uint32_t { RECORD_MEMORY = 1, RECORD_PACKET = 2, RECORD_END = 3 };
struct Head { uint32_t kind, a, b; };                           // memory: address, bytes; packet: 0, dwords
FILE *file;
std::unordered_map<uint32_t, uint64_t> written;                 // page: hash of what the file has

void put(const void *data, size_t bytes)
{
    if (fwrite(data, 1, bytes, file) != bytes) X360_LOG_ONCE("gpu", "the capture cannot be written");
}
} // namespace

bool active() { return file; }

bool begin(const char *path, const uint32_t *registers, uint64_t bin_mask, uint64_t bin_select)
{
    file = fopen(path, "wb");
    if (!file) return x360_log("gpu", "cannot write %s", path), false;
    written.clear();
    put(&MAGIC, 4), put(registers, REGISTER_COUNT * 4), put(&bin_mask, 8), put(&bin_select, 8);
    x360_log("gpu", "capture of this frame: %s", path);
    return true;
}

void touch(uint32_t start, uint32_t length)
{
    if (!file || !length || start >= X360_PHYSICAL_SIZE) return;
    const uint32_t end = (uint32_t)std::min<uint64_t>((uint64_t)start + length, X360_PHYSICAL_SIZE);
    for (uint32_t p = start / PAGE; p <= (end - 1) / PAGE; p++)
    {
        const uint64_t h = pages::content_hash(physical(p * PAGE), PAGE);
        if (const auto at = written.find(p); at != written.end() && at->second == h) continue;
        written[p] = h;
        const Head head{RECORD_MEMORY, p * PAGE, PAGE};
        put(&head, sizeof head), put(physical(p * PAGE), PAGE);
    }
}

void packet(const uint32_t *dwords, uint32_t count)
{
    if (!file) return;
    const Head head{RECORD_PACKET, 0, count};
    put(&head, sizeof head), put(dwords, (size_t)count * 4);
}

void end()
{
    if (!file) return;
    const Head head{RECORD_END, 0, 0};
    put(&head, sizeof head);
    fclose(file), file = nullptr;
    x360_log("gpu", "capture finished, %zu pages of memory", written.size());
}

bool read(const char *path, const Reader &reader)
{
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    std::vector<uint32_t> registers(REGISTER_COUNT), data;
    uint32_t magic = 0;
    uint64_t bins[2];
    bool good = fread(&magic, 4, 1, f) == 1 && magic == MAGIC && fread(registers.data(), 4, REGISTER_COUNT, f) == REGISTER_COUNT && fread(bins, 8, 2, f) == 2;
    if (good) reader.start(registers.data(), bins[0], bins[1]);
    while (good)
    {
        Head h;
        good = fread(&h, sizeof h, 1, f) == 1;
        if (!good || h.kind == RECORD_END) break;
        const uint32_t bytes = h.kind == RECORD_PACKET ? h.b * 4 : h.b;
        good = bytes <= 1 << 24 && (h.kind == RECORD_PACKET || (h.kind == RECORD_MEMORY && (uint64_t)h.a + bytes <= X360_PHYSICAL_SIZE));
        if (!good) break;
        data.resize((bytes + 3) / 4);
        good = fread(data.data(), 1, bytes, f) == bytes;
        if (!good) break;
        if (h.kind == RECORD_PACKET) reader.packet(data.data(), h.b);
        else reader.memory(h.a, (const uint8_t *)data.data(), bytes);
    }
    fclose(f);
    return good;
}
} // namespace gpu::capture
