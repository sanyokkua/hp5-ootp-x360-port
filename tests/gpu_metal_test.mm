// SPDX-License-Identifier: MIT
// Draws through made-up command streams and compares the pixels in guest memory. Built twice: with hand-written shaders in
// place of the translator (the first microcode dword names one of them), and with REAL_TRANSLATOR, where the same shaders
// are microcode.
#include "gpu_support.h"
#include "../engine/x360/gpu/capture.h"
#include "../engine/x360/gpu/command_processor.h"
#include "../engine/x360/gpu/debug.h"
#include "../engine/x360/gpu/draw_state.h"
#include "../engine/x360/gpu/edram.h"
#include "../engine/x360/gpu/shader_msl.h"
#include "../engine/x360/gpu/archive_folder.h"
#include "../engine/x360/gpu/prepared.h"
#include "../engine/x360/gpu/texture_layout.h"
#ifdef REAL_TRANSLATOR
#include "ucode_assembler.h"
#endif
#import <Metal/Metal.h>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <unistd.h>
#include <vector>

using namespace gpu;
void install_fault_handler();
extern std::vector<std::string> log_lines;

// ---- the stand-in for the translator -----------------------------------------------------------------------------------------
enum : uint32_t { VS = 0x11, VS_TEXTURE = 0x12, VS_TWO = 0x13, PS_CONSTANT = 0x21, PS_TEXTURE = 0x22, PS_COLOUR = 0x23, PS_TWO = 0x24, PS_DEPTH = 0x25 };

#ifdef REAL_TRANSLATOR
static std::vector<uint32_t> microcode(uint32_t name)
{
    using namespace assembler;
    switch (name)
    {
    case VS:
        return program({exec({VertexFetch{.dest = 1, .stride = 8}, VertexFetch{.dest = 2, .stride = 8, .offset = 4}, export_(62, r(1)), export_(0, r(2))}, true)});
    case VS_TEXTURE:
        return program({exec({VertexFetch{.dest = 1, .stride = 8}, VertexFetch{.dest = 2, .stride = 8, .offset = 4}, TextureFetch{.dest = 2, .source = 2, .texture = 1},
                              export_(62, r(1)), export_(0, r(2))}, true)});
    case VS_TWO:
        return program({exec({VertexFetch{.dest = 1, .stride = 8}, VertexFetch{.dest = 2, .stream = 1, .stride = 8}, export_(62, r(1)), export_(0, r(2))}, true)});
    case PS_CONSTANT: return program({exec({export_(0, c(0))}, true)});
    case PS_TEXTURE: return program({exec({TextureFetch{.dest = 0, .source = 0, .texture = 1}, export_(0, r(0))}, true)});
    case PS_TWO: return program({exec({export_(0, c(0)), export_(1, c(1))}, true)});
    case PS_DEPTH: return program({exec({export_(0, c(0)), export_(1, c(1)), export_(61, c(0, "xxxx"), "x")}, true)});
    default: return program({exec({export_(0, r(0))}, true)});
    }
}
#else
static std::vector<uint32_t> microcode(uint32_t name) { return {name}; }

ShaderInfo shader_analyse(const uint32_t *code, size_t, bool pixel)
{
    ShaderInfo i;
    i.pixel = pixel, i.valid = true, i.interpolators = 1;
    if (!pixel) i.streams = {{0, 8}};
    if (code[0] == VS_TWO) i.streams.push_back({1, 8});
    else i.colour_exports = code[0] == PS_TWO || code[0] == PS_DEPTH ? 3 : 1, i.exports_depth = code[0] == PS_DEPTH;
    if (code[0] == PS_CONSTANT || code[0] == PS_TWO) i.constants_used[0] = 3, i.interpolators = 0;
    if (code[0] == PS_TEXTURE || code[0] == VS_TEXTURE) i.textures = {{1, 1, 0, 0, 0, 0, 0}};
    return i;
}
const char *shader_common_source()
{
    return
#include "../engine/x360/gpu/shader_common.metal.inc"
        ;
}
std::string shader_to_msl(const uint32_t *code, size_t, const ShaderInfo &info, const ShaderVariant &v)
{
    const std::string passes = v.interpolators & 1 ? "1" : "0";
    std::string s = "#define PASSES " + passes + "\n#define RECTANGLE " + (v.rectangle ? "1" : "0") + "\n#define ALPHA_TEST " + (v.alpha_test ? "1" : "0") + R"(
#if PASSES
#define FIELD float4 i0 [[user(i0)]];
#else
#define FIELD
#endif
)";
    if (!info.pixel) return s + "#define TEXTURED " + (code[0] == VS_TEXTURE ? "1" : "0") + "\n#define COLOURS " + (code[0] == VS_TWO ? "1" : "0") + R"(
struct Out { float4 position [[position, invariant]]; FIELD };
struct One { float4 position, i0; };
static One fetch(uint n, const device uint *indices, constant XeDraw &draw, const device uint *memory, const device uint *copies, constant XeVertexFetch *streams)
{
    int at = int(xe_index(xe_guest_vertex(n, draw), indices, draw)) * 8;
#if COLOURS
    return {xe_position(as_type<float4>(xe_words<4>(memory, copies, streams[0], at)), draw), as_type<float4>(xe_words<4>(memory, copies, streams[1], at))};
#endif
    return {xe_position(as_type<float4>(xe_words<4>(memory, copies, streams[0], at)), draw), as_type<float4>(xe_words<4>(memory, copies, streams[0], at + 4))};
}
vertex Out xe_vertex(uint id [[vertex_id]], constant XeDraw &draw [[buffer(2)]], const device uint *memory [[buffer(3)]], const device uint *copies [[buffer(4)]],
                     constant XeVertexFetch *streams [[buffer(5)]], constant XeTexture *textures [[buffer(6)]], const device uint *indices [[buffer(7)]])
{
    Out o;
#if RECTANGLE
    One v[3];
    for (uint i = 0; i < 3; i++) v[i] = fetch(id / 6 * 3 + i, indices, draw, memory, copies, streams);
    uint c = xe_rectangle_corner(v[0].position, v[1].position, v[2].position, draw), corner = id % 6;
    One a = v[c], b = v[(c + 1) % 3], d = v[(c + 2) % 3], m = {b.position + d.position - a.position, b.i0 + d.i0 - a.i0};
    One r = corner == 0 ? a : corner == 1 || corner == 3 ? b : corner == 2 || corner == 5 ? d : m;
#else
    One r = fetch(id, indices, draw, memory, copies, streams);
#endif
    o.position = r.position;
#if PASSES
    o.i0 = r.i0;
#if TEXTURED
    o.i0 = xe_sample_2d(textures[1], 0, r.i0.xy, level(0));
#endif
#endif
    return o;
}
)";
    s += "struct In { float4 position [[position]]; FIELD };\n";
    if (code[0] == PS_TWO)
        return s + "struct Two { float4 a [[color(0)]]; float4 b [[color(1)]]; };\nfragment Two xe_pixel(In in [[stage_in]], constant float4 *constants [[buffer(0)]]) { return {constants[0], constants[1]}; }\n";
    const char *value = code[0] == PS_CONSTANT ? "constants[0]" : code[0] == PS_TEXTURE ? "xe_sample_2d(textures[1], 0, in.i0.xy, level(in.i0.z))" : "in.i0";
    return s + "fragment float4 xe_pixel(In in [[stage_in]], constant float4 *constants [[buffer(0)]], constant XeDraw &draw [[buffer(2)]], constant XeTexture *textures [[buffer(6)]])\n{\n    float4 c = " +
           value + ";\n#if ALPHA_TEST\n    if (!xe_alpha_passes(c.a, draw)) discard_fragment();\n#endif\n    return c;\n}\n";
}
#endif

// ---- the command processor's thread: the test's own thread plays the game ------------------------------------------------------
static std::atomic<const std::function<void()> *> job;
static std::atomic<bool> leaving;
static std::thread worker;
static void on_gpu(const std::function<void()> &f)
{
    job = &f;
    while (job.load()) __builtin_arm_yield();
}
static void work()
{
    while (!leaving)
    {
        if (const auto *f = job.load()) { @autoreleasepool { (*f)(); } job = nullptr; }
        else renderer::check_requests();
    }
}
static void finish() { on_gpu(renderer::finish); }
static void forget_all() { on_gpu(renderer::forget_all); }
static bool start(id<MTLDevice> device, const std::string &cache_dir = "")
{
    std::string error;
    bool good = false;
    on_gpu([&] { good = start_without_ring((__bridge void *)device, error, cache_dir); });
    if (!good) printf("%s\n", error.c_str());
    return good;
}

// ---- command streams -----------------------------------------------------------------------------------------------------------
constexpr uint32_t VERTICES = 0x01000000, RECTANGLE = 0x01010000, INDICES = 0x01020000, FENCE = 0x01040000, REPORT = 0x01030000, TARGET = 0x02000000, TARGET2 = 0x03000000, TEXTURE = 0x04000000;
static uint32_t f(float v) { return std::bit_cast<uint32_t>(v); }

struct Commands
{
    std::vector<uint32_t> d;
    Commands &reg(uint32_t r, std::initializer_list<uint32_t> v) { d.push_back(packet0(r, (uint32_t)v.size())), d.insert(d.end(), v); return *this; }
    Commands &packet(Opcode o, std::initializer_list<uint32_t> v) { d.push_back(packet3(o, (uint32_t)v.size())), d.insert(d.end(), v); return *this; }
    Commands &shaders(uint32_t pixel, uint32_t vertex = VS)
    {
        for (uint32_t stage = 0; stage < 2; stage++)
        {
            const std::vector<uint32_t> code = microcode(stage ? pixel : vertex);
            d.insert(d.end(), {packet3(PM4_IM_LOAD_IMMEDIATE, 2 + (uint32_t)code.size()), stage, (uint32_t)code.size()});
            d.insert(d.end(), code.begin(), code.end());
        }
        return *this;
    }
    Commands &constant(uint32_t n, float x, float y, float z, float w) { return reg(ALU_CONSTANTS + (256 + n) * 4, {f(x), f(y), f(z), f(w)}); }
    Commands &draw(uint32_t primitive, uint32_t count) { return packet(PM4_DRAW_INDX_2, {primitive | 2 << 6 | count << 16}); }
    // With a fence at the end: only after one may the game write over what the commands read.
    void run() { packet(PM4_EVENT_WRITE_SHD, {22, FENCE | 2, 1}); on_gpu([this] { execute(d.data(), (uint32_t)d.size()); }); d.clear(); }
};

struct Vertex { float x, y, z, w, i[4]; };
static void write_floats(uint32_t address, const float *v, size_t n)
{
    for (size_t i = 0; i < n; i++) *(bef32 *)physical(address + (uint32_t)i * 4) = v[i];
}
static void vertices(uint32_t address, const std::vector<Vertex> &v) { write_floats(address, &v[0].x, v.size() * 8); }

