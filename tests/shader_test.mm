// SPDX-License-Identifier: MIT
// Runs hand-made microcode through the translator on the GPU and checks the numbers. No game data.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include "shader_msl.h"
#include "disc_shaders.h"
#include "ucode_assembler.h"
#include <array>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>

using namespace assembler;
using Float4 = std::array<float, 4>;
using Words = std::vector<uint32_t>;

// The structures of shader_common.metal.inc.
struct Flow { uint32_t bools[8], loops[32]; };
struct Draw
{
    float position_scale[4], position_offset[4];
    uint32_t vte_flags, index_mode, index_endian; int32_t index_offset;
    uint32_t index_first, primitive; float alpha_reference; uint32_t alpha_function;
    float pixel_scale[2], target_size[2];
    uint32_t edge_fix, vertex_count, small_float, alpha_to_mask;
};
struct VertexStream { uint32_t address, size_dwords, endian, stride; };
struct Texture
{
    MTLResourceID t1, t2, t3, tc, samplers[4];
    float size[4], lod_bias;
    uint32_t swizzle, signs, flags;
    float exponent;
    uint32_t reserved[7];
};
static_assert(sizeof(Draw) == 96 && sizeof(Texture) == 128);

static int failures, checks;
static const float inf = INFINITY, nan_ = NAN;
static constexpr int size = 8;                      // the target, in guest pixels

static bool close(float got, float want, float tolerance)
{
    if (std::isnan(want)) return std::isnan(got);
    if (std::isinf(want) || std::isinf(got)) return got == want;
    return std::fabs(got - want) <= tolerance * std::max(1.0f, std::fabs(want));
}
static void expect(const std::string &name, Float4 got, Float4 want, int components = 4, float tolerance = 1e-5f)
{
    checks++;
    bool same = true;
    for (int i = 0; i < components; i++) same &= close(got[size_t(i)], want[size_t(i)], tolerance);
    if (same) return;
    failures++;
    printf("FAIL %s: %g %g %g %g, want %g %g %g %g\n", name.c_str(), got[0], got[1], got[2], got[3], want[0], want[1], want[2], want[3]);
}
static void expect(const std::string &name, bool good)
{
    checks++;
    if (!good) failures++, printf("FAIL %s\n", name.c_str());
}

struct Picture
{
    int width = size;
    std::vector<Float4> pixel;
    std::vector<float> depth;
    Float4 at(int x, int y) const { return pixel[size_t(y * width + x)]; }
};

struct Machine
{
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    id<MTLCommandQueue> queue = [device newCommandQueue];
    id<MTLBuffer> constants[2], flow, draw_buffer, memory, copies, streams, textures, indices;
    NSMutableArray<id<MTLTexture>> *resident = [NSMutableArray new];
    NSMutableArray<id<MTLSamplerState>> *samplers = [NSMutableArray new];
    MTLClearColor clear = MTLClearColorMake(-9, -9, -9, -9);
    int scale = 1;                                  // host pixels per guest pixel
    std::string last_source;

    Machine()
    {
        const auto buffer = [&](size_t bytes) { id<MTLBuffer> b = [device newBufferWithLength:bytes options:MTLResourceStorageModeShared]; memset(b.contents, 0, bytes); return b; };
        constants[0] = buffer(4096), constants[1] = buffer(4096), flow = buffer(sizeof(Flow)), draw_buffer = buffer(sizeof(Draw));
        memory = buffer(1 << 16), copies = buffer(1 << 16), streams = buffer(96 * sizeof(VertexStream)), textures = buffer(32 * sizeof(Texture)), indices = buffer(4096);
        Draw &d = draw();
        // Clip space straight through, w is w.
        for (int i = 0; i < 3; i++) d.position_scale[i] = 1;
        d.vte_flags = 0x43F, d.primitive = 4, d.alpha_function = 7;
        d.pixel_scale[0] = d.pixel_scale[1] = 1, d.target_size[0] = d.target_size[1] = size;
        // Stream 95: a triangle over the whole target: position and a texture coordinate 0..1 over it.
        const float corners[] = {-1, 1, 0, 0, 3, 1, 2, 0, -1, -3, 0, 2};
        write(1000, corners, 12);
        stream(95) = {1000, 12, 2, 0};
    }
    Draw &draw() { return *(Draw *)draw_buffer.contents; }
    Flow &flow_values() { return *(Flow *)flow.contents; }
    VertexStream &stream(int n) { return ((VertexStream *)streams.contents)[n]; }
    Texture &texture(int n) { return ((Texture *)textures.contents)[n]; }
    void constant(int stage, int n, Float4 v) { memcpy((float *)constants[stage].contents + n * 4, v.data(), 16); }
    // Big-endian dwords, as the console's memory holds them.
    void write_words(int address, const Words &values, bool copy = false)
    {
        uint32_t *p = (uint32_t *)(copy ? copies : memory).contents + address;
        for (uint32_t v : values) *p++ = __builtin_bswap32(v);
    }
    void write(int address, const float *values, int count)
    {
        Words w(size_t(count), 0);
        memcpy(w.data(), values, size_t(count) * 4);
        write_words(address, w);
    }

    id<MTLFunction> function(const Words &words, bool pixel, ShaderVariant variant, ShaderInfo &info)
    {
        info = shader_analyse(words.data(), words.size(), pixel);
        if (!info.valid) { printf("not valid: %s\n%s", info.problem.c_str(), shader_disassemble(words.data(), words.size(), pixel).c_str()); return nil; }
        last_source = shader_to_msl(words.data(), words.size(), info, variant);
        MTLCompileOptions *options = [MTLCompileOptions new];
        options.mathMode = MTLMathModeSafe, options.preserveInvariance = YES, options.languageVersion = MTLLanguageVersion3_0;
        NSError *error = nil;
        id<MTLLibrary> library = [device newLibraryWithSource:@((shader_common_source() + last_source).c_str()) options:options error:&error];
        if (!library) printf("%s\n%s\n", error.localizedDescription.UTF8String, last_source.c_str());
        return [library newFunctionWithName:pixel ? @"xe_pixel" : @"xe_vertex"];
    }

    // Every program with vertex fetches runs in open form too, and has to give the same bits.
    int opened = 0;
    Picture run(const Words &vertex, const Words &pixel, ShaderVariant vertex_variant = {}, ShaderVariant pixel_variant = {}, int vertices = 3, int target = 0)
    {
        const Picture picture = run_as_it_is(vertex, pixel, vertex_variant, pixel_variant, vertices, target);
        const std::string source = last_source;
        const Words open = gpu::open_form(vertex, rows);
        if (open.empty()) return picture;
        // Strides stand in the code of these tests; the renderer has them in the stream table.
        const std::vector<uint8_t> table((uint8_t *)streams.contents, (uint8_t *)streams.contents + 96 * sizeof(VertexStream));
        bool one_stride = true;
        uint32_t strides[96];
        std::fill_n(strides, 96, ~0u);
        for (const ShaderStreamUse &u : shader_analyse(vertex.data(), vertex.size(), false).streams)
        {
            const uint32_t stride = u.stride_dwords ? u.stride_dwords : stream(u.constant).stride;
            one_stride &= strides[u.constant] == ~0u || strides[u.constant] == stride;
            strides[u.constant] = stride;
        }
        if (one_stride)
        {
            for (int i = 0; i < 96; i++) if (strides[i] != ~0u) stream(i).stride = strides[i];
            const Picture same = run_as_it_is(open, pixel, vertex_variant, pixel_variant, vertices, target);
            const auto differ = [](float a, float b) { return std::isnan(a) ? !std::isnan(b) : a != b; };
            bool equal = same.pixel.size() == picture.pixel.size();
            for (size_t i = 0; equal && i < picture.pixel.size(); i++)
            {
                for (size_t c = 0; c < 4; c++) equal &= !differ(picture.pixel[i][c], same.pixel[i][c]);
                equal &= !differ(picture.depth[i], same.depth[i]);
            }
            expect("the same in open form", equal), opened++;
            memcpy(streams.contents, table.data(), table.size());
        }
        last_source = source;
        return picture;
    }
    std::vector<gpu::FetchRow> rows;

