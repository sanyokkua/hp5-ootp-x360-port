// SPDX-License-Identifier: MIT
#import "stats.h"
#include "../x360.h"
#include <algorithm>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace gpu::stats
{
bool on;
std::atomic<uint64_t> counters[COUNTERS];

namespace
{
constexpr NSUInteger SAMPLES = 4096;                            // the most one buffer can hold
struct Pass { std::string label; NSUInteger first; bool render; };
struct Sums { uint64_t count = 0; double vertex = 0, fragment = 0; };

id<MTLDevice> dev;
id<MTLCounterSet> timestamps;
uint32_t interval, frames;
uint64_t started;
double tick = 1e-9;                                             // seconds a GPU time stamp counts
id<MTLCounterSampleBuffer> samples;                             // of the work item being recorded
std::vector<Pass> passes;

std::mutex lock;                                                // what completed work items report
std::map<std::string, Sums> sums;
std::vector<std::pair<double, double>> busy;

NSUInteger take(std::string label, bool render)
{
    if (!samples && timestamps)
    {
        MTLCounterSampleBufferDescriptor *d = [MTLCounterSampleBufferDescriptor new];
        d.counterSet = timestamps, d.sampleCount = SAMPLES, d.storageMode = MTLStorageModeShared;
        samples = [dev newCounterSampleBufferWithDescriptor:d error:nil];
    }
    if (!samples || (passes.size() + 1) * 4 > SAMPLES) return MTLCounterDontSample;
    passes.push_back({std::move(label), passes.size() * 4, render});
    return passes.back().first;
}

std::string describe(MTLRenderPassDescriptor *d)
{
    char text[160];
    auto action = [](MTLLoadAction a) { return a == MTLLoadActionLoad ? "load" : a == MTLLoadActionClear ? "clear" : "none"; };
    std::string s;
    for (int i = 0; i < 4; i++)
        if (id<MTLTexture> t = d.colorAttachments[i].texture)
        {
            snprintf(text, sizeof text, "%s%lux%lu x%lu colour %lu %s%s", s.empty() ? "" : " + ", t.width, t.height, t.sampleCount, (unsigned long)t.pixelFormat, action(d.colorAttachments[i].loadAction),
                     d.colorAttachments[i].storeAction == MTLStoreActionStore ? "/store" : "");
            s += text;
        }
    if (id<MTLTexture> t = d.depthAttachment.texture)
    {
        snprintf(text, sizeof text, "%s%lux%lu x%lu depth %s%s", s.empty() ? "" : " + ", t.width, t.height, t.sampleCount, action(d.depthAttachment.loadAction),
                 d.depthAttachment.storeAction == MTLStoreActionStore ? "/store" : "");
        s += text;
    }
    return s;
}

void report(uint32_t frame)
{
    const double n = frames, wall = (double)(now() - started) / 1e6;
    uint64_t c[COUNTERS];
    for (int i = 0; i < COUNTERS; i++) c[i] = counters[i].exchange(0);
    std::map<std::string, Sums> parts;
    std::vector<std::pair<double, double>> spans;
    { std::lock_guard guard(lock); parts.swap(sums), spans.swap(busy); }
    std::sort(spans.begin(), spans.end());
    double total = 0, end = 0;
    for (const auto &[a, b] : spans) total += std::max(0.0, b - std::max(a, end)), end = std::max(end, b);
    auto ms = [&](Counter k) { return (double)c[k] / 1e6 / n; };
    x360_log("stats", "frame %u: %.2f ms a frame (%.1f fps), GPU busy %.2f ms, submits %.1f, draws %.0f, indices %.0f k", frame, wall / n, 1000 * n / wall, total * 1000 / n, (double)c[SUBMITS] / n, (double)c[DRAWS] / n,
             (double)c[INDICES] / n / 1000);
    x360_log("stats", "  command thread waits: frame limit %.2f ms, no commands %.2f ms, polls %.2f ms, pipelines %.2f ms", ms(SWAP_WAIT_NS), ms(IDLE_NS), ms(POLL_NS), ms(PIPELINE_WAIT_NS));
    x360_log("stats", "  writers held back: %.1f a frame, %.2f ms together, %.2f a frame gave up; copies %.0f (%.0f KB); textures by CPU %.1f (%.0f KB), by GPU %.1f; watch calls %.1f", (double)c[READER_WAITS] / n, ms(READER_NS),
             (double)c[READER_MISSES] / n, (double)c[COPIES] / n, (double)c[COPIED_BYTES] / n / 1024, (double)c[LOADS_CPU] / n, (double)c[LOADED_BYTES] / n / 1024, (double)c[LOADS_GPU] / n, (double)c[WATCH_CALLS] / n);
    std::vector<std::pair<std::string, Sums>> order(parts.begin(), parts.end());
    std::sort(order.begin(), order.end(), [](const auto &a, const auto &b) { return a.second.vertex + a.second.fragment > b.second.vertex + b.second.fragment; });
    double vertex = 0, fragment = 0, count = 0;
    for (const auto &[label, s] : order) vertex += s.vertex, fragment += s.fragment, count += (double)s.count;
    x360_log("stats", "  %.1f encoders a frame; stage times: vertex %.2f ms, fragment and other %.2f ms", count / n, vertex * 1000 / n, fragment * 1000 / n);
    for (const auto &[label, s] : order)
        if ((s.vertex + s.fragment) * 1000 / n >= 0.02) x360_log("stats", "  %5.1f x  vertex %6.2f  fragment %6.2f ms  %s", (double)s.count / n, s.vertex * 1000 / n, s.fragment * 1000 / n, label.c_str());
}
} // namespace

void start(id<MTLDevice> device, uint32_t every)
{
    dev = device, interval = every, frames = 0, started = now(), on = every != 0;
    for (auto &c : counters) c = 0;
    if (!on) return;
    if ([dev supportsCounterSampling:MTLCounterSamplingPointAtStageBoundary])
        for (id<MTLCounterSet> set in dev.counterSets) if ([set.name isEqualToString:MTLCommonCounterSetTimestamp]) timestamps = set;
    MTLTimestamp cpu[2], gpu[2];
    [dev sampleTimestamps:&cpu[0] gpuTimestamp:&gpu[0]];
    timespec pause{0, 20000000};
    nanosleep(&pause, nullptr);
    [dev sampleTimestamps:&cpu[1] gpuTimestamp:&gpu[1]];
    if (gpu[1] > gpu[0]) tick = (double)(cpu[1] - cpu[0]) / (double)(gpu[1] - gpu[0]) / 1e9;
}

void begin_frame(uint32_t frame)
{
    if (!on) return;
    static uint64_t last_frame, last_waited;
    const uint64_t t = now(), waited = counters[PIPELINE_WAIT_NS];
    if (last_frame && t - last_frame > 50'000'000)
        x360_log("stats", "frame %u took %llu ms, %llu ms of it for pipelines", frame, (t - last_frame) / 1000000, (waited - last_waited) / 1000000);
    last_frame = t, last_waited = waited;
    if (++frames < interval) return;
    report(frame);
    frames = 0, started = now(), last_waited = 0;
}

void render_pass(MTLRenderPassDescriptor *d)
{
    if (!on) return;
    const NSUInteger at = take(describe(d), true);
    if (at == MTLCounterDontSample) return;
    MTLRenderPassSampleBufferAttachmentDescriptor *a = d.sampleBufferAttachments[0];
    a.sampleBuffer = samples;
    a.startOfVertexSampleIndex = at, a.endOfVertexSampleIndex = at + 1, a.startOfFragmentSampleIndex = at + 2, a.endOfFragmentSampleIndex = at + 3;
}

void compute_pass(MTLComputePassDescriptor *d, const char *what)
{
    if (!on) return;
    const NSUInteger at = take(what, false);
    if (at == MTLCounterDontSample) return;
    d.sampleBufferAttachments[0].sampleBuffer = samples;
    d.sampleBufferAttachments[0].startOfEncoderSampleIndex = at + 2, d.sampleBufferAttachments[0].endOfEncoderSampleIndex = at + 3;
}

void blit_pass(MTLBlitPassDescriptor *d)
{
    if (!on) return;
    const NSUInteger at = take("blit", false);
    if (at == MTLCounterDontSample) return;
    d.sampleBufferAttachments[0].sampleBuffer = samples;
    d.sampleBufferAttachments[0].startOfEncoderSampleIndex = at + 2, d.sampleBufferAttachments[0].endOfEncoderSampleIndex = at + 3;
}

void submitted(id<MTLCommandBuffer> main, id<MTLCommandBuffer> upload)
{
    if (!on) return;
    add(SUBMITS);
    const id<MTLCounterSampleBuffer> buffer = samples;
    const std::vector<Pass> list = std::move(passes);
    samples = nil, passes.clear();
    auto note = [](id<MTLCommandBuffer> b) {
        std::lock_guard guard(lock);
        busy.push_back({b.GPUStartTime, b.GPUEndTime});
    };
    [upload addCompletedHandler:^(id<MTLCommandBuffer> b) { note(b); }];
    [main addCompletedHandler:^(id<MTLCommandBuffer> b) {
        note(b);
        if (!buffer || list.empty()) return;
        NSData *data = [buffer resolveCounterRange:NSMakeRange(0, list.size() * 4)];
        const auto *t = (const MTLCounterResultTimestamp *)data.bytes;
        if (data.length < list.size() * 4 * sizeof *t) return;
        auto span = [&](NSUInteger i) {
            const uint64_t a = t[i].timestamp, z = t[i + 1].timestamp;
            return a == MTLCounterErrorValue || z == MTLCounterErrorValue || z < a ? 0.0 : (double)(z - a) * tick;
        };
        std::lock_guard guard(lock);
        for (const Pass &p : list)
        {
            Sums &s = sums[p.label];
            s.count++;
            if (p.render) s.vertex += span(p.first);
            s.fragment += span(p.first + 2);
        }
    }];
}
} // namespace gpu::stats