// Pixels as positions, one target of `pitch` at base 0, depth at `depth_base`.
static Commands setup(uint32_t pitch, uint32_t msaa, uint32_t width, uint32_t height, uint32_t depth_base = 1024)
{
    Commands c;
    c.reg(RB_SURFACE_INFO, {pitch | msaa << 16, 0, depth_base}).reg(PA_SC_SCREEN_SCISSOR_TL, {0, 8192 | 8192 << 16}).reg(PA_SC_WINDOW_OFFSET, {0, 0, width | height << 16});
    c.reg(RB_COLOR_MASK, {15}).reg(RB_DEPTHCONTROL, {0x700, NO_BLEND, 7}).reg(PA_CL_CLIP_CNTL, {1 << 19, 1 << 16, 0x700}).reg(RB_MODECONTROL, {MODE_COLOUR_DEPTH});
    c.reg(PA_SU_VTX_CNTL, {0}).reg(SQ_VS_CONST, {255 << 12, 256 | 255 << 12}).reg(SQ_PROGRAM_CNTL, {15 | 15 << 8, 0, ~0u}).reg(VGT_INDX_OFFSET, {0});
    c.reg(FETCH_CONSTANTS, {VERTICES | 3, 2 | 0x10000 << 2});
    return c;
}
struct Copy { uint32_t control = 0x100000, to = TARGET, pitch = 128, height = 64, format = TF_8_8_8_8, endian = 2, clear_colour = 0, clear_depth = 0; };
static void resolve(Commands &c, float x0, float y0, float x1, float y1, const Copy &r)
{
    const float corners[] = {x0 - 0.5f, y0 - 0.5f, x1 - 0.5f, y0 - 0.5f, x1 - 0.5f, y1 - 0.5f};
    write_floats(RECTANGLE, corners, 6);
    c.reg(FETCH_CONSTANTS, {RECTANGLE | 3, 2 | 6 << 2}).reg(RB_MODECONTROL, {MODE_COPY});
    c.reg(RB_COPY_CONTROL, {r.control, r.to, r.pitch | r.height << 16, r.endian | r.format << 7}).reg(RB_DEPTH_CLEAR, {r.clear_depth, r.clear_colour});
    c.draw(RECTANGLE_LIST, 3).reg(RB_MODECONTROL, {MODE_COLOUR_DEPTH}).reg(FETCH_CONSTANTS, {VERTICES | 3, 2 | 0x10000 << 2});
}
static uint32_t pixel(uint32_t base, uint32_t pitch, uint32_t x, uint32_t y) { return *(be32 *)physical(base + tiled_offset_2d(x, y, pitch, 2)); }
static void fetch_2d(Commands &c, uint32_t base, uint32_t pitch, uint32_t w, uint32_t h, uint32_t format, uint32_t endian = 2)
{
    c.reg(FETCH_CONSTANTS + 6, {0x80000002 | pitch / 32 << 22 | 2 << 10 | 2 << 13, base | format | endian << 6, (w - 1) | (h - 1) << 13, 0x688u << 1, 0, 1 << 9});
}
static std::vector<Vertex> rectangle(float x0, float y0, float x1, float y1, float z = 0, float u = 1, float v = 1)
{
    return {{x0 - 0.5f, y0 - 0.5f, z, 1, {0, 0, 0, 1}}, {x1 - 0.5f, y0 - 0.5f, z, 1, {u, 0, 0, 1}}, {x0 - 0.5f, y1 - 0.5f, z, 1, {0, v, 0, 1}}};
}

static void test_shapes()
{
    // A clear, a triangle and two rectangles with the two corner orders.
    Commands c = setup(160, 0, 128, 64);
    resolve(c, 0, 0, 128, 64, {.control = 0x300000 | 1 << 8 | 1 << 9, .clear_colour = 0xFF102030, .clear_depth = 0xFFFFFF00});
    std::vector<Vertex> v = {{-0.5f, -0.5f, 0, 1, {}}, {31.5f, -0.5f, 0, 1, {}}, {-0.5f, 31.5f, 0, 1, {}}};
    for (const Vertex &r : rectangle(40, 8, 56, 24)) v.push_back(r);
    v.insert(v.end(), {{63.5f, 7.5f, 0, 1, {}}, {79.5f, 7.5f, 0, 1, {}}, {79.5f, 23.5f, 0, 1, {}}});      // right angle at the second
    vertices(VERTICES, v);
    c.shaders(PS_CONSTANT).constant(0, 1, 0, 0, 1).draw(TRIANGLE_LIST, 3);
    c.constant(0, 0, 1, 0, 1).packet(PM4_SET_CONSTANT2, {VGT_INDX_OFFSET, 3}).draw(RECTANGLE_LIST, 6);
    resolve(c, 0, 0, 128, 64, {});
    c.run();
    finish();
    CHECK_EQUAL(pixel(TARGET, 128, 100, 50), 0xFF102030);       // component x in the low byte
    CHECK_EQUAL(pixel(TARGET, 128, 0, 0), 0xFF0000FF), CHECK_EQUAL(pixel(TARGET, 128, 20, 5), 0xFF0000FF), CHECK_EQUAL(pixel(TARGET, 128, 20, 20), 0xFF102030);
    int wrong = 0;
    for (uint32_t y = 0; y < 64; y++)
        for (uint32_t x = 36; x < 128; x++)
            wrong += pixel(TARGET, 128, x, y) != (y >= 8 && y < 24 && ((x >= 40 && x < 56) || (x >= 64 && x < 80)) ? 0xFF00FF00 : 0xFF102030);
    CHECK_EQUAL(wrong, 0);
}

#ifdef REAL_TRANSLATOR
static void test_clip_planes()
{
    // What lies behind any of the planes that are switched on is cut away. Here x >= 16 and, for the second draw, also y < 40.
    Commands c = setup(160, 0, 128, 64);
    resolve(c, 0, 0, 128, 64, {.control = 0x300000 | 1 << 8, .clear_colour = 0xFF102030});
    std::vector<Vertex> v = rectangle(0, 0, 32, 64), strip = {{63.5f, -0.5f, 0, 1, {}}, {-0.5f, -0.5f, 0, 1, {}}, {63.5f, 63.5f, 0, 1, {}}, {-0.5f, 63.5f, 0, 1, {}}};
    v.insert(v.end(), strip.begin(), strip.end());
    vertices(VERTICES, v);
    c.reg(PA_CL_UCP_0_X, {f(1), 0, 0, f(-15.5f), 0, 0, 0, f(-1), 0, f(-1), 0, f(39.5f)}).shaders(PS_CONSTANT).constant(0, 1, 0, 0, 1);
    c.reg(PA_CL_CLIP_CNTL, {1 << 16 | 1}).draw(RECTANGLE_LIST, 3);
    c.reg(PA_CL_CLIP_CNTL, {1 << 16 | 5}).packet(PM4_SET_CONSTANT2, {VGT_INDX_OFFSET, 3}).constant(0, 0, 1, 0, 1).draw(TRIANGLE_STRIP, 4);
    c.reg(PA_CL_CLIP_CNTL, {1 << 16});
    resolve(c, 0, 0, 128, 64, {});
    c.run();
    finish();
    int wrong = 0;
    for (uint32_t y = 0; y < 64; y++)
        for (uint32_t x = 0; x < 128; x++) wrong += pixel(TARGET, 128, x, y) != (x < 16 || x >= 64 ? 0xFF102030 : y < 40 ? 0xFF00FF00 : x < 32 ? 0xFF0000FF : 0xFF102030);
    CHECK_EQUAL(wrong, 0);
}
#endif

static void test_indices_and_reuse()
{
    // Indexed quads, drawn twice from memory the "game" overwrites as soon as the fence is there.
    Commands c = setup(160, 0, 128, 64);
    resolve(c, 0, 0, 128, 64, {.control = 0x300000 | 1 << 8});
    c.shaders(PS_COLOUR);
    auto quad = [](float x, float r) {
        vertices(VERTICES, {{9, 9, 0, 1, {}}, {x - 0.5f, -0.5f, 0, 1, {r, 0, 0, 1}}, {x + 15.5f, -0.5f, 0, 1, {r, 0, 0, 1}}, {x + 15.5f, 15.5f, 0, 1, {r, 0, 0, 1}}, {x - 0.5f, 15.5f, 0, 1, {r, 0, 0, 1}}});
        const uint16_t index[] = {1, 2, 3, 4};
        for (int i = 0; i < 4; i++) *(be16 *)physical(INDICES + (uint32_t)i * 2) = index[i];
    };
    for (int frame = 0; frame < 40; frame++)
    {
        quad(0, 1);
        c.packet(PM4_DRAW_INDX, {0, QUAD_LIST | 4 << 16, INDICES, 4 | 1u << 30}).packet(PM4_EVENT_WRITE_SHD, {22, REPORT | 0x100 | 2, (uint32_t)frame}).run();
        CHECK_EQUAL(*(be32 *)physical(REPORT + 0x100), (uint32_t)frame);
        quad(32, 0.2f);
        c.packet(PM4_DRAW_INDX, {0, QUAD_LIST | 4 << 16, INDICES, 4 | 1u << 30}).packet(PM4_EVENT_WRITE_SHD, {22, REPORT | 0x100 | 2, 7}).run();
        memset(physical(VERTICES), 0, 160);
        resolve(c, 0, 0, 128, 64, {.control = 0x100000 | 1 << 8});
        c.run();
        on_gpu(renderer::submit);
        if (frame % 8) continue;
        finish();
        CHECK_EQUAL(pixel(TARGET, 128, 5, 5), 0xFF0000FF), CHECK_EQUAL(pixel(TARGET, 128, 35, 5), 0xFF000033), CHECK_EQUAL(pixel(TARGET, 128, 20, 5), 0);
    }
    finish();
}

static void test_depth_and_stencil()
{
    Commands c = setup(160, 0, 128, 64);
    resolve(c, 0, 0, 128, 64, {.control = 0x300000 | 1 << 8 | 1 << 9, .clear_depth = 0xFFFFFF00});
    std::vector<Vertex> v = rectangle(0, 0, 64, 64, 0.25f), far = rectangle(32, 0, 96, 64, 0.5f);
    v.insert(v.end(), far.begin(), far.end());
    vertices(VERTICES, v);
    // Less-equal with writes, stencil replace with 5.
    c.reg(RB_DEPTHCONTROL, {1 | 2 | 4 | 3 << 4 | 7 << 8 | 2 << 14}).reg(RB_STENCILREFMASK, {5 | 0xFFFF << 8}).shaders(PS_CONSTANT).constant(0, 1, 0, 0, 1).draw(RECTANGLE_LIST, 3);
    c.packet(PM4_SET_CONSTANT2, {VGT_INDX_OFFSET, 3}).constant(0, 0, 0, 1, 1).draw(RECTANGLE_LIST, 3);
    // Depth only: the leftover pixel shader and alpha test must not matter.
    vertices(VERTICES + 0xC0, rectangle(112, 0, 128, 64, 0.75f));
    c.reg(RB_MODECONTROL, {MODE_DEPTH_ONLY}).reg(RB_COLORCONTROL, {8 | 0}).packet(PM4_SET_CONSTANT2, {VGT_INDX_OFFSET, 6}).draw(RECTANGLE_LIST, 3).reg(RB_COLORCONTROL, {7});
    resolve(c, 0, 0, 128, 64, {});
    resolve(c, 0, 0, 128, 64, {.control = 0x100004, .to = TARGET2});
    c.run();
    finish();
    CHECK_EQUAL(pixel(TARGET, 128, 40, 10), 0xFF0000FF), CHECK_EQUAL(pixel(TARGET, 128, 80, 10), 0xFFFF0000);
    CHECK_EQUAL(pixel(TARGET2, 128, 40, 10), depth_to_unorm24(0.25f) << 8 | 5), CHECK_EQUAL(pixel(TARGET2, 128, 80, 10), depth_to_unorm24(0.5f) << 8 | 5);
    CHECK_EQUAL(pixel(TARGET2, 128, 100, 10), 0xFFFFFF00), CHECK_EQUAL(pixel(TARGET2, 128, 120, 10), depth_to_unorm24(0.75f) << 8 | 5);
}

static void test_multisampling()
{
    Commands c = setup(160, 2, 128, 64);
    resolve(c, 0, 0, 128, 64, {.control = 0x300000 | 1 << 8, .clear_colour = 0xFF000000});
    vertices(VERTICES, {{-0.5f, -0.5f, 0, 1, {}}, {63.5f, -0.5f, 0, 1, {}}, {-0.5f, 63.5f, 0, 1, {}}});
    c.shaders(PS_CONSTANT).constant(0, 1, 1, 1, 1).draw(TRIANGLE_LIST, 3);
    resolve(c, 0, 0, 128, 64, {.control = 0x100060});
    c.run();
    finish();
    int between = 0;                                            // the long edge crosses one pixel a row
    double sum = 0;
    for (uint32_t y = 0; y < 64; y++)
        for (uint32_t x = 0; x < 128; x++)
        {
            const uint32_t v = pixel(TARGET, 128, x, y) & 255;
            between += v && v != 255, sum += v / 255.0;
        }
    CHECK_EQUAL(between, 64);
    CHECK(std::fabs(sum - 2048) < 20);

    // More drawn on the same surface, then copied in two strips: both have it. A clear in between is seen as well.
    vertices(VERTICES, {{-0.5f, -0.5f, 0, 1, {}}, {127.5f, -0.5f, 0, 1, {}}, {-0.5f, 63.5f, 0, 1, {}}, {127.5f, 63.5f, 0, 1, {}}});
    c.reg(RB_MODECONTROL, {MODE_COLOUR_DEPTH}).shaders(PS_CONSTANT).constant(0, 0, 1, 0, 1).draw(TRIANGLE_STRIP, 4);
    resolve(c, 0, 0, 128, 32, {.control = 0x100060});
    c.run();
    resolve(c, 0, 32, 128, 64, {.control = 0x100060});
    c.run();
    finish();
    const uint32_t upper = pixel(TARGET, 128, 100, 10), lower = pixel(TARGET, 128, 100, 50);
    CHECK_EQUAL(upper, lower);
    CHECK_EQUAL(upper & 0xFFFFFF, 0x00FF00u);
    resolve(c, 0, 0, 128, 64, {.control = 0x300000 | 1 << 8, .clear_colour = 0xFF0000FF});
    c.run();
    resolve(c, 0, 0, 128, 64, {.control = 0x100060});
    c.run();
    finish();
    CHECK(pixel(TARGET, 128, 100, 10) != upper);
}