    Picture run_as_it_is(const Words &vertex, const Words &pixel, ShaderVariant vertex_variant = {}, ShaderVariant pixel_variant = {}, int vertices = 3, int target = 0)
    {
        Picture picture;
        picture.width = size * scale;
        const auto side = NSUInteger(picture.width);
        picture.pixel.assign(side * side, {nan_, nan_, nan_, nan_}), picture.depth.assign(side * side, nan_);
        ShaderInfo vertex_info, pixel_info;
        MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
        d.vertexFunction = function(vertex, false, vertex_variant, vertex_info);
        pixel_variant.interpolators &= vertex_info.interpolators;
        d.fragmentFunction = function(pixel, true, pixel_variant, pixel_info);
        if (!d.vertexFunction || !d.fragmentFunction) return picture;
        for (int i = 0; i < 2; i++)
        {
            d.colorAttachments[NSUInteger(i)].pixelFormat = MTLPixelFormatRGBA32Float;
            if (!(pixel_info.colour_exports & pixel_variant.colour_targets & (1u << i))) d.colorAttachments[NSUInteger(i)].writeMask = MTLColorWriteMaskNone;
        }
        d.depthAttachmentPixelFormat = MTLPixelFormatDepth32Float;
        NSError *error = nil;
        id<MTLRenderPipelineState> pipeline = [device newRenderPipelineStateWithDescriptor:d error:&error];
        if (!pipeline) { printf("%s\n", error.localizedDescription.UTF8String); return picture; }

        const auto attachment = [&](MTLPixelFormat format) {
            MTLTextureDescriptor *t = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:side height:side mipmapped:NO];
            t.usage = MTLTextureUsageRenderTarget, t.storageMode = MTLStorageModeShared;
            return [device newTextureWithDescriptor:t];
        };
        id<MTLTexture> colour[2] = {attachment(MTLPixelFormatRGBA32Float), attachment(MTLPixelFormatRGBA32Float)}, depth = attachment(MTLPixelFormatDepth32Float);
        MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor new];
        for (NSUInteger i = 0; i < 2; i++) pass.colorAttachments[i].texture = colour[i], pass.colorAttachments[i].loadAction = MTLLoadActionClear, pass.colorAttachments[i].storeAction = MTLStoreActionStore, pass.colorAttachments[i].clearColor = clear;
        pass.depthAttachment.texture = depth, pass.depthAttachment.loadAction = MTLLoadActionClear, pass.depthAttachment.storeAction = MTLStoreActionStore, pass.depthAttachment.clearDepth = 1;
        MTLDepthStencilDescriptor *z = [MTLDepthStencilDescriptor new];
        z.depthCompareFunction = MTLCompareFunctionAlways, z.depthWriteEnabled = YES;

        id<MTLCommandBuffer> commands = [queue commandBuffer];
        id<MTLRenderCommandEncoder> encoder = [commands renderCommandEncoderWithDescriptor:pass];
        [encoder setRenderPipelineState:pipeline];
        [encoder setDepthStencilState:[device newDepthStencilStateWithDescriptor:z]];
        [encoder setFrontFacingWinding:MTLWindingClockwise];
        id<MTLBuffer> vertex_buffers[] = {constants[0], flow, draw_buffer, memory, copies, streams, textures, indices};
        for (NSUInteger i = 0; i < 8; i++) [encoder setVertexBuffer:vertex_buffers[i] offset:0 atIndex:i];
        if (vertex_info.open_layout) [encoder setVertexBytes:rows.data() length:rows.size() * sizeof(gpu::FetchRow) atIndex:9];
        id<MTLBuffer> pixel_buffers[] = {constants[1], flow, draw_buffer};
        for (NSUInteger i = 0; i < 3; i++) [encoder setFragmentBuffer:pixel_buffers[i] offset:0 atIndex:i];
        [encoder setFragmentBuffer:textures offset:0 atIndex:6];
        for (id<MTLTexture> t in resident) [encoder useResource:t usage:MTLResourceUsageRead stages:MTLRenderStageVertex | MTLRenderStageFragment];
        [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:NSUInteger(vertices)];
        [encoder endEncoding];
        [commands commit];
        [commands waitUntilCompleted];
        if (commands.error) printf("%s\n", commands.error.localizedDescription.UTF8String), failures++;
        const MTLRegion all = MTLRegionMake2D(0, 0, side, side);
        [colour[target] getBytes:picture.pixel.data() bytesPerRow:side * 16 fromRegion:all mipmapLevel:0];
        [depth getBytes:picture.depth.data() bytesPerRow:side * 4 fromRegion:all mipmapLevel:0];
        return picture;
    }

    // A texture of half floats; `value` gives the texel at (x, y, layer or slice, level).
    void make_texture(int n, MTLTextureType type, int width, int height, int depth, int levels, const std::function<Float4(int, int, int, int)> &value, bool linear = false,
                      MTLPixelFormat format = MTLPixelFormatRGBA16Float)
    {
        MTLTextureDescriptor *d = [MTLTextureDescriptor new];
        d.textureType = type, d.pixelFormat = format, d.width = NSUInteger(width), d.height = NSUInteger(height), d.mipmapLevelCount = NSUInteger(levels);
        const bool volume = type == MTLTextureType3D, cube = type == MTLTextureTypeCube;
        if (volume) d.depth = NSUInteger(depth);
        if (type == MTLTextureType2DArray) d.arrayLength = NSUInteger(depth);
        id<MTLTexture> t = [device newTextureWithDescriptor:d];
        for (int level = 0; level < levels; level++)
            for (int z = 0; z < (cube ? 6 : depth); z++)
            {
                const int w = std::max(width >> level, 1), h = std::max(height >> level, 1);
                std::vector<__fp16> texels;
                std::vector<uint8_t> bytes;
                for (int y = 0; y < h; y++)
                    for (int x = 0; x < w; x++)
                        for (float v : value(x, y, z, level)) texels.push_back(__fp16(v)), bytes.push_back(uint8_t(v));
                const bool half = format == MTLPixelFormatRGBA16Float;
                const size_t row = size_t(w) * (half ? 8 : 4);
                [t replaceRegion:MTLRegionMake3D(0, 0, volume ? NSUInteger(z) : 0, NSUInteger(w), NSUInteger(h), 1) mipmapLevel:NSUInteger(level) slice:volume ? 0 : NSUInteger(z)
                       withBytes:half ? (const void *)texels.data() : bytes.data() bytesPerRow:type == MTLTextureType1D ? 0 : row bytesPerImage:volume ? row * size_t(h) : 0];
            }
        [resident addObject:t];
        Texture &slot = texture(n);
        slot = {};
        (type == MTLTextureType1D ? slot.t1 : volume ? slot.t3 : cube ? slot.tc : slot.t2) = t.gpuResourceID;
        for (int s = 0; s < 4; s++)
        {
            MTLSamplerDescriptor *sampler = [MTLSamplerDescriptor new];
            sampler.minFilter = sampler.magFilter = linear ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
            sampler.mipFilter = levels > 1 ? MTLSamplerMipFilterNearest : MTLSamplerMipFilterNotMipmapped;
            sampler.sAddressMode = sampler.tAddressMode = sampler.rAddressMode = MTLSamplerAddressModeClampToEdge;
            sampler.supportArgumentBuffers = YES;
            id<MTLSamplerState> state = [device newSamplerStateWithDescriptor:sampler];
            [samplers addObject:state];
            slot.samplers[s] = state.gpuResourceID;
        }
        slot.size[0] = float(width), slot.size[1] = float(height), slot.size[2] = float(depth), slot.swizzle = 0x688, slot.exponent = 1;
        slot.flags = (type == MTLTextureType2DArray && depth > 1 ? 1 : 0) | (linear ? 0 : 2 | 4);
    }
};

// Position from stream 95, its texture coordinate in o0.
static Words plain_vertex(std::vector<Instruction> more = {})
{
    std::vector<Instruction> body = {VertexFetch{.dest = 1, .stream = 95}, export_(62, r(1, "xyyy"), "xy"), Alu{.vector = 2, .vector_dest = 62, .vector_mask = "w", .scalar_mask = "w", .exported = true, .export_zero = false}};
    body.push_back(export_(0, r(1, "zwzw")));
    body.insert(body.end(), more.begin(), more.end());
    return program({exec(body, true)});
}

static Words pixel_program(std::vector<Instruction> body, Operand result = r(0))
{
    std::vector<Control> control;
    body.push_back(export_(0, result));
    for (size_t i = 0; i < body.size(); i += 6)
        control.push_back(exec({body.begin() + long(i), body.begin() + long(std::min(i + 6, body.size()))}, i + 6 >= body.size()));
    return program(control);
}

static Float4 pixel(Machine &m, std::vector<Instruction> body, Operand result = r(0)) { return m.run(plain_vertex(), pixel_program(body, result)).at(3, 3); }

