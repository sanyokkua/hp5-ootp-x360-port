// SPDX-License-Identifier: MIT
// Copyright (c) 2026 sanyokkua and contributors
#import "occlusion.h"
#include "../x360.h"
#import "edram.h"
#import "metal_queue.h"
#include <cmath>
#include <map>

SceneView gpu_scene_view;

namespace gpu::occlusion
{
namespace
{
NSString *const SOURCE = @R"(
#include <metal_stdlib>
using namespace metal;
struct Seen { float2 size, tangent; float a, b, reach, strength, fade_from, fade_to, way; int step; };  // depth d is at a / (way * (b - d)); way is -1 when near is 1

struct Flat { depth2d<float> t; float at(int2 c) const { return t.read(uint2(clamp(c, int2(0), int2(t.get_width(), t.get_height()) - 1))); } };
struct Many { depth2d_ms<float> t; float at(int2 c) const { return t.read(uint2(clamp(c, int2(0), int2(t.get_width(), t.get_height()) - 1)), 0); } };

float3 at_distance(constant Seen &u, int2 c, float z) { return float3(((float2(c) + 0.5) / u.size * 2 - 1) * u.tangent, 1) * z; }
template <typename Depth> float distance(constant Seen &u, Depth depth, int2 c) { return u.a / max(u.way * (u.b - depth.at(c)), 1e-9); }
template <typename Depth> float3 place(constant Seen &u, Depth depth, int2 c)
{
    c = clamp(c, int2(0), int2(u.size) - 1);
    return at_distance(u, c, distance(u, depth, c));
}

// The distances of every step-th pixel, both ways: the others read many of them, and the small picture is read much faster.
template <typename Depth> void thin(constant Seen &u, Depth depth, texture2d<float, access::write> far, uint2 p)
{
    far.write(distance(u, depth, min(int2(p) * u.step, int2(u.size) - 1)), p);
}

constant float2 AROUND[12] = {{1.0000000, 0.0000000}, {-0.7373689, 0.6754903}, {0.0874257, -0.9961710}, {0.6084389, 0.7936007}, {-0.9847135, -0.1741818}, {0.8437552, -0.5367282}, {-0.2596041, 0.9657151}, {-0.4609072, -0.8874483}, {0.9393214, 0.3430384}, {-0.9243455, 0.3815567}, {0.4238457, -0.9057344}, {0.2992842, 0.9541640}};     // each 137.5 degrees on
// At every step-th pixel: how much of the half sphere over the surface is closed off nearby.
template <typename Depth> void find(constant Seen &u, Depth depth, texture2d<float> thinned, texture2d<float, access::write> shade, uint2 p)
{
    const int2 c = min(int2(p) * u.step, int2(u.size) - 1);
    const float3 here = place(u, depth, c);
    const float far = 1 - smoothstep(u.fade_from, u.fade_to, here.z);
    if (far <= 0) return shade.write(0, p);
    // the surface, by the nearer neighbour on each side: at an edge the other is something else's
    const float3 right = place(u, depth, c + int2(1, 0)) - here, left = here - place(u, depth, c - int2(1, 0));
    const float3 below = place(u, depth, c + int2(0, 1)) - here, above = here - place(u, depth, c - int2(0, 1));
    const int2 last = int2(u.size) - 1;                         // past the picture's edge there is no neighbour
    float3 n = cross(c.x == 0 || (c.x < last.x && dot(right, right) < dot(left, left)) ? right : left,
                     c.y == 0 || (c.y < last.y && dot(below, below) < dot(above, above)) ? below : above);
    n *= dot(n, here) > 0 ? -1 : 1;
    n = normalize(n);
    const float reach = clamp(u.reach / (here.z * u.tangent.y) * u.size.y * 0.5, 3.0, u.size.y * 0.08);     // pixels
    const uint2 cell = p & 3;
    const float turn = float((cell.x + cell.y * 4) * 7 & 15) * (M_PI_F / 8), cs = cos(turn), sn = sin(turn);
    float lost = 0;
    for (int i = 0; i < 12; i++)
    {
        const float2 to = AROUND[i];
        const int2 q = clamp(int2(p) + int2(rint(float2(cs * to.x - sn * to.y, sn * to.x + cs * to.y) * reach * (float(i) + 0.5) / float(12 * u.step))), int2(0), int2(thinned.get_width(), thinned.get_height()) - 1);
        const float3 v = at_distance(u, q * u.step, thinned.read(uint2(q)).r) - here;
        const float d2 = max(dot(v, v), 1e-8);
        lost += max(dot(n, v) * rsqrt(d2) - 0.1, 0.0) * max(1 - d2 / (u.reach * u.reach), 0.0);
    }
    shade.write(saturate(lost / 12 * 3.2) * far, p);
}

// For each pixel the mean of its 16 neighbours at the same distance, read four at a time.
template <typename Depth> float smooth(constant Seen &u, Depth depth, texture2d<float> thinned, texture2d<float> found, uint2 p)
{
    constexpr sampler four(coord::pixel, address::clamp_to_edge, filter::nearest);
    const float own = distance(u, depth, int2(p));
    if (own > u.fade_to) return 0;
    const float2 base = floor((float2(p) - 0.5) / float(u.step));            // the corner between the first four
    float sum = 0, weights = 0;
    for (int i = 0; i < 4; i++)
    {
        const float2 at = base + float2(i & 1, i >> 1) * 2;
        const float4 apart = (thinned.gather(four, at) - own) / own;
        const float4 w = 1 / (1 + apart * apart * 4e4);         // half a percent apart is another surface
        sum += dot(w, found.gather(four, at)), weights += dot(w, 1);
    }
    return sum / max(weights, 1e-4) * u.strength;
}
kernel void thin_1(constant Seen &u [[buffer(0)]], depth2d<float> d [[texture(0)]], texture2d<float, access::write> t [[texture(1)]], uint2 p [[thread_position_in_grid]]) { thin(u, Flat{d}, t, p); }
kernel void find_1(constant Seen &u [[buffer(0)]], depth2d<float> d [[texture(0)]], texture2d<float, access::write> s [[texture(1)]], texture2d<float> t [[texture(3)]], uint2 p [[thread_position_in_grid]]) { find(u, Flat{d}, t, s, p); }
kernel void thin_ms(constant Seen &u [[buffer(0)]], depth2d_ms<float> d [[texture(0)]], texture2d<float, access::write> t [[texture(1)]], uint2 p [[thread_position_in_grid]]) { thin(u, Many{d}, t, p); }
kernel void find_ms(constant Seen &u [[buffer(0)]], depth2d_ms<float> d [[texture(0)]], texture2d<float, access::write> s [[texture(1)]], texture2d<float> t [[texture(3)]], uint2 p [[thread_position_in_grid]]) { find(u, Many{d}, t, s, p); }

vertex float4 over_vertex(uint n [[vertex_id]]) { return float4(n == 1 ? 3 : -1, n == 2 ? 3 : -1, 0, 1); }
fragment float4 over_1(float4 at [[position]], constant Seen &u [[buffer(0)]], depth2d<float> d [[texture(0)]], texture2d<float> f [[texture(1)]], texture2d<float> t [[texture(2)]]) { return float4(0, 0, 0, smooth(u, Flat{d}, t, f, uint2(at.xy))); }
fragment float4 over_ms(float4 at [[position]], constant Seen &u [[buffer(0)]], depth2d_ms<float> d [[texture(0)]], texture2d<float> f [[texture(1)]], texture2d<float> t [[texture(2)]]) { return float4(0, 0, 0, smooth(u, Many{d}, t, f, uint2(at.xy))); }
)";

struct { float size[2], tangent[2], a, b, reach, strength, fade_from, fade_to, way; int step; } seen;
id<MTLLibrary> library;
std::map<std::string, id<MTLComputePipelineState>> kernels;
std::map<uint32_t, id<MTLRenderPipelineState>> over;            // by format and samples
id<MTLDepthStencilState> no_depth;
id<MTLTexture> thinned, found;
uint32_t done_frame = ~0u;
bool broken;

void fail(NSError *e)
{
    broken = true;
    x360_log("gpu", "no ambient occlusion: %s", e ? e.localizedDescription.UTF8String : "a shader is missing");
}

bool load()
{
    if (library || broken) return !broken;
    NSError *e = nil;
    library = [queue::device() newLibraryWithSource:SOURCE options:nil error:&e];
    if (!library) return fail(e), false;
    for (const char *name : {"thin_1", "thin_ms", "find_1", "find_ms"})
        if (!(kernels[name] = [queue::device() newComputePipelineStateWithFunction:[library newFunctionWithName:@(name)] error:&e])) return fail(e), false;
    MTLDepthStencilDescriptor *d = [MTLDepthStencilDescriptor new];
    no_depth = [queue::device() newDepthStencilStateWithDescriptor:d];
    return true;
}

id<MTLRenderPipelineState> over_pipeline(MTLPixelFormat format, int samples)
{
    auto &p = over[(uint32_t)format << 8 | (uint32_t)samples];
    if (p) return p;
    MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
    d.vertexFunction = [library newFunctionWithName:@"over_vertex"], d.fragmentFunction = [library newFunctionWithName:samples > 1 ? @"over_ms" : @"over_1"];
    d.rasterSampleCount = (NSUInteger)samples;
    MTLRenderPipelineColorAttachmentDescriptor *c = d.colorAttachments[0];
    c.pixelFormat = format, c.blendingEnabled = YES;
    c.sourceRGBBlendFactor = MTLBlendFactorZero, c.destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    c.writeMask = MTLColorWriteMaskRed | MTLColorWriteMaskGreen | MTLColorWriteMaskBlue;
    NSError *e = nil;
    if (!(p = [queue::device() newRenderPipelineStateWithDescriptor:d error:&e])) fail(e);
    return p;
}

id<MTLTexture> sized(id<MTLTexture> old, NSUInteger w, NSUInteger h, MTLPixelFormat format = MTLPixelFormatR8Unorm)
{
    if (old.width == w && old.height == h) return old;
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:w height:h mipmapped:NO];
    d.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite, d.storageMode = MTLStorageModePrivate;
    return [queue::device() newTextureWithDescriptor:d];        // command buffers keep the old one while they need it
}
} // namespace