// A game draws people into the depth of its 2x picture, moved by a quarter pixel, copies it (sample 0), writes it back into a plain target and draws
// their colours where they are "nearer or equal". Every pixel must pass, however the triangle leans.
static void test_first_sample()
{
    gpu_options.first_sample_centred = true;
    std::vector<uint32_t> depths[2];
    for (uint32_t msaa : {0u, 1u})
    {
        forget_all();
        const uint32_t pitch = 1280;                            // wide enough for the resolution scale
        Commands c = setup(pitch, msaa, 128, 64);
        vertices(VERTICES, {{-1, 1, 0.1f, 1, {}}, {1, 1, 0.5f, 1, {}}, {-1, -1, 0.9f, 1, {}}, {1, -1, 0.2f, 1, {}}});
        const float move = msaa ? 0.25f : 0;
        c.reg(PA_CL_VPORT_XSCALE, {f(64), f(64 - move), f(-32), f(32 + move), f(1), 0}).reg(PA_CL_VTE_CNTL, {0x43F});
        c.reg(RB_DEPTHCONTROL, {0x776}).shaders(PS_CONSTANT).constant(0, 1, 0, 0, 1).draw(TRIANGLE_STRIP, 4);
        c.reg(PA_CL_VTE_CNTL, {0x300});
        resolve(c, 0, 0, 128, 64, {.control = 0x100004, .to = TARGET2});
        c.run();
        finish();
        for (uint32_t y = 0; y < 64; y++) for (uint32_t x = 0; x < 128; x++) depths[msaa].push_back(pixel(TARGET2, 128, x, y) >> 8);
    }
    CHECK(depths[0].front() != depths[0].back());
    CHECK(depths[0] == depths[1]);
    gpu_options.first_sample_centred = false;
    forget_all();
}

static void test_tiled_opening_clear()
{
    // A tiled scene begins with a drawn clear that has an open scissor. What another surface left in EDRAM below the tile is no part of it.
    for (int separate = 0; separate < 2; separate++)
    {
        debug::switches.tiles = separate;
        forget_all();
        for (int scene = 0; scene < 2; scene++)
        {
            Commands other = setup(280, 2, 256, 256, 1824);     // its depth lies where rows 456 on of the scene's colour would be
            resolve(other, 0, 0, 256, 256, {.control = 0x300000 | 1 << 8 | 1 << 9, .clear_depth = 0xFFFFFF00});
            other.run();
            Commands c = setup(1280, 2, 8192, 8192);
            c.packet(PM4_SET_BIN_SELECT, {0, ~0u}).reg(PA_CL_VTE_CNTL, {0x300}).reg(PA_SU_SC_MODE_CNTL, {1 << 16}).reg(RB_COLOR_INFO, {0});
            vertices(VERTICES, rectangle(0, 0, 1280, 256));
            c.shaders(PS_CONSTANT).constant(0, 0, 0, 0, 1).draw(RECTANGLE_LIST, 3).run();
            for (uint32_t tile = 0; tile < 3; tile++)
            {
                c.packet(PM4_SET_BIN_SELECT, {0, 1u << tile});
                c.reg(PA_SC_WINDOW_OFFSET, {(uint32_t)(-256 * (int)tile & 0x7FFF) << 16, 1u << 31, 1280 | (tile == 2 ? 208u : 256u) << 16});
                vertices(VERTICES + 0x100, {{-0.5f, -0.5f, 0.5f, 1, {}}, {0.5f, -0.5f, 0.5f, 1, {}}, {0, 0.5f, 0.5f, 1, {}}});      // rows 180 to 540
                c.reg(PA_CL_VTE_CNTL, {0x43F}).reg(PA_CL_VPORT_XSCALE, {f(640), f(640), f(-360), f(360), f(1), f(0)}).packet(PM4_SET_CONSTANT2, {VGT_INDX_OFFSET, 8});
                c.shaders(PS_CONSTANT).constant(0, 0, 1, 0, 1).draw(TRIANGLE_LIST, 3).packet(PM4_SET_CONSTANT2, {VGT_INDX_OFFSET, 0}).run();
                resolve(c, 0, (float)tile * 256, 1280, tile == 2 ? 720 : (float)tile * 256 + 256, {.control = 0x100160, .to = TARGET + tile * 1280 * 256 * 4, .pitch = 1280, .height = 720 - tile * 256, .clear_colour = 0xFF000000});
                c.run();
            }
            c.packet(PM4_SET_BIN_SELECT, {~0u, ~0u}).run();
            finish();
        }
        for (uint32_t y : {5u, 250u, 260u, 460u, 508u, 516u, 715u}) CHECK_EQUAL(pixel(TARGET, 1280, 20, y), 0xFF000000);
        CHECK_EQUAL(pixel(TARGET, 1280, 640, 400), 0xFF00FF00);
    }
    debug::switches.tiles = false;
}

static void test_tiled_nothing()
{
    // A tiled scene with nothing in it but its opening clear, as behind a loading note, before any other scene: the depth's clear value,
    // whose tiles follow the first tile's colour, is not the colour of the second one.
    forget_all();
    for (int scene = 0; scene < 2; scene++)
    {
        Commands c = setup(1280, 2, 8192, 8192);
        c.packet(PM4_SET_BIN_SELECT, {0, ~0u}).reg(PA_CL_VTE_CNTL, {0x300}).reg(PA_SU_SC_MODE_CNTL, {1 << 16}).reg(RB_COLOR_INFO, {0});
        vertices(VERTICES, rectangle(0, 0, 1280, 256));
        c.shaders(PS_CONSTANT).constant(0, 0, 0, 0, 1).draw(RECTANGLE_LIST, 3).run();
        for (uint32_t tile = 0; tile < 3; tile++)
        {
            c.packet(PM4_SET_BIN_SELECT, {0, 1u << tile});
            c.reg(PA_SC_WINDOW_OFFSET, {(uint32_t)(-256 * (int)tile & 0x7FFF) << 16, 1u << 31, 1280 | (tile == 2 ? 208u : 256u) << 16});
            resolve(c, 0, (float)tile * 256, 1280, tile == 2 ? 720 : (float)tile * 256 + 256, {.control = 0x100360, .to = TARGET + tile * 1280 * 256 * 4, .pitch = 1280, .height = 720 - tile * 256, .clear_colour = 0, .clear_depth = 0xFFFFFF00});
            c.run();
        }
        c.packet(PM4_SET_BIN_SELECT, {~0u, ~0u}).run();
        finish();
        for (uint32_t y : {5u, 250u, 260u, 500u, 516u, 715u}) CHECK_EQUAL(pixel(TARGET, 1280, 20, y) & 0xFFFFFF, 0);
    }
}

static void test_tile_masks()
{
    // 1280 x 720 at 2x in a left and a right tile. Each draw names the tiles it touches; the scene is drawn once, in the first tile, and
    // what lies only in the second one belongs to it too. A draw of no tile is drawn nowhere.
    for (int separate = 0; separate < 2; separate++)
    {
        debug::switches.tiles = separate;
        forget_all();
        Commands c = setup(640, 1, 640, 720);
        c.reg(PA_CL_VTE_CNTL, {0x43F}).reg(PA_SU_SC_MODE_CNTL, {1 << 16}).reg(PA_CL_VPORT_XSCALE, {f(640), f(640), f(-360), f(360), f(1), f(0)});
        std::vector<Vertex> v;
        for (const auto &[x, y] : {std::pair{200.0f, 100.0f}, {1000.0f, 300.0f}, {640.0f, 500.0f}, {300.0f, 650.0f}})
            for (const auto &[dx, dy] : {std::pair{-60.0f, 40.0f}, {60.0f, 40.0f}, {0.0f, -40.0f}}) v.push_back({(x + dx) / 640 - 1, 1 - (y + dy) / 360, 0.5f, 1, {}});
        vertices(VERTICES, v);
        const uint32_t clear = 0xFF000000, masks[] = {0xA2, 0xA8, 0xAA, 0};
        resolve(c, 0, 0, 640, 720, {.control = 0x300000 | 1 << 8 | 1 << 9, .clear_colour = clear, .clear_depth = 0xFFFFFF00});
        c.shaders(PS_CONSTANT).constant(0, 0, 1, 0, 1);
        for (uint32_t tile = 0; tile < 2; tile++)
        {
            c.packet(PM4_SET_BIN_SELECT, {0, tile ? 0xCu : 0x80000003u});
            c.reg(PA_SC_WINDOW_OFFSET, {-640 * tile & 0x7FFF, 1u << 31, 640 | 720 << 16});
            for (uint32_t i = 0; i < 4; i++)
            {
                c.packet(PM4_SET_BIN_MASK, {0, masks[i]}).packet(PM4_SET_CONSTANT2, {VGT_INDX_OFFSET, i * 3}).draw(TRIANGLE_LIST, 3);
                c.d[c.d.size() - 2] |= 1;                       // the draw asks for its tiles
            }
            c.packet(PM4_SET_BIN_MASK, {~0u, ~0u}).packet(PM4_SET_CONSTANT2, {VGT_INDX_OFFSET, 0}).run();
            resolve(c, (float)tile * 640, 0, (float)tile * 640 + 640, 720, {.control = 0x100360, .to = TARGET + tile * 0x14000, .pitch = 1280, .height = 720, .clear_colour = clear, .clear_depth = 0xFFFFFF00});
            c.run();
        }
        c.packet(PM4_SET_BIN_SELECT, {~0u, ~0u}).run();
        finish();
        const uint32_t green = 0xFF00FF00;
        CHECK_EQUAL(pixel(TARGET, 1280, 200, 110), green);
        CHECK_EQUAL(pixel(TARGET, 1280, 1000, 310), green);     // only in the right tile
        CHECK_EQUAL(pixel(TARGET, 1280, 630, 510), green);
        CHECK_EQUAL(pixel(TARGET, 1280, 650, 510), green);
        CHECK_EQUAL(pixel(TARGET, 1280, 300, 660), clear);
        CHECK_EQUAL(pixel(TARGET, 1280, 360, 310), clear);      // where the right one would be without the window offset
    }
    debug::switches.tiles = false;
}

