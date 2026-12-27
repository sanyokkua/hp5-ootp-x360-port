// SPDX-License-Identifier: MIT
// The GPU part without a GPU: tiling, mip tails, draw state, index lists, the command stream.
#include "gpu_support.h"
#include "ucode_assembler.h"
#include "../engine/x360/gpu/command_processor.h"
#include "../engine/x360/gpu/draw_state.h"
#include "../engine/x360/gpu/disc_shaders.h"
#include "../engine/x360/gpu/primitives.h"
#include "../engine/x360/gpu/texture_layout.h"
#include <cmath>
#include <cstring>
#include <set>
#include <unistd.h>
#include <vector>

using namespace gpu;
extern std::atomic<int> calls[2], processor_seen;
extern std::vector<std::string> log_lines;

// The renderer is not linked: the command processor runs in null mode.
namespace gpu::renderer
{
bool start(void *, const std::string &, std::string &) { return false; }
void stop() {}
void load_shader(bool, const uint8_t *, uint32_t) {}
void draw(State &) {}
void sample_report(uint32_t) {}
void fence() {}
bool swap(const uint32_t *, uint32_t, uint32_t, const GammaRamp &, uint32_t) { return false; }
void submit() {}
void finish() {}
void check_requests() {}
void forget_all() {}
void *picture(uint32_t &, uint32_t &, uint64_t &) { return nullptr; }
}

// The address formula as the console's documentation for texture tools gives it: another form of the same function.
static uint32_t documented_2d(uint32_t x, uint32_t y, uint32_t width, uint32_t b)
{
    const uint32_t macro = ((x >> 5) + (y >> 5) * (width >> 5)) << (b + 7), micro = ((x & 7) + ((y & 6) << 2)) << b;
    const uint32_t offset = macro + ((micro & ~15u) << 1) + (micro & 15) + ((y & 8) << (3 + b)) + ((y & 1) << 4);
    return ((offset & ~511u) << 3) + ((offset & 448) << 2) + (offset & 63) + ((y & 16) << 7) + (((((y & 8) >> 2) + (x >> 3)) & 3) << 6);
}

static void tiling()
{
    for (uint32_t b = 0; b <= 4; b++)
    {
        std::set<uint32_t> seen;
        for (uint32_t y = 0; y < 128; y++)
            for (uint32_t x = 0; x < 160; x++)
            {
                const uint32_t a = tiled_offset_2d(x, y, 160, b);
                if (a != documented_2d(x, y, 160, b)) { CHECK_EQUAL(a, documented_2d(x, y, 160, b)); return; }
                seen.insert(a);
            }
        CHECK_EQUAL(seen.size(), 128u * 160);                   // no two blocks share a place
        if (b >= 2) CHECK_EQUAL(*seen.rbegin(), (128u * 160 - 1) << b);
        seen.clear();
        for (uint32_t z = 0; z < 8; z++)
            for (uint32_t y = 0; y < 64; y++)
                for (uint32_t x = 0; x < 64; x++) seen.insert(tiled_offset_3d(x, y, z, 64, 64, b));
        CHECK_EQUAL(seen.size(), 8u * 64 * 64);
        if (b >= 1) CHECK_EQUAL(*seen.rbegin(), (8u * 64 * 64 - 1) << b);
    }
    for (uint32_t t = 0; t < 40 * 23; t++) CHECK_EQUAL(tiled_offset_2d(t % 40 * 32, t / 40 * 32, 1280, 2), t * 4096);
    CHECK_EQUAL(tiled_offset_2d(640, 0, 1280, 2), 20u * 4096);  // the right half of the scene: 20 blocks further
}

static void layouts()
{
    // 256 x 256 DXT1 with all mips and a packed tail.
    uint32_t c[6] = {0x80000002 | 8u << 22, 0x01000000 | TF_DXT1 | 1 << 6, 255 | 255 << 13, 0, 8u << 6, 0x01010000 | 1 << 9 | 1 << 11};
    TextureInfo t = decode_fetch_constant(c);
    CHECK(t.valid && t.tiled && t.packed_mips);
    CHECK_EQUAL(t.width, 256u), CHECK_EQUAL(t.max_mip, 8);
    CHECK_EQUAL(base_bytes(t), 64u * 64 * 8);
    CHECK_EQUAL(level_layout(t, 1).offset, 0u), CHECK_EQUAL(level_layout(t, 1).slice_bytes, 8192u);
    CHECK_EQUAL(level_layout(t, 2).offset, 8192u), CHECK_EQUAL(level_layout(t, 3).offset, 16384u), CHECK_EQUAL(level_layout(t, 4).offset, 24576u);
    const struct { uint32_t level, x, y; } square[] = {{4, 4, 0}, {5, 2, 0}, {6, 1, 0}, {7, 0, 2}, {8, 0, 1}};
    for (auto &s : square) { const LevelLayout l = level_layout(t, s.level); CHECK_EQUAL(l.offset, 24576u), CHECK_EQUAL(l.x, s.x), CHECK_EQUAL(l.y, s.y); }
    CHECK_EQUAL(mip_bytes(t), 24576u + 8192);

    // Wide and tall, 32 bits a texel: 64 x 16 lies in the tail as a whole.
    c[0] = 0x80000002 | 2u << 22, c[1] = 0x01000000 | TF_8_8_8_8 | 2 << 6, c[2] = 63 | 15 << 13, c[4] = 6u << 6;
    t = decode_fetch_constant(c);
    LevelLayout l = level_layout(t, 0);
    CHECK(!l.in_mips), CHECK_EQUAL(l.x, 0u), CHECK_EQUAL(l.y, 16u);
    l = level_layout(t, 1), CHECK(l.in_mips), CHECK_EQUAL(l.offset, 0u), CHECK_EQUAL(l.y, 8u);
    l = level_layout(t, 3), CHECK_EQUAL(l.x, 32u), CHECK_EQUAL(l.y, 0u);
    l = level_layout(t, 4), CHECK_EQUAL(l.x, 16u);
    c[0] = 0x80000002 | 1u << 22, c[2] = 15 | 63 << 13;
    t = decode_fetch_constant(c);
    l = level_layout(t, 0), CHECK_EQUAL(l.x, 16u), CHECK_EQUAL(l.y, 0u);
    l = level_layout(t, 3), CHECK_EQUAL(l.x, 0u), CHECK_EQUAL(l.y, 32u);

    // A cube: faces on 4 KB borders.
    c[0] = 0x80000002 | 8u << 22, c[2] = 255 | 255 << 13, c[4] = 0, c[5] = 3 << 9;
    t = decode_fetch_constant(c);
    CHECK_EQUAL(t.layers, 6u), CHECK_EQUAL(base_bytes(t), 6u * 256 * 1024);
}