static void test_decoder()
{
    // The worked examples of the encoding sheet.
    const Words w = {0x00052002, 0x00011000, 0xC2000000, 0x00002004, 0x00002000, 0,
                     0x05F81000, 0x00390A88, 0x00000008, 0x00082000, 0x4006060A, 0x00000300,
                     0xAC870302, 0xA100004E, 0x81810A14, 0xC90F0004, 0x19006C00, 0x8B010506};
    const std::string listing = shader_disassemble(w.data(), w.size(), false);
    for (const char *part : {"vfetch r1.xyz1, r0.x, vf95, format 57", "stride 8, offset 0", "vfetch_mini r2.zyxw, r0.x, vf0, format 6 8_8_8_8 unsigned normalised, offset 3",
                             "mul r2.xyz_, |r1|, c[10+a0]", "mulsc r3.___w, -c20.x, -r13.z", "(p0) mad_sat r4, r1, c5.xxxx, -c6", "alloc position"})
        expect(std::string("listing has: ") + part, listing.find(part) != std::string::npos);
    const Words more = {0x00012001, 0x00002000, 0, 0xC2085060, 0x3E199F08, 0x7FFFFF04, 0x10180021, 0x1FFFF688, 0x03E141F0};
    const std::string other = shader_disassemble(more.data(), more.size(), true);
    expect("listing of a signed fetch", other.find("vfetch r5.xy0_, r3.w, vf1, format 25 16_16 signed normalised, stride 4, offset -1, exponent -2, rounded") != std::string::npos);
    const Words texture = {0x00011001, 0x00002000, 0, 0x10180021, 0x1FFFF688, 0x03E141F0};
    expect("listing of a texture fetch", shader_disassemble(texture.data(), texture.size(), true).find("tfetch2D r0.xyzw, r1.xy, tf1, bias -0.25, offset 0.5 -0.5 0") != std::string::npos);
    const Words bad = {0x00001001, 0x00002000, 0, 0xC80F8000, 0, 0xFF000000};
    expect("undefined opcode is refused", !shader_analyse(bad.data(), bad.size(), true).valid);
}

static void test_vector_operations(Machine &m)
{
    struct Case { const char *name; int op; Float4 a, b, c, want; };
    const Case cases[] = {
        {"add", 0, {1, 2, 3, 4}, {10, 20, 30, 40}, {}, {11, 22, 33, 44}},
        {"mul", 1, {2, 0, 0, inf}, {3, inf, nan_, 0}, {}, {6, 0, 0, 0}},
        {"max", 2, {1, nan_, 5, -1}, {2, 3, nan_, -2}, {}, {2, 3, nan_, -1}},
        {"min", 3, {1, nan_, 5, -1}, {2, 3, nan_, -2}, {}, {1, 3, nan_, -2}},
        {"seq", 4, {1, nan_, 5, 0}, {1, nan_, 4, 0}, {}, {1, 0, 0, 1}},
        {"sgt", 5, {1, nan_, 5, 0}, {1, 0, 4, 1}, {}, {0, 0, 1, 0}},
        {"sge", 6, {1, nan_, 5, 0}, {1, 0, 4, 1}, {}, {1, 0, 1, 0}},
        {"sne", 7, {1, nan_, 5, 0}, {1, 0, 4, 0}, {}, {0, 1, 1, 0}},
        {"frc", 8, {1.25f, -1.25f, 2, 0.5f}, {}, {}, {0.25f, 0.75f, 0, 0.5f}},
        {"trunc", 9, {1.75f, -1.75f, 2, -0.5f}, {}, {}, {1, -1, 2, 0}},
        {"floor", 10, {1.75f, -1.75f, 2, -0.5f}, {}, {}, {1, -2, 2, -1}},
        {"mad", 11, {2, 0, nan_, -3}, {3, inf, 0, 4}, {1, 7, 8, 5}, {7, 7, 8, -7}},
        {"cndeq", 12, {0, 1, -1, nan_}, {1, 2, 3, 4}, {5, 6, 7, 8}, {1, 6, 7, 8}},
        {"cndge", 13, {0, 1, -1, nan_}, {1, 2, 3, 4}, {5, 6, 7, 8}, {1, 2, 7, 8}},
        {"cndgt", 14, {0, 1, -1, nan_}, {1, 2, 3, 4}, {5, 6, 7, 8}, {5, 2, 7, 8}},
        {"dp4", 15, {1, 2, 3, 0}, {4, 5, 6, inf}, {}, {32, 32, 32, 32}},
        {"dp3", 16, {1, 2, 0, 9}, {4, 5, nan_, 9}, {}, {14, 14, 14, 14}},
        {"dp2add", 17, {1, 2, 9, 9}, {4, 5, 9, 9}, {100, 9, 9, 9}, {114, 114, 114, 114}},
        {"max4", 19, {1, 7, 3, -8}, {}, {}, {7, 7, 7, 7}},
        {"setp_eq_push", 20, {3, 0, 0, 1}, {0, 0, 0, 0}, {}, {4, 4, 4, 4}},
        {"setp_ne_push match", 21, {0, 0, 0, 0}, {2, 0, 0, 0}, {}, {0, 0, 0, 0}},
        {"setp_gt_push", 22, {0, 0, 0, 0}, {-1, 0, 0, 0}, {}, {1, 1, 1, 1}},
        {"setp_ge_push", 23, {0, 0, 0, 0}, {0, 0, 0, 0}, {}, {0, 0, 0, 0}},
        {"kill_gt that spares", 25, {0, 0, 0, 0}, {0, 0, 0, 0}, {}, {0, 0, 0, 0}},
        {"dst", 28, {9, 2, 3, 9}, {9, 5, 9, 7}, {}, {1, 10, 3, 7}},
        {"maxa", 29, {1, 2, 3, 4}, {4, 3, 2, 1}, {}, {4, 3, 3, 4}}};
    for (const Case &k : cases)
    {
        m.constant(1, 0, k.a), m.constant(1, 1, k.b), m.constant(1, 2, k.c);
        expect(k.name, pixel(m, {vector(k.op, 0, "xyzw", {c(0), c(1), c(2)})}), k.want);
        // The same through a partial mask and from registers.
        expect(std::string(k.name) + " masked", pixel(m, {move(0, "xyzw", c(3)), move(3, "xyzw", c(0)), move(4, "xyzw", c(1)), move(5, "xyzw", c(2)), vector(k.op, 0, "yw", {r(3), r(4), r(5)})}),
               {0, k.want[1], 0, k.want[3]});
    }

    const struct { Float4 direction, want; } cube[] = {
        {{5, 1, 2, 0}, {-1, -2, 10, 0}}, {{-5, 1, 2, 0}, {-1, 2, -10, 1}}, {{1, 5, 2, 0}, {2, 1, 10, 2}},
        {{1, -5, 2, 0}, {-2, 1, -10, 3}}, {{1, 2, 5, 0}, {-2, 1, 10, 4}}, {{1, 2, -5, 0}, {-2, -1, -10, 5}}, {{3, 3, 3, 0}, {-3, 3, 6, 4}}};
    for (const auto &k : cube)
    {
        m.constant(1, 0, k.direction);
        expect("cube", pixel(m, {vector(18, 0, "xyzw", {c(0, "zzxy"), c(0, "yxzz")})}), k.want);
    }
}

static void test_scalar_operations(Machine &m)
{
    const float ps = 10;                            // set by the instruction before
    struct Case { const char *name; int op; float a, b, want; };
    const Case cases[] = {
        {"adds", 0, 2, 3, 5}, {"adds_prev", 1, 2, 0, 12}, {"muls", 2, 0, inf, 0}, {"muls", 2, 4, 5, 20}, {"muls_prev", 3, 2, 0, 20},
        {"muls_prev2", 4, 2, 1, 20}, {"muls_prev2 b <= 0", 4, 2, 0, -FLT_MAX}, {"maxs", 5, 2, 3, 3}, {"mins", 6, 2, 3, 2}, {"seqs", 7, 0, 0, 1},
        {"sgts", 8, 0, 0, 0}, {"sges", 9, 0, 0, 1}, {"snes", 10, nan_, 0, 1}, {"frcs", 11, -0.25f, 0, 0.75f}, {"truncs", 12, -1.5f, 0, -1},
        {"floors", 13, -1.5f, 0, -2}, {"exp", 14, 3, 0, 8}, {"logc", 15, 0, 0, -FLT_MAX}, {"log", 16, 8, 0, 3}, {"log of 0", 16, 0, 0, -inf},
        {"rcpc", 17, 0, 0, FLT_MAX}, {"rcpf", 18, 0, 0, 0}, {"rcp", 19, 4, 0, 0.25f}, {"rcp of 0", 19, 0, 0, inf}, {"rsqc", 20, 0, 0, FLT_MAX},
        {"rsqf", 21, 0, 0, 0}, {"rsq", 22, 4, 0, 0.5f}, {"rsq of 0", 22, 0, 0, inf}, {"maxas", 23, 2, 3, 3}, {"maxasf", 24, 2, 3, 3}, {"subs", 25, 2, 3, -1},
        {"subs_prev", 26, 2, 0, -8}, {"setp_eq", 27, 0, 0, 0}, {"setp_ne", 28, 0, 0, 1}, {"setp_gt", 29, 1, 0, 0}, {"setp_ge", 30, -1, 0, 1},
        {"setp_inv 1", 31, 1, 0, 0}, {"setp_inv 0", 31, 0, 0, 1}, {"setp_inv 3", 31, 3, 0, 3}, {"setp_pop", 32, 3, 0, 2}, {"setp_pop to 0", 32, 1, 0, 0},
        {"setp_clr", 33, 0, 0, FLT_MAX}, {"setp_rstr", 34, 2, 0, 2}, {"kills_eq", 35, 1, 0, 0}, {"kills_one", 39, 0, 0, 0},
        {"sqrt", 40, 9, 0, 3}, {"sin", 48, 1, 0, sinf(1)}, {"cos", 49, 1, 0, cosf(1)}, {"retain_prev", 50, 0, 0, ps}};
    m.constant(1, 1, {ps, 0, 0, 0});
    for (const Case &k : cases)
    {
        m.constant(1, 0, {k.a, k.b, 0, 0});
        expect(k.name, pixel(m, {scalar(5, 0, "", c(1), 'x', 'x'), scalar(k.op, 0, "xyzw", c(0), 'x', 'y')}), {k.want, k.want, k.want, k.want});
    }
    // Constant and temporary: r13.z and c20.x, number and flags spread as the sheet's example (c).
    m.constant(1, 20, {7, 0, 0, 0}), m.constant(1, 0, {2, 3, 4, 5});
    for (const auto &[op, want] : std::map<int, float>{{43, -7 * -4.0f}, {45, -7 + -4.0f}, {47, -7 - -4.0f}})
    {
        Instruction i;
        i.w[0] = uint32_t(op) << 26 | 0xFu << 20, i.w[1] = 0x0100004E, i.w[2] = 0xC2000014;
        expect("constant with temporary", pixel(m, {move(13, "xyzw", c(0)), i}), {want, want, want, want});
    }
}