static void test_tiled_scene()
{
    // 1280 x 720 at 4x in three tiles of 256 rows, two views (split screen), then the same without merging.
    std::vector<uint32_t> pictures[2];
    for (int separate = 0; separate < 2; separate++)
    {
        debug::switches.tiles = separate;
        forget_all();
        Commands c = setup(1280, 2, 1280, 256);
        c.reg(PA_CL_VTE_CNTL, {0x43F}).reg(PA_SU_SC_MODE_CNTL, {1 << 16});
        // Clip space; reaches out of its viewport on all sides.
        vertices(VERTICES, {{-1.5f, 1.5f, 0.5f, 1, {1, 0, 0, 1}}, {1.5f, 1.2f, 0.5f, 1, {0, 1, 0, 1}}, {-0.2f, -1.7f, 0.5f, 1, {0, 0, 1, 1}}});
        const uint32_t clear = 0xFF404040;
        resolve(c, 0, 0, 1280, 256, {.control = 0x300000 | 1 << 8 | 1 << 9, .clear_colour = clear, .clear_depth = 0xFFFFFF00});
        for (uint32_t tile = 0; tile < 3; tile++)
        {
            c.packet(PM4_SET_BIN_SELECT, {0, 1u << tile});
            c.reg(PA_SC_WINDOW_OFFSET, {(uint32_t)(-256 * (int)tile & 0x7FFF) << 16, 1u << 31, 1280 | (tile == 2 ? 208u : 256u) << 16});
            c.reg(RB_DEPTHCONTROL, {2 | 4 | 3 << 4 | 0x700}).shaders(PS_COLOUR);
            for (float centre : {180.0f, 540.0f})
                c.reg(PA_CL_VPORT_XSCALE, {f(640), f(640), f(-180), f(centre), f(1), f(0)}).draw(TRIANGLE_LIST, 3);
            c.reg(RB_MODECONTROL, {MODE_COPY});
            c.run();                                            // the resolve rectangle is written per tile
            resolve(c, 0, (float)tile * 256, 1280, tile == 2 ? 720 : (float)tile * 256 + 256, {.control = 0x100360, .to = TARGET + tile * 1280 * 256 * 4, .pitch = 1280, .height = 720 - tile * 256, .clear_colour = clear, .clear_depth = 0xFFFFFF00});
            c.run();
        }
        c.packet(PM4_SET_BIN_SELECT, {~0u, ~0u}).run();
        finish();
        for (uint32_t y = 0; y < 720; y++)
            for (uint32_t x = 0; x < 1280; x++) pictures[separate].push_back(pixel(TARGET, 1280, x, y));
        for (uint32_t n = 0; n < 1280 * 736 / 1024; n++) memset(physical(TARGET + n * 4096), 0, 4096);
    }
    debug::switches.tiles = false;
    // The window offset may round samples on an edge differently; inside and outside of the triangles nothing may differ.
    size_t inside = 0, edge = 0, different = 0, clear = 0;
    const std::vector<uint32_t> &p = pictures[0];
    for (int y = 0; y < 720; y++)
        for (int x = 0; x < 1280; x++)
        {
            const size_t i = (size_t)(y * 1280 + x);
            clear += p[i] == 0xFF404040;
            int empty = 0, all = 0;
            for (int v = std::max(y - 1, 0); v <= std::min(y + 1, 719); v++)
                for (int u = std::max(x - 1, 0); u <= std::min(x + 1, 1279); u++) all++, empty += p[(size_t)(v * 1280 + u)] == 0xFF404040;
            const bool on_edge = empty && empty != all;
            edge += on_edge;
            bool differs = false;
            for (int k = 0; k < 32; k += 8) differs |= std::abs((int)(p[i] >> k & 255) - (int)(pictures[1][i] >> k & 255)) > 1;
            if (differs) different++, inside += !on_edge;
        }
    printf("tiles merged and one by one: %zu of %zu edge pixels differ, %zu others\n", different - inside, edge, inside);
    CHECK_EQUAL(inside, 0);
    CHECK(different * 20 < edge);
    CHECK(clear > 50000 && clear < 700000);
    CHECK_EQUAL(pictures[0][359 * 1280 + 1279] == 0xFF404040, pictures[0][719 * 1280 + 1279] == 0xFF404040);
}

static void test_textures()
{
    // A tiled texture the CPU wrote, drawn 1:1; changed by the CPU; then a resolved picture as texture, whole and in parts.
    auto draw_texture = [](uint32_t base, uint32_t w, uint32_t h, uint32_t format, uint32_t to) {
        Commands c = setup(160, 0, 128, 64);
        resolve(c, 0, 0, 128, 64, {.control = 0x300000 | 1 << 8});
        vertices(VERTICES, rectangle(0, 0, (float)w, (float)h));
        fetch_2d(c, base, 64, w, h, format);
        c.shaders(PS_TEXTURE).draw(RECTANGLE_LIST, 3);
        resolve(c, 0, 0, 128, 64, {.to = to});
        c.run();
    };
    for (uint32_t y = 0; y < 64; y++)
        for (uint32_t x = 0; x < 64; x++) *(be32 *)physical(TEXTURE + tiled_offset_2d(x, y, 64, 2)) = 0xFF000000 | x * 4 | y << 10;
    auto wrong = [](uint32_t base, uint32_t w, uint32_t h, uint32_t extra) {
        int n = 0;
        for (uint32_t y = 0; y < h; y++)
            for (uint32_t x = 0; x < w; x++) n += pixel(base, 128, x, y) != (0xFF000000 | x * 4 | y << 10 | (x < 8 && y < 8 ? extra : 0));
        return n;
    };
    draw_texture(TEXTURE, 64, 64, TF_8_8_8_8, TARGET);
    finish();
    CHECK_EQUAL(wrong(TARGET, 64, 64, 0), 0);
    for (int round = 1; round < 20; round++)                    // the page is watched now: each change must be seen
    {
        for (uint32_t y = 0; y < 8; y++)
            for (uint32_t x = 0; x < 8; x++) *(be32 *)physical(TEXTURE + tiled_offset_2d(x, y, 64, 2)) = 0xFF000000 | x * 4 | y << 10 | (uint32_t)round << 16;
        draw_texture(TEXTURE, 64, 64, TF_8_8_8_8, TARGET + (uint32_t)round * 0x10000);
    }
    finish();
    for (uint32_t round = 1; round < 20; round++) CHECK_EQUAL(wrong(TARGET + round * 0x10000, 64, 64, round << 16), 0);

    // Resolve 64 x 64 of it to TARGET2 and sample that before anything was submitted: once as it is, once as another size
    // (goes through guest memory), once linear 16 bit... all in one stream.
    Commands c = setup(160, 0, 128, 64);
    vertices(VERTICES, rectangle(0, 0, 64, 64));
    fetch_2d(c, TEXTURE, 64, 64, 64, TF_8_8_8_8);
    c.shaders(PS_TEXTURE).draw(RECTANGLE_LIST, 3);
    resolve(c, 0, 0, 64, 64, {.to = TARGET2, .pitch = 64, .height = 64});
    c.run();
    draw_texture(TARGET2, 64, 64, TF_8_8_8_8, TARGET);
    draw_texture(TARGET2, 64, 32, TF_8_8_8_8, TARGET + 0x10000);
    draw_texture(TARGET2, 64, 64, TF_2_10_10_10, TARGET + 0x20000);     // another format: untiled by the GPU
    finish();
    CHECK_EQUAL(wrong(TARGET, 64, 64, 19 << 16), 0), CHECK_EQUAL(wrong(TARGET + 0x10000, 64, 32, 19 << 16), 0);
    const uint32_t raw = pixel(TARGET2, 64, 33, 21), seen = pixel(TARGET + 0x20000, 128, 33, 21);
    CHECK_EQUAL(raw, 0xFF000000 | 33 * 4 | 21 << 10);
    CHECK_EQUAL(seen & 255, (uint32_t)((raw & 1023) / 1023.0 * 255 + 0.5));
    // The CPU writes over the resolved picture.
    *(be32 *)physical(TARGET2 + tiled_offset_2d(3, 3, 64, 2)) = 0x01020304;
    draw_texture(TARGET2, 64, 64, TF_8_8_8_8, TARGET);
    finish();
    CHECK_EQUAL(pixel(TARGET, 128, 3, 3), 0x01020304), CHECK_EQUAL(pixel(TARGET, 128, 40, 40), 0xFF000000 | 160 | 40 << 10);

    // 5_6_5 and 1_5_5_5: component x lies in the low bits.
    for (uint32_t format : {(uint32_t)TF_5_6_5, (uint32_t)TF_1_5_5_5, (uint32_t)TF_4_4_4_4})
    {
        for (uint32_t i = 0; i < 4096 * 2; i += 2) *(be16 *)physical(TEXTURE + 0x100000 + i) = 0x001F & (format == TF_4_4_4_4 ? 0xF : 0x1F);
        c = setup(160, 0, 128, 64);
        vertices(VERTICES, rectangle(0, 0, 32, 32));
        fetch_2d(c, TEXTURE + 0x100000, 32, 32, 32, format, 1);
        c.shaders(PS_TEXTURE).draw(RECTANGLE_LIST, 3);
        resolve(c, 0, 0, 128, 64, {});
        c.run();
        finish();
        CHECK_EQUAL(pixel(TARGET, 128, 9, 9), format == TF_5_6_5 ? 0xFF0000FF : 0x000000FF);
    }

    // Floats marked as signed: 0.75 and 0.25 stay what they are.
    for (uint32_t i = 0; i < 32 * 32 * 4; i++) *(be16 *)physical(TEXTURE + 0x100000 + i * 2) = (uint16_t)std::array{0x3A00, 0x3400, 0xB800, 0x3C00}[i & 3];
    c = setup(160, 0, 128, 64);
    vertices(VERTICES, rectangle(0, 0, 32, 32));
    fetch_2d(c, TEXTURE + 0x100000, 32, 32, 32, TF_16_16_16_16_FLOAT, 1);
    c.reg(FETCH_CONSTANTS + 6, {0x80000002 | 32 / 32 << 22 | 2 << 10 | 2 << 13 | 0x55 << 2});
    c.shaders(PS_TEXTURE).draw(RECTANGLE_LIST, 3);
    resolve(c, 0, 0, 128, 64, {});
    c.run();
    finish();
    CHECK_EQUAL(pixel(TARGET, 128, 9, 9), 0xFF0040BF);
}

// The vertices of a pass may run before the pixels of the passes before it, but not when they read what those draw.
static void test_vertex_textures()
{
    for (uint32_t round = 1; round <= 8; round++)
    {
        Commands c = setup(1280, 0, 1280, 512);
        vertices(VERTICES, rectangle(0, 0, 1280, 512, 0, 0.04f, 0.06f));
        c.constant(0, (float)(round * 17) / 255, 0, 1, 1).shaders(PS_CONSTANT);
        for (int n = 0; n < 200; n++) c.draw(RECTANGLE_LIST, 3);       // keeps the GPU at the pixels for a while
        resolve(c, 0, 0, 128, 64, {.to = TARGET2, .pitch = 1280, .height = 512});
        fetch_2d(c, TARGET2, 1280, 1280, 512, TF_8_8_8_8);
        c.shaders(PS_COLOUR, VS_TEXTURE).draw(RECTANGLE_LIST, 3);
        resolve(c, 0, 0, 128, 64, {.to = TARGET + round * 0x10000});
        c.run();
    }
    finish();
    for (uint32_t round = 1; round <= 8; round++) CHECK_EQUAL(pixel(TARGET + round * 0x10000, 128, 60, 30), 0xFFFF0000 | round * 17);
}
// The same with vertices from memory that a copy of a target has just written.
static void test_copied_vertices()
{
    for (uint32_t round = 0; round < 8; round++)
    {
        const uint32_t v = 0x3F000000 | round << 20;            // as a float 1/2 + round / 16, from the pixels of a target
        Commands c = setup(1280, 0, 1280, 512);
        vertices(VERTICES, rectangle(0, 0, 1280, 512));
        c.constant(0, 0, 0, (float)(v >> 16 & 255) / 255, (float)(v >> 24) / 255).shaders(PS_CONSTANT);
        for (int n = 0; n < 200; n++) c.draw(RECTANGLE_LIST, 3);
        resolve(c, 0, 0, 128, 64, {.to = TARGET2, .pitch = 1280, .height = 512});
        c.reg(FETCH_CONSTANTS + 2, {TARGET2 | 3, 2 | 0x400 << 2}).shaders(PS_COLOUR, VS_TWO).draw(RECTANGLE_LIST, 3);
        resolve(c, 0, 0, 128, 64, {.to = TARGET + round * 0x10000});
        c.run();
    }
    finish();
    for (uint32_t round = 0; round < 8; round++)
    {
        const uint32_t g = (uint32_t)std::lround(255 * (0.5 + round / 16.0));
        CHECK_EQUAL(pixel(TARGET + round * 0x10000, 128, 60, 30), g * 0x01010101);
    }
}
static void test_fixed_point_copies()
{
    // A target of 16 bit fixed point holds steps of 32 / 32767. The copy keeps what it holds, as unsigned fractions (number type 0) or
    // signed ones (1). A game that adapts its exposure through such a target comes to rest where a step rounds to nothing.
    const int scale_before = gpu_options.resolution_scale;
    for (int scale : {1, 2}) for (uint32_t number : {0u, 1u})
    {
        gpu_options.resolution_scale = scale;
        forget_all();
        Commands c = setup(160, 0, 128, 64);
        c.reg(RB_COLOR_INFO, {(uint32_t)CF_16_16_16_16 << 16}).constant(0, 0.75f, 0.25f, 0.0103f, 1);
        vertices(VERTICES, rectangle(0, 0, 128, 64));
        c.shaders(PS_CONSTANT).draw(RECTANGLE_LIST, 3);
        resolve(c, 0, 0, 128, 64, {.to = TARGET2, .endian = 1, .format = TF_16_16_16_16 | number << 6});
        c.reg(RB_COLOR_INFO, {0}).run();
        finish();
        const be16 *v = (const be16 *)physical(TARGET2 + tiled_offset_2d(9, 9, 128, 3));
        CHECK_EQUAL((uint32_t)v[0], number ? 0x6000 : 0xC001), CHECK_EQUAL((uint32_t)v[1], number ? 0x2000 : 0x4000), CHECK_EQUAL((uint32_t)v[2], number ? 352 : 704), CHECK_EQUAL((uint32_t)v[3], number ? 0x7FFF : 0xFFFF);
        if (number) continue;
        // The same through the picture a shader samples, times 64: 0.0107 is 0.6875, unrounded it would be 0.659.
        Commands r = setup(160, 0, 128, 64);
        r.reg(FETCH_CONSTANTS + 6, {0x80000002 | 128 / 32 << 22 | 2 << 10 | 2 << 13, TARGET2 | TF_16_16_16_16 | 1 << 6, 127 | 63 << 13, 0x688u << 1 | 6 << 13, 0, 1 << 9});
        r.shaders(PS_TEXTURE).draw(RECTANGLE_LIST, 3);
        resolve(r, 0, 0, 128, 64, {.to = TARGET});
        r.run();
        finish();
        CHECK_EQUAL(pixel(TARGET, 128, 9, 9) >> 16 & 0xFF, pixel(TARGET, 128, 100, 40) >> 16 & 0xFF);
        const uint32_t p = pixel(TARGET, 128, 9, 9);
        CHECK((p & 0xFF) == 175 || (p >> 8 & 0xFF) == 175 || (p >> 16 & 0xFF) == 175 || p >> 24 == 175);
    }
    gpu_options.resolution_scale = scale_before;
    forget_all();
}