static void untile()
{
    for (uint32_t format : {(uint32_t)TF_8, (uint32_t)TF_5_6_5, (uint32_t)TF_8_8_8_8, (uint32_t)TF_16_16_16_16, (uint32_t)TF_32_32_32_32_FLOAT})
        for (uint32_t endian = 0; endian < 4; endian++)
        {
            const uint32_t b = format_info(format).log2_bytes;
            uint32_t c[6] = {0x80000002 | 3u << 22, 0x01000000 | format | endian << 6, 76 | 44 << 13, 0, 0, 1 << 9};
            const TextureInfo t = decode_fetch_constant(c);
            std::vector<uint8_t> memory(base_bytes(t)), out(77 * 45 << b);
            for (size_t i = 0; i < memory.size(); i++) memory[i] = (uint8_t)(i * 37 ^ i >> 8);
            read_level(memory.data(), t, level_layout(t, 0), 0, out.data(), (size_t)77 << b);
            bool good = true;
            for (uint32_t y = 0; y < 45; y++)
                for (uint32_t x = 0; x < 77; x++)
                    for (uint32_t k = 0; k < 1u << b; k++)
                    {
                        const uint32_t flip = endian == 1 ? 1 : endian == 2 ? 3 : endian == 3 ? 2 : 0;
                        good &= out[((y * 77 + x) << b) + k] == memory[(tiled_offset_2d(x, y, 96, b) + k) ^ flip];
                    }
            if (!good) printf("FAIL untile format %u endian %u\n", format, endian), failures++;
        }
}

static void depth_packing()
{
    CHECK_EQUAL(depth_to_unorm24(1.0f), 0xFFFFFFu);             // must not run over into 0
    CHECK_EQUAL(depth_to_unorm24(2.0f), 0xFFFFFFu), CHECK_EQUAL(depth_to_unorm24(0.0f), 0u);
    CHECK(depth_from_unorm24(0xFFFFFF) == 1.0f);
    for (uint32_t v : {0u, 1u, 0xFFFFFu, 0x100000u, 0x800000u, 0xF00000u, 0xFFFFFFu}) CHECK_EQUAL(depth_to_float24(depth_from_float24(v)), v);
    CHECK(depth_from_float24(0xF00000) == 1.0f);
    CHECK(unpack_7e3(0x3FF) == 31.875f);
}

static uint32_t f(float v) { return std::bit_cast<uint32_t>(v); }