static void test_operands(Machine &m)
{
    m.constant(1, 0, {1, 2, 3, 4}), m.constant(1, 1, {-5, 6, -7, 8}), m.constant(1, 2, {2.5f, 0, 0, -3});
    for (int i = 10; i < 20; i++) m.constant(1, i, {float(i), float(i) + 0.5f, 0, 1});
    expect("swizzle", pixel(m, {move(0, "xyzw", c(0, "wzyx"))}), {4, 3, 2, 1});
    expect("negate and absolute", pixel(m, {vector(0, 0, "xyzw", {-absolute(c(1)), absolute(c(1, "yyyy"))})}), {1, 0, -1, -2});
    expect("absolute temporary", pixel(m, {move(1, "xyzw", c(1)), vector(0, 0, "xyzw", {-absolute(r(1)), c(0)})}), {-4, -4, -4, -4});
    expect("mask keeps the rest", pixel(m, {move(0, "xyzw", c(0)), move(0, "yw", c(1))}), {1, 6, 3, 8});
    expect("clamp", pixel(m, {Alu{.vector = 2, .vector_dest = 0, .vector_mask = "xyzw", .sources = {c(1), c(1)}, .vector_clamp = true}}), {0, 1, 0, 1});
    // The scalar result is clamped when written, ps keeps the full value.
    expect("scalar clamp", pixel(m, {move(0, "xyzw", c(3)), Alu{.sources = {r(0), r(0), c(0)}, .scalar = 5, .scalar_dest = 0, .scalar_mask = "x", .scalar_clamp = true}, scalar(50, 0, "y", c(0), 'x')}), {1, 4, 0, 0});
    // Both parts read the old registers.
    expect("co-issue swaps", pixel(m, {move(0, "xyzw", c(0)), Alu{.vector = 2, .vector_dest = 0, .vector_mask = "x", .sources = {r(0, "yyyy"), r(0, "yyyy"), r(0, "xxxx")}, .scalar = 5, .scalar_dest = 0, .scalar_mask = "y"}}),
           {2, 1, 3, 4});
    expect("scalar write wins", pixel(m, {Alu{.vector = 2, .vector_dest = 0, .vector_mask = "xyzw", .sources = {c(0), c(0), c(1, "xxxx")}, .scalar = 5, .scalar_dest = 0, .scalar_mask = "y"}}), {1, -5, 3, 4});
    // a0: rounded (maxa, maxas) or not (maxasf); relative constants; both ends of the range.
    const auto with_a0 = [&](Instruction set, int base, Float4 want, const char *name) {
        expect(name, pixel(m, {set, Alu{.vector = 2, .vector_dest = 0, .vector_mask = "xyzw", .sources = {relative(c(base)), relative(c(base))}, .base_a0 = true}}), want);
    };
    with_a0(vector(29, 1, "", {c(2, "xxxx"), c(2)}), 10, {13, 13.5f, 0, 1}, "maxa rounds");
    with_a0(scalar(23, 1, "", c(2), 'x'), 10, {13, 13.5f, 0, 1}, "maxas rounds");
    with_a0(scalar(24, 1, "", c(2), 'x'), 10, {12, 12.5f, 0, 1}, "maxasf does not");
    with_a0(scalar(24, 1, "", c(2), 'w'), 2, {0, 0, 0, 0}, "constant below 0");
    with_a0(scalar(24, 1, "", c(2), 'x'), 254, {0, 0, 0, 0}, "constant past 255");
    // One address per instruction: the first constant is relative, the second not.
    expect("relative flag of one operand", pixel(m, {scalar(24, 1, "", c(2), 'x'), Alu{.vector = 0, .vector_dest = 0, .vector_mask = "xyzw", .sources = {relative(c(10)), c(10)}, .base_a0 = true}}), {22, 23, 0, 2});
}

static void test_predicates_and_exports(Machine &m)
{
    m.constant(1, 0, {1, 2, 3, 4}), m.constant(1, 1, {0, 1, -1, 5});
    expect("predicated instructions", pixel(m, {move(0, "xyzw", c(3)), scalar(27, 1, "", c(1), 'x'), move(0, "x", c(0)).when(true), move(0, "y", c(0)).when(false), scalar(28, 1, "", c(1), 'x'), move(0, "z", c(0)).when(true), move(0, "w", c(0)).when(false)}), {1, 0, 0, 4});
    expect("setp_clr", pixel(m, {scalar(27, 1, "", c(1), 'x'), scalar(33, 1, "", c(1), 'x'), move(0, "xyzw", c(0)).when(false)}), {1, 2, 3, 4});
    // Export: vector, scalar, constant 1 and constant 0 components in one instruction.
    const Instruction mixed = Alu{.vector = 2, .vector_dest = 0, .vector_mask = "xw", .sources = {c(0), c(0), c(1, "wwww")}, .scalar = 5, .scalar_mask = "yw", .exported = true, .export_zero = true};
    expect("export constants", m.run(plain_vertex(), program({exec({export_(0, c(0, "wwww")), mixed}, true)})).at(2, 2), {1, 5, 0, 1});
    const Instruction partial = Alu{.vector = 2, .vector_dest = 0, .vector_mask = "x", .sources = {c(0), c(0)}, .exported = true};
    expect("export in parts", m.run(plain_vertex(), program({exec({export_(0, c(1)), partial}, true)})).at(2, 2), {1, 1, -1, 5});

    ShaderVariant two;
    two.colour_targets = 3;
    const Words outputs = program({exec({export_(0, c(0)), export_(1, c(1)), export_(61, c(0, "xxxx"), "x")}, true)});
    m.constant(1, 0, {0.25f, 2, 3, 4});
    expect("second colour", m.run(plain_vertex(), outputs, {}, two, 3, 1).at(2, 2), {0, 1, -1, 5});
    const Picture one = m.run(plain_vertex(), outputs, {}, {}, 3, 1);
    expect("target that is not there", one.at(2, 2), {-9, -9, -9, -9});
    expect("depth export", {one.depth[9], 0, 0, 0}, {0.25f, 0, 0, 0});

    // Kill: x of the texture coordinate against 0.5.
    m.constant(1, 0, {0.5f, 0.5f, 0.5f, 0.5f});
    const Picture killed = m.run(plain_vertex(), program({exec({vector(25, 1, "", {r(0, "xxxx"), c(0)}), export_(0, c(1))}, true)}));
    expect("kill spares", killed.at(3, 3), {0, 1, -1, 5}), expect("kill removes", killed.at(4, 3), {-9, -9, -9, -9});
    const Picture scalar_kill = m.run(plain_vertex(), program({exec({vector(0, 1, "x", {r(0, "xxxx"), -c(0)}), scalar(36, 1, "", r(1), 'x'), export_(0, c(1))}, true)}));
    expect("scalar kill spares", scalar_kill.at(3, 3), {0, 1, -1, 5}), expect("scalar kill removes", scalar_kill.at(4, 3), {-9, -9, -9, -9});

    // A target of 7e3 floats holds 0 to 31.875, and alpha 0 to 1; one of plain floats takes everything.
    m.constant(1, 0, {-2, 0.5f, 40, 3});
    expect("float target", m.run(plain_vertex(), outputs, {}, two, 3, 0).at(2, 2), {-2, 0.5f, 40, 3});
    m.draw().small_float = 1;
    expect("7e3 target", m.run(plain_vertex(), outputs, {}, two, 3, 0).at(2, 2), {0, 0.5f, 31.875f, 1});
    expect("7e3 target beside another", m.run(plain_vertex(), outputs, {}, two, 3, 1).at(2, 2), {0, 1, -1, 5});
    m.draw().small_float = 0;
    m.constant(1, 0, {0.5f, 0.5f, 0.5f, 0.5f});

    ShaderVariant alpha;
    alpha.alpha_test = true;
    m.draw().alpha_reference = 0.5f;
    const bool left[8] = {false, true, false, true, false, true, false, true}, right[8] = {false, false, false, false, true, true, true, true};
    for (uint32_t f = 0; f < 8; f++)
    {
        m.draw().alpha_function = f;
        const Picture p = m.run(plain_vertex(), program({exec({export_(0, r(0, "xxxx"))}, true)}), {}, alpha);
        expect("alpha function " + std::to_string(f), (p.at(1, 1)[0] > -1) == left[f] && (p.at(6, 1)[0] > -1) == right[f]);
    }
    m.draw().alpha_function = 7;

    // Alpha to mask: of the 16 thresholds of 2x2 pixels with 4 samples each, as many are passed as alpha says.
    m.draw().alpha_to_mask = 0x100 | 0x87;
    m.constant(1, 0, {0, 0.25f, 0.5f, 1});
    for (int part = 0; part < 4; part++)
    {
        const std::string swizzle(4, "xyzw"[part]);
        const Picture p = m.run(plain_vertex(), program({exec({export_(0, c(0, swizzle.c_str()))}, true)}), {}, alpha);
        int drawn = 0;
        for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) drawn += p.at(x, y)[0] > -1;
        expect("alpha to mask " + std::to_string(part), drawn == (int[]){0, 4, 8, 16}[part]);
    }
    m.draw().alpha_to_mask = 0;

    ShaderVariant generated;
    generated.param_gen = true, generated.param_gen_register = 1;
    m.scale = 2, m.draw().pixel_scale[0] = m.draw().pixel_scale[1] = 2;
    expect("param_gen in guest pixels", m.run(plain_vertex(), program({exec({export_(0, r(1))}, true)}), {}, generated).at(11, 6), {5, 3, 0, 0});
    m.scale = 1, m.draw().pixel_scale[0] = m.draw().pixel_scale[1] = 1;
}