// A copy with an exponent may be the target itself: a reader multiplies. What is drawn or copied afterwards must not disturb that.
static void test_copies_with_exponent()
{
    forget_all();
    const auto scene = [] { return std::move(setup(1280, 0, 1280, 64).reg(RB_COLOR_INFO, {(uint32_t)CF_16_16_16_16_FLOAT << 16})); };
    const auto copy = [](Commands &c, float x0, float x1) { resolve(c, x0, 0, x1, 64, {.to = TARGET2, .pitch = 1280, .height = 64, .format = TF_16_16_16_16_FLOAT, .endian = 1 | (uint32_t)(-3 & 63) << 16}); };
    const auto read = [](uint32_t to, uint32_t exponent) {      // the copy, times 2 to the exponent, as 8 bit
        Commands c = setup(1280, 0, 1280, 64, 1536);
        c.reg(RB_COLOR_INFO, {1024}).reg(FETCH_CONSTANTS + 6, {0x80000002 | 1280 / 32 << 22 | 2 << 10 | 2 << 13, TARGET2 | TF_16_16_16_16_FLOAT | 1 << 6, 1279 | 63 << 13, 0x688u << 1 | exponent << 13, 0, 1 << 9});
        c.shaders(PS_TEXTURE).draw(RECTANGLE_LIST, 3);
        resolve(c, 0, 0, 1280, 64, {.to = to, .pitch = 1280});
        c.run();
    };
    const auto all = [](uint32_t base, uint32_t x0, uint32_t x1, uint32_t want) {
        int wrong = 0;
        for (uint32_t y = 0; y < 64; y++) for (uint32_t x = x0; x < x1; x++) wrong += pixel(base, 1280, x, y) != want;
        if (wrong) printf("copy with exponent at %08X, columns %u-%u: %08X %08X, not %08X\n", base, x0, x1, pixel(base, 1280, x0, 0), pixel(base, 1280, x1 - 1, 63), want);
        CHECK_EQUAL(wrong, 0);
    };
    vertices(VERTICES, rectangle(0, 0, 1280, 64));
    Commands c = scene();
    c.shaders(PS_CONSTANT).constant(0, 1, 0, 0.2f, 1).draw(RECTANGLE_LIST, 3);
    copy(c, 0, 1280);
    c.constant(0, 0, 1, 0, 1).draw(RECTANGLE_LIST, 3).run();    // on, over what the copy may still be
    read(TARGET, 3), read(TARGET + 0x100000, 0);
    c = scene();
    copy(c, 640, 1280);                                         // half of it anew
    c.run();
    read(TARGET + 0x200000, 3);
    c = scene();
    copy(c, 0, 1280);
    c.run();
    read(TARGET + 0x300000, 3);
    finish();
    all(TARGET, 0, 1280, 0xFF3300FF), all(TARGET + 0x100000, 0, 1280, 0x20060020);
    all(TARGET + 0x200000, 0, 640, 0xFF3300FF), all(TARGET + 0x200000, 640, 1280, 0xFF00FF00), all(TARGET + 0x300000, 0, 1280, 0xFF00FF00);
    const be16 *v = (const be16 *)physical(TARGET2 + tiled_offset_2d(9, 9, 1280, 3));      // guest memory has the exponent
    CHECK_EQUAL((uint32_t)v[1], 0x3000);
    forget_all();
}

// Only a part of a picture is ever copied, like a shadow map a game fills for a person: the copy stays as sharp as it was drawn, and the
// rest is what the console's memory holds.
static void test_partial_copy()
{
    forget_all();
    memory_will_write(0xA0000000 + TARGET2, 1280 * 64 * 4);
    for (uint32_t y = 0; y < 64; y++) for (uint32_t x = 0; x < 1280; x++) *(be32 *)physical(TARGET2 + tiled_offset_2d(x, y, 1280, 2)) = 0xFF000000 | x;
    const auto look = [](uint32_t to, float u0) {               // 8 pixels for one of the picture
        Commands c = setup(1280, 0, 1280, 64);
        std::vector<Vertex> v = rectangle(0, 0, 1280, 64, 0, u0 + 0.125f, 0.125f);
        v[0].i[0] = v[2].i[0] = u0;
        vertices(VERTICES + 0x1000, v);
        fetch_2d(c, TARGET2, 1280, 1280, 64, TF_8_8_8_8);
        c.reg(VGT_INDX_OFFSET, {128}).shaders(PS_TEXTURE).draw(RECTANGLE_LIST, 3).reg(VGT_INDX_OFFSET, {0});
        resolve(c, 0, 0, 1280, 64, {.to = to, .pitch = 1280});
        c.run();
    };
    for (int round = 0; round < 2; round++)                     // again: with the rest known by then
    {
        Commands c = setup(1280, 0, 1280, 64);
        resolve(c, 0, 0, 1280, 64, {.control = 0x300000 | 1 << 8, .clear_colour = 0xFF000000});
        vertices(VERTICES, {{-0.5f, -0.5f, 0, 1, {}}, {63.5f, -0.5f, 0, 1, {}}, {-0.5f, 63.5f, 0, 1, {}}});
        c.shaders(PS_CONSTANT).constant(0, 1, 1, 1, 1).draw(TRIANGLE_LIST, 3);
        resolve(c, 0, 0, 640, 64, {.to = TARGET2, .pitch = 1280});
        c.run();
        look(TARGET, 0), look(TARGET + 0x100000, 0.5f);
        finish();
        int steps = 0, wrong = 0;
        for (uint32_t y = 0; y < 64; y++) for (uint32_t x = 0; x < 512; x++) steps += y % 8 && pixel(TARGET, 1280, x, y) != pixel(TARGET, 1280, x, y - 1);
        for (uint32_t y = 0; y < 64; y++) for (uint32_t x = 0; x < 1280; x++) wrong += pixel(TARGET + 0x100000, 1280, x, y) != (0xFF000000 | (640 + x / 8));
        CHECK(gpu_options.resolution_scale == 1 ? steps == 0 : steps > 0);
        CHECK_EQUAL(wrong, 0);
    }
    forget_all();
}

// With the port's option a full-size copy stays in graphics memory above 1x: a later frame samples it, the console's memory keeps what it had.
static void test_large_copies_unread()
{
    forget_all();
    gpu_options.large_copies_unread = true;
    memory_will_write(0xA0000000 + TARGET2, 1280 * 512 * 4);
    for (uint32_t i = 0; i < 1280 * 512; i++) ((be32 *)physical(TARGET2))[i] = 0x11223344;
    Commands c = setup(1280, 0, 1280, 512);
    vertices(VERTICES, rectangle(0, 0, 1280, 512));
    c.constant(0, 1, 0, 0, 1).shaders(PS_CONSTANT).draw(RECTANGLE_LIST, 3);
    resolve(c, 0, 0, 1280, 512, {.to = TARGET2, .pitch = 1280, .height = 512});
    c.run();
    Commands small = setup(1280, 0, 1280, 512);                 // a small one is written as always
    resolve(small, 0, 0, 128, 64, {.to = TARGET + 0x200000});
    small.run();
    finish();
    const uint32_t drawn = pixel(TARGET + 0x200000, 128, 60, 30);
    CHECK_EQUAL(pixel(TARGET2, 1280, 700, 300), gpu_options.resolution_scale == 1 ? drawn : 0x11223344);
    Commands r = setup(1280, 0, 1280, 512);
    fetch_2d(r, TARGET2, 1280, 1280, 512, TF_8_8_8_8);
    r.shaders(PS_TEXTURE).draw(RECTANGLE_LIST, 3);
    resolve(r, 0, 0, 128, 64, {.to = TARGET});
    r.run();
    finish();
    CHECK_EQUAL(pixel(TARGET, 128, 60, 30), drawn);
    gpu_options.large_copies_unread = false;
    forget_all();
}

static void test_same_copy_again()
{
    // A depth copied twice to the same place: left out, unless something was drawn to the depth or written to the memory between them.
    forget_all();
    const auto draw = [](float z, bool depth) {
        Commands c = setup(160, 0, 128, 64);
        vertices(VERTICES, rectangle(0, 0, 128, 64, z));
        c.reg(RB_DEPTHCONTROL, {depth ? 0x776u : 0x700u}).shaders(PS_CONSTANT).constant(0, 1, 1, 1, 1).draw(RECTANGLE_LIST, 3);
        c.run();
    };
    const auto copy = [](bool left_out) {
        const size_t before = log_lines.size();
        gpu::debug::switches.trace_first = 0, gpu::debug::switches.trace_last = ~0u;
        Commands c = setup(160, 0, 128, 64);
        resolve(c, 0, 0, 128, 64, {.control = 0x100004, .to = TARGET2});
        c.run();
        gpu::debug::switches.trace_first = 1, gpu::debug::switches.trace_last = 0;
        finish();
        CHECK_EQUAL((int)std::count_if(log_lines.begin() + (long)before, log_lines.end(), [](const std::string &l) { return l.find("left out") != std::string::npos; }), (int)left_out);
    };
    draw(0.5f, true), copy(false);
    draw(0.25f, false), copy(true);                             // colour only
    CHECK_EQUAL(pixel(TARGET2, 128, 60, 30) >> 8, depth_to_unorm24(0.5f));
    draw(0.25f, true), copy(false);
    CHECK_EQUAL(pixel(TARGET2, 128, 60, 30) >> 8, depth_to_unorm24(0.25f));
    draw(0.75f, true), copy(false);                             // draws in a row to the same targets, a copy between them
    CHECK_EQUAL(pixel(TARGET2, 128, 60, 30) >> 8, depth_to_unorm24(0.75f));
    memory_will_write(0xA0000000 + TARGET2, 4);
    *(be32 *)physical(TARGET2) = 0;
    copy(false);
    CHECK_EQUAL(pixel(TARGET2, 128, 0, 0) >> 8, depth_to_unorm24(0.75f));
    Commands c = setup(160, 0, 128, 64);                        // another copy to that place
    resolve(c, 0, 0, 128, 64, {.to = TARGET2});
    c.run();
    copy(false);
    CHECK_EQUAL(pixel(TARGET2, 128, 60, 30) >> 8, depth_to_unorm24(0.75f));
    forget_all();
}