static void draw_states()
{
    static uint32_t r[REGISTER_COUNT];
    r[RB_SURFACE_INFO] = 1280 | 2 << 16, r[RB_DEPTH_INFO] = 1024;
    r[PA_SC_SCREEN_SCISSOR_BR] = 8192 | 8192 << 16, r[PA_SC_WINDOW_SCISSOR_BR] = 1280 | 256 << 16;
    r[PA_CL_VTE_CNTL] = 0x43F, r[PA_SU_SC_MODE_CNTL] = 1 << 16;
    r[PA_CL_VPORT_XSCALE] = f(640), r[PA_CL_VPORT_XOFFSET] = f(640), r[PA_CL_VPORT_YSCALE] = f(-360), r[PA_CL_VPORT_YOFFSET] = f(360), r[PA_CL_VPORT_ZSCALE] = f(1);
    CHECK_EQUAL(colour_layout(r, 0).tiles_per_row(), 32u);
    CHECK_EQUAL(depth_layout(r).rows(), 256u);
    CHECK(tile_pass(r, 0x80000000) == TilePass::First && tile_pass(r, ~0ull) == TilePass::First);
    const DrawArea a = draw_area(r, TilePass::First, window_scissor(r), 0, 0, 256);
    CHECK((a.clip == Rect{0, 0, 1280, 720})), CHECK_EQUAL(a.height, 720);
    // A clear with an open scissor before the tile's own draws: they must reach the whole picture all the same.
    r[PA_SC_WINDOW_SCISSOR_BR] = 8192 | 8192 << 16;
    Rect tile = first_tile_bounds(r, {});
    CHECK(tile.empty());
    r[PA_CL_VTE_CNTL] = 0x300;                                  // such a clear does not make the picture larger
    CHECK((draw_area(r, TilePass::First, tile, 1280, 720, 256).clip == Rect{0, 0, 1280, 720})), CHECK((draw_area(r, TilePass::First, tile, 0, 0, 256).clip == Rect{0, 0, 1280, 256}));
    r[PA_CL_VTE_CNTL] = 0x43F;
    r[PA_SC_WINDOW_SCISSOR_BR] = 1280 | 256 << 16;
    tile = first_tile_bounds(r, tile);
    CHECK((tile == Rect{0, 0, 1280, 256})), CHECK((draw_area(r, TilePass::First, tile, 0, 0, 256).clip == Rect{0, 0, 1280, 720}));
    r[PA_SC_WINDOW_SCISSOR_BR] = 8192 | 8192 << 16, r[PA_CL_VTE_CNTL] = 0x300;      // the next scene in the same surface begins with such a clear too
    CHECK((draw_area(r, TilePass::First, tile, 1280, 720, 256).clip == Rect{0, 0, 1280, 720})), CHECK((draw_area(r, TilePass::First, tile, 0, 0, 256).clip == Rect{0, 0, 1280, 256}));
    r[PA_CL_VTE_CNTL] = 0x43F;
    r[PA_SC_WINDOW_SCISSOR_BR] = 640 | 128 << 16;               // part of the tile
    CHECK((first_tile_bounds(r, tile) == tile)), CHECK((draw_area(r, TilePass::First, tile, 0, 0, 256).clip == Rect{0, 0, 640, 128}));
    r[PA_SC_WINDOW_SCISSOR_BR] = 1280 | 256 << 16;
    // Split screen: the second player's viewport.
    r[PA_CL_VPORT_YSCALE] = f(-180), r[PA_CL_VPORT_YOFFSET] = f(540);
    CHECK((draw_area(r, TilePass::First, window_scissor(r), 1280, 720, 256).clip == Rect{0, 360, 1280, 720}));
    CHECK(draw_area(r, TilePass::None, {}, 0, 0, 256).clip.empty());
    // The lower half of a split screen lies wholly below the first tile: Direct3D leaves an empty scissor there.
    const uint32_t kept[2] = {r[PA_SC_WINDOW_SCISSOR_TL], r[PA_SC_WINDOW_SCISSOR_BR]};
    r[PA_SC_WINDOW_SCISSOR_TL] = r[PA_SC_WINDOW_SCISSOR_BR] = 0;
    CHECK((draw_area(r, TilePass::First, {0, 0, 1280, 256}, 1280, 720, 256).clip == Rect{0, 360, 1280, 720}));
    CHECK(draw_area(r, TilePass::First, {0, 0, 1280, 512}, 1280, 720, 256).clip.empty());
    r[PA_SC_WINDOW_SCISSOR_TL] = kept[0], r[PA_SC_WINDOW_SCISSOR_BR] = kept[1];
    r[PA_SC_WINDOW_OFFSET] = (uint32_t)(-256 & 0x7FFF) << 16;
    CHECK(tile_pass(r, ~0ull) == TilePass::Later);
    r[PA_SC_WINDOW_OFFSET] = 0, r[PA_CL_VPORT_YSCALE] = f(-360), r[PA_CL_VPORT_YOFFSET] = f(360);

    const Transform t = draw_transform(r, 1280, 720, 1);        // the clip space corner comes half a pixel inside, as D3D 9 wants
    CHECK(std::fabs(-t.scale[0] + t.offset[0] - (-1 + 1.0f / 1280)) < 1e-6f && std::fabs(t.scale[1] + t.offset[1] - (1 - 1.0f / 720)) < 1e-6f);
    CHECK(t.z_near == 0 && t.z_far == 1 && t.scale[2] == 1);
    r[PA_CL_VTE_CNTL] = 0x700;                                  // pixels
    const Transform p = draw_transform(r, 1280, 720, 1);
    CHECK(std::fabs(640 * p.scale[0] + p.offset[0] - 1.0f / 1280) < 1e-6f && std::fabs(360 * p.scale[1] + p.offset[1] + 1.0f / 720) < 1e-6f);

    r[RB_DEPTHCONTROL] = 0x700 | 3 << 4 | 4;                    // z off: nothing left of the z function
    CHECK_EQUAL(depth_stencil(r).control, 0x770u);
    CHECK(!uses_depth(r) && !writes_depth(r));
    r[RB_DEPTHCONTROL] = 2 | 4 | 3 << 4;
    CHECK_EQUAL(depth_stencil(r).control, 0x736u), CHECK(writes_depth(r));
    r[RB_BLENDCONTROL0] = 0x47064706;                           // max
    CHECK_EQUAL(blend_control(r, 0), 0x07060706u);              // bits outside the fields fall away

    // Resolves: the third tile of the scene, and the right half of a scene in two.
    r[PA_SC_WINDOW_OFFSET] = (uint32_t)(-512 & 0x7FFF) << 16;
    r[PA_SC_WINDOW_SCISSOR_TL] = 1u << 31, r[PA_SC_WINDOW_SCISSOR_BR] = 1280 | 256 << 16;
    r[RB_COPY_DEST_PITCH] = 1280 | 208 << 16, r[RB_COPY_CONTROL] = 0x00100360, r[RB_COPY_DEST_INFO] = 2 | TF_8_8_8_8 << 7, r[RB_COPY_DEST_BASE] = 0x01000000 + 1280 * 512 * 4;
    const float third[6] = {-0.5f, 511.5f, 1279.5f, 511.5f, 1279.5f, 719.5f};
    ResolveInfo i = resolve_info(r, third);
    CHECK((i.rect == Rect{0, 0, 1280, 208})), CHECK_EQUAL(i.to_y, 0), CHECK(i.clears_colour && i.clears_depth && i.copies), CHECK_EQUAL(i.samples, 6);
    r[PA_SC_WINDOW_OFFSET] = (uint32_t)(-640 & 0x7FFF);
    r[RB_SURFACE_INFO] = 640 | 1 << 16, r[PA_SC_WINDOW_SCISSOR_BR] = 640 | 720 << 16, r[RB_COPY_DEST_BASE] = 0x01000000 + 20 * 4096;
    const float right[6] = {639.5f, -0.5f, 1279.5f, -0.5f, 1279.5f, 719.5f};
    i = resolve_info(r, right);
    CHECK((i.rect == Rect{0, 0, 640, 720})), CHECK_EQUAL(i.to_x, 0);
}