static void test_control_flow(Machine &m)
{
    for (int i = 0; i < 256; i++) m.constant(1, i, {float(i), 1, 0, 0});
    m.flow_values().bools[133 >> 5] = 1u << (133 & 31);
    m.flow_values().loops[3] = 3 | 2 << 8 | 2 << 16;            // 3 times, aL = 2, 4, 6
    m.flow_values().loops[4] = 2 | 0 << 8 | 1 << 16;
    m.flow_values().loops[5] = 0;
    m.flow_values().loops[6] = 3 | 10 << 8 | 0xFF << 16;        // aL = 10, 9, 8
    const Instruction add_relative = vector(0, 0, "x", {r(0), relative(c(100))}), count = vector(0, 0, "y", {r(0), c(0, "yyyy")});
    const Control clear = exec({move(0, "xyzw", c(0, "xxxx"))}), end = exec({export_(0, r(0))}, true);
    const auto run = [&](const char *name, std::vector<Control> control, Float4 want) {
        expect(name, m.run(plain_vertex(), program(control)).at(3, 3), want, 2);
        return m.last_source.find("switch (pc)") != std::string::npos;
    };
    bool machine = run("loop", {clear, loop_start(3, 4), exec({add_relative, count}), loop_end(3, 2), end}, {312, 3});
    machine |= run("loop with a negative step", {clear, loop_start(6, 4), exec({add_relative, count}), loop_end(6, 2), end}, {327, 3});
    machine |= run("loop of 0", {clear, loop_start(5, 4), exec({add_relative, count}), loop_end(5, 2), end}, {0, 0});
    // Inner aL 0, 1 for each of the outer 2, 4, 6; the outer aL is back after the inner loop.
    machine |= run("nested loops", {clear, loop_start(3, 7), loop_start(4, 5), exec({add_relative, count}), loop_end(4, 3), exec({add_relative}), loop_end(3, 2), end}, {603 + 312, 6});
    machine |= run("repeat keeps aL", {clear, loop_start(3, 7), loop_start(4, 5, true), exec({add_relative, count}), loop_end(4, 3), exec({count}), loop_end(3, 2), end}, {2 * 312 + 3, 9});
    // Leaves when y reaches 2.
    machine |= run("predicated break", {clear, loop_start(3, 5), exec({add_relative, count, vector(0, 1, "x", {r(0, "yyyy"), -c(2, "xxxx")}), scalar(30, 1, "", r(1), 'x')}), {}, loop_end(3, 2, true, true), end}, {206, 2});
    machine |= run("bool constants", {clear, exec_bool(133, true, {count}), exec_bool(134, true, {count}), exec_bool(134, false, {count}), end}, {0, 2});
    machine |= run("end that is not taken", {clear, exec_bool(134, true, {export_(0, c(9))}, true), exec({count}), end}, {0, 1});
    machine |= run("end that is taken", {clear, exec_bool(133, true, {export_(0, c(9))}, true), end}, {9, 1});
    machine |= run("predicated block", {clear, exec({scalar(27, 1, "", c(0), 'x')}), exec_predicate(true, {count}), exec_predicate(false, {count}), exec_predicate(true, {export_(0, c(9)).when(true)}, true), end}, {9, 1});
    machine |= run("predicated end that is not taken", {clear, exec({scalar(28, 1, "", c(0), 'x')}), exec_predicate(true, {export_(0, c(9))}, true), exec({count}), end}, {0, 1});
    machine |= run("jump over", {clear, jump_bool(3, 133, true), exec({count}), exec({count}), end}, {0, 1});
    machine |= run("jump not taken", {clear, jump_bool(3, 134, true), exec({count}), exec({count}), end}, {0, 2});
    expect("nested programs need no switch", !machine);
    machine = run("jump", {clear, jump(3), exec({count}), exec({count}), end}, {0, 1});
    // Main: call 5, count, call 5, end. 5: count, return.
    machine &= run("call and return", {clear, call(5), exec({count}), call(5), end, exec({count, add_relative}), ret()}, {200, 3});
    machine &= run("jump back", {clear, exec({count, vector(0, 1, "x", {r(0, "yyyy"), -c(5, "xxxx")}), scalar(30, 1, "", r(1), 'x')}), jump_predicate(1, false), end}, {0, 5});
    // The same loops through the general form: a jump that does nothing forces it.
    machine &= run("loops in the general form", {clear, jump(2), loop_start(3, 8), loop_start(4, 6), exec({add_relative, count}), loop_end(4, 4), exec({add_relative}), loop_end(3, 3), end}, {603 + 312, 6});
    machine &= run("break in the general form", {clear, jump(2), loop_start(3, 5), exec({add_relative, count, vector(0, 1, "x", {r(0, "yyyy"), -c(2, "xxxx")}), scalar(30, 1, "", r(1), 'x')}), loop_end(3, 3, true, true), end}, {206, 2});
    expect("the others use one", machine);
    // Registers through aL: r2, r4, r6 = 1 each time.
    Alu relative_write{.vector = 2, .vector_dest = 1, .vector_mask = "x", .sources = {relative(c(100)), relative(c(100))}, .dest_relative = true};
    run("relative registers", {clear, loop_start(3, 4), exec({relative_write}), loop_end(3, 2), exec({move(0, "x", r(3)), move(0, "y", r(7, "xxxx"))}), end}, {102, 106});
}

// The value of one vertex fetch, passed on flat.
static Float4 fetched(Machine &m, std::vector<Instruction> fetches, Operand result = r(2))
{
    std::vector<Instruction> body = fetches;
    body.push_back(export_(0, result));
    ShaderVariant flat;
    flat.flat = 1;
    const Words vertex = program({exec(body), exec({VertexFetch{.dest = 1, .stream = 95}, export_(62, r(1, "xyyy"), "xy"), Alu{.vector = 2, .vector_dest = 62, .vector_mask = "w", .scalar_mask = "w", .exported = true}}, true)});
    return m.run(vertex, program({exec({export_(0, r(0))}, true)}), {}, flat).at(3, 3);
}

