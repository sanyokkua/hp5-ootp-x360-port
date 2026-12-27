// SPDX-License-Identifier: MIT
// Copyright (c) 2026 sanyokkua and contributors
// The window's picture, on a thread of its own: the game's newest one in its shape with black bars, the settings menu over it, the FPS
// meter. A new one is shown when the game made one; without that only the open menu and a changed window are drawn again.
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#include <simd/simd.h>

#include <algorithm>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <thread>

#include "../x360.h"
#include "fps_meter.h"
#include "host.h"
#include "motion_log.h"
#include "overlay.h"
#include "picture_look.h"
#include "picture_pace.h"

namespace
{
constexpr MTLPixelFormat FORMAT = MTLPixelFormatBGRA8Unorm;

NSString *const SHADERS = @R"(
#include <metal_stdlib>
using namespace metal;
struct Point { float4 position [[position]]; float2 at; };
vertex Point picture_vertex(uint n [[vertex_id]])
{
    const float2 at = float2(n == 1 ? 2 : 0, n == 2 ? 2 : 0);
    return {float4(at.x * 2 - 1, 1 - at.y * 2, 0, 1), at};
}
struct Look { float brightness, contrast, gamma, saturation, warmth; };     // PictureLook in picture_look.h
constant bool GRADED [[function_constant(0)]], SHARP [[function_constant(1)]];     // off: not one pixel is changed
static float3 graded(float3 c, constant Look &l)
{
    c *= 1 + l.warmth * float3(0.15, 0.02, -0.25);
    c = pow(saturate((c - 0.5) * l.contrast + 0.5 + l.brightness), 1 / l.gamma);
    return mix(float3(dot(c, float3(0.2126, 0.7152, 0.0722))), c, l.saturation);
}
static float3 seen(texture2d<float> picture, float2 at, float2 reach)
{
    constexpr sampler s(filter::linear, address::clamp_to_edge);
    float3 c = 0;
    for (int i = 0; i < 4; i++) c += picture.sample(s, at + reach * float2(i & 1 ? 1 : -1, i & 2 ? 1 : -1)).rgb;
    return c / 4;
}
// reach: how far from the middle of a window's dot to look, in the picture; 0 unless the picture is drawn smaller than it is
fragment float4 picture_fragment(Point p [[stage_in]], texture2d<float> picture [[texture(0)]], constant float2 &reach [[buffer(0)]],
                                 constant Look &look [[buffer(1)]], constant float3 &sharp [[buffer(2)]])
{
    float3 c = seen(picture, p.at, reach);
    if (SHARP)          // away from the mean of the four beside it, at most half the way to the lightest or darkest
                        // of them: no rims, and two dots side by side never change places
    {
        const float3 l = seen(picture, p.at - float2(sharp.x, 0), reach), r = seen(picture, p.at + float2(sharp.x, 0), reach),
                     u = seen(picture, p.at - float2(0, sharp.y), reach), d = seen(picture, p.at + float2(0, sharp.y), reach);
        c = clamp(c + sharp.z * (4 * c - l - r - u - d), (c + min(c, min(min(l, r), min(u, d)))) / 2, (c + max(c, max(max(l, r), max(u, d)))) / 2);
    }
    if (GRADED) c = graded(c, look);
    return float4(c, 1);
}
vertex float4 box_vertex(uint n [[vertex_id]], uint i [[instance_id]], constant int4 *boxes [[buffer(0)]], constant float2 &window [[buffer(1)]])
{
    const int4 b = boxes[i];
    const float2 at = float2(b.xy) + float2(b.zw) * float2(n & 1, n >> 1);
    return float4(at.x / window.x * 2 - 1, 1 - at.y / window.y * 2, 0, 1);
}
fragment float4 box_fragment(constant float4 &colour [[buffer(0)]]) { return colour; }
)";

id<MTLDevice> device;
id<MTLCommandQueue> queue;
id<MTLRenderPipelineState> picture_pipelines[2][2], box_pipeline;       // [sharpened][graded]
CAMetalLayer *layer;