static void index_lists()
{
    auto guest16 = [](std::vector<uint16_t> v) { for (uint16_t &x : v) x = __builtin_bswap16(x); return v; };
    auto run = [&](uint32_t primitive, const std::vector<uint16_t> &v, bool restart, uint32_t restart_index, IndexResult &r) {
        const std::vector<uint16_t> g = guest16(v);
        IndexSource s{(const uint8_t *)g.data(), false, 1, (uint32_t)g.size(), restart, restart_index};
        std::vector<uint32_t> out(index_bytes(primitive, s.count) / 4 + 4, 0xDEADBEEF);
        r = convert_indices(primitive, s, out.data());
        CHECK(out.back() == 0xDEADBEEF);
        std::vector<uint32_t> list;
        for (uint32_t i = 0; i < r.count; i++) list.push_back(r.wide ? out[i] : ((uint16_t *)out.data())[i]);
        return list;
    };
    using L = std::vector<uint32_t>;
    IndexResult r;
    CHECK((run(QUAD_LIST, {5, 6, 7, 8, 9}, false, 0, r) == L{5, 6, 7, 5, 7, 8})), CHECK_EQUAL(r.lowest, 5u), CHECK_EQUAL(r.highest, 8u);
    CHECK((run(QUAD_STRIP, {0, 1, 2, 3, 4, 5}, false, 0, r) == L{0, 1, 3, 0, 3, 2, 2, 3, 5, 2, 5, 4}));
    CHECK((run(TRIANGLE_FAN, {0, 1, 2, 3}, false, 0, r) == L{0, 1, 2, 0, 2, 3}));
    CHECK((run(LINE_LOOP, {0, 1, 2}, false, 0, r) == L{0, 1, 1, 2, 2, 0}));
    CHECK((run(TRIANGLE_STRIP, {0, 1, 2, 7, 3, 4, 5}, true, 7, r) == L{0, 1, 2, ~0u, 3, 4, 5})), CHECK(r.wide), CHECK_EQUAL(r.highest, 5u);
    CHECK((run(TRIANGLE_STRIP, {0, 1, 2, 0xFFFF, 3, 4, 5, 6, 7, 8}, true, 0xFFFF, r) == L{0, 1, 2, 0xFFFF, 3, 4, 5, 6, 7, 8})), CHECK(!r.wide), CHECK_EQUAL(r.highest, 8u);
    CHECK((run(TRIANGLE_STRIP, {0, 1, 0xFFFF}, false, 0, r) == L{0, 1, 0xFFFF})), CHECK(r.wide), CHECK_EQUAL(r.highest, 0xFFFFu);
    CHECK((run(TRIANGLE_LIST, {0, 1, 2, 9, 3, 4, 5}, true, 9, r) == L{0, 1, 2, 3, 4, 5}));
    std::vector<uint16_t> many;
    for (uint16_t i = 0; i < 100; i++) many.push_back((uint16_t)(1000 - i * 3));
    run(TRIANGLE_LIST, many, false, 0, r);
    CHECK_EQUAL(r.lowest, 703u), CHECK_EQUAL(r.highest, 1000u);
    r = convert_indices(TRIANGLE_STRIP, {nullptr, false, 0, 4, false, 0}, nullptr);
    CHECK(r.direct && r.count == 4 && r.highest == 3);
}

// ---- the ring ----------------------------------------------------------------------------------------------------------------
constexpr uint32_t RING = 0x00100000, LIST = 0x00200000, DATA = 0x00300000;
static uint32_t ring_at;
static void ring(std::initializer_list<uint32_t> v)
{
    for (uint32_t x : v) *(be32 *)physical(RING + ring_at * 4) = x, ring_at = (ring_at + 1) % 1024;
}
static void kick() { gpu_mmio_write(0x7FC80000 + CP_RB_WPTR * 4, ring_at); }
template <typename Test> static bool soon(Test test)
{
    for (int i = 0; i < 2000; i++) { if (test()) return true; usleep(1000); }
    return false;
}
static uint32_t data(uint32_t n) { return __builtin_bswap32(__atomic_load_n((uint32_t *)physical(DATA + n * 4), __ATOMIC_ACQUIRE)); }