static void test_vertex_fetch(Machine &m)
{
    m.stream(0) = {200, 64, 2, 0};
    struct Case { const char *name; VertexFetch fetch; Words words; Float4 want; };
    const auto f = [](int format, bool is_signed, bool integer, bool no_zero = false, int exponent = 0) { return VertexFetch{.dest = 2, .format = format, .stride = 0, .is_signed = is_signed, .integer = integer, .no_zero = no_zero, .exponent = exponent}; };
    const Case cases[] = {
        {"8888 unorm", f(6, false, false), {0xFF80007F}, {127 / 255.0f, 0, 128 / 255.0f, 1}},
        {"8888 uint", f(6, false, true), {0xFF80007F}, {127, 0, 128, 255}},
        {"8888 snorm", f(6, true, false), {0x7F80FF81}, {-1, -1 / 127.0f, -1, 1}},
        {"8888 snorm no zero", f(6, true, false, true), {0x7F80FF00}, {1 / 255.0f, -1 / 255.0f, -1, 1}},
        {"8888 sint", f(6, true, true), {0x7F80FF81}, {-127, -1, -128, 127}},
        {"2_10_10_10 unorm", f(7, false, false), {3u << 30 | 1023u << 20 | 512u << 10 | 1}, {1 / 1023.0f, 512 / 1023.0f, 1, 1}},
        {"2_10_10_10 snorm", f(7, true, false), {2u << 30 | 512u << 20 | 511u << 10 | 1023}, {-1 / 511.0f, 1, -1, -1}},
        {"10_11_11 sint", f(16, true, true), {512u << 22 | 1023u << 11 | 2047}, {-1, 1023, -512, 0}},
        {"11_11_10 uint", f(17, false, true), {2047u << 21 | 5u << 10 | 1023}, {1023, 5, 2047, 0}},
        {"16_16 snorm", f(25, true, false), {0x7FFF8000}, {-1, 1, 0, 0}},
        {"16_16 sint, exponent", f(25, true, true, false, -2), {0x0004FFFC}, {-1, 1, 0, 0}},
        {"16_16_16_16 unorm", f(26, false, false), {0xFFFF0000, 0x8000FFFF}, {0, 1, 1, 32768 / 65535.0f}},
        {"half x 2", f(31, false, false), {0xC0003C00}, {1, -2, 0, 0}},
        {"half, large and denormal", f(32, false, false), {0x7C000001, 0xFFFF7BFF}, {1 / 16777216.0f, 65536, 65504, -131008}},
        {"32 uint", f(33, false, true), {70000}, {70000, 0, 0, 0}},
        {"32_32 sint", f(34, true, true), {0xFFFFFFFF, 5}, {-1, 5, 0, 0}},
        {"32 x 4 unorm", f(35, false, false), {0xFFFFFFFF, 0, 0x80000000, 0}, {1, 0, 0.5f, 0}},
        {"float", f(36, false, false), {0x40490FDB}, {3.14159265f, 0, 0, 0}},
        {"float2", f(37, false, false, false, 3), {0x3F800000, 0xBF800000}, {8, -8, 0, 0}},
        {"float3", f(57, false, false), {0x3F800000, 0xBF800000, 0x40000000}, {1, -1, 2, 0}},
        {"float4", f(38, false, false), {0x3F800000, 0xBF800000, 0x40000000, 0x40400000}, {1, -1, 2, 3}}};
    for (const Case &k : cases)
    {
        m.write_words(200, k.words);
        expect(k.name, fetched(m, {k.fetch}), k.want, 4, 1e-6f);
    }

    // Endian modes on the memory bytes 01 02 03 04.
    m.write_words(200, {0x01020304});
    const float bytes[4][4] = {{1, 2, 3, 4}, {2, 1, 4, 3}, {4, 3, 2, 1}, {3, 4, 1, 2}};
    for (uint32_t endian = 0; endian < 4; endian++)
    {
        m.stream(0).endian = endian;
        const float *b = bytes[endian];
        expect("endian " + std::to_string(endian), fetched(m, {f(6, false, true)}), {b[0], b[1], b[2], b[3]});
    }
    m.stream(0).endian = 2;

    Words numbers;
    for (uint32_t i = 0; i < 32; i++) numbers.push_back(i);
    m.write_words(200, numbers);
    m.constant(0, 0, {2.5f, 7, 0, 0}), m.constant(0, 1, {30, -1, 0, 0});
    const Instruction index = move(3, "xyzw", c(0)), far = move(3, "xyzw", c(1));
    const auto ints = [](VertexFetch v) { v.dest = 2, v.integer = true; return v; };
    const VertexFetch base{.format = 35, .stride = 4, .source = 3};
    expect("index is cut", fetched(m, {index, ints(base)}), {8, 9, 10, 11});
    VertexFetch rounded = base, negative = base, swizzled = base, mini = base, two = base, one = base;
    rounded.rounded = true, negative.offset = -3, swizzled.swizzle = "z1_0";
    expect("index is rounded", fetched(m, {index, ints(rounded)}), {12, 13, 14, 15});
    expect("negative offset", fetched(m, {index, ints(negative)}), {5, 6, 7, 8});
    expect("destination swizzle", fetched(m, {index, move(2, "xyzw", c(0, "yyyy")), ints(swizzled)}), {10, 1, 7, 0});
    // The mini fetch uses the base without the full fetch's offset, even when the index register changed.
    mini.mini = true, mini.offset = 1, mini.source = 0, mini.stride = 0, mini.stream = 0;
    expect("mini fetch", fetched(m, {index, ints(negative), move(3, "xyzw", c(1)), ints(mini)}), {9, 10, 11, 12});
    m.stream(0).size_dwords = 31, one.stride = 1;
    expect("past the end reads 0", fetched(m, {far, ints(one)}), {30, 0, 0, 0});
    two.stride = 1, two.source = 3;
    m.constant(0, 1, {-1, 0, 0, 0});
    expect("before the start reads 0", fetched(m, {far, ints(two)}), {0, 0, 1, 2});
    m.write_words(40, {70, 71, 72, 73}, true);
    m.stream(0) = {0x80000000 | 40, 4, 2, 0};
    expect("the frame's copies", fetched(m, {ints(VertexFetch{.format = 35, .stride = 0})}), {70, 71, 72, 73});
}