static void test_occlusion_and_targets()
{
    uint32_t *report = (uint32_t *)physical(REPORT);
    for (int i = 0; i < 16; i++) report[i] = 0xFFFFFEED;
    Commands c = setup(160, 2, 128, 64);
    resolve(c, 0, 0, 128, 64, {.control = 0x300000 | 1 << 8 | 1 << 9, .clear_depth = 0xFFFFFF00});
    vertices(VERTICES, rectangle(0, 0, 10, 10, 0.5f));
    c.reg(RB_SAMPLE_COUNT_ADDR, {REPORT + 0x20}).packet(PM4_EVENT_WRITE_ZPD, {21});
    c.reg(RB_COLOR_MASK, {0}).reg(RB_DEPTHCONTROL, {2 | 3 << 4 | 0x700}).shaders(PS_CONSTANT).draw(RECTANGLE_LIST, 3).draw(RECTANGLE_LIST, 3);
    c.reg(RB_SAMPLE_COUNT_ADDR, {REPORT}).packet(PM4_EVENT_WRITE_ZPD, {21});
    c.run();
    CHECK_EQUAL(report[0], 0xFFFFFEED);                         // pending until the GPU is done
    finish();
    CHECK_EQUAL(report[4] + report[5] - report[12] - report[13], 2 * 100 * 4), CHECK_EQUAL(report[0], 800), CHECK_EQUAL(report[2], 0);

    // Two targets at once, the second with a mask.
    c = setup(160, 0, 128, 64);
    c.reg(RB_COLOR1_INFO, {48}).reg(RB_BLENDCONTROL1, {NO_BLEND}).reg(RB_COLOR_MASK, {0xF | 0x3 << 4}).shaders(PS_TWO).constant(0, 1, 0, 0, 1).constant(1, 1, 1, 1, 1);
    c.reg(PA_CL_VTE_CNTL, {0x700}).draw(RECTANGLE_LIST, 3).reg(RB_COLOR_MASK, {15});
    resolve(c, 0, 0, 128, 64, {});
    resolve(c, 0, 0, 128, 64, {.control = 0x100001, .to = TARGET2});
    c.run();
    finish();
    CHECK_EQUAL(pixel(TARGET, 128, 2, 2), 0xFF0000FF), CHECK_EQUAL(pixel(TARGET2, 128, 2, 2) & 0xFFFF, 0xFFFF);
}

static void test_ambient_occlusion(bool at_depth_copy, bool reversed)
{
    // A box a little before a wall: with the option on the wall gets darker beside it, and nothing else changes.
    std::vector<uint32_t> seen[2];
    gpu_scene_view.at_zero = reversed ? 100 : 1, gpu_scene_view.at_one = reversed ? 1 : 100, gpu_scene_view.tangent_y = 0.5f, gpu_scene_view.reach = 2;
    gpu_scene_view.width = 128, gpu_scene_view.height = 64, gpu_scene_view.at_depth_copy = at_depth_copy;
    for (int on = 0; on < 2; on++)
    {
        gpu_options.ambient_occlusion = (float)on;
        forget_all();
        Commands c = setup(160, at_depth_copy ? 0 : 2, 128, 64);
        resolve(c, 0, 0, 128, 64, {.control = 0x300000 | 1 << 8 | 1 << 9, .clear_depth = 0xFFFFFF00});
        std::vector<Vertex> v = rectangle(0, 0, 128, 64, reversed ? 0.1f : 0.9f), box = rectangle(0, 0, 32, 64, reversed ? 0.11f : 0.89f);
        v.insert(v.end(), box.begin(), box.end());
        vertices(VERTICES, v);
        c.reg(RB_DEPTHCONTROL, {2 | 4 | 7 << 4 | 0x700}).shaders(PS_CONSTANT).constant(0, 1, 1, 1, 1).draw(RECTANGLE_LIST, 6);
        if (at_depth_copy) resolve(c, 0, 0, 128, 64, {.control = 0x100004, .to = TARGET2});
        resolve(c, 0, 0, 128, 64, {.control = at_depth_copy ? 0x100000u : 0x100060u});
        c.run();
        finish();
        for (uint32_t y = 0; y < 64; y++) for (uint32_t x = 0; x < 128; x++) seen[on].push_back(pixel(TARGET, 128, x, y));
    }
    gpu_options.ambient_occlusion = 0, gpu_scene_view.at_zero = 0, gpu_scene_view.at_depth_copy = false;
    auto at = [&](int on, int x, int y) { return seen[on][(size_t)(y * 128 + x)]; };
    int changed = 0;
    for (int y = 0; y < 64; y++) for (int x = 0; x < 128; x++) changed += at(0, x, y) != 0xFFFFFFFF || ((x < 24 || x > 48) && at(1, x, y) != 0xFFFFFFFF);
    CHECK_EQUAL(changed, 0);
    CHECK((at(1, 34, 32) & 255) < 230 && at(1, 34, 32) >> 24 == 255);
}

static void test_memory(id<MTLDevice> device)
{
    // A depth picture read in another component order in every frame: the old ones must go, not wait for their views.
    size_t first = 0;
    for (int frame = 0; frame < 40; frame++)
    {
        Commands c = setup(1280, 0, 1280, 720);
        vertices(VERTICES, rectangle(0, 0, 1280, 720, 0.5f));
        c.reg(RB_DEPTHCONTROL, {2 | 4 | 7 << 4 | 0x700}).shaders(PS_CONSTANT).constant(0, 1, 1, 1, 1).draw(RECTANGLE_LIST, 3);
        resolve(c, 0, 0, 1280, 720, {.control = 0x100004, .to = TARGET2, .pitch = 1280, .height = 736});
        c.reg(RB_DEPTHCONTROL, {0x700});
        fetch_2d(c, TARGET2, 1280, 1280, 720, TF_24_8);
        c.reg(FETCH_CONSTANTS + 9, {0u << 1});                 // x in all four components
        c.shaders(PS_TEXTURE).draw(RECTANGLE_LIST, 3);
        c.run();
        finish();
        if (frame == 4) first = device.currentAllocatedSize;
    }
    CHECK(device.currentAllocatedSize < first + (100 << 20));
}

static void test_layout_change()
{
    // A clear through one layout must be found by another over the same tiles (640 at 2x, then 1280 at 1x).
    forget_all();
    Commands c = setup(640, 1, 640, 360, 1312);
    resolve(c, 0, 0, 640, 360, {.control = 0x300000 | 1 << 9, .clear_depth = 0x40000000});
    c.run();
    c = setup(1280, 0, 1280, 64, 1312);
    vertices(VERTICES, rectangle(0, 0, 1280, 64, 0.5f));
    c.reg(RB_DEPTHCONTROL, {2 | 1 << 4 | 0x700}).shaders(PS_CONSTANT).constant(0, 1, 1, 1, 1).draw(RECTANGLE_LIST, 3);
    resolve(c, 0, 0, 1280, 64, {.control = 0x100004, .to = TARGET2, .pitch = 1280, .height = 64});
    c.run();
    finish();
    CHECK_EQUAL(pixel(TARGET2, 1280, 700, 20), 0x40000000);

    // So must a picture drawn through one: Direct3D clears a 1280 target at 1x as one of 640 at 4x, by drawing a rectangle.
    forget_all();
    std::vector<Vertex> v = rectangle(0, 0, 640, 32, 0.25f);
    for (const auto &next : {rectangle(320, 0, 640, 32, 0.75f), rectangle(0, 0, 16, 16, 0.5f)}) v.insert(v.end(), next.begin(), next.end());
    vertices(VERTICES, v);
    c = setup(640, 2, 640, 32, 1312);
    c.reg(RB_DEPTHCONTROL, {0x76}).shaders(PS_CONSTANT).constant(0, 1, 0, 0, 1).draw(RECTANGLE_LIST, 3);
    c.packet(PM4_SET_CONSTANT2, {VGT_INDX_OFFSET, 3}).constant(0, 0, 1, 0, 1).draw(RECTANGLE_LIST, 3);
    c.run();
    c = setup(1280, 0, 1280, 64, 1312);
    c.reg(RB_DEPTHCONTROL, {0x76}).packet(PM4_SET_CONSTANT2, {VGT_INDX_OFFSET, 6}).shaders(PS_CONSTANT).constant(0, 0, 0, 1, 1).draw(RECTANGLE_LIST, 3);
    resolve(c, 0, 0, 1280, 64, {.pitch = 1280, .height = 64});
    resolve(c, 0, 0, 1280, 64, {.control = 0x100004, .to = TARGET2, .pitch = 1280, .height = 64});
    c.run();
    finish();
    CHECK_EQUAL(pixel(TARGET, 1280, 4, 4), 0xFFFF0000), CHECK_EQUAL(pixel(TARGET, 1280, 630, 60), 0xFF0000FF), CHECK_EQUAL(pixel(TARGET, 1280, 650, 60), 0xFF00FF00);
    CHECK_EQUAL(pixel(TARGET2, 1280, 4, 4) >> 8, depth_to_unorm24(0.5f)), CHECK_EQUAL(pixel(TARGET2, 1280, 630, 60) >> 8, depth_to_unorm24(0.25f)), CHECK_EQUAL(pixel(TARGET2, 1280, 1270, 60) >> 8, depth_to_unorm24(0.75f));

    // A view that writes only the stencil, or only the depth, must leave the other as it was.
    auto both = [&](uint32_t depth, uint32_t stencil) {
        c = setup(1280, 0, 1280, 64, 1312);
        resolve(c, 0, 0, 1280, 64, {.control = 0x100004, .to = TARGET2, .pitch = 1280, .height = 64});
        c.run(), finish();
        CHECK_EQUAL(pixel(TARGET2, 1280, 4, 4), depth << 8 | stencil), CHECK_EQUAL(pixel(TARGET2, 1280, 1270, 60), depth << 8 | stencil);
    };
    v = rectangle(0, 0, 1280, 64, 0.5f);
    for (const auto &next : {rectangle(0, 0, 640, 32, 0.0f), rectangle(0, 0, 640, 32, 0.25f)}) v.insert(v.end(), next.begin(), next.end());
    vertices(VERTICES, v);
    c = setup(1280, 0, 1280, 64, 1312);
    c.reg(RB_DEPTHCONTROL, {0x8777}).reg(RB_STENCILREFMASK, {0xFFFF03}).packet(PM4_SET_CONSTANT2, {VGT_INDX_OFFSET, 0}).shaders(PS_CONSTANT).constant(0, 0, 0, 1, 1).draw(RECTANGLE_LIST, 3);
    c.run(), both(depth_to_unorm24(0.5f), 3);
    c = setup(640, 2, 640, 32, 1312);
    c.reg(RB_DEPTHCONTROL, {0x8701}).reg(RB_STENCILREFMASK, {0xFFFF09}).packet(PM4_SET_CONSTANT2, {VGT_INDX_OFFSET, 3}).shaders(PS_CONSTANT).constant(0, 0, 0, 1, 1).draw(RECTANGLE_LIST, 3);
    c.run(), both(depth_to_unorm24(0.5f), 9);
    c = setup(640, 2, 640, 32, 1312);
    c.reg(RB_DEPTHCONTROL, {0x76}).packet(PM4_SET_CONSTANT2, {VGT_INDX_OFFSET, 6}).shaders(PS_CONSTANT).constant(0, 0, 0, 1, 1).draw(RECTANGLE_LIST, 3);
    c.run(), both(depth_to_unorm24(0.25f), 9);

    // Also when that view reaches over a picture behind the depth, and only this picture is drawn before it writes again.
    v = rectangle(0, 0, 640, 40, 0.0f);
    const std::vector<Vertex> picture = rectangle(0, 0, 1280, 16, 0.0f);
    const std::vector<Vertex> nearer = rectangle(0, 0, 1280, 64, 0.75f);
    v.insert(v.end(), picture.begin(), picture.end()), v.insert(v.end(), nearer.begin(), nearer.end());
    vertices(VERTICES, v);
    c = setup(1280, 0, 1280, 64, 1312);
    c.reg(RB_DEPTHCONTROL, {0x76}).packet(PM4_SET_CONSTANT2, {VGT_INDX_OFFSET, 6}).shaders(PS_CONSTANT).constant(0, 0, 0, 1, 1).draw(RECTANGLE_LIST, 3);
    c.run(), both(depth_to_unorm24(0.75f), 9);
    const auto stencil_only = [&](uint32_t value) {
        c = setup(640, 2, 640, 40, 1312);
        c.reg(RB_DEPTHCONTROL, {0x8701}).reg(RB_STENCILREFMASK, {0xFFFF00 | value}).packet(PM4_SET_CONSTANT2, {VGT_INDX_OFFSET, 0}).shaders(PS_CONSTANT).constant(0, 0, 0, 1, 1).draw(RECTANGLE_LIST, 3);
        c.run(), both(depth_to_unorm24(0.75f), value);
    };
    stencil_only(5);
    c = setup(1280, 0, 1280, 16, 1312);
    c.reg(RB_COLOR_INFO, {1312 + 64}).reg(RB_DEPTHCONTROL, {0x700}).packet(PM4_SET_CONSTANT2, {VGT_INDX_OFFSET, 3}).shaders(PS_CONSTANT).constant(0, 1, 1, 1, 1).draw(RECTANGLE_LIST, 3);
    c.run();
    stencil_only(7);

    // And when a colour and the depth are drawn to together after it: both keep what they held, and the draw sees the new stencil.
    v = rectangle(0, 0, 640, 32, 0.0f);
    const std::vector<Vertex> left = rectangle(0, 0, 640, 64, 0.0f), all = rectangle(0, 0, 1280, 64, 0.0f);
    v.insert(v.end(), left.begin(), left.end()), v.insert(v.end(), all.begin(), all.end());
    vertices(VERTICES, v);
    c = setup(1280, 0, 1280, 64, 1312);                         // green
    c.reg(RB_COLOR_INFO, {1312 + 64}).reg(RB_DEPTHCONTROL, {0x700}).packet(PM4_SET_CONSTANT2, {VGT_INDX_OFFSET, 6}).shaders(PS_CONSTANT).constant(0, 0, 1, 0, 1).draw(RECTANGLE_LIST, 3);
    c.run();
    for (uint32_t round = 1; round < 4; round++)
    {
        c = setup(640, 2, 640, 32, 1312);
        c.reg(RB_COLOR_MASK, {0}).reg(RB_DEPTHCONTROL, {0x8701}).reg(RB_STENCILREFMASK, {0xFFFF00 | round}).packet(PM4_SET_CONSTANT2, {VGT_INDX_OFFSET, 0}).shaders(PS_CONSTANT).draw(RECTANGLE_LIST, 3);
        c.run();
        c = setup(1280, 0, 1280, 64, 1312);                     // the left half red where the stencil is this round's, then all where it is the last one's: nowhere
        c.reg(RB_COLOR_MASK, {15}).reg(RB_COLOR_INFO, {1312 + 64}).reg(RB_DEPTHCONTROL, {0x201}).reg(RB_STENCILREFMASK, {0xFFFF00 | round}).packet(PM4_SET_CONSTANT2, {VGT_INDX_OFFSET, 3}).shaders(PS_CONSTANT).constant(0, 1, 0, 0, 1).draw(RECTANGLE_LIST, 3);
        c.reg(RB_STENCILREFMASK, {0xFFFF00 | (round - 1)}).packet(PM4_SET_CONSTANT2, {VGT_INDX_OFFSET, 6}).constant(0, 0, 0, 1, 1).draw(RECTANGLE_LIST, 3);
        resolve(c, 0, 0, 1280, 64, {.pitch = 1280, .height = 64});
        c.run(), both(depth_to_unorm24(0.75f), round);
        CHECK_EQUAL(pixel(TARGET, 1280, 4, 4), 0xFF0000FF), CHECK_EQUAL(pixel(TARGET, 1280, 630, 60), 0xFF0000FF), CHECK_EQUAL(pixel(TARGET, 1280, 650, 60), 0xFF00FF00);
    }

    // Such a view that is also drawn to in other ways is a target of its own: its clears stay in it, whatever the large one holds.
    v = rectangle(0, 0, 640, 32, 0.5f);
    v.insert(v.end(), {{-0.5f, -0.5f, 0.25f, 1, {}}, {31.5f, -0.5f, 0.25f, 1, {}}, {-0.5f, 31.5f, 0.25f, 1, {}}});
    vertices(VERTICES, v);
    for (int round = 0; round < 2; round++)
    {
        c = setup(1280, 0, 1280, 64, 1312);
        c.reg(RB_DEPTHCONTROL, {0x76}).packet(PM4_SET_CONSTANT2, {VGT_INDX_OFFSET, 0}).shaders(PS_CONSTANT).constant(0, 0, 0, 1, 1).draw(RECTANGLE_LIST, 3);
        c.run();
        c = setup(640, 2, 640, 32, 1312);
        c.reg(RB_DEPTHCONTROL, {0x76}).packet(PM4_SET_CONSTANT2, {VGT_INDX_OFFSET, 0}).shaders(PS_CONSTANT).constant(0, 1, 0, 0, 1).draw(RECTANGLE_LIST, 3);
        c.packet(PM4_SET_CONSTANT2, {VGT_INDX_OFFSET, 3}).constant(0, 0, 1, 0, 1).draw(TRIANGLE_LIST, 3);
        resolve(c, 0, 0, 640, 32, {.control = 0x100060, .pitch = 640, .height = 32});
        c.run(), finish();
    }
    CHECK_EQUAL(pixel(TARGET, 640, 4, 4), 0xFF00FF00), CHECK_EQUAL(pixel(TARGET, 640, 600, 20), 0xFF0000FF);
}