static void command_stream()
{
    std::string error;
    CHECK(gpu_init(nullptr, "", error));
    gpu_set_read_pointer_writeback(DATA + 0x1000, 6);
    gpu_set_ring(RING, 4096);
    int swaps_seen = 0;
    gpu_set_swap_listener([&] { swaps_seen++; });
    auto &r = state().r;

    // Registers by all three ways, an endian-swapped store, a nested list, a zero dword and filler in between.
    *(be32 *)physical(LIST) = packet3(PM4_SET_CONSTANT, 3), *(be32 *)physical(LIST + 4) = 4 << 16 | 0x105;
    *(be32 *)physical(LIST + 8) = 11, *(be32 *)physical(LIST + 12) = 12;
    ring({packet0(0x2200, 2), 1, 2, 0, PACKET2, 1u << 30 | 0x205 << 11 | 0x204, 7, 8});
    ring({packet3(PM4_INDIRECT_BUFFER, 2), LIST, 4});
    ring({packet3(PM4_SET_CONSTANT, 5), 0 << 16 | 1020, f(1), f(2), f(3), f(4)});
    ring({packet0(0x1F00, 1), 0x31, packet3(PM4_REG_RMW, 3), 0x1F00, 0xF0, 0x05});
    ring({packet3(PM4_MEM_WRITE, 3), DATA | 2, 0x11223344, 0x55667788});
    ring({packet3(PM4_EVENT_WRITE_SHD, 3), 22, (DATA + 8) | 2, 0xCAFE});
    kick();
    CHECK(soon([] { return data(2) == 0xCAFE; }));
    CHECK_EQUAL(data(0), 0x11223344u), CHECK_EQUAL(data(1), 0x55667788u);
    CHECK_EQUAL(r[0x1F00], 0x35u), CHECK_EQUAL(r[0x2200], 1u), CHECK_EQUAL(r[0x2201], 2u), CHECK_EQUAL(r[0x2105], 11u), CHECK_EQUAL(r[0x2106], 12u);
    CHECK(as_float(r[ALU_CONSTANTS + 1023]) == 4);
    CHECK(soon([] { return data(0x400) == ring_at; }));         // read pointer

    // The same ring set again (a game that makes its device twice): read from the start.
    gpu_set_ring(RING, 4096);
    ring_at = 0;
    ring({packet3(PM4_MEM_WRITE, 2), (DATA + 24) | 2, 0xBEEF});
    kick();
    CHECK(soon([] { return data(6) == 0xBEEF; }));

    // Predicates: a packet runs when mask and select meet.
    ring({packet3(PM4_SET_BIN_MASK, 2), 0, 1, packet3(PM4_SET_BIN_SELECT, 2), 0, 2});
    ring({packet3(PM4_MEM_WRITE, 2) | 1, (DATA + 12) | 2, 1, packet3(PM4_SET_BIN_SELECT_LO, 1), 3, packet3(PM4_MEM_WRITE, 2) | 1, (DATA + 16) | 2, 1});
    ring({packet3(PM4_SET_BIN_SELECT, 2), ~0u, ~0u, packet3(PM4_SET_BIN_MASK, 2), ~0u, ~0u});
    // A wait that the CPU ends, and the cache flush that must never hold.
    ring({packet0(COHER_STATUS_HOST, 1), 0x80000000, packet3(PM4_WAIT_REG_MEM, 5), 3, COHER_STATUS_HOST, 0, 0x80000000, 1});
    ring({packet3(PM4_WAIT_REG_MEM, 5), 0x13, (DATA + 0x100) | 2, 77, ~0u, 1, packet3(PM4_MEM_WRITE, 2), (DATA + 20) | 2, 1});
    ring({packet3(PM4_INTERRUPT, 1), 1 << 4});
    kick();
    usleep(20000);
    CHECK_EQUAL(data(3), 0u), CHECK_EQUAL(data(4), 1u), CHECK_EQUAL(data(5), 0u);
    gpu_set_interrupt_callback(0x82000000, 5);
    *(be32 *)physical(DATA + 0x100) = 77;
    CHECK(soon([] { return data(5) == 1; }));
    CHECK(soon([] { return calls[1] == 1; })), CHECK_EQUAL(processor_seen.load(), 4);

    // Many laps around the ring, packets across its end, a swap in the middle.
    for (uint32_t i = 1; i <= 2000; i++)
    {
        ring({packet3(PM4_SET_CONSTANT, 6), 0, i, i, i, i, i});
        ring({packet3(PM4_EVENT_WRITE_SHD, 3), 22, (DATA + 24) | 2, i});
        if (i == 1000)
        {
            uint32_t slot[64];
            const uint32_t fetch[6] = {0x80000002, 0xA1000000 | TF_8_8_8_8, 0, 0, 0, 0};
            gpu_write_swap_packet(slot, 0x01000000, fetch, 1280, 720);
            for (uint32_t v : slot) ring({__builtin_bswap32(v)});
        }
        kick();
        if (i % 50 == 0) CHECK(soon([&] { return data(6) == i; }));
    }
    CHECK_EQUAL(swaps_seen, 1), CHECK_EQUAL(r[FETCH_CONSTANTS + 1], 0x01000000u | TF_8_8_8_8);

    // Scratch registers write through; unknown packets are stepped over.
    ring({packet0(SCRATCH_UMSK, 2), 2, DATA + 0x200, packet0(SCRATCH_REG0 + 1, 1), 99, packet3((Opcode)0x7E, 2), 1, 2, packet3(PM4_MEM_WRITE, 2), (DATA + 28) | 2, 5});
    kick();
    CHECK(soon([] { return data(7) == 5; })), CHECK_EQUAL(data(0x81), 99u);

    const uint64_t before = gpu_vblank_count();
    gpu_start_vblank();
    const uint64_t t0 = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    for (int i = 0; i < 30; i++) gpu_wait_vblank(gpu_vblank_count() + 1);
    const double ms = (double)(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - t0) / 1e6;
    CHECK(gpu_vblank_count() >= before + 30 && ms > 480 && ms < 530);
    CHECK(calls[0] >= 29);
    gpu_shutdown();
}