static void test_indices_and_primitives(Machine &m)
{
    // Stream 1: x, y in guest pixels, u, v.
    const auto vertices = [&](std::vector<Float4> list) {
        for (size_t i = 0; i < list.size(); i++) m.write(int(400 + i * 4), list[i].data(), 4);
        m.stream(1) = {400, uint32_t(list.size() * 4), 2, 0};
    };
    const Words vertex = program({exec({VertexFetch{.dest = 1, .stream = 1}, export_(62, r(1, "xyyy"), "xy"), Alu{.vector = 2, .vector_dest = 62, .vector_mask = "w", .scalar_mask = "w", .exported = true}, export_(0, r(1, "zwzw"))}, true)});
    const Words show = program({exec({export_(0, r(0))}, true)});
    Draw before = m.draw(), &d = m.draw();
    const auto check = [&](const std::string &name, const Picture &p, float left, float top, float right, float bottom, const std::function<Float4(float, float)> &want) {
        bool same = true;
        for (int y = 0; y < p.width; y++)
            for (int x = 0; x < p.width; x++)
            {
                const float px = (float(x) + 0.5f) / float(m.scale), py = (float(y) + 0.5f) / float(m.scale);
                const bool inside = px >= left && px < right && py >= top && py < bottom;
                const Float4 w = inside ? want(px, py) : Float4{-9, -9, -9, -9}, g = p.at(x, y);
                same &= close(g[0], w[0], 1e-4f) && close(g[1], w[1], 1e-4f);
            }
        expect(name, same);
    };
    // Screen-space draw: pixels, D3D 9 pixel centres (half a pixel added).
    const auto pixels = [&] {
        d.position_scale[0] = 2.0f / size, d.position_scale[1] = -2.0f / size, d.position_offset[0] = 1.0f / size - 1, d.position_offset[1] = 1 - 1.0f / size;
        d.vte_flags = 0x300;
    };
    pixels();
    ShaderVariant rectangle;
    rectangle.rectangle = true;
    const auto uv = [](float x, float y) { return Float4{(x - 1.5f) * 0.1f, (y - 2.5f) * 0.2f, 0, 0}; };
    const Float4 a = {1, 2, 0, 0}, b = {6, 2, 0.5f, 0}, c4 = {6, 7, 0.5f, 1}, e = {1, 7, 0, 1};
    const std::vector<std::vector<Float4>> orders = {{a, b, e}, {b, c4, a}, {b, a, e}, {e, a, b}, {c4, e, b}, {a, e, c4}};
    d.primitive = 8;
    for (size_t i = 0; i < orders.size(); i++)
    {
        vertices(orders[i]);
        check("rectangle, order " + std::to_string(i), m.run(vertex, show, rectangle, {}, 6), 1.5f, 2.5f, 6.5f, 7.5f, uv);
    }
    // At twice the resolution the left and top edge of the target move out by half a guest pixel.
    vertices({{0, 0, 0, 0}, {4, 0, 0, 0}, {0, 8, 0, 0}});
    m.scale = 2, d.edge_fix = 1;
    const auto zero = [](float, float) { return Float4{0, 0, 0, 0}; };
    check("edge fix", m.run(vertex, show, rectangle, {}, 6), 0, 0, 4.5f, 9, zero);
    d.edge_fix = 0;
    check("no edge fix", m.run(vertex, show, rectangle, {}, 6), 0.5f, 0.5f, 4.5f, 9, zero);
    m.scale = 1;

    // Quads and a fan from index buffers in every form. Vertex 0 is far away and must not be used.
    vertices({{-90, -90, 9, 9}, a, b, c4, e, e, c4});
    uint32_t *words = (uint32_t *)m.indices.contents;
    const auto quad = [&](const std::string &name, int count) { check(name, m.run(vertex, show, {}, {}, count), 1.5f, 2.5f, 6.5f, 7.5f, uv); };
    d.primitive = 13, d.index_first = 1, d.index_offset = 1;
    const uint16_t halves[] = {9, 0, 1, 2, 3, 0};
    for (uint32_t endian = 0; endian < 4; endian++)
    {
        for (int i = 0; i < 6; i++) ((uint16_t *)words)[endian == 3 ? i ^ 1 : i] = endian == 1 || endian == 2 ? __builtin_bswap16(halves[i]) : halves[i];
        d.index_mode = 1, d.index_endian = endian;
        quad("quad, 16 bit indices, endian " + std::to_string(endian), 6);
    }
    for (int i = 0; i < 6; i++) words[i] = __builtin_bswap32(halves[i]);
    d.index_mode = 2, d.index_endian = 2;
    quad("quad, 32 bit indices", 6);
    d.primitive = 5;
    quad("fan", 6);
    d.primitive = 14, d.index_offset = 0;
    const uint32_t strip[] = {9, 1, 2, 4, 3};
    for (int i = 0; i < 5; i++) words[i] = __builtin_bswap32(strip[i]);
    quad("quad strip", 6);
    d = before;

    // Clip space with 1/w and with x, y, z already divided by it: w = 2 has no effect on the place.
    pixels();
    d.vte_flags = 0x300;
    m.constant(0, 0, {0.5f, 0.5f, 0.5f, 0.5f});
    vertices({{-0.5f, -0.5f, 0, 0}, {15.5f, -0.5f, 0, 0}, {-0.5f, 15.5f, 0, 0}});
    const Words half_w = program({exec({VertexFetch{.dest = 1, .stream = 1}, export_(62, r(1, "xyzz"), "xyz"), export_(62, c(0), "w"), export_(0, r(1, "xyxy"))}, true)});
    const Picture divided = m.run(half_w, show);
    expect("reciprocal w", divided.at(2, 5), {2, 5, 0, 0}, 2);
    d = before;

    // Vertex kill: bit pattern of z in register 63.
    m.constant(0, 1, {1, 0, 1, 0});
    const Words dropped = program({exec({VertexFetch{.dest = 1, .stream = 95}, export_(62, r(1, "xyyy"), "xy"), Alu{.vector = 2, .vector_dest = 62, .vector_mask = "w", .scalar_mask = "w", .exported = true}, export_(63, c(1), "xyz"), export_(0, r(1))}, true)});
    expect("dropped vertices", m.run(dropped, show).at(3, 3), {-9, -9, -9, -9});
    // An interpolator the vertex shader does not write reads 0.
    expect("missing interpolator", m.run(plain_vertex(), program({exec({export_(0, r(5))}, true)})).at(3, 3), {0, 0, 0, 0});
}

