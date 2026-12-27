// SPDX-License-Identifier: MIT
#import "edram.h"
#include "../x360.h"
#include "debug.h"
#include "kernel_arguments.h"
#import "metal_queue.h"
#import "shaders.h"
#import "textures.h"
#include <algorithm>
#include <memory>
#include <unordered_map>
#include <vector>

namespace gpu
{
struct PendingClear { Rect rect; uint32_t high, low; };         // the value as EDRAM stores it

struct Surface
{
    SurfaceLayout layout;
    int width = 0, height = 0, scale = 1, samples = 1;
    bool merged = false, has_clear_value = false;
    Rect tile;                                                  // merged: what is really in EDRAM
    uint32_t clear_high = 0, clear_low = 0;
    MTLPixelFormat format = MTLPixelFormatInvalid;
    TargetTexture on;
    TargetTexture flat;                                         // several samples: them as one, since a copy asked for it and until something is drawn
    std::vector<PendingClear> clears;                           // not on the host texture yet; in order, never overlapping
    uint64_t stamp = 0;                                         // of the newest content we know
    uint64_t lender = 0;                                        // depth: the layout whose content we stand on but could not take over
    bool wrote_depth = false, wrote_stencil = false;            // since then: only this goes back to it
    uint32_t last_frame = 0;