// A scene that the game draws without multisampling gets the samples of the option, and still finds Direct3D's clears.
static void test_scene_samples()
{
    const auto edge = [] {                                      // pixels between black and white along a slanted edge
        forget_all();
        Commands c = setup(1280, 0, 1280, 64);
        resolve(c, 0, 0, 1280, 64, {.control = 0x300000 | 1 << 8, .clear_colour = 0xFF000000});
        vertices(VERTICES, {{-0.5f, -0.5f, 0, 1, {}}, {63.5f, -0.5f, 0, 1, {}}, {-0.5f, 63.5f, 0, 1, {}}});
        c.shaders(PS_CONSTANT).constant(0, 1, 1, 1, 1).draw(TRIANGLE_LIST, 3);
        resolve(c, 0, 0, 1280, 64, {.pitch = 1280, .height = 64});
        c.run();
        finish();
        int between = 0;
        for (uint32_t y = 0; y < 64; y++) for (uint32_t x = 0; x < 128; x++) if (const uint32_t v = pixel(TARGET, 1280, x, y) & 255; v && v != 255) between++;
        return between;
    };
    gpu_options.least_samples = 4;
    if (gpu_options.resolution_scale == 1) CHECK_EQUAL(edge(), 0);
    gpu_options.scene_pitch = 1280;
    CHECK_EQUAL(edge(), 64);
    test_layout_change();
    gpu_options.scene_pitch = 0, gpu_options.least_samples = 1;
    forget_all();
}

static void test_swap(id<MTLDevice> device, uint32_t scale)
{
    Commands c = setup(1280, 0, 1280, 720);
    resolve(c, 0, 0, 1280, 720, {.control = 0x300000 | 1 << 8, .clear_colour = 0xFF800000});
    vertices(VERTICES, rectangle(0, 0, 640, 720));
    c.shaders(PS_CONSTANT).constant(0, 1, 0, 0, 1).draw(RECTANGLE_LIST, 3);
    resolve(c, 0, 0, 1280, 720, {.pitch = 1280, .height = 720});
    // A ramp that halves everything, written as D3D does.
    c.reg(DC_LUT_RW_MODE, {0}).reg(DC_LUT_RW_INDEX, {0}).reg(DC_LUT_WRITE_EN_MASK, {7});
    for (uint32_t i = 0; i < 256; i++) c.reg(DC_LUT_30_COLOR, {(i * 2) * 0x00100401u}).packet(PM4_COND_WRITE, {3, DC_LUT_30_COLOR, (i * 2) * 0x00100401u, ~0u, DC_LUT_RW_INDEX, i + 1});
    const uint32_t fetch[6] = {0x80000002 | 40u << 22, TARGET | TF_8_8_8_8 | 2 << 6, 1279 | 719 << 13, 0x688u << 1, 0, 1 << 9};
    uint32_t slot[64];
    gpu_write_swap_packet(slot, TARGET, fetch, 1280, 720);
    for (uint32_t v : slot) c.d.push_back(__builtin_bswap32(v));
    // The window hears of a picture when it can take that one, not one before it.
    static std::atomic<int> calls;
    static std::atomic<uint64_t> heard;
    const uint64_t before = gpu_picture().frame;
    calls = 0;
    gpu_set_swap_listener([] { calls++, heard = gpu_picture().frame; });
    c.run();
    finish();
    gpu_set_swap_listener(nullptr);
    CHECK_EQUAL(calls.load(), 1);
    CHECK(heard > before && heard == gpu_picture().frame);
    const GpuPicture p = gpu_picture();
    CHECK(p.texture && p.width == 1280 * scale && p.height == 720 * scale);
    if (!p.texture) return;
    id<MTLCommandBuffer> b = [[device newCommandQueue] commandBuffer];
    id<MTLBuffer> out = [device newBufferWithLength:p.width * p.height * 4 options:MTLResourceStorageModeShared];
    id<MTLBlitCommandEncoder> e = [b blitCommandEncoder];
    [e copyFromTexture:(__bridge id<MTLTexture>)p.texture sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(p.width, p.height, 1)
              toBuffer:out destinationOffset:0 destinationBytesPerRow:p.width * 4 destinationBytesPerImage:p.width * p.height * 4];
    [e endEncoding];
    [b commit], [b waitUntilCompleted];
    const uint32_t *v = (const uint32_t *)out.contents;
    CHECK_EQUAL(v[0], 0xFF00007F), CHECK_EQUAL(v[640 * scale - 1], 0xFF00007F), CHECK_EQUAL(v[640 * scale], 0xFF400000);
}

// The renderer leaves a constant's component order to texture views, for textures with a border too: the border has to go
// through the view's order like a texel does.
void border_order()
{
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    id<MTLLibrary> library = [device newLibraryWithSource:@"#include <metal_stdlib>\nusing namespace metal;\n"
        "kernel void k(texture2d<float> plain [[texture(0)]], texture2d<float> view [[texture(1)]], sampler s [[sampler(0)]], device float4 *out [[buffer(0)]]) {\n"
        "    out[0] = plain.sample(s, float2(-3), level(0)); out[1] = view.sample(s, float2(-3), level(0)); }"
                                                    options:nil error:nil];
    id<MTLComputePipelineState> pipeline = [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"k"] error:nil];
    id<MTLBuffer> out = [device newBufferWithLength:32 options:MTLResourceStorageModeShared];
    id<MTLCommandQueue> commands = [device newCommandQueue];
    const MTLPixelFormat formats[] = {MTLPixelFormatR32Float, MTLPixelFormatRGBA8Unorm};
    for (MTLPixelFormat format : formats)
        for (NSUInteger colour = 0; colour < 3; colour++)          // transparent black, opaque black, opaque white
        {
            MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:4 height:4 mipmapped:NO];
            id<MTLTexture> texture = [device newTextureWithDescriptor:d];
            // w, x, one, zero: every kind of source.
            id<MTLTexture> view = [texture newTextureViewWithPixelFormat:format textureType:MTLTextureType2D levels:NSMakeRange(0, 1) slices:NSMakeRange(0, 1)
                swizzle:MTLTextureSwizzleChannelsMake(MTLTextureSwizzleAlpha, MTLTextureSwizzleRed, MTLTextureSwizzleOne, MTLTextureSwizzleZero)];
            MTLSamplerDescriptor *s = [MTLSamplerDescriptor new];
            s.sAddressMode = s.tAddressMode = MTLSamplerAddressModeClampToBorderColor, s.borderColor = (MTLSamplerBorderColor)colour;
            id<MTLCommandBuffer> work = [commands commandBuffer];
            id<MTLComputeCommandEncoder> e = [work computeCommandEncoder];
            [e setComputePipelineState:pipeline], [e setTexture:texture atIndex:0], [e setTexture:view atIndex:1], [e setSamplerState:[device newSamplerStateWithDescriptor:s] atIndex:0], [e setBuffer:out offset:0 atIndex:0];
            [e dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)], [e endEncoding], [work commit], [work waitUntilCompleted];
            const float *border = (const float *)out.contents, *got = border + 4;
            const float wanted[4] = {border[3], border[0], 1, 0};
            for (int i = 0; i < 4; i++)
                if (got[i] != wanted[i]) printf("border %lu of format %lu, component %d: %g, not %g\n", (unsigned long)colour, (unsigned long)format, i, got[i], wanted[i]), failures++;
        }
}