std::thread worker;
std::mutex lock;
std::condition_variable wake;
bool swapped = false, resized = false, stopping = false;     // under lock
int width = 0, height = 0;                                   // under lock
std::atomic<bool> any{false};                                // the game's first picture came
std::atomic<float> window_aspect{16.0f / 9};                 // the last one seen
constexpr float OWN_ASPECT = 16.0f / 9;                      // every game here is made for a 16:9 screen, whatever its picture's size

std::mutex meter_lock;
FpsMeter meter;
std::atomic<bool> unseen{true};            // the window was covered since the last picture
PicturePace pace;
std::atomic<double> refresh{0};            // of the screen, in seconds; 0: unknown

id<MTLRenderPipelineState> pipeline(id<MTLLibrary> library, NSString *vertex, NSString *fragment, bool graded, bool sharp, std::string &error)
{
    MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
    d.vertexFunction = [library newFunctionWithName:vertex];
    NSError *problem = nil;
    MTLFunctionConstantValues *constants = [MTLFunctionConstantValues new];
    [constants setConstantValue:&graded type:MTLDataTypeBool atIndex:0];
    [constants setConstantValue:&sharp type:MTLDataTypeBool atIndex:1];
    d.fragmentFunction = [library newFunctionWithName:fragment constantValues:constants error:&problem];
    if (!d.fragmentFunction) { error = problem.localizedDescription.UTF8String; return nil; }
    d.colorAttachments[0].pixelFormat = FORMAT;
    id<MTLRenderPipelineState> state = [device newRenderPipelineStateWithDescriptor:d error:&problem];
    if (!state) error = problem.localizedDescription.UTF8String;
    return state;
}

void draw_boxes(id<MTLRenderCommandEncoder> encoder, const std::vector<FpsBox> &boxes, uint32_t argb)
{
    static_assert(sizeof(FpsBox) == 16);
    if (boxes.empty()) return;
    const float colour[4] = {(float)(argb >> 16 & 255) / 255, (float)(argb >> 8 & 255) / 255, (float)(argb & 255) / 255, 1};
    [encoder setVertexBytes:boxes.data() length:boxes.size() * sizeof(FpsBox) atIndex:0];     // two numbers: at most 78 boxes, below 4 KB
    [encoder setFragmentBytes:colour length:sizeof colour atIndex:0];
    [encoder drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4 instanceCount:boxes.size()];
}

void draw_meter(id<MTLRenderCommandEncoder> encoder, const FpsBox &picture, int w, int h)
{
    int rate, slowest;
    {
        std::lock_guard guard(meter_lock);
        rate = meter.rate, slowest = meter.slowest_ms;
    }
    const FpsLayout l = fps_layout(rate, slowest, host_settings.fps_corner, host_settings.fps_size, picture);
    const float window[2] = {(float)w, (float)h};
    [encoder setRenderPipelineState:box_pipeline];
    [encoder setViewport:{0, 0, (double)w, (double)h, 0, 1}];
    [encoder setVertexBytes:window length:sizeof window atIndex:1];
    draw_boxes(encoder, l.edge, 0xFF101010);
    draw_boxes(encoder, l.rate, fps_rate_colour(rate));
    draw_boxes(encoder, l.time, 0xFFE0E0E0);
}