static void test_textures(Machine &m)
{
    // Texel = (x, y, level, layer) of an 8 x 8 texture with 4 levels.
    const auto place = [](int x, int y, int z, int level) { return Float4{float(x), float(y), float(level), float(z)}; };
    m.make_texture(0, MTLTextureType2DArray, 8, 8, 1, 4, place);
    m.constant(1, 0, {2.5f / 8, 5.5f / 8, 0, 0}), m.constant(1, 1, {2.5f, 5.5f, 2, -1}), m.constant(1, 2, {0, 1, 0.5f, 0.25f});
    const Instruction at = move(0, "xyzw", c(0)), texels = move(0, "xyzw", c(1));
    expect("2D", pixel(m, {at, TextureFetch{}}), {2, 5, 0, 0});
    expect("coordinate and destination swizzle", pixel(m, {at, TextureFetch{.swizzle = "y_1x", .coordinates = "yxx"}}), {2, 5.5f / 8, 1, 5});
    expect("offset", pixel(m, {at, TextureFetch{.offset_x = 2, .offset_y = -4}}), {3, 3, 0, 0});
    expect("half texel offset", pixel(m, {at, TextureFetch{.offset_x = 3}}), {4, 5, 0, 0});
    expect("texel coordinates", pixel(m, {texels, TextureFetch{.unnormalised = true, .offset_y = 2}}), {2, 6, 0, 0});
    // Levels: the sum is the level itself without a computed one, else a bias on it (here the coordinates stand still).
    expect("instruction level", pixel(m, {at, TextureFetch{.computed_lod = false, .bias = 32}}), {0, 1, 2, 0});
    expect("register level", pixel(m, {at, TextureFetch{.op = 24, .source = 0, .coordinates = "xxx"}, move(1, "xyzw", c(1)), TextureFetch{.op = 24, .source = 1, .coordinates = "zzz"}, TextureFetch{.computed_lod = false, .register_lod = true, .bias = -16}}), {1, 2, 1, 0});
    m.texture(0).lod_bias = 1;
    expect("constant's bias", pixel(m, {at, TextureFetch{.computed_lod = false, .bias = 16}}), {0, 1, 2, 0});
    m.texture(0).lod_bias = 0;
    // The coordinate of the triangle times 2: two texels a pixel, level 1. A bias moves from there.
    const Instruction twice = vector(0, 0, "xyzw", {r(0), r(0)});
    const auto level_of = [&](const char *name, TextureFetch f, float want) { expect(name, {pixel(m, {twice, f})[2], 0, 0, 0}, {want, 0, 0, 0}); };
    level_of("computed level", {}, 1);
    level_of("bias on the computed level", {.bias = 16}, 2);
    expect("register level is a bias", {pixel(m, {twice, move(1, "xyzw", c(1)), TextureFetch{.op = 24, .source = 1, .coordinates = "zzz"}, TextureFetch{.register_lod = true}})[2], 0, 0, 0}, {3, 0, 0, 0});
    expect("getLOD", pixel(m, {twice, TextureFetch{.op = 17}}), {1, 0, 0, 0}, 4, 1e-2f);
    expect("getGradients", pixel(m, {TextureFetch{.op = 18}}), {1 / 8.0f, 0, 0, 1 / 8.0f});
    m.constant(1, 3, {4 / 8.0f, 0, 0, 0}), m.constant(1, 4, {0, 4 / 8.0f, 0, 0});
    const Instruction gradients[] = {move(1, "xyzw", c(3)), move(2, "xyzw", c(4)), TextureFetch{.op = 25, .source = 1}, TextureFetch{.op = 26, .source = 2}};
    expect("register gradients", {pixel(m, {at, gradients[0], gradients[1], gradients[2], gradients[3], TextureFetch{.register_gradients = true}})[2], 0, 0, 0}, {2, 0, 0, 0});
    expect("register gradients with bias", {pixel(m, {at, gradients[0], gradients[1], gradients[2], gradients[3], TextureFetch{.register_gradients = true, .bias = -16}})[2], 0, 0, 0}, {1, 0, 0, 0});

    // Predicated: a skipped fetch writes nothing, and the level stays right where the condition changes inside a quad.
    const Picture split = m.run(plain_vertex(), pixel_program({vector(0, 1, "x", {r(0, "xxxx"), -c(5, "xxxx")}), scalar(29, 1, "", r(1), 'x'), Instruction(TextureFetch{.dest = 2}).when(true), Instruction(TextureFetch{.op = 24, .source = 1}).when(true)}, r(2)));
    m.constant(1, 5, {2.6f / 8, 0, 0, 0});
    const Picture predicated = m.run(plain_vertex(), pixel_program({vector(0, 1, "x", {r(0, "xxxx"), -c(5, "xxxx")}), scalar(29, 1, "", r(1), 'x'), Instruction(TextureFetch{.dest = 2}).when(true)}, r(2)));
    expect("fetch under a condition", split.at(1, 1), {1, 1, 0, 0});
    expect("skipped fetch", predicated.at(2, 4), {0, 0, 0, 0}), expect("taken beside a skipped one", predicated.at(3, 4), {3, 4, 0, 0});

    // The constant's swizzle, signs, exponent. Bytes 0, 64, 129, 255.
    m.make_texture(1, MTLTextureType2DArray, 1, 1, 1, 1, [](int, int, int, int) { return Float4{0, 64, 129, 255}; }, false, MTLPixelFormatRGBA8Unorm);
    const auto constant_form = [&](const char *name, uint32_t swizzle, uint32_t signs, float exponent, uint32_t flags, Float4 want) {
        m.texture(1).swizzle = swizzle, m.texture(1).signs = signs, m.texture(1).exponent = exponent, m.texture(1).flags = flags;
        expect(name, pixel(m, {TextureFetch{.texture = 1}}), want, 4, 1e-4f);
    };
    constant_form("plain texel", 0x688, 0, 1, 0, {0, 64 / 255.0f, 129 / 255.0f, 1});
    constant_form("swizzle z y x 1", 2 | 1 << 3 | 0 << 6 | 5 << 9, 0, 1, 0, {129 / 255.0f, 64 / 255.0f, 0, 1});
    constant_form("swizzle w 0 1 x", 3 | 4 << 3 | 5 << 6 | 0 << 9, 0, 2, 0, {2, 0, 1, 0});
    constant_form("signed", 0x688, 0x55, 1, 0, {0, 64 / 127.0f, -1, -1 / 127.0f});
    constant_form("signed view", 0x688, 0x55, 1, 8, {0, 64 / 255.0f, 129 / 255.0f, 1});
    constant_form("biased and exponent", 0x688, 0xAA, 4, 0, {-4, (128 / 255.0f - 1) * 4, (258 / 255.0f - 1) * 4, 4});
    constant_form("gamma", 0x688, 0xFF, 1, 0, {0, 32 / 255.0f - 0.0625f, 129 / 255.0f - 0.25f, 1});

    // Shapes. 3D and stacked use the same instruction.
    m.make_texture(2, MTLTextureType3D, 4, 4, 4, 1, place);
    m.make_texture(3, MTLTextureType2DArray, 4, 4, 5, 1, place);
    m.make_texture(4, MTLTextureType1D, 8, 1, 1, 1, place);
    m.constant(1, 6, {2.5f / 4, 1.5f / 4, 3.5f / 4, 0}), m.constant(1, 7, {2.5f, 1.5f, 3, 0});
    expect("3D", pixel(m, {move(0, "xyzw", c(6)), TextureFetch{.texture = 2, .dimension = 2}}), {2, 1, 0, 3});
    expect("3D offset", pixel(m, {move(0, "xyzw", c(6)), TextureFetch{.texture = 2, .dimension = 2, .offset_z = -4}}), {2, 1, 0, 1});
    expect("stacked", pixel(m, {move(0, "xyzw", c(7)), TextureFetch{.texture = 3, .dimension = 2, .unnormalised = true}}), {2, 1, 0, 3});
    expect("1D", pixel(m, {at, TextureFetch{.texture = 4, .dimension = 0}}), {2, 0, 0, 0});

    // Cube, the way a compiled shader does it: cube, divide by the major axis, + 1.5, fetch with (s, t, face).
    m.make_texture(5, MTLTextureTypeCube, 16, 16, 1, 1, place);
    m.constant(1, 9, {1.5f, 0, 0, 0});
    const Float4 directions[] = {{4, 1.1f, 2.2f, 0}, {-4, 1.1f, 2.2f, 0}, {1.1f, 4, 2.2f, 0}, {1.1f, -4, 2.2f, 0}, {1.1f, 2.2f, 4, 0}, {1.1f, 2.2f, -4, 0}};
    const float st[6][2] = {{-2.2f, -1.1f}, {2.2f, -1.1f}, {1.1f, 2.2f}, {1.1f, -2.2f}, {1.1f, -2.2f}, {-1.1f, -2.2f}};
    for (int face = 0; face < 6; face++)
    {
        m.constant(1, 8, directions[face]);
        Alu divide = {.vector = 11, .vector_dest = 0, .vector_mask = "xy", .sources = {r(0), r(1, "wwww"), c(9, "xxxx")}};
        const Float4 want = {floorf((st[face][0] / 4 + 1) * 8), floorf((st[face][1] / 4 + 1) * 8), 0, float(face)};
        expect("cube face " + std::to_string(face), pixel(m, {vector(18, 0, "xyzw", {c(8, "zzxy"), c(8, "yxzz")}), scalar(19, 1, "w", absolute(r(0)), 'z'), divide, TextureFetch{.texture = 5, .dimension = 3, .coordinates = "yxw"}}), want);
    }

    // Weights: fractions of the bilinear filter; none when the filter is point.
    m.constant(1, 0, {2.75f / 8, 5.25f / 8, 0, 0});
    expect("getWeights", pixel(m, {at, TextureFetch{.op = 19, .mag = 1, .min = 1, .mip = 1, .computed_lod = false, .bias = 20}}), {0.25f, 0.75f, 0, 0.25f});
    expect("getWeights of a point filter", pixel(m, {at, TextureFetch{.op = 19, .mag = 0, .min = 0, .mip = 0, .computed_lod = false, .bias = 20}}), {0, 0, 0, 0});
    m.constant(1, 0, {7.75f / 8, 5.25f / 8, 0, 0});
    expect("border fraction without border", pixel(m, {at, TextureFetch{.op = 16, .mag = 1}}), {0, 0, 0, 0});
    m.texture(0).flags = 16;
    expect("border fraction", pixel(m, {at, TextureFetch{.op = 16, .mag = 1}}), {0.25f, 0, 0, 0});

    // Filters of the instruction get their own sampler slots, repeated ones share.
    const Words filters = pixel_program({at, TextureFetch{.dest = 1}, TextureFetch{.dest = 2, .mag = 0, .min = 0}, TextureFetch{.dest = 3}, TextureFetch{.dest = 4, .texture = 1}});
    const ShaderInfo info = shader_analyse(filters.data(), filters.size(), true);
    expect("sampler slots", info.textures.size() == 3 && info.textures[0].sampler == 0 && info.textures[1].sampler == 1 && info.textures[1].mag == 0 && info.textures[2].sampler == 0);

    // A vertex shader has no derivatives: level 0 plus the sum.
    m.constant(0, 0, {2.5f / 8, 5.5f / 8, 0, 0});
    m.texture(0).flags = 0;
    expect("fetch in a vertex shader", fetched(m, {move(3, "xyzw", c(0)), TextureFetch{.dest = 2, .source = 3}}), {2, 5, 0, 0});
}

static void test_analysis()
{
    const Words w = program({exec({vector(0, 1, "xyzw", {r(0), c(5)}), TextureFetch{.dest = 2, .source = 3, .texture = 7}, export_(0, r(2)), export_(61, r(1), "x")}), exec_bool(40, true, {vector(24, 9, "", {c(200), r(9)})}, true)});
    const ShaderInfo i = shader_analyse(w.data(), w.size(), true);
    expect("interpolators read", i.interpolators == (1u << 0 | 1u << 3 | 1u << 9));
    ShaderVariant no_depth;
    no_depth.depth_target = false;
    expect("depth without a target", shader_to_msl(w.data(), w.size(), i, {}).find("[[depth") != std::string::npos && shader_to_msl(w.data(), w.size(), i, no_depth).find("[[depth") == std::string::npos);
    expect("exports", i.colour_exports == 1 && i.exports_depth && i.kills && !i.memory_export);
    expect("constants", i.constants_used[0] == 1ull << 5 && i.constants_used[3] == 1ull << (200 - 192) && !i.relative_constants);
    expect("bools and registers", i.bools_used[1] == 1u << 8 && i.registers == 10);
    const Words v = program({exec({VertexFetch{.stream = 95, .stride = 8}, export_(62, r(1)), export_(3, r(1)), export_(63, r(1), "x")}, true)});
    const ShaderInfo j = shader_analyse(v.data(), v.size(), false);
    expect("vertex exports", j.interpolators == 8 && j.exports_point_size && j.streams.size() == 1 && j.streams[0].constant == 95 && j.streams[0].stride_dwords == 8);
}

int main()
{
    @autoreleasepool
    {
        test_decoder(), test_analysis();
        const auto with_machine = [](void (*test)(Machine &)) { @autoreleasepool { Machine m; test(m); } };
        with_machine(test_vector_operations), with_machine(test_scalar_operations), with_machine(test_operands), with_machine(test_predicates_and_exports);
        with_machine(test_control_flow), with_machine(test_vertex_fetch), with_machine(test_indices_and_primitives), with_machine(test_textures);
        printf("shader test: %d checks, %d failures\n", checks, failures);
        return failures != 0;
    }
}