// Direct3D fills in the vertex fetches of a copy, sorts them and cuts exports; both ways have to meet.
void disc_shaders()
{
    using namespace assembler;
    const std::vector<uint32_t> whole = program({exec({VertexFetch{}, VertexFetch{}, export_(62, r(1)), export_(0, r(2))}, true)});
    gpu::DiscShader disc;
    disc.code = whole;
    const size_t at = 3;                                                    // the first instruction
    auto place = [&](std::vector<uint32_t> &c, int slot, uint32_t dest, uint32_t swizzle, uint32_t offset) {
        uint32_t *w = &c[at + (size_t)slot * 3];
        w[0] = dest << 12 | 1u << 19, w[1] = swizzle, w[2] = offset << 8;
    };
    place(disc.code, 0, 2, 0x688, 0), place(disc.code, 1, 1, 0x688, 0);
    disc.inputs = {{1, 5, 0}, {2, 0, 0}};
    // position: three floats at 0; texture coordinates: two 16-bit parts at 12
    const std::vector<gpu::VertexElement> layout = {{0, 0, 0x2A23B9, 0, 0}, {0, 12, 0x2C2359, 5, 0}};
    const std::vector<uint32_t> ahead = gpu::with_layout(disc, layout);
    CHECK(!ahead.empty() && gpu::with_layout(disc, {layout[0]}).empty());

    std::vector<uint32_t> given = ahead;                                    // as the GPU gets it: position first, then a mini fetch
    CHECK((given[at] >> 12 & 63) == 1 && (given[at + 3] >> 12 & 63) == 2);
    given[at + 2] |= 4, given[at + 4] |= 1u << 30, given[at + 3] &= ~0x07F80000u;
    const std::vector<uint32_t> given_open = given;
    given[at + 9] = 0xC8000000, given[at + 10] = 0, given[at + 11] = 0x02000000;    // the second export is cut
    const std::vector<uint32_t> normal = gpu::normal_form(given);
    const std::vector<gpu::DiscShader> originals = {disc};
    const gpu::DiscShader *o = gpu::find_original(normal, originals);
    CHECK(o && gpu::restored(normal, *o) == ahead);
    gpu::DiscShader other = disc;
    other.code[at + 6] ^= 1;                                                // another arithmetic instruction
    CHECK(!gpu::find_original(normal, {other}));
    CHECK(gpu::normal_form(ahead) == ahead);
    // What no instruction uses says nothing: compilers leave anything there, and a game keeps one of two shaders that differ only so.
    std::vector<uint32_t> twins[2] = {ahead, ahead};
    twins[0].insert(twins[0].end(), {0, 0x12345678, 0x9ABCDEF0}), twins[1].insert(twins[1].end(), {7, 8, 9});
    CHECK(gpu::without_rest(twins[0]) == gpu::without_rest(twins[1])), CHECK(gpu::without_rest(ahead) == ahead);

    // An element the layout lacks, when asked for: Direct3D fetches a constant 0 at offset 0 (what the shader masks stays masked).
    disc.code[at + 1] = 0xFC8;
    const std::vector<uint32_t> filled = gpu::with_layout(disc, {layout[0]}, true);
    CHECK(filled.size() == disc.code.size() && gpu::normal_form(filled) == filled);
    int zero = -1;
    for (int i = 0; !filled.empty() && i < 2; i++) if ((filled[at + (size_t)i * 3] >> 12 & 63) == 2) zero = i;
    CHECK(zero >= 0 && filled[at + (size_t)zero * 3 + 1] == 0x60FE4 && filled[at + (size_t)zero * 3 + 2] == 0);

    // The open form: the same code from the disc alone and from every layout; what differs is in the rows.
    disc.code[at + 1] = 0x688;
    const std::vector<gpu::VertexElement> turned = {{0, 8, 0x2A23B9, 0, 0}, {1, 0, 0x2C23A5, 5, 0}};     // position last, two whole floats from another stream
    std::vector<gpu::FetchRow> first, second, third;
    const std::vector<uint32_t> open = gpu::open_form(disc);
    CHECK(!open.empty() && open == gpu::open_form(ahead, first) && open == gpu::open_form(gpu::with_layout(disc, turned), second) && open == gpu::open_form(given_open, third));
    CHECK(first.size() == 2 && second.size() == 2 && !memcmp(first.data(), third.data(), 2 * sizeof(gpu::FetchRow)));
    CHECK(first[0].stream == 95 && first[0].offset == 0 && first[0].words == 3 && first[1].offset == 3 && first[1].words == 1);      // by register: 1 is the position
    CHECK(second[0].stream == 95 && second[0].offset == 2 && second[1].stream == 94 && second[1].offset == 0 && second[1].words == 2);
    disc.code[at + 1] = 0xFC8;

    // Two fetches that both overwrite the index: the second takes the address of the first, as a mini fetch.
    gpu::DiscShader both;
    both.code = whole;
    place(both.code, 0, 0, 0xFC8, 0), place(both.code, 1, 0, 0x23F, 0);
    both.inputs = {{1, 0, 0}, {2, 5, 0}};
    const std::vector<gpu::VertexElement> pairs = {{0, 0, 0x2C23A5, 0, 0}, {0, 8, 0x2C23A5, 5, 0}};
    const std::vector<uint32_t> latched = gpu::with_layout(both, pairs);
    CHECK(latched.size() == both.code.size() && !(latched[at + 1] >> 30 & 1) && (latched[at + 4] >> 30 & 1) && gpu::normal_form(latched) == latched);
    std::vector<uint32_t> drawn = latched;
    drawn[at + 2] |= 4, drawn[at + 3] &= ~0x07F80000u;                      // as the GPU gets it
    const std::vector<uint32_t> as_normal = gpu::normal_form(drawn);
    const std::vector<gpu::DiscShader> one = {both};
    const gpu::DiscShader *from = gpu::find_original(as_normal, one);
    CHECK(from && gpu::restored(as_normal, *from) == latched);
    drawn = latched, drawn[at + 4] &= ~(1u << 30), drawn[at + 3] ^= 1u << 25;  // from two streams: no such form, left as it is
    CHECK(gpu::normal_form(drawn) == drawn);

    // Neighbouring blocks that always run are sorted as one, also with a jump behind them; not where a jump lands between them.
    for (const bool between : {false, true})
    {
        const auto fetch = [](int dest, int offset) { return VertexFetch{.dest = dest, .offset = offset}; };
        const std::vector<uint32_t> blocks = program({exec({fetch(1, 4), fetch(2, 8)}), exec({fetch(3, 0), export_(62, r(1))}), jump_bool(between ? 1 : 4, 0, true), exec({export_(0, r(2))}), exec({export_(1, r(3))}, true)});
        const size_t units = 3 * 3;                                         // five control instructions are three units
        const std::vector<uint32_t> sorted = gpu::normal_form(blocks);
        CHECK_EQUAL(sorted[units] >> 12 & 63, between ? 1u : 3u);
        CHECK(gpu::normal_form(sorted) == sorted);
    }

    // What Direct3D does when a pixel shader reads another set than the vertex shader writes: other places, the rest cut.
    {
        gpu::DiscShader v, p;
        v.code = program({exec({VertexFetch{}, export_(62, r(1)), export_(0, r(2)), export_(1, r(3))}, true)});
        v.links = {{5, 0, 0, {3}}, {10, 0, 1, {4}}}, p.pixel = true, p.links = {{5, 0, 0}, {10, 0, 1}};
        CHECK(gpu::linked(v, p) == v);
        p.links = {{5, 0, 0}};
        CHECK(gpu::linked(v, p) == v);                                      // cut by Direct3D, but in its place: the original does
        p.links = {{10, 0, 0}};
        const gpu::DiscShader l = gpu::linked(v, p);
        const std::vector<uint32_t> wanted = program({exec({VertexFetch{}, export_(62, r(1)), export_(0, r(2)), export_(0, r(3))}, true)});
        CHECK(l.code.size() == wanted.size() && std::equal(l.code.begin() + 12, l.code.end(), wanted.begin() + 12) && l.code[9] == 0xC8000000 && l.links.size() == 1);
        p.links = {{5, 1, 0}};
        CHECK(gpu::linked(v, p).code.empty());                              // nobody writes it
    }

    std::vector<uint8_t> file(64, 0);
    std::string error;
    CHECK(gpu::read_effect(file.data(), file.size(), error).empty() && !error.empty());
    CHECK(gpu::find_containers(file.data(), file.size()).empty());

    // Containers of both generations. The later one has its shader header one word on, and literals before the code.
    const uint32_t bytes = (uint32_t)whole.size() * 4;
    auto container = [&](bool later, uint32_t inputs) {
        const uint32_t at = later ? 36 : 24, first = at + (later ? 40 : 44), head = first + inputs * 4, literals = later ? 64 : 0;
        std::vector<uint32_t> w(head / 4 + literals / 4, 0);
        w[0] = later ? 0x102A1101 : 0x102A0E01, w[1] = head, w[2] = literals + bytes, w[later ? 6 : 5] = at;
        if (later) w[at / 4] = literals, w[at / 4 + 1] = bytes;
        w[at / 4 + 7] = inputs;
        for (uint32_t i = 0; i < inputs; i++) w[first / 4 + i] = 0x300000 | i % 2 << 16 | 5 << 12 | (1 + i);
        w.insert(w.end(), whole.begin(), whole.end());
        for (uint32_t &v : w) v = __builtin_bswap32(v);
        const uint8_t *p = (const uint8_t *)w.data();
        return std::vector<uint8_t>(p, p + w.size() * 4);
    };
    for (const bool later : {false, true})
    {
        gpu::DiscShader s;
        std::vector<uint8_t> c = container(later, 17);                      // the most seen on a disc
        CHECK(gpu::read_container(c.data(), c.size(), s) && !s.pixel && s.code == whole && s.inputs.size() == 17);
        CHECK(s.inputs.size() == 17 && s.inputs[1].unit == 2 && s.inputs[1].usage == 5 && s.inputs[1].index == 1);
        CHECK(!gpu::read_container(c.data(), c.size() - 4, s));             // cut off
        CHECK_EQUAL(gpu::find_containers(c.data(), c.size()).size(), 1u);
        c = container(later, 33);
        CHECK(!gpu::read_container(c.data(), c.size(), s));
    }
    // A pixel shader that gets its place on the screen in register 3.
    {
        std::vector<uint8_t> c = container(true, 0);
        gpu::DiscShader s;
        const auto put_word = [&](size_t at, uint32_t v) { v = __builtin_bswap32(v), memcpy(&c[at], &v, 4); };
        put_word(0, 0x102A1100), put_word(36 + 8, 0x10000400), put_word(36 + 12, 0x30A);
        CHECK(gpu::read_container(c.data(), c.size(), s) && s.pixel && s.generated == -1);
        put_word(36 + 8, 0x10040400);
        CHECK(gpu::read_container(c.data(), c.size(), s) && s.pixel && s.generated == 3 && s.links.empty());
        c = container(true, 4);                                             // room for: one input, two outputs, the second in two exports
        put_word(36 + 20, 0x42), put_word(36 + 28, 1), put_word(36 + 32, 3);
        put_word(36 + 44, 0x3050), put_word(36 + 48, 0x1F1A0), put_word(36 + 52, 0x1003), put_word(36 + 56, 4), put_word(36 + 60, 0x1005);
        CHECK(gpu::read_container(c.data(), c.size(), s) && s.links.size() == 2 && s.links[0].usage == 5 && s.links[0].units == std::vector<uint32_t>{3});
        CHECK(s.links.size() == 2 && s.links[1].usage == 10 && s.links[1].place == 1 && s.links[1].units == std::vector<uint32_t>({4, 5}));
    }
    // Two shaders in one container: the second header stands behind the first one, its code behind the first code.
    std::vector<uint8_t> two = container(true, 1);
    {
        std::vector<uint32_t> w(two.size() / 4);
        memcpy(w.data(), two.data(), two.size());
        for (uint32_t &v : w) v = __builtin_bswap32(v);
        const uint32_t head = w[1], code = w[2];
        std::vector<uint32_t> second(w.begin() + 9, w.begin() + 20);        // the header and its one input
        second[0] = code, second[10] = 0x305002;
        w.insert(w.begin() + head / 4, second.begin(), second.end());
        w.insert(w.end(), whole.begin(), whole.end());
        w[0] |= 0x20, w[1] = head + 44, w[2] = code + bytes, w[8] = head;
        for (uint32_t &v : w) v = __builtin_bswap32(v);
        two.assign((const uint8_t *)w.data(), (const uint8_t *)(w.data() + w.size()));
        gpu::DiscShader s;
        CHECK(gpu::read_container(two.data(), two.size(), s) && s.code == whole && s.inputs.size() == 1 && s.inputs[0].unit == 1);
        CHECK(gpu::read_container(two.data(), two.size(), s, true) && s.code == whole && s.inputs.size() == 1 && s.inputs[0].unit == 2);
        CHECK_EQUAL(gpu::find_containers(two.data(), two.size()).size(), 2u);
        const std::vector<uint8_t> one = container(true, 1);
        CHECK(!gpu::read_container(one.data(), one.size(), s, true));
    }
    std::vector<uint8_t> beyond = container(true, 1);
    beyond[36 + 3] = 0xFC;                                                  // code said to start past the end
    gpu::DiscShader s;
    CHECK(!gpu::read_container(beyond.data(), beyond.size(), s));

    // An effect file of either generation of the compiler: one technique, one pass, a vertex shader with two inputs, no pixel shader.
    for (const bool later : {false, true})
    {
        file.assign(0x700, 0);
        auto put = [&](size_t to, std::initializer_list<uint32_t> words) {
            for (uint32_t v : words) v = __builtin_bswap32(v), memcpy(&file[to], &v, 4), to += 4;
        };
        put(0, {later ? 0xA3D70141u : 0xA3D70101u}), put(0x20C, {0x300}), put(0x218, {1});
        put(12 + 0x300, {0x310}), put(12 + 0x310, {0x400, 1, 1});               // the technique: its name, number of passes
        put(12 + 0x310 + (later ? 16 : 12), {0x340});
        put(12 + 0x340, {later ? 0xFFFFFFFFu : 0x410u, 0, 0x380});              // the pass: its name (or none), its block
        put(0x380 + 0x54, {0x500, 0x420});                                      // vertex, pixel: {0, size, container} each
        memcpy(&file[12 + 0x400], "wall", 5), memcpy(&file[12 + 0x410], "p0", 3);
        const size_t shader = 12 + 0x500 + 8, part = 0x40, head = 0x80;
        put(shader - 4, {uint32_t(0x100)});
        put(shader, {later ? 0x102A1101u : 0x102A0E01u, (uint32_t)head, 24}), put(shader + (later ? 24 : 20), {(uint32_t)part});
        if (later) put(shader + part, {0, 24});                                 // where the code begins, its size
        put(shader + part + 28, {2}), put(shader + part + (later ? 40 : 44), {0x100003, 0x315004});
        put(shader + head, {1, 2, 3, 4, 5, 6});
        const std::vector<gpu::EffectPass> passes = gpu::read_effect(file.data(), file.size(), error);
        CHECK_EQUAL(passes.size(), 1u);
        if (passes.size() != 1) continue;
        const gpu::EffectPass &e = passes[0];
        CHECK(e.technique == "wall" && e.pixel.code.empty() && e.vertex.code == (std::vector<uint32_t>{1, 2, 3, 4, 5, 6}));
        CHECK(e.vertex.inputs.size() == 2 && e.vertex.inputs[0].unit == 3 && e.vertex.inputs[1].unit == 4);
        CHECK(e.vertex.inputs.size() == 2 && e.vertex.inputs[1].usage == 5 && e.vertex.inputs[1].index == 1);
        CHECK_EQUAL(gpu::find_containers(file.data(), file.size()).size(), 1u);
    }
}

int main()
{
    std::string error;
    if (!memory_init(error)) return printf("%s\n", error.c_str()), 2;
    tiling(), layouts(), untile(), depth_packing(), draw_states(), index_lists(), command_stream(), disc_shaders();
    printf("gpu unit test: %s\n", failures ? "FAILED" : "ok");
    return failures != 0;
}