// One picture on the screen. `fresh`: the game made a new one. Returns its command buffer, nil when the window takes none now.
id<MTLCommandBuffer> show(id<CAMetalDrawable> drawable, const GpuPicture &picture, bool fresh)
{
    const int w = (int)drawable.texture.width, h = (int)drawable.texture.height;
    id<MTLCommandBuffer> commands = [queue commandBuffer];
    MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
    pass.colorAttachments[0].texture = drawable.texture;
    pass.colorAttachments[0].loadAction = MTLLoadActionClear;
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLRenderCommandEncoder> encoder = [commands renderCommandEncoderWithDescriptor:pass];
    FpsBox at = {0, 0, w, h};
    if (picture.texture)
    {
        id<MTLTexture> texture = (__bridge id<MTLTexture>)picture.texture;
        const PictureBox box = picture_box(w, h, host_picture_shape().aspect);
        at = {box.x, box.y, box.w, box.h};
        const HostSettings &s = host_settings;
        const PictureLook look = PICTURE_LOOKS[s.look].look + PictureLook{s.brightness, s.contrast, s.gamma, s.saturation, s.warmth};
        const float sharpening = s.sharpening, reach[2] = {(int)texture.width > at.w ? 0.25f / (float)at.w : 0, (int)texture.height > at.h ? 0.25f / (float)at.h : 0};
        [encoder setRenderPipelineState:picture_pipelines[sharpening > 0][!(look == PictureLook{})]];
        [encoder setViewport:{(double)at.x, (double)at.y, (double)at.w, (double)at.h, 0, 1}];
        [encoder setFragmentTexture:texture atIndex:0];
        [encoder setFragmentBytes:reach length:sizeof reach atIndex:0];
        [encoder setFragmentBytes:&look length:sizeof look atIndex:1];
        // the dot beside it: the picture's own, or the window's where those are larger
        const simd_float3 sharp = {1.0f / (float)std::min((int)texture.width, at.w), 1.0f / (float)std::min((int)texture.height, at.h), sharpening};
        [encoder setFragmentBytes:&sharp length:sizeof sharp atIndex:2];
        [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    }
    if (host_settings.show_fps) draw_meter(encoder, at, w, h);
    [encoder endEncoding];
    overlay_present_metal((__bridge void *)commands, (__bridge void *)drawable.texture);
    const uint64_t number = picture.frame;
    // The game's pictures come at an even rate, but are ready a little earlier or later. On a 120 Hz screen each would show at once, so
    // unevenly. So each gets its time: the one before plus the time it stands for.
    const double now = CACurrentMediaTime(), stay = host_settings.picture_vblanks / 60.;
    const double at_time = fresh && layer.displaySyncEnabled ? pace.next(now, stay, refresh) : 0;
    if (fresh)
        [drawable addPresentedHandler:^(id<MTLDrawable> d) {
            if (at_time && d.presentedTime > 0) pace.seen(at_time, d.presentedTime);
            const double now = d.presentedTime > 0 ? d.presentedTime : CACurrentMediaTime();    // no time: a locked screen
            std::lock_guard guard(meter_lock);
            static const bool log = x360_env("PICTURE_LOG");         // for measurements: every picture's time on the screen, in ms
            static double before;
            const double took = (now - before) * 1000;
            if (log) x360_log("picture", "shown after %.2f ms%s", took, d.presentedTime > 0 ? "" : " (the system gave no time)");
            if (motion_log_on()) x360_log("motion", "shown %llu after %.2f ms", number, took);
            // Always in the log, for reports of stutter. A loading screen shows here too; a window nobody saw does not.
            if (before && took > 60 && !unseen.exchange(false)) X360_LOG_LIMIT("picture", 500, "a picture took %.0f ms", took);
            before = now;
            meter.shown(now);
        }];
    if (at_time) [commands presentDrawable:drawable atTime:at_time];
    else [commands presentDrawable:drawable];
    if (static const bool log = x360_env("PICTURE_LOG"); log && fresh)
    {
        const uint64_t n = picture.frame;
        static std::atomic<int> waiting{0};                 // given to the screen and not on it yet, this one too
        const int queued = ++waiting;
        [commands addCompletedHandler:^(id<MTLCommandBuffer> b) {
            x360_log("path", "picture %llu shown %.2f planned %.2f begun %.2f ended %.2f queued %d", n, now * 1000, at_time * 1000, b.GPUStartTime * 1000,
                     b.GPUEndTime * 1000, queued);
        }];
        [drawable addPresentedHandler:^(id<MTLDrawable> d) {
            waiting--;
            x360_log("path", "picture %llu glass %.2f", n, d.presentedTime * 1000);
        }];
    }
    [commands commit];
    return commands;
}

void loop()
{
    pthread_setname_np("picture");
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    const bool scripted = getenv(OVERLAY_PREFIX "_OVERLAY_SCRIPT") || getenv(OVERLAY_PREFIX "_OVERLAY_PAD");    // the menu's clock is its drawing
    id<MTLCommandBuffer> before = nil;
    uint64_t shown = 0;
    int said_width = 0;
    for (;;)
    {
        @autoreleasepool
        {
            {
                // the menu is drawn at 60 a second; closed, it still looks for its keys 20 times a second when the game makes no pictures
                // (longer than a picture at 30: else an old one goes out again just before the new one)
                const auto patience = std::chrono::milliseconds(overlay_input_blocked() || scripted ? 16 : 50);
                std::unique_lock guard(lock);
                wake.wait_for(guard, patience, [] { return swapped || resized || stopping; });
                if (stopping) break;
                swapped = resized = false;
                if (width <= 0 || height <= 0) { unseen = true; continue; }
                if (layer.drawableSize.width != width || layer.drawableSize.height != height) layer.drawableSize = CGSizeMake(width, height);
            }
            const BOOL sync = host_settings.vsync;
            if (layer.displaySyncEnabled != sync) layer.displaySyncEnabled = sync;
            [before waitUntilCompleted];                // the GPU part may draw over the last picture once the next is asked for
            id<CAMetalDrawable> drawable = [layer nextDrawable];    // may wait for the screen: before the newest picture is taken
            if (!drawable) { before = nil; continue; }
            const GpuPicture picture = gpu_picture();
            const bool fresh = picture.texture && picture.frame != shown;
            shown = picture.frame;
            if (picture.texture && said_width != (int)[(__bridge id<MTLTexture>)picture.texture width])
            {
                said_width = (int)[(__bridge id<MTLTexture>)picture.texture width];
                x360_log("host", "the game's picture: %ux%u, drawn %d wide", picture.width, picture.height, said_width);
            }
            before = show(drawable, picture, fresh);
        }
    }
    [before waitUntilCompleted];
}
}   // namespace