void start()
{
    if (!(gpu_options.ambient_occlusion > 0) || !load()) return;
    for (MTLPixelFormat format : {MTLPixelFormatRGBA8Unorm, MTLPixelFormatRGBA16Float})
        for (int samples : {1, 2, 4}) over_pipeline(format, samples);
}
void forget_all() { done_frame = ~0u; }
void stop() { library = nil, no_depth = nil, thinned = found = nil, kernels.clear(), over.clear(), broken = false, done_frame = ~0u; }

void before_resolve(const uint32_t *r, const ResolveInfo &info, TilePass pass, uint32_t frame)
{
    const float strength = gpu_options.ambient_occlusion;
    const SceneView &v = gpu_scene_view;
    const bool early = v.at_depth_copy;
    if (!(strength > 0) || done_frame == frame || !info.copies || info.depth != early || !(early || info.surface.msaa) || pass == TilePass::Later) return;
    const float near = v.at_zero, far = v.at_one;
    if (!(near > 0) || !(far > 0) || near == far) return;
    Surface *colour = edram::known(early ? colour_layout(r, 0) : info.surface), *depth = edram::known(depth_layout(r));
    edram::Pixels c, d;
    if (!edram::pixels(colour, c) || !edram::pixels(depth, d) || c.samples != d.samples || c.scale != d.scale) return;
    const NSUInteger w = v.width * (NSUInteger)c.scale, h = v.height * (NSUInteger)c.scale;
    if (c.texture.width < w || c.texture.height < h || d.texture.width < w || d.texture.height < h || !load()) return;
    done_frame = frame;

    const int step = std::max(2, c.scale);                      // never coarser than the console's pixels
    const NSUInteger wide = (w + (NSUInteger)step - 1) / (NSUInteger)step, high = (h + (NSUInteger)step - 1) / (NSUInteger)step;
    thinned = sized(thinned, wide, high, MTLPixelFormatR32Float), found = sized(found, wide, high);
    seen = {{(float)w, (float)h}, {v.tangent_x, v.tangent_y}, near * far / std::abs(far - near), far / (far - near), v.reach, strength, v.reach * 50, v.reach * 90, far > near ? 1.0f : -1.0f, step};
    const bool many = d.samples > 1;
    id<MTLComputeCommandEncoder> e = queue::compute("ambient occlusion");
    [e setBytes:&seen length:sizeof seen atIndex:0];
    [e setTexture:d.texture atIndex:0];
    [e setComputePipelineState:kernels[many ? "thin_ms" : "thin_1"]];
    [e setTexture:thinned atIndex:1];
    [e dispatchThreads:MTLSizeMake(wide, high, 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)];
    [e setTexture:thinned atIndex:3];
    [e setComputePipelineState:kernels[many ? "find_ms" : "find_1"]];
    [e setTexture:found atIndex:1];
    [e dispatchThreads:MTLSizeMake(wide, high, 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)];

    edram::Target target;
    target.colour[0] = colour;
    const edram::Pass &p = edram::open_pass(target, (int)v.width, (int)v.height, nil, false);     // without the depth, which is read here
    id<MTLRenderPipelineState> pipeline = over_pipeline(c.texture.pixelFormat, p.samples);
    if (pipeline)
    {
        [p.encoder setRenderPipelineState:pipeline];
        [p.encoder setDepthStencilState:no_depth];
        [p.encoder setViewport:{0, 0, (double)w, (double)h, 0, 1}];
        [p.encoder setScissorRect:{0, 0, w, h}];
        [p.encoder setCullMode:MTLCullModeNone];
        [p.encoder setFragmentBytes:&seen length:sizeof seen atIndex:0];
        [p.encoder setFragmentTexture:d.texture atIndex:0];
        [p.encoder setFragmentTexture:found atIndex:1];
        [p.encoder setFragmentTexture:thinned atIndex:2];
        [p.encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    }
    queue::end_encoder();                                       // the renderer's own state starts anew
}
} // namespace gpu::occlusion