    Rect all() const { return {0, 0, width, height}; }
    bool cleared_whole() const { return clears.size() == 1 && clears[0].rect == all(); }
};

namespace edram
{
namespace
{
struct TileState { uint64_t stamp = 0; bool cleared = false; uint32_t high = 0, low = 0; uint64_t owner = 0; };
TileState tiles[EDRAM_TILES];
uint64_t stamp = 1;
struct { Target target; uint64_t begun = 0, ended = 0; } row;   // of draws to the same targets: the stamps from its start to now
uint32_t frame;
struct Spare { TargetTexture on; uint32_t last_frame; };
std::vector<Spare> spares;                                      // came back from pictures
struct Held { TargetTexture on; int count; };
std::vector<Held> held;                                         // by pictures
std::unordered_map<uint64_t, std::unique_ptr<Surface>> surfaces;
struct Waiting { ResolveArguments a; const char *kernel; TargetTexture from; id<MTLTexture> small; uint32_t start, end; };
std::vector<Waiting> waiting;                                   // copies on their way to the console's memory, in order: write_back()

Pass current;
Target current_target;
bool pass_known;                                                // current describes the last opened encoder
std::unordered_map<uint64_t, uint64_t> depth_partner;           // colour surfaces that needed this depth surface later in a pass
// The other way round: a pass of depth alone whose next draws want a colour as well. Which one follows depends on the place in the
// frame, told by the pass before; a guess that fails more often than one time in three is given up.
struct Guess { uint64_t colour = 0; int score = 0; };
std::unordered_map<uint64_t, Guess> colour_partner;
uint64_t pass_place, depth_place;                               // the last pass opened; the one of depth alone that is open, or 0
Guess *guessed;                                                 // the open pass has a colour nothing was drawn to yet

SurfaceLayout plain(SurfaceLayout l)
{
    if (l.depth) return l;
    if (l.format == CF_8_8_8_8_GAMMA) l.format = CF_8_8_8_8;
    if (l.format == CF_2_10_10_10_AS_16) l.format = CF_2_10_10_10;
    if (l.format == CF_2_10_10_10_FLOAT_AS_16) l.format = CF_2_10_10_10_FLOAT;
    return l;
}

MTLPixelFormat host_format(const SurfaceLayout &l)
{
    if (l.depth) return MTLPixelFormatDepth32Float_Stencil8;
    switch (l.format)
    {
    case CF_2_10_10_10: return MTLPixelFormatRGB10A2Unorm;
    case CF_2_10_10_10_FLOAT: case CF_16_16_16_16: case CF_16_16_16_16_FLOAT: return MTLPixelFormatRGBA16Float;
    case CF_16_16: case CF_16_16_FLOAT: return MTLPixelFormatRG16Float;     // the fixed point ones reach from -32 to 32
    case CF_32_FLOAT: return MTLPixelFormatR32Float;
    case CF_32_32_FLOAT: return MTLPixelFormatRG32Float;
    default: return MTLPixelFormatRGBA8Unorm;
    }
}

// The EDRAM tiles below a rectangle of the surface.
template <typename Do> void each_tile(const Surface &s, Rect r, Do action)
{
    const SurfaceLayout &l = s.layout;
    if (s.merged && !s.tile.empty()) r = intersect(r, {0, 0, s.tile.x1, s.tile.y1});
    r = intersect(r, {0, 0, std::max<int>(l.pitch, s.width), s.height});
    if (r.empty()) return;
    const uint32_t row = l.tiles_per_row(), high = l.rows_per_tile(), x_samples = (l.msaa == 2) + 1, words = !l.depth && colour_is_64bit(l.format) ? 2 : 1;
    const uint32_t first = (uint32_t)r.x0 * x_samples / 80 * words, last = std::min(((uint32_t)r.x1 * x_samples + 79) / 80 * words, row);
    for (uint32_t y = (uint32_t)r.y0 / high; y < ((uint32_t)r.y1 + high - 1) / high; y++)
        for (uint32_t x = first; x < last; x++)
            if (const uint32_t n = l.base + y * row + x; n < EDRAM_TILES) action(tiles[n], y);
}

Colour clear_colour(const Surface &s, uint32_t high, uint32_t low) { return unpack_colour(s.layout.format, high, low); }
float clear_depth(const Surface &s, uint32_t v) { return s.layout.format ? std::min(1.0f, depth_from_float24(v >> 8)) : depth_from_unorm24(v >> 8); }

void add_clear(Surface &s, Rect r, uint32_t high, uint32_t low)
{
    r = intersect(r, s.all());
    if (r.empty()) return;
    std::vector<PendingClear> keep;
    for (const PendingClear &c : s.clears)
    {
        const Rect both = intersect(c.rect, r);
        if (both.empty()) { keep.push_back(c); continue; }
        // What is left of the older one, in up to four pieces.
        const Rect parts[] = {{c.rect.x0, c.rect.y0, c.rect.x1, both.y0}, {c.rect.x0, both.y1, c.rect.x1, c.rect.y1},
                              {c.rect.x0, both.y0, both.x0, both.y1}, {both.x1, both.y0, c.rect.x1, both.y1}};
        for (const Rect &p : parts) if (!p.empty()) keep.push_back({p, c.high, c.low});
    }
    for (bool joined = true; joined;)                           // tiles of one picture: make them whole again
    {
        joined = false;
        for (size_t i = 0; i < keep.size(); i++)
        {
            const PendingClear &c = keep[i];
            if (c.high != high || c.low != low) continue;
            const bool above = c.rect.x0 == r.x0 && c.rect.x1 == r.x1 && (c.rect.y1 == r.y0 || c.rect.y0 == r.y1);
            const bool beside = c.rect.y0 == r.y0 && c.rect.y1 == r.y1 && (c.rect.x1 == r.x0 || c.rect.x0 == r.x1);
            if (!above && !beside) continue;
            r = {std::min(r.x0, c.rect.x0), std::min(r.y0, c.rect.y0), std::max(r.x1, c.rect.x1), std::max(r.y1, c.rect.y1)};
            keep.erase(keep.begin() + (ptrdiff_t)i);
            joined = true;
            break;
        }
    }
    keep.push_back({r, high, low});
    s.clears = std::move(keep);
    s.has_clear_value = true, s.clear_high = high, s.clear_low = low;
}

bool in_pass(const Surface *s)
{
    if (!pass_known || !queue::rendering()) return false;
    for (const Surface *c : current_target.colour) if (c == s) return true;
    return current_target.depth == s;
}

TargetTexture make_target(const Surface &s, int width, int height)
{
    const auto w = (NSUInteger)(width * s.scale), h = (NSUInteger)(height * s.scale);
    for (size_t i = spares.size(); i-- > 0;)                    // work runs in order: one that is still read may be drawn to next
        if (id<MTLTexture> t = spares[i].on.texture; t.width == w && t.height == h && t.pixelFormat == s.format && (int)t.sampleCount == s.samples)
        {
            const TargetTexture found = spares[i].on;
            spares.erase(spares.begin() + (ptrdiff_t)i);
            return found;
        }
    MTLTextureDescriptor *d = [MTLTextureDescriptor new];
    d.textureType = s.samples > 1 ? MTLTextureType2DMultisample : MTLTextureType2D;
    d.pixelFormat = s.format, d.sampleCount = (NSUInteger)s.samples;
    d.width = w, d.height = h;
    d.storageMode = MTLStorageModePrivate;
    d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead | (s.layout.depth ? MTLTextureUsagePixelFormatView : 0);
    d.hazardTrackingMode = MTLHazardTrackingModeUntracked;
    TargetTexture t;
    t.texture = [queue::device() newTextureWithDescriptor:d];
    if (!t.texture) x360_fatal("gpu", "no memory for a surface of %d x %d", width, height);
    queue::add(t.texture);
    if (s.layout.depth) t.stencil = [t.texture newTextureViewWithPixelFormat:MTLPixelFormatX32_Stencil8], queue::add(t.stencil);
    else if (s.samples == 1)
    {
        const NSRange one = NSMakeRange(0, 1);
        t.picture = [t.texture newTextureViewWithPixelFormat:s.format textureType:MTLTextureType2DArray levels:one slices:one];
        const MTLTextureSwizzleChannels swap = MTLTextureSwizzleChannelsMake(MTLTextureSwizzleBlue, MTLTextureSwizzleGreen, MTLTextureSwizzleRed, MTLTextureSwizzleAlpha);
        t.swapped = [t.texture newTextureViewWithPixelFormat:s.format textureType:MTLTextureType2DArray levels:one slices:one swizzle:swap];
        t.swapped_flat = [t.texture newTextureViewWithPixelFormat:s.format textureType:MTLTextureType2D levels:one slices:one swizzle:swap];
        queue::add(t.picture), queue::add(t.swapped), queue::add(t.swapped_flat);
    }
    return t;
}

void drop_target(const TargetTexture &t)
{
    textures::drop_views_of(t.picture), textures::drop_views_of(t.swapped);
    queue::release(t.picture), queue::release(t.swapped), queue::release(t.swapped_flat), queue::release(t.stencil), queue::release(t.texture);
}

void copy_target(const TargetTexture &from, const TargetTexture &to, int width, int height)     // host pixels
{
    [queue::blit() copyFromTexture:from.texture sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake((NSUInteger)width, (NSUInteger)height, 1)
                         toTexture:to.texture destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
}

bool lent(const Surface &s)
{
    return std::any_of(held.begin(), held.end(), [&](const Held &h) { return h.on.texture == s.on.texture; });
}

void drop_flat(Surface &s)
{
    if (s.flat.texture) give_back(s.flat);
    s.flat = {};
}

void before_write(Surface &s)                                   // a picture keeps what was drawn so far
{
    drop_flat(s);
    if (!lent(s)) return;
    const TargetTexture old = s.on;
    s.on = make_target(s, s.width, s.height);
    if (!s.cleared_whole()) copy_target(old, s.on, s.width * s.scale, s.height * s.scale);
}

void resize(Surface &s, int width, int height)
{
    width = std::max(width, s.width), height = std::max(height, s.height);
    if (s.on.texture && width == s.width && height == s.height) return;
    if (in_pass(&s)) queue::end_encoder();
    drop_flat(s);
    const bool whole = s.on.texture && s.cleared_whole(), shown = s.on.texture && lent(s);
    const TargetTexture old = s.on;
    const Rect before = s.all();
    s.on = make_target(s, width, height), row.ended = 0;        // tiles it did not have before
    s.width = width, s.height = height;
    const uint32_t high = s.clear_high, low = s.clear_low;
    if (old.texture && !whole)
    {
        copy_target(old, s.on, before.x1 * s.scale, before.y1 * s.scale);
        if (height > before.y1) add_clear(s, {0, before.y1, width, height}, high, low);
        if (width > before.x1) add_clear(s, {before.x1, 0, width, before.y1}, high, low);
    }
    else add_clear(s, s.all(), high, low);                      // new, or a clear that also counts for the new part
    if (old.texture && !shown) drop_target(old);
}

MTLClearColor metal_colour(const Colour &c) { return MTLClearColorMake(c.v[0], c.v[1], c.v[2], c.v[3]); }

// Clears of parts, inside the pass that is open. Slot 0 or depth.
void draw_clears(id<MTLRenderCommandEncoder> e, Surface &s, const Pass &p)
{
    static id<MTLDepthStencilState> write_all, leave;
    if (!write_all)
    {
        MTLDepthStencilDescriptor *d = [MTLDepthStencilDescriptor new];
        leave = [queue::device() newDepthStencilStateWithDescriptor:d];
        d.depthWriteEnabled = YES;
        MTLStencilDescriptor *st = [MTLStencilDescriptor new];
        st.depthStencilPassOperation = MTLStencilOperationReplace;
        d.frontFaceStencil = d.backFaceStencil = st;
        write_all = [queue::device() newDepthStencilStateWithDescriptor:d];
    }
    for (const PendingClear &c : s.clears)
    {
        ClearArguments a{};
        a.rect[0] = (float)c.rect.x0 * 2 / (float)p.width - 1, a.rect[1] = 1 - (float)c.rect.y0 * 2 / (float)p.height;
        a.rect[2] = (float)c.rect.x1 * 2 / (float)p.width - 1, a.rect[3] = 1 - (float)c.rect.y1 * 2 / (float)p.height;
        if (s.layout.depth) a.depth = clear_depth(s, c.high);
        else memcpy(a.colour, clear_colour(s, c.high, c.low).v, 16);
        [e setRenderPipelineState:shaders::clear_pipeline(p.colour_format, p.depth, p.samples, !s.layout.depth)];
        [e setDepthStencilState:s.layout.depth ? write_all : leave];
        [e setStencilReferenceValue:s.layout.depth ? c.high & 255 : 0];
        [e setVertexBytes:&a length:sizeof a atIndex:0];
        if (!s.layout.depth) [e setFragmentBytes:&a length:sizeof a atIndex:0];
        [e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
    }
    s.clears.clear();
}

// For gpu_options.first_sample_centred. A copy takes sample 0 for the depth, and the game writes it back into a target of one sample and
// draws the same triangles again where they are "nearer or equal": off the centre, those that lean one way would all fail. The second of
// two samples lies half a pixel right and up, as on the console from its first one; four are Metal's own places, moved.
static void place_samples(MTLRenderPassDescriptor *d, int samples)
{
    static const MTLSamplePosition two[] = {{0.5f, 0.5f}, {0.9375f, 0}}, four[] = {{0.5f, 0.5f}, {0, 0.75f}, {0.25f, 0}, {0.75f, 0.25f}};
    if (samples == 2 || samples == 4) [d setSamplePositions:samples == 2 ? two : four count:(NSUInteger)samples];
}

void begin(const Target &t, int width, int height, id<MTLBuffer> visibility)
{
    if (guessed) guessed->score -= 2, guessed = nullptr;
    pass_place = ((t.colour[0] ? t.colour[0]->layout.key() : 0) * 0x9E3779B97F4A7C15ull) ^ (t.depth ? t.depth->layout.key() : 0), depth_place = 0;
    // Colour surfaces beyond the first that wait for a clear of a part: each gets a pass of its own first.
    for (int i = 1; i < 4; i++)
        if (Surface *s = t.colour[i]; s && !s->clears.empty() && !s->cleared_whole())
        {
            Target alone;
            alone.colour[0] = s;
            begin(alone, s->width, s->height, nil);
        }
    // The colour a picture took over is drawn into the next texture at the start of the pass, instead of a copy and then a load.
    id<MTLTexture> drawn_before = nil;
    if (Surface *s = t.colour[0]; s && !t.colour[1] && !t.colour[2] && !t.colour[3] && s->samples == 1 && s->clears.empty() && s->width == width && s->height == height && lent(*s))
        drawn_before = s->on.texture, s->on = make_target(*s, width, height);
    for (Surface *s : {t.colour[0], t.colour[1], t.colour[2], t.colour[3], t.depth}) if (s) before_write(*s);
    MTLRenderPassDescriptor *d = [MTLRenderPassDescriptor new];
    Pass p{};
    p.width = width, p.height = height;
    std::vector<Surface *> parts;
    auto action = [&](Surface *s) {
        if (s->cleared_whole()) return MTLLoadActionClear;
        if (!s->clears.empty()) parts.push_back(s);
        return MTLLoadActionLoad;
    };
    for (int i = 0; i < 4; i++)
        if (Surface *s = t.colour[i])
        {
            MTLRenderPassColorAttachmentDescriptor *a = d.colorAttachments[i];
            a.texture = s->on.texture, a.loadAction = action(s), a.storeAction = MTLStoreActionStore;
            if (drawn_before) a.loadAction = MTLLoadActionDontCare;
            if (a.loadAction == MTLLoadActionClear) a.clearColor = metal_colour(clear_colour(*s, s->clears[0].high, s->clears[0].low)), s->clears.clear();
            p.colour_format[i] = (uint16_t)s->format, p.scale = s->scale, p.samples = s->samples;
        }
    if (Surface *s = t.depth)
    {
        const MTLLoadAction load = action(s);
        d.depthAttachment.texture = d.stencilAttachment.texture = s->on.texture;
        d.depthAttachment.loadAction = d.stencilAttachment.loadAction = load;
        d.depthAttachment.storeAction = d.stencilAttachment.storeAction = MTLStoreActionStore;
        if (load == MTLLoadActionClear)
            d.depthAttachment.clearDepth = clear_depth(*s, s->clears[0].high), d.stencilAttachment.clearStencil = s->clears[0].high & 255, s->clears.clear();
        p.depth = true, p.scale = s->scale, p.samples = s->samples;
    }
    d.renderTargetWidth = (NSUInteger)(width * p.scale), d.renderTargetHeight = (NSUInteger)(height * p.scale);
    d.visibilityResultBuffer = visibility;
    if (gpu_options.first_sample_centred) place_samples(d, p.samples);
    p.encoder = queue::render(d);
    if (debug::tracing()) x360_log("gpu", "  PASS %dx%d x%d colour %016llx %s depth %016llx %s", width * p.scale, height * p.scale, p.samples, t.colour[0] ? t.colour[0]->layout.key() : 0, d.colorAttachments[0].loadAction == MTLLoadActionLoad ? "load" : "clear", t.depth ? t.depth->layout.key() : 0, d.depthAttachment.loadAction == MTLLoadActionLoad ? "load" : "clear");
    p.fresh = true;
    [p.encoder setViewport:{0, 0, (double)(width * p.scale), (double)(height * p.scale), 0, 1}];
    if (drawn_before)
    {
        const CarryArguments a{{-1, 1, 1, -1}, {1, 1}, 1};
        static id<MTLDepthStencilState> leave = [queue::device() newDepthStencilStateWithDescriptor:[MTLDepthStencilDescriptor new]];
        [p.encoder setRenderPipelineState:shaders::carry_pipeline(p.colour_format[0], 1, 1, p.depth)];
        [p.encoder setDepthStencilState:leave];
        [p.encoder setVertexBytes:&a length:sizeof a atIndex:0], [p.encoder setFragmentBytes:&a length:sizeof a atIndex:0];
        [p.encoder setFragmentTexture:drawn_before atIndex:0];
        [p.encoder drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
    }
    for (Surface *s : parts) draw_clears(p.encoder, *s, p);
    current = p, current_target = t, pass_known = true;
}

void settle(Surface &s)                                         // clears that wait become pixels
{
    if (s.clears.empty()) return;
    Target alone;
    (s.layout.depth ? alone.depth : alone.colour[0]) = &s;
    begin(alone, s.width, s.height, nil);
}
bool same_tiles(const SurfaceLayout &a, const SurfaceLayout &b) { return a.base == b.base && a.depth == b.depth && a.format == b.format && a.tiles_per_row() == b.tiles_per_row(); }
// The surface with this key when its samples lie in EDRAM as the pixels of `s` do: Direct3D clears a large target as one of half the
// size with 4 samples, four pixels at a time.
Surface *same_samples(const Surface &s, uint64_t key)
{
    const auto at = surfaces.find(key);
    if (at == surfaces.end() || !at->second->on.texture) return nullptr;
    const SurfaceLayout &a = at->second->layout, &b = s.layout;
    return same_tiles(a, b) && a.msaa > b.msaa && (s.samples == 1 || !b.msaa) && !s.merged ? at->second.get() : nullptr;
}
// The other way round: `s` stands on what the surface with this key holds, and hands back what it changed.
bool borrows(const Surface &s, uint64_t key)
{
    const auto at = surfaces.find(key);
    return s.layout.depth && at != surfaces.end() && at->second->on.texture && same_samples(*at->second, s.layout.key()) == &s;
}

// Layouts with 4 samples whose clears were for another layout each time: that one. 0: for several, or drawn to or read as they are.
std::unordered_map<uint64_t, uint64_t> clears_for;
id<MTLBuffer> pass_visibility;                                 // of the pass that open_pass is about to open
Surface *pass_colour;                                          // its colour when it has just one: a depth is carried over inside that pass
bool carried_beside;                                           // carry() has opened it so

void carry(Surface &from, Surface &to, int y0, int y1)        // leaves its pass open: often the next draw wants the same one
{
    if (from.layout.msaa == 2)
        if (uint64_t &target = clears_for.try_emplace(from.layout.key(), 1).first->second; target != to.layout.key()) target = target == 1 ? to.layout.key() : 0;
    settle(from);
    const int wide = (from.layout.msaa == 2) - (to.layout.msaa == 2), high = (from.layout.msaa > 0) - (to.layout.msaa > 0);
    const int x1 = std::min(to.width, from.width << wide);
    y1 = std::min({y1, to.height, from.height << high});
    if (x1 <= 0 || y1 <= y0) return;
    static id<MTLDepthStencilState> writes[4];                  // 1: depth, 2: stencil
    const bool part = from.lender && from.lender == to.layout.key();
    const int what = part ? from.wrote_depth | from.wrote_stencil << 1 : 3;
    if (!what) return;
    if (!writes[what] && to.layout.depth)
    {
        MTLDepthStencilDescriptor *d = [MTLDepthStencilDescriptor new];
        d.depthWriteEnabled = what & 1;
        MTLStencilDescriptor *st = [MTLStencilDescriptor new];
        st.depthStencilPassOperation = MTLStencilOperationReplace;
        if (what & 2) d.frontFaceStencil = d.backFaceStencil = st;
        writes[what] = [queue::device() newDepthStencilStateWithDescriptor:d];
    }
    Target alone;
    (to.layout.depth ? alone.depth : alone.colour[0]) = &to;
    Surface *const beside = to.layout.depth ? pass_colour : nullptr;
    if (beside) alone.colour[0] = beside, carried_beside = true;
    begin(alone, to.width, to.height, pass_visibility);
    CarryArguments a{};
    a.rect[0] = -1, a.rect[1] = 1 - (float)y0 * 2 / (float)to.height, a.rect[2] = (float)x1 * 2 / (float)to.width - 1, a.rect[3] = 1 - (float)y1 * 2 / (float)to.height;
    a.step[0] = (float)from.scale / (float)(to.scale << wide), a.step[1] = (float)from.scale / (float)(to.scale << high);
    a.samples = (uint32_t)from.samples;
    id<MTLRenderCommandEncoder> e = current.encoder;
    [e setRenderPipelineState:shaders::carry_pipeline(to.layout.depth ? 0 : (uint16_t)to.format, from.samples, to.samples, beside ? (uint16_t)beside->format : 0)];
    if (to.layout.depth) [e setDepthStencilState:writes[what]], [e setFragmentTexture:from.on.stencil atIndex:1];
    [e setVertexBytes:&a length:sizeof a atIndex:0];
    [e setFragmentBytes:&a length:sizeof a atIndex:0];
    [e setFragmentTexture:from.on.texture atIndex:0];
    [e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
}

// A resolve's picture, drawn: much faster than writing it from a kernel. For pixels that stay where they are.
void draw_picture(const Surface &s, bool swapped, id<MTLTexture> picture, const Rect &part)
{
    const float width = (float)picture.width, height = (float)picture.height;
    const int x1 = std::min(part.x1 * s.scale, (int)picture.width), y1 = std::min(part.y1 * s.scale, (int)picture.height);
    const bool whole = part.x0 == 0 && part.y0 == 0 && x1 == (int)picture.width && y1 == (int)picture.height;
    MTLRenderPassDescriptor *d = [MTLRenderPassDescriptor new];
    d.colorAttachments[0].texture = picture;
    d.colorAttachments[0].loadAction = whole ? MTLLoadActionDontCare : MTLLoadActionLoad;
    d.colorAttachments[0].storeAction = MTLStoreActionStore;
    CarryArguments a{};
    a.rect[0] = (float)(part.x0 * s.scale) * 2 / width - 1, a.rect[1] = 1 - (float)(part.y0 * s.scale) * 2 / height, a.rect[2] = (float)x1 * 2 / width - 1, a.rect[3] = 1 - (float)y1 * 2 / height;
    a.step[0] = a.step[1] = 1, a.samples = 1;
    id<MTLRenderCommandEncoder> e = queue::render(d);
    [e setRenderPipelineState:shaders::carry_pipeline((uint16_t)picture.pixelFormat, 1, 1)];
    [e setVertexBytes:&a length:sizeof a atIndex:0];
    [e setFragmentBytes:&a length:sizeof a atIndex:0];
    [e setFragmentTexture:swapped ? s.on.swapped_flat : s.on.texture atIndex:0];
    [e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
    queue::end_encoder();
    pass_known = false;
}

// All samples of each pixel as one.
void average(const Surface &from, const TargetTexture &to)
{
    MTLRenderPassDescriptor *d = [MTLRenderPassDescriptor new];
    d.colorAttachments[0].texture = from.on.texture, d.colorAttachments[0].resolveTexture = to.texture;
    d.colorAttachments[0].loadAction = MTLLoadActionLoad, d.colorAttachments[0].storeAction = MTLStoreActionStoreAndMultisampleResolve;
    queue::render(d), queue::end_encoder();
    pass_known = false;
}

// Takes over what other layouts did to our tiles since we were used last.
void inherit(Surface &s)
{
    const uint32_t high = s.layout.rows_per_tile();
    struct Row { bool newer = false, drawn = false; uint32_t high = 0, low = 0; uint64_t owner = 0; };
    std::vector<Row> rows;
    uint64_t newest = s.stamp;
    each_tile(s, s.all(), [&](const TileState &t, uint32_t y) {
        if (rows.size() <= y) rows.resize(y + 1);
        if (t.stamp <= s.stamp) return;
        Row &r = rows[y];
        r.newer = true, newest = std::max(newest, t.stamp);
        if (t.cleared) r.high = t.high, r.low = t.low;
        else r.drawn = true, r.owner = t.owner;
    });
    if (newest == s.stamp) return;
    row.ended = 0;                                              // the next draw marks its targets again: what they held until now is known here
    // Only a part of the tiles may be new, like those of a picture behind the depth: then what was borrowed, and written since, stays so.
    const bool lent_again = std::any_of(rows.begin(), rows.end(), [&](const Row &r) { return r.drawn && !same_samples(s, r.owner) && borrows(s, r.owner); });
    if (lent_again || std::all_of(rows.begin(), rows.end(), [](const Row &r) { return r.newer; })) s.lender = 0, s.wrote_depth = s.wrote_stencil = false;
    struct Part { Surface *from; int y0, y1; };
    std::vector<Part> parts;
    for (uint32_t y = 0; y < rows.size();)
    {
        const Row first = rows[y];
        uint32_t end = y + 1;
        while (end < rows.size() && rows[end].newer == first.newer && rows[end].drawn == first.drawn && rows[end].high == first.high && rows[end].low == first.low && rows[end].owner == first.owner) end++;
        if (first.newer && !first.drawn)
        {
            const bool whole = y == 0 && end == rows.size();   // then the unseen part of a merged picture as well
            add_clear(s, whole ? s.all() : Rect{0, (int)(y * high), s.width, (int)(end * high)}, first.high, first.low);
        }
        else if (Surface *from = first.drawn ? same_samples(s, first.owner) : nullptr) parts.push_back({from, (int)(y * high), (int)(end * high)});
        else if (first.drawn && borrows(s, first.owner)) s.lender = first.owner;
        else if (first.drawn)
        {
            for (auto &[from, target] : clears_for)             // the clear may have been for this one
                if (target == first.owner || from == first.owner)
                    if (const auto at = surfaces.find(from); at != surfaces.end() && same_tiles(at->second->layout, s.layout)) target = 0;
            X360_LOG_LIMIT("gpu", 2, "EDRAM: layout %012llx (base %u, pitch %u, %ux) starts on what %012llx drew, rows %u-%u: not carried over",
                           s.layout.key(), s.layout.base, s.layout.pitch, 1u << s.layout.msaa, first.owner, y * high, end * high);
        }
        y = end;
    }
    s.stamp = newest;
    for (const Part &p : parts) carry(*p.from, s, p.y0, p.y1);
}
} // namespace

void start()
{
    for (TileState &t : tiles) t = {};
    stamp = 1, row = {}, pass_known = false;
    queue::before_submit = [] {
        if (gpu_options.large_copies_unread) std::erase_if(waiting, [](const Waiting &w) { if (w.a.size[0] < 640 || w.a.size[1] < 360) return false; give_back(w.from); return true; });
        write_back();
    };
}
void stop() { queue::before_submit = nullptr, waiting.clear(), clears_for.clear(), surfaces.clear(), spares.clear(), held.clear(), depth_partner.clear(), colour_partner.clear(), guessed = nullptr, pass_known = false, current = {}, current_target = {}; }

static void drop(Surface &s)
{
    if (in_pass(&s)) queue::end_encoder();
    pass_known = false;
    drop_flat(s);
    if (!lent(s)) drop_target(s.on);
}

void hold(const TargetTexture &t)
{
    for (Held &h : held) if (h.on.texture == t.texture) { h.count++; return; }
    held.push_back({t, 1});
}

void give_back(const TargetTexture &t)
{
    for (size_t i = 0; i < held.size(); i++)
        if (held[i].on.texture == t.texture)
        {
            if (--held[i].count) return;
            held.erase(held.begin() + (ptrdiff_t)i);
            break;
        }
    for (auto &[key, s] : surfaces) if (s->on.texture == t.texture) return;
    spares.push_back({t, frame});
}

void begin_frame(uint32_t now)
{
    frame = now;
    if (now % 64) return;
    for (size_t i = 0; i < spares.size();)
        if (now - spares[i].last_frame > 60) drop_target(spares[i].on), spares.erase(spares.begin() + (ptrdiff_t)i);
        else i++;
    for (auto it = surfaces.begin(); it != surfaces.end();)
        if (now - it->second->last_frame > 600) drop(*it->second), it = surfaces.erase(it);
        else ++it;
}

void forget_all()
{
    for (auto &[key, s] : surfaces) drop(*s);
    for (const Spare &s : spares) drop_target(s.on);
    surfaces.clear(), spares.clear();
    start();
}

size_t held_bytes()
{
    size_t n = 0;
    for (auto &[key, s] : surfaces) n += s->on.texture.allocatedSize;
    for (const Spare &s : spares) n += s.on.texture.allocatedSize;
    return n;
}

int samples_for(const SurfaceLayout &l, int scale)
{
    const uint32_t msaa = l.msaa;
    if (!msaa && l.pitch == gpu_options.scene_pitch) return gpu_options.least_samples;
    if (scale == 1 || !msaa) return 1 << msaa;
    return std::max(scale == 2 ? 2 : 1, std::min(gpu_options.least_samples, 1 << msaa));    // the higher resolution takes over part of the work
}

bool clears_larger(SurfaceLayout *colour, SurfaceLayout *depth, bool clears)
{
    SurfaceLayout larger[2];
    int n = 0;
    for (SurfaceLayout *l : {colour, depth})
    {
        if (!l) continue;
        if (l->msaa != 2) return false;
        uint64_t &target = clears_for.try_emplace(plain(*l).key(), 1).first->second;      // 1: not seen yet
        if (!clears) { target = 0; continue; }
        SurfaceLayout &to = larger[n++] = *l;
        to.pitch *= 2, to.msaa = 0;
        const Surface *s = known(to);
        if (!s || !s->on.texture || s->merged || s->last_frame + 2 < frame || to.tiles_per_row() != l->tiles_per_row() || target != s->layout.key()) return false;
    }
    if (!clears) return false;
    n = 0;
    for (SurfaceLayout *l : {colour, depth}) if (l) *l = larger[n++];
    return n > 0;
}

int scale_for(const SurfaceLayout &l)
{
    if (l.pitch < 640 || l.pitch > 1280) return 1;
    const int most = l.depth && l.pitch == gpu_options.shadow_pitch ? gpu_options.most_shadow_scale : X360_MOST_SCALE;
    return std::clamp(gpu_options.resolution_scale, 1, std::max(most, 1));
}

Surface *known(const SurfaceLayout &layout)
{
    const auto at = surfaces.find(plain(layout).key());
    return at == surfaces.end() ? nullptr : at->second.get();
}

void size(const Surface *s, int &width, int &height) { width = s ? s->width : 0, height = s ? s->height : 0; }

bool pixels(const Surface *s, Pixels &out)
{
    if (!s || !s->on.texture || !s->clears.empty()) return false;
    return out = {s->on.texture, s->scale, s->samples}, true;
}

Surface *surface(const SurfaceLayout &layout, bool merged, const Rect &tile)
{
    const SurfaceLayout l = plain(layout);
    auto &slot = surfaces[l.key()];
    const int scale = scale_for(l);
    if (slot && slot->scale != scale) drop(*slot), slot.reset();        // the option changed
    if (!slot)
    {
        if (!layout.depth && layout.format == CF_8_8_8_8_GAMMA) X360_LOG_ONCE("gpu", "a colour target with gamma: drawn as plain 8 bit");
        slot = std::make_unique<Surface>();
        slot->layout = l, slot->scale = scale, slot->samples = samples_for(l, scale), slot->format = host_format(l);
    }
    if (merged) slot->merged = true;
    if (merged && !tile.empty()) slot->tile = tile;           // not known yet at a clear that opens the scene: the last scene's then
    slot->last_frame = frame;
    return slot.get();
}

const Pass &open_pass(const Target &wanted, int width, int height, id<MTLBuffer> visibility, bool with_partner)
{
    Target t = wanted;
    // Go on with the open pass?
    if (pass_known && queue::rendering() && width <= current.width && height <= current.height)
    {
        bool fits = !t.depth || t.depth == current_target.depth;
        for (int i = 0; i < 4; i++) fits &= !t.colour[i] || t.colour[i] == current_target.colour[i];
        for (const Surface *s : {t.colour[0], t.colour[1], t.colour[2], t.colour[3], t.depth}) fits &= !s || s->clears.empty();
        // Another colour surface over the same place would write to the same tiles: rare enough to simply split.
        if (fits) return current.fresh = false, current;
        // The same colour, now with depth: next time open the pass with both.
        if (t.depth && !current_target.depth && t.colour[0] && t.colour[0] == current_target.colour[0]) depth_partner[t.colour[0]->layout.key()] = t.depth->layout.key();
        if (depth_place && (!t.depth || t.depth == current_target.depth) && t.colour[0] && !t.colour[1] && !t.colour[2] && !t.colour[3])
        {
            Guess &g = colour_partner[depth_place];
            if (g.colour != t.colour[0]->layout.key()) g = {t.colour[0]->layout.key(), 0};
            g.score = std::min(g.score + 1, 8);
        }
    }
    if (with_partner && !t.depth && t.colour[0])
        if (const auto at = depth_partner.find(t.colour[0]->layout.key()); at != depth_partner.end())
            if (const auto s = surfaces.find(at->second); s != surfaces.end() && s->second->on.texture && s->second->samples == t.colour[0]->samples && s->second->scale == t.colour[0]->scale)
                t.depth = s->second.get();

    const bool depth_alone = t.depth && !t.colour[0] && !t.colour[1] && !t.colour[2] && !t.colour[3];
    const uint64_t place = pass_place * 31 ^ (t.depth ? t.depth->layout.key() : 0);
    Guess *guess = nullptr;
    if (with_partner && depth_alone)
        if (const auto at = colour_partner.find(place); at != colour_partner.end() && at->second.score > 0)
            if (const auto s = surfaces.find(at->second.colour); s != surfaces.end())
                if (Surface *c = s->second.get(); c->on.texture && c->samples == t.depth->samples && c->scale == t.depth->scale && c->width == t.depth->width && c->height == t.depth->height && c->width >= width && c->height >= height)
                    t.colour[0] = c, guess = &at->second;

    Surface *all[] = {t.colour[0], t.colour[1], t.colour[2], t.colour[3], t.depth};
    for (const Surface *s : all) if (s) width = std::max(width, s->width), height = std::max(height, s->height);
    pass_visibility = visibility;
    carried_beside = false;
    for (Surface *s : all)
        if (s)
        {
            resize(*s, width, height);
            pass_colour = s == t.depth && !t.colour[1] && !t.colour[2] && !t.colour[3] ? t.colour[0] : nullptr;
            inherit(*s), s->last_frame = frame;
        }
    pass_visibility = nil, pass_colour = nullptr;
    if (carried_beside && t.depth->clears.empty()) return guessed = guess, current;
    // carry() may just have opened this very pass.
    if (t.depth && !t.colour[0] && !t.colour[1] && !t.colour[2] && !t.colour[3] && t.depth->clears.empty() && in_pass(t.depth) && !current_target.colour[0] && current.width == width && current.height == height)
        return depth_place = place, current;
    begin(t, width, height, visibility);
    if (depth_alone && !guess) depth_place = place;
    guessed = guess;
    return current;
}

void drew(const Target &t, uint32_t colour_mask, bool depth, bool stencil)
{
    if (t.depth) t.depth->wrote_depth |= depth, t.depth->wrote_stencil |= stencil;
    if (guessed && colour_mask) guessed->score = std::min(guessed->score + 1, 8), guessed = nullptr;
    // Draws in a row to the same targets mark each of them once, also where some leave out the depth or a colour.
    if (stamp != row.ended || memcmp(&row.target, &t, sizeof t)) row.target = t, row.begun = stamp;
    auto mark = [&](Surface *s) {
        if (!s || s->stamp > row.begun) return;
        s->stamp = ++stamp;
        each_tile(*s, s->all(), [&](TileState &state, uint32_t) { state = {s->stamp, false, 0, 0, s->layout.key()}; });
    };
    for (int i = 0; i < 4; i++) if (colour_mask >> i & 1) mark(t.colour[i]);
    if (depth || stencil) mark(t.depth);
    row.ended = stamp;
}

static void clear(const SurfaceLayout &layout, Rect r, uint32_t high, uint32_t low, TilePass pass, const Rect &tile, bool only_clear)
{
    if (r.empty() || !layout.pitch) return;
    Surface *s = surface(layout, pass == TilePass::First, tile);
    if (in_pass(s)) queue::end_encoder();
    if (!s->on.texture)                                          // the clear is all there is to know
    {
        s->has_clear_value = true, s->clear_high = high, s->clear_low = low;
        resize(*s, r.x1, r.y1);
    }
    else
    {
        const bool covers = r.x0 <= 0 && r.y0 <= 0 && r.x1 >= s->width && r.y1 >= s->height;
        if (!covers) inherit(*s), s->wrote_depth = s->wrote_stencil = true;
        else s->lender = 0;
        // The first tile's clear before drawing stands for the same clear of every other tile.
        if (only_clear && pass == TilePass::First && !tile.empty() && r.x0 == 0 && r.y0 == 0 && r.x1 >= std::min(tile.x1, s->width) && r.y1 >= std::min(tile.y1, s->height))
            r = {0, 0, std::max(s->width, r.x1), std::max(s->height, r.y1)};
        resize(*s, r.x1, r.y1);
    }
    add_clear(*s, r, high, low);
    s->stamp = ++stamp, s->last_frame = frame;
    each_tile(*s, r, [&](TileState &t, uint32_t) { t = {s->stamp, true, high, low, layout.key()}; });
}

const char *format_name(uint32_t format)
{
    constexpr const char *names[] = {"8888", "8888 gamma", "2101010", "7e3", "16_16", "16x4", "16_16F", "16x4F", "?", "?", "2101010", "?", "7e3", "?", "32F", "32_32F"};
    return names[format & 15];
}

static void to_memory(const ResolveArguments &a, const char *kernel, const TargetTexture &from, id<MTLTexture> picture, id<MTLTexture> small)
{
    id<MTLComputeCommandEncoder> c = queue::compute(kernel);
    [c setComputePipelineState:shaders::kernel(kernel)];
    [c setBytes:&a length:sizeof a atIndex:0];
    [c setBuffer:queue::guest_memory() offset:0 atIndex:1];
    [c setTexture:from.texture atIndex:0];
    [c setTexture:picture atIndex:1];
    [c setTexture:small atIndex:2];
    if (from.stencil) [c setTexture:from.stencil atIndex:3];
    [c dispatchThreads:MTLSizeMake(a.size[0], a.size[1], 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)];
}

void write_back(uint32_t start, uint32_t bytes)
{
    const uint64_t end = (uint64_t)start + bytes;
    size_t n = waiting.size();
    while (n && (waiting[n - 1].end <= start || waiting[n - 1].start >= end)) n--;
    if (!n) return;
    const std::vector<Waiting> now(waiting.begin(), waiting.begin() + (ptrdiff_t)n);      // the older ones too: they may lie below it
    waiting.erase(waiting.begin(), waiting.begin() + (ptrdiff_t)n);
    for (const Waiting &w : now) to_memory(w.a, w.kernel, w.from, textures::nothing(), w.small), give_back(w.from);
}

void resolve(const uint32_t *r, const ResolveInfo &info, TilePass pass, const Rect &tile)
{
    if (info.rect.empty()) return;
    if (info.copies && info.surface.msaa == 2) clears_for[plain(info.surface).key()] = 0;
    // In a merged picture every tile lies at its own place.
    Rect from = info.rect;
    Surface *s = known(info.surface);
    const bool merged = pass != TilePass::None && s && s->merged;
    // A scene with nothing in it but clears never told its tile's size; without it, the later tiles would lie on whatever follows in EDRAM.
    if (merged && s->tile.empty()) s->tile = {0, 0, info.rect.x1, info.rect.y1};
    if (merged) from = {from.x0 - info.offset_x, from.y0 - info.offset_y, from.x1 - info.offset_x, from.y1 - info.offset_y};
    const Rect to{info.to_x, info.to_y, info.to_x + from.width(), info.to_y + from.height()};
    const auto clears = [&] {
        if (info.clears_colour) clear(info.depth ? colour_layout(r, 0) : info.surface, from, info.clear_colour, colour_is_64bit(info.surface.format) ? info.clear_colour_low : info.clear_colour, pass, tile, !info.copies);
        if (info.clears_depth) clear(depth_layout(r), from, info.clear_depth, info.clear_depth, pass, tile, !info.copies);
    };

    const FormatInfo f = format_info(info.format);
    const uint32_t pitch = (info.pitch + 31) & ~31u, height = std::max<uint32_t>((info.height + 31) & ~31u, (uint32_t)(to.y1 + 31) & ~31u);
    if (info.copies && (!f.block || f.block > 1 || !pitch || to.x0 < 0 || to.y0 < 0 || to.x1 > (int)pitch))
        X360_LOG_LIMIT("gpu", 10, "resolve not supported: format %u, pitch %u, to %d,%d-%d,%d, control %08X, info %08X", info.format, pitch, to.x0, to.y0, to.x1, to.y1, r[RB_COPY_CONTROL], r[RB_COPY_DEST_INFO]);
    else if (info.copies && (uint64_t)info.base + ((uint64_t)pitch * height << f.log2_bytes) * (info.array ? (info.slice & ~3u) + 4 : 1) > X360_PHYSICAL_SIZE)
        X360_LOG_LIMIT("gpu", 10, "resolve past the end of memory: %08X, %u x %u", info.base, pitch, height);
    else if (info.copies)
    {
        const uint32_t usual = info.surface.msaa == 2 ? 6 : info.surface.msaa == 1 ? 4 : 0;
        if (info.samples != usual && !(info.depth && info.samples < 4)) X360_LOG_LIMIT("gpu", 5, "resolve with sample choice %u of a %ux surface", info.samples, 1u << info.surface.msaa);
        if (info.command == 2) X360_LOG_ONCE("gpu", "resolve with a constant colour: copied as usual");
        if (info.exponent) X360_LOG_LIMIT("gpu", 5, "resolve with exponent bias %d", info.exponent);
        if (info.array) X360_LOG_LIMIT("gpu", 5, "resolve into slice %u of a 3D texture at %08X", info.slice, info.base);

        s = surface(info.surface, false, tile);
        if (!s->on.texture) resize(*s, from.x1, from.y1);
        else if (from.x1 > s->width || from.y1 > s->height) resize(*s, from.x1, from.y1);
        inherit(*s);
        for (const PendingClear &c : s->clears) if (!intersect(c.rect, from).empty()) { settle(*s); break; }

        int x = 0, y = 0;
        ResolvedImage *image = info.array ? nullptr : textures::image_for(info.base, pitch, height, info.format, info.endian, to, s->scale, x, y);
        // The same depth copy again, and no depth was drawn since (a scene's, before each layer of glass and smoke). Not for colour: occlusion.mm
        // draws to it without a new stamp; what is saved there is the average below, which any pass ends.
        if (image && info.depth && pass == TilePass::None)
        {
            const auto two = [](int a, int b) { return (uint64_t)(uint32_t)a << 32 | (uint32_t)b; };
            const std::array<uint64_t, 7> copy = {s->stamp, s->layout.key(), two(from.x0, from.y0), two(from.x1, from.y1), two(to.x0, to.y0), info.base,
                                                  two(info.exponent, (int)info.samples << 2 | info.swap_red_blue << 1 | info.is_signed)};
            if (image->copied == copy && textures::still_there(*image, info.base, pitch, f.log2_bytes, to))
            {
                if (debug::tracing()) x360_log("gpu", "  the same copy again: left out");
                return clears();
            }
            image->copied = copy;
            row.ended = 0;                                      // the next draw marks its targets again: it makes the surface another one
        }
        else if (image) image->copied = {};

        // The copy holds the steps of a fixed point target (kernels.metal.inc, held), so it cannot be the finer surface itself.
        const bool fixed = !info.depth && (s->layout.format == CF_16_16 || s->layout.format == CF_16_16_16_16);
        // Exact as half numbers: 8 bit and float surfaces. Of 10 and 16 bit ones some values would be rounded another way.
        const bool exact = s->format == MTLPixelFormatRGBA8Unorm || s->format == MTLPixelFormatRGBA16Float;
        const uint32_t every = (1u << s->samples) - 1, chosen = info.samples < 4 ? 1u << info.samples : info.samples == 4 ? 3 : info.samples == 5 ? 12 : 15;
        const bool all_samples = s->samples != 1 << info.surface.msaa || !(chosen & every) || (chosen & every) == every;
        // Rows over the whole width with all their samples: Metal makes one of them in the tiles, once for all strips of a scene, and the copy goes on
        // as from a surface with one.
        Surface flat;
        if (s->samples > 1 && !info.depth && exact && !fixed && all_samples && from.x0 <= 0 && from.x1 >= s->width)
        {
            flat = *s, flat.samples = 1;
            if (!s->flat.texture) s->flat = make_target(flat, s->width, s->height), hold(s->flat), average(*s, s->flat);
            flat.on = s->flat, s = &flat;
        }

        const bool same_place = image && x + to.x0 == from.x0 && y + to.y0 == from.y0;
        const float factor = __builtin_ldexpf(1.0f, info.exponent);
        const bool shared = same_place && !fixed && s->samples == 1 && textures::share(*image, s->on, s->width, s->height, s->scale, from, info.swap_red_blue, merged, factor);
        if (debug::tracing()) x360_log("gpu", "  to picture %u at %d,%d: %ux%u, surface %dx%d x%d%s", image ? image->number : 0, x, y, image ? image->width : 0, image ? image->rows : 0, s->width, s->height, s->samples, shared ? ", shared" : "");
        if (image && !shared) textures::prepare_write(*image, {x + to.x0, y + to.y0, x + to.x1, y + to.y1});
        const bool eight = exact && !info.depth && info.format == TF_8_8_8_8 && !info.exponent && !info.array && s->samples == 1;
        const bool drawn = eight && image && !shared && same_place && image->full.pixelFormat == MTLPixelFormatRGBA8Unorm;
        if (drawn) draw_picture(*s, info.swap_red_blue, image->full, from);
        ResolveArguments a{};
        a.from[0] = (uint32_t)from.x0, a.from[1] = (uint32_t)from.y0;
        a.to[0] = (uint32_t)to.x0, a.to[1] = (uint32_t)to.y0;
        a.size[0] = (uint32_t)from.width(), a.size[1] = (uint32_t)from.height();
        a.base = info.base, a.pitch = pitch, a.rows = height, a.format = info.format, a.endian = info.endian, a.log2_bytes = f.log2_bytes;
        // A fixed point target reaches from -32 to 32, but a copy keeps its values: games write 0 to 1 and read that back.
        const bool to_signed = info.is_signed && info.format >= TF_16 && info.format <= TF_16_16_16_16;
        a.exponent = factor;
        a.scale = (uint32_t)s->scale;
        a.sample_mask = flat.on.texture ? 1 : all_samples ? every : chosen & every;
        a.flags = (info.swap_red_blue ? RESOLVE_SWAP : 0) | (image && !shared && !drawn ? RESOLVE_IMAGE : 0) | (image && image->scale > 1 ? RESOLVE_GUEST_IMAGE : 0) | (info.array ? RESOLVE_3D : 0) |
                  (to_signed ? RESOLVE_SIGNED : 0) | (fixed ? RESOLVE_FIXED : 0);
        a.slice = info.slice;
        a.image_x = (uint32_t)x, a.image_y = (uint32_t)y;
        if (a.scale > 1 && a.flags & RESOLVE_IMAGE)
        {
            // The picture in a pass of its own, a thread for each of its pixels: at 3x five times faster than threads that write 9 each.
            const char *kernel = info.depth ? s->samples > 1 ? "picture_depth_ms" : "picture_depth_1" : s->samples > 1 ? "picture_colour_ms" : "picture_colour_1";
            id<MTLComputeCommandEncoder> c = queue::compute(kernel);
            [c setComputePipelineState:shaders::kernel(kernel)];
            a.exponent = factor / image->factor;
            [c setBytes:&a length:sizeof a atIndex:0];
            a.exponent = factor;
            [c setTexture:s->on.texture atIndex:0];
            [c setTexture:image->full atIndex:1];
            [c dispatchThreads:MTLSizeMake(a.size[0] * a.scale, a.size[1] * a.scale, 1) threadsPerThreadgroup:MTLSizeMake(16, 16, 1)];
            a.flags &= ~(uint32_t)RESOLVE_IMAGE;
        }

        // Copies that this one covers whole are never seen.
        const uint32_t end = info.base + (pitch * height << f.log2_bytes);
        std::erase_if(waiting, [&](const Waiting &w) {
            const ResolveArguments &o = w.a;
            const bool covered = !info.array && image && w.small == image->guest && o.base == a.base && o.pitch == a.pitch && o.log2_bytes == a.log2_bytes &&
                                 o.to[0] >= a.to[0] && o.to[1] >= a.to[1] && o.to[0] + o.size[0] <= a.to[0] + a.size[0] && o.to[1] + o.size[1] <= a.to[1] + a.size[1];
            if (covered) give_back(w.from);
            return covered;
        });

        const char *kernel = info.depth ? s->samples > 1 ? "resolve_depth_ms" : "resolve_depth_1" : s->samples > 1 ? "resolve_colour_ms"
                             : eight && s->scale <= 5 ? "resolve_colour_8" : "resolve_colour_1";
        if (shared && image->scale > 1)
        {
            hold(s->on), waiting.push_back({a, kernel, s->on, image->guest, info.base, end});
            queue::end_encoder(), pass_known = false;           // what is drawn next goes to another texture
            // One that was read the last time will be again: made now, it does not cut a pass in two later.
            if (info.depth && image->read && !image->before && !image->before_source.texture) textures::full_picture(*image);
        }
        else
        {
            write_back(info.base, end - info.base);
            to_memory(a, kernel, s->on, image && !shared ? image->full : textures::nothing(), image && image->scale > 1 ? image->guest : textures::nothing());
        }
        if (info.array) textures::wrote_range(info.base, (pitch * height << f.log2_bytes) * ((info.slice & ~3u) + 4));
        else textures::wrote(info.base, pitch, f.log2_bytes, to, image);
        if (image) image->read = false;
        if (image && debug::dumping()) debug::dump_texture(textures::full_picture(*image), "resolve", info.base, info.depth);
    }

    clears();
}
} // namespace edram
} // namespace gpu