// What one start needed, prepared; the next start then compiles nothing and draws the same.
static void test_prepared(id<MTLDevice> device, const std::string &folder)
{
    const std::string dir = folder + "/cache";
    std::filesystem::remove_all(dir), std::filesystem::create_directories(dir);
    auto draw = [] { test_shapes(), test_depth_and_stencil(), test_textures(); };
    auto last = [] { for (auto i = log_lines.rbegin(); i != log_lines.rend(); ++i) if (i->starts_with("pipelines: ")) return *i; return std::string(); };
    if (!start(device, dir)) return check(false, "prepared", 0, "start");
    draw(), on_gpu(stop_without_ring);
    CHECK(last().starts_with("pipelines: 0 were prepared"));

    shaders::Cache seen;
    CHECK(shaders::read_cache(dir + "/gpu_pipelines.bin", seen) && !seen.pipelines.empty());
    DrawRecipe recipe;
    auto code = [&](uint64_t hash) { for (auto &s : seen.shaders) if (s.hash == hash) return s.code; return std::vector<uint32_t>(); };
    for (const PipelineKey &k : seen.pipelines) recipe.pairs.push_back({code(k.vertex), code(k.pixel), (bool)k.rectangle, {}, {}}), recipe.blends.push_back(k.pixel ? k.blend[0] : (uint32_t)NO_BLEND);
    std::string error;
    // A pixel shader that exports depth: without a depth surface it is another function, and two pictures at once have one.
    DrawRecipe exporter;
    exporter.pairs.push_back({microcode(VS), microcode(PS_DEPTH)}), exporter.blends = {(uint32_t)NO_BLEND};
    size_t bare = 0, two = 0;
    for (const PipelineKey &k : keys_of(exporter))
    {
        CHECK(!k.pixel || k.depth || k.colour_targets & NO_DEPTH_TARGET), CHECK(!(k.depth && k.colour_targets & NO_DEPTH_TARGET));
        bare += k.pixel && !k.depth, two += k.colour_targets == 3 && k.depth;
    }
    CHECK(bare == 13 && two == 1);                         // 3 sample counts, 2 masks, with and without the alpha test; two pictures
    exporter.pairs[0].generated = 3;
    for (const PipelineKey &k : keys_of(exporter)) CHECK(k.pixel ? k.param_gen && k.param_gen_register == 3 : !k.param_gen);
    // Fewer states, where the port knows how a kind of shader is used.
    DrawRecipe few;
    few.pairs.push_back({microcode(VS), microcode(PS_CONSTANT)}), few.blends = {(uint32_t)NO_BLEND, 0x01000101}, few.float_scene = true;
    const size_t every = keys_of(few).size();
    few.pairs[0].states = {.samples = 1 | 2, .depth = 2, .masks = 2, .formats = 2, .alpha_test = false, .depth_only = false, .any_texture = true};
    const std::vector<PipelineKey> chosen = keys_of(few);
    CHECK(every > 50 && chosen.size() == 4);                    // 2 blend modes, 2 sample counts
    for (const PipelineKey &k : chosen)
        CHECK(k.pixel && k.depth && k.samples < 4 && k.write_mask == 15 && k.colour_format[0] == MTLPixelFormatRGBA16Float && !k.alpha_test && !k.plain_textures);
    few.ten_bit = true, few.pairs[0].states.formats = 8;
    CHECK(keys_of(few).size() == 4 && keys_of(few)[0].colour_format[0] == MTLPixelFormatRGB10A2Unorm);
    few.pairs[0].states.formats = 4;                            // shadow maps of two floats: never by default
    CHECK(keys_of(few).size() == 4 && keys_of(few)[0].colour_format[0] == MTLPixelFormatRG16Float);
    few.pairs[0].states.masks = 4;
    CHECK(keys_of(few).size() == 4 && keys_of(few)[0].write_mask == 8);
    // Single points that only ask what can be seen: the shape alone, once more as points.
    few.pairs[0].states = {.samples = 1, .depth = 2, .masks = 2, .formats = 1, .alpha_test = false, .points = true};
    size_t points = 0, shapes = 0;
    for (const PipelineKey &k : keys_of(few)) points += k.points, shapes += !k.points && !k.pixel, CHECK(!k.points || !k.pixel && k.depth && k.samples == 1);
    CHECK(points == 2 && shapes == 2);                          // with and without a colour target
    // Fewer states, and a pair whose passes name theirs: colour with the alpha test, then depth alone; cut by a plane with 4 samples.
    exporter.pairs[0].states = {.samples = 1, .depth = 2, .masks = 2, .formats = 1, .alpha_test = false, .depth_only = false};
    size_t one = 0;
    for (const PipelineKey &k : keys_of(exporter)) if (k.colour_targets == 1) one++, CHECK(k.pixel && k.depth && k.samples == 1 && k.write_mask == 15 && !k.alpha_test);
    CHECK(one == 1);
    exporter.pairs[0].states = {.samples = 1 | 4, .formats = 1}, exporter.pairs[0].passes = {{0x07060706, 15, true}, {(uint32_t)NO_BLEND, 0, false}};
    exporter.ten_bit = true, exporter.clip_planes = 1;
    size_t passes = 0, cut = 0, colour = 0;
    for (const PipelineKey &k : keys_of(exporter))
    {
        CHECK(k.pixel && k.depth && k.samples != 2 && k.colour_format[0] != MTLPixelFormatRGB10A2Unorm);
        passes++, cut += k.clip_planes == 1 && k.samples == 4, colour += k.write_mask == 15 && k.blend[0] == 0x07060706 && k.alpha_test;
    }
    CHECK(passes == 12 && cut == 4 && colour == 3);
    // A float scene: the same states once more, for its format.
    const std::vector<PipelineKey> plain = keys_of(recipe);
    recipe.float_scene = true;
    size_t floats = 0, colours = 0;
    for (const PipelineKey &k : plain) colours += k.colour_format[0] != 0;
    const std::vector<PipelineKey> both = keys_of(recipe);
    for (const PipelineKey &k : both) floats += k.colour_format[0] == MTLPixelFormatRGBA16Float;
    CHECK(colours && floats == colours && both.size() == plain.size() + colours);
    recipe.float_scene = false;
    int percent = 0;
    void *metal = (__bridge void *)device;
    CHECK(!prepared(metal, dir) && !prepare(metal, recipe, dir, [](int) { return false; }, error) && !prepared(metal, dir) && !std::filesystem::exists(dir + "/prepared.new"));
    const int removed = ArchiveFolder::removed;
    CHECK(prepare(metal, recipe, dir, [&](int p) { return percent = p, true; }, error) && percent == 100 && prepared(metal, dir));
    // A port that prepares the chosen samples only: another choice is not prepared. For the others nothing changes.
    const int samples = gpu_options.least_samples;
    const std::string any = prepared_stamp(device);
    gpu_options.least_samples = 4;
    CHECK(prepared_stamp(device) == any);
    gpu_options.only_chosen_samples = true;
    const std::string four = prepared_stamp(device);
    gpu_options.least_samples = 1;
    CHECK(four != prepared_stamp(device) && four != any && !prepared(metal, dir));
    gpu_options.only_chosen_samples = false, gpu_options.least_samples = samples;
    if (PreparedIndex made; read_prepared(dir + "/prepared", made))     // Metal's working folders: one for each archive, none left
        check(ArchiveFolder::removed - removed == (int)made.archives, "prepared", 0, "Metal's working folders were left behind");

    std::filesystem::remove(dir + "/gpu_pipelines.bin");
    if (!start(device, dir)) return check(false, "prepared", 0, "start again");
    draw(), on_gpu(stop_without_ring);
    check(last().ends_with(" were prepared, 0 compiled during play"), "prepared", 0, last().c_str());

    // Only the general shaders: draws with plain textures take them too, and those of any vertex layout one in open form.
    size_t opened = 0;
    std::vector<FetchRow> rows;
    for (DrawPair &pair : recipe.pairs)
    {
        pair.states.any_texture = true;
        if (std::vector<uint32_t> open = open_form(pair.vertex, rows); !open.empty()) pair.vertex = open, opened++;
    }
#ifdef REAL_TRANSLATOR
    CHECK(opened == recipe.pairs.size());
#endif
    recipe.archive_pipelines = 20;
    CHECK(prepare(metal, recipe, dir, [](int) { return true; }, error));
    PreparedIndex small;                                        // many small files: Metal opens large ones very slowly
    CHECK(read_prepared(dir + "/prepared", small) && small.archives > small.keys.size() / 20);
    std::vector<uint32_t> held(small.archives);
    for (uint16_t a : small.archive_of) held[a]++;
    CHECK(*std::max_element(held.begin(), held.end()) <= 20 && !held.back());
    std::filesystem::remove(dir + "/gpu_pipelines.bin");
    if (!start(device, dir)) return check(false, "prepared", 0, "start with general shaders");
    draw(), on_gpu(stop_without_ring);
    check(last().ends_with(" were prepared, 0 compiled during play"), "general", 0, last().c_str());

    // The same handed over while the game runs, as for shaders it makes itself: no draw has to start one.
    const std::string other = folder + "/handed";
    std::filesystem::remove_all(other), std::filesystem::create_directories(other);
    const size_t before = log_lines.size();
    if (!start(device, other)) return check(false, "prepared", 0, "start without anything prepared");
    prepare_now(recipe);
    draw(), on_gpu(stop_without_ring);
    const auto logged = [&](const char *text) { return std::count_if(log_lines.begin() + (long)before, log_lines.end(), [&](const std::string &l) { return l.find(text) != std::string::npos; }); };
    CHECK(logged("the game made itself") == 1 && logged("compiled during play (") == 0);

    PreparedIndex index;                                        // as after an update of macOS
    CHECK(read_prepared(dir + "/prepared", index));
    index.stamp += "x";
    CHECK(write_prepared(dir + "/prepared", index) && !prepared(metal, dir));
    if (FILE *f = fopen((dir + "/prepared/index.bin").c_str(), "r+")) ftruncate(fileno(f), 100), fclose(f);
    CHECK(!read_prepared(dir + "/prepared", index) && !prepared(metal, dir));
}

static void test_shadow_scale()
{
    SurfaceLayout map, scene;                                   // depth targets: a shadow map and the scene's own
    map.depth = scene.depth = true, map.pitch = 1040, scene.pitch = 1280;
    gpu_options.resolution_scale = 5;
    CHECK(edram::scale_for(map) == 5);                          // the port names none
    gpu_options.shadow_pitch = 1040;
    CHECK(edram::scale_for(map) == 2 && edram::scale_for(scene) == 5);
    map.depth = false;
    CHECK(edram::scale_for(map) == 5);
    map.depth = true, gpu_options.resolution_scale = 1;
    CHECK(edram::scale_for(map) == 1);
    gpu_options.shadow_pitch = 0;
}

int main(int argc, char **argv)
{
    std::string error;
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    if (!device) return printf("no Metal device\n"), 2;
    border_order(), test_shadow_scale();
    if (!memory_init(error)) return printf("%s\n", error.c_str()), 2;
    install_fault_handler();
    worker = std::thread(work);
    const std::string folder = argc > 1 ? argv[1] : ".";
    for (int scale = 1; scale <= 3; scale++)
    {
        gpu_options.resolution_scale = scale;
        if (!start(device)) return 2;
#ifdef REAL_TRANSLATOR
        test_clip_planes();
#endif
        test_shapes(),
        test_indices_and_reuse(),
        test_depth_and_stencil(),
        test_multisampling(),
        test_first_sample(),
        test_textures(),
        test_vertex_textures(),
        test_copied_vertices(),
        test_fixed_point_copies(),
        test_copies_with_exponent(),
        test_partial_copy(),
        test_large_copies_unread(),
        test_same_copy_again(),
        test_occlusion_and_targets(),
        test_ambient_occlusion(false, false),
        test_ambient_occlusion(true, false),
        test_ambient_occlusion(false, true),
        test_layout_change(),
        test_scene_samples(),
        test_memory(device),
        test_tile_masks(),
        test_tiled_scene(),
        test_tiled_opening_clear(),
        test_tiled_nothing();
        test_swap(device, (uint32_t)scale);
        on_gpu(stop_without_ring);
        printf("scale %d: %d failures so far\n", scale, failures);
    }

    // Capture a small frame, play it into wiped memory: the same pixels.
    gpu_options.resolution_scale = 1;
    if (!start(device)) return 2;
    const std::string file = folder + "/test.gpu";
    forget_all();
    on_gpu([&] { CHECK(capture::begin(file.c_str(), state().r, ~0ull, ~0ull)); });
    test_shapes();
    on_gpu(capture::end);
    const uint32_t before = pixel(TARGET, 128, 45, 10);
    forget_all();
    memory_will_write(0xA0000000 + VERTICES, 0x4000000);
    memset(physical(VERTICES), 0, 0x4000000);
    const capture::Reader reader{set_registers, [](uint32_t a, const uint8_t *d, uint32_t n) { memory_will_write(0xA0000000 + a, n), memcpy(physical(a), d, n); }, execute};
    on_gpu([&] { CHECK(capture::read(file.c_str(), reader)); });
    finish();
    CHECK(before == 0xFF00FF00 && pixel(TARGET, 128, 45, 10) == before);
    on_gpu(stop_without_ring);

    test_prepared(device, folder);
    leaving = true, worker.join();

    for (const std::string &line : log_lines) if (line.find("failed") != std::string::npos || line.find("not compile") != std::string::npos) check(false, "log", 0, line.c_str());
    printf("gpu metal test: %s\n", failures ? "FAILED" : "ok");
    return failures != 0;
}