void *picture_device()
{
    if (!device) device = MTLCreateSystemDefaultDevice();
    return (__bridge void *)device;
}

bool picture_start(void *metal_layer, std::string &error)
{
    if (!picture_device()) { error = "this Mac has no Metal graphics"; return false; }
    queue = [device newCommandQueue];
    NSError *problem = nil;
    id<MTLLibrary> library = [device newLibraryWithSource:SHADERS options:nil error:&problem];
    if (!library) { error = problem.localizedDescription.UTF8String; return false; }
    for (bool sharp : {false, true})
        for (bool graded : {false, true})
            if (!(picture_pipelines[sharp][graded] = pipeline(library, @"picture_vertex", @"picture_fragment", graded, sharp, error))) return false;
    if (!(box_pipeline = pipeline(library, @"box_vertex", @"box_fragment", false, false, error))) return false;
    overlay_warm_metal((__bridge void *)queue, FORMAT);     // the menu's first opening then compiles nothing
    layer = (__bridge CAMetalLayer *)metal_layer;
    layer.device = device;
    layer.pixelFormat = FORMAT;
    layer.maximumDrawableCount = 3;
    layer.framebufferOnly = getenv(OVERLAY_PREFIX "_OVERLAY_SHOT") == nullptr;      // a test's shot reads it
    layer.opaque = YES;
    CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    layer.colorspace = srgb;
    CGColorSpaceRelease(srgb);
    gpu_set_swap_listener([] {
        any = true;
        { std::lock_guard guard(lock); swapped = true; }
        wake.notify_one();
    });
    worker = std::thread(loop);
    return true;
}

PictureShape host_picture_shape()
{
    const float wanted = host_settings.own_shape ? 0 : host_settings.aspect.load();
    return picture_shape(OWN_ASPECT, wanted < 0 ? window_aspect.load() : wanted);
}

void picture_size(int w, int h)
{
    if (w > 0 && h > 0) window_aspect = (float)w / (float)h;
    { std::lock_guard guard(lock); resized = true, width = w, height = h; }
    wake.notify_one();
}

void picture_refresh(double hz) { refresh = hz > 0 ? 1 / hz : 0; }

bool picture_seen() { return any; }

void picture_stop()
{
    if (!worker.joinable()) return;
    { std::lock_guard guard(lock); stopping = true; }
    wake.notify_one();
    worker.join();
}
