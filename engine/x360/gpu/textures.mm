// SPDX-License-Identifier: MIT
#import "textures.h"
#include "../x360.h"
#include "capture.h"
#import "edram.h"
#include "guest_pages.h"
#include "kernel_arguments.h"
#import "metal_queue.h"
#import "shaders.h"
#import "stats.h"
#include <cmath>
#include <memory>
#include <unordered_map>

namespace gpu::textures
{
namespace
{
constexpr uint32_t PAGE = 4096, PAGES = 0x20000000 / PAGE;
constexpr uint32_t NO_IMAGE = 1;                                // written by the GPU, but no ResolvedImage holds it

struct HostFormat
{
    MTLPixelFormat plain = MTLPixelFormatInvalid, is_signed = MTLPixelFormatInvalid;
    MTLTextureSwizzleChannels swizzle = MTLTextureSwizzleChannelsDefault;
    bool swizzled = false, writable = false;
};

HostFormat host_format(uint32_t format)
{
    using S = MTLTextureSwizzle;
    auto mixed = [](MTLPixelFormat f, S r, S g, S b, S a) { return HostFormat{f, MTLPixelFormatInvalid, MTLTextureSwizzleChannelsMake(r, g, b, a), true, false}; };
    auto plain = [](MTLPixelFormat f, MTLPixelFormat s = MTLPixelFormatInvalid) { return HostFormat{f, s, MTLTextureSwizzleChannelsDefault, false, true}; };
    auto blocks = [](MTLPixelFormat f, MTLPixelFormat s = MTLPixelFormatInvalid) { return HostFormat{f, s, MTLTextureSwizzleChannelsDefault, false, false}; };
    switch (plain_format(format))                               // component x is always in the lowest bits
    {
    case TF_8: case TF_8_A: case TF_8_B: return plain(MTLPixelFormatR8Unorm, MTLPixelFormatR8Snorm);
    case TF_1_5_5_5: return mixed(MTLPixelFormatBGR5A1Unorm, MTLTextureSwizzleBlue, MTLTextureSwizzleGreen, MTLTextureSwizzleRed, MTLTextureSwizzleAlpha);
    case TF_5_6_5: return mixed(MTLPixelFormatB5G6R5Unorm, MTLTextureSwizzleBlue, MTLTextureSwizzleGreen, MTLTextureSwizzleRed, MTLTextureSwizzleOne);
    case TF_4_4_4_4: return mixed(MTLPixelFormatABGR4Unorm, MTLTextureSwizzleAlpha, MTLTextureSwizzleBlue, MTLTextureSwizzleGreen, MTLTextureSwizzleRed);
    case TF_8_8: return plain(MTLPixelFormatRG8Unorm, MTLPixelFormatRG8Snorm);
    case TF_8_8_8_8: case TF_8_8_8_8_A: return plain(MTLPixelFormatRGBA8Unorm, MTLPixelFormatRGBA8Snorm);
    case TF_2_10_10_10: return plain(MTLPixelFormatRGB10A2Unorm);
    case TF_24_8: case TF_24_8_FLOAT: case TF_32_FLOAT: return plain(MTLPixelFormatR32Float);
    case TF_16: return plain(MTLPixelFormatR16Unorm, MTLPixelFormatR16Snorm);
    case TF_16_16: return plain(MTLPixelFormatRG16Unorm, MTLPixelFormatRG16Snorm);
    case TF_16_16_16_16: return plain(MTLPixelFormatRGBA16Unorm, MTLPixelFormatRGBA16Snorm);
    case TF_16_FLOAT: return plain(MTLPixelFormatR16Float);
    case TF_16_16_FLOAT: return plain(MTLPixelFormatRG16Float);
    case TF_16_16_16_16_FLOAT: return plain(MTLPixelFormatRGBA16Float);
    case TF_32_32_FLOAT: return plain(MTLPixelFormatRG32Float);
    case TF_32_32_32_32_FLOAT: return plain(MTLPixelFormatRGBA32Float);
    case TF_DXT1: return blocks(MTLPixelFormatBC1_RGBA);
    case TF_DXT2_3: return blocks(MTLPixelFormatBC2_RGBA);
    case TF_DXT4_5: return blocks(MTLPixelFormatBC3_RGBA);
    case TF_DXT5A: return blocks(MTLPixelFormatBC4_RUnorm, MTLPixelFormatBC4_RSnorm);
    case TF_DXN: return blocks(MTLPixelFormatBC5_RGUnorm, MTLPixelFormatBC5_RGSnorm);
    default: return {};
    }
}
uint32_t components(uint32_t format)
{
    switch (plain_format(format))
    {
    case TF_8: case TF_8_A: case TF_8_B: case TF_16: case TF_DXT5A: return 1;
    case TF_8_8: case TF_16_16: case TF_DXN: return 2;
    default: return 4;
    }
}
bool is_depth(uint32_t format) { return format == TF_24_8 || format == TF_24_8_FLOAT; }

struct Handles { MTLResourceID t1, t2, t3, tc; };

struct Check { uint32_t start, length, generation; uint64_t hash; };      // the part of one 16 KB page that is ours

struct Texture
{
    TextureInfo info;
    HostFormat host;
    bool is_signed = false, usable = false, loaded = false, by_gpu = false;
    id<MTLTexture> object;                      // nil until loaded
    id<MTLTexture> view, view_2d;               // component order; faces as an array
    struct Spare { id<MTLTexture> object; uint64_t serial; };
    std::vector<Spare> spares;                  // older objects, for textures that change all the time (films)
    Handles handles, dressed;                   // dressed: with the component order `dressed_as` of a constant
    uint32_t dressed_as = 0x688;
    std::vector<Check> checks;
    uint64_t epoch = 0, stamp = 0, loaded_stamp = 0;
    uint64_t last_use = 0;                      // work item
    uint64_t written_in = 0;                    // the work item whose main stream wrote it last
    uint32_t last_frame = 0;
    ResolvedImage *image = nullptr;             // shows this instead of `object`
};

struct Owner { uint32_t image = 0, generation = 0; uint64_t serial = 0, stamp = 0; };
std::vector<Owner> owners;                      // by 4 KB page
std::vector<uint8_t> owned_in;                  // by 16 KB page: how many of its four

std::unordered_map<uint64_t, std::unique_ptr<Texture>> cache;
struct Memo { uint32_t constant[6]; Texture *texture; } memo[32];
std::vector<std::unique_ptr<ResolvedImage>> images;
struct Sampler { id<MTLSamplerState> state; MTLResourceID handle; };      // asking the state for its handle costs time in every draw
std::unordered_map<uint64_t, Sampler> samplers;
Handles none;
struct Dressed { id<MTLTexture> original, view; uint32_t last_frame; };
struct DressedHash { size_t operator()(const std::pair<void *, uint32_t> &k) const { return (size_t)k.first * 31 + k.second; } };
std::unordered_map<std::pair<void *, uint32_t>, Dressed, DressedHash> wardrobe;     // views by texture and component order
id<MTLTexture> none_1d, none_2d, none_3d, none_cube;
Sampler none_sampler;
uint32_t frame, next_image = NO_IMAGE + 1;
uint64_t stamp = 1;                             // counts resolves
uint64_t last_write;                            // work item of the newest one

// ---- page ownership -------------------------------------------------------------------------------------------------------
void disown(uint32_t p)
{
    if (owners[p].image) owners[p].image = 0, owned_in[p / 4]--;
}

// The GPU's writes are the newest content of the page. Once they are done and the CPU wrote somewhere in the host page,
// guest memory holds the truth for either case, and the CPU can read it.
bool gpu_wrote(uint32_t p)
{
    Owner &o = owners[p];
    if (!o.image) return false;
    if (pages::generation(p / 4) != o.generation && queue::completed() >= o.serial) return disown(p), false;
    return true;
}

void own(uint32_t p, uint32_t image)
{
    Owner &o = owners[p];
    if (!o.image) owned_in[p / 4]++;
    o = {image, pages::generation(p / 4), queue::serial(), stamp};
    last_write = o.serial;
}

ResolvedImage *image_by_id(uint32_t id)
{
    for (auto &i : images) if (i->number == id) return i.get();
    return nullptr;
}

// ---- host objects -----------------------------------------------------------------------------------------------------------
id<MTLTexture> make_texture(MTLTextureType type, MTLPixelFormat format, uint32_t w, uint32_t h, uint32_t depth, uint32_t layers, uint32_t levels, MTLTextureUsage usage)
{
    MTLTextureDescriptor *d = [MTLTextureDescriptor new];
    d.textureType = type, d.pixelFormat = format;
    d.width = w, d.height = h, d.depth = depth, d.arrayLength = layers, d.mipmapLevelCount = levels;
    d.storageMode = MTLStorageModePrivate, d.hazardTrackingMode = MTLHazardTrackingModeUntracked, d.usage = usage;
    id<MTLTexture> t = [queue::device() newTextureWithDescriptor:d];
    if (!t) x360_fatal("gpu", "no memory for a texture of %u x %u", w, h);
    queue::add(t);
    return t;
}

void drop_views(Texture &t)
{
    textures::drop_views_of(t.view), textures::drop_views_of(t.view_2d);
    if (t.view && t.view != t.object) queue::release(t.view);
    if (t.view_2d) queue::release(t.view_2d);
    t.view = nil, t.view_2d = nil;
}

void make_object(Texture &t)
{
    const TextureInfo &i = t.info;
    const uint32_t levels = i.max_mip + 1u;
    const MTLPixelFormat format = t.is_signed ? t.host.is_signed : t.host.plain;
    const MTLTextureUsage usage = MTLTextureUsageShaderRead | (t.host.swizzled || i.dimension == DIM_CUBE ? MTLTextureUsagePixelFormatView : 0);
    if (t.object) t.spares.push_back({t.object, t.last_use}), t.object = nil;
    for (size_t n = 0; n < t.spares.size(); n++)
        if (t.spares[n].serial <= queue::completed())
        {
            t.object = t.spares[n].object;
            t.spares.erase(t.spares.begin() + (ptrdiff_t)n);
            break;
        }
    drop_views(t);
    if (!t.object)
        switch (i.dimension)
        {
        case DIM_1D: t.object = make_texture(MTLTextureType1D, format, i.width, 1, 1, 1, 1, usage); break;
        case DIM_3D: t.object = make_texture(MTLTextureType3D, format, i.width, i.height, i.depth, 1, levels, usage); break;
        case DIM_CUBE: t.object = make_texture(MTLTextureTypeCube, format, i.width, i.width, 1, 1, levels, usage); break;
        default: t.object = make_texture(MTLTextureType2DArray, format, i.width, i.height, 1, i.layers, levels, usage);
        }
    t.view = t.object;
    if (t.host.swizzled)
    {
        t.view = [t.object newTextureViewWithPixelFormat:format textureType:t.object.textureType levels:NSMakeRange(0, t.object.mipmapLevelCount)
                                                  slices:NSMakeRange(0, i.dimension == DIM_CUBE ? 6 : t.object.arrayLength) swizzle:t.host.swizzle];
        queue::add(t.view);
    }
    t.handles = none, t.dressed_as = 0x688;
    switch (i.dimension)
    {
    case DIM_1D: t.handles.t1 = t.view.gpuResourceID; break;
    case DIM_3D: t.handles.t3 = t.view.gpuResourceID; break;
    case DIM_CUBE:
        t.handles.tc = t.view.gpuResourceID;
        t.view_2d = [t.object newTextureViewWithPixelFormat:format textureType:MTLTextureType2DArray levels:NSMakeRange(0, levels)
                                                     slices:NSMakeRange(0, 6) swizzle:t.host.swizzle];
        queue::add(t.view_2d);
        t.handles.t2 = t.view_2d.gpuResourceID;
        break;
    default: t.handles.t2 = t.view.gpuResourceID;
    }
}

// ---- loading ------------------------------------------------------------------------------------------------------------------
template <typename Do> void each_range(const TextureInfo &i, Do action)
{
    action(i.base, base_bytes(i));
    if (i.max_mip) action(i.mips, mip_bytes(i));
}

void renew_checks(Texture &t, bool with_hash)
{
    t.checks.clear();
    each_range(t.info, [&](uint32_t start, uint32_t length) {
        pages::watch(start, length);
        for (uint32_t at = start, end = start + length; at < end;)
        {
            const uint32_t next = std::min(end, (at | (pages::SIZE - 1)) + 1);
            t.checks.push_back({at, next - at, pages::generation(at >> pages::SHIFT), with_hash ? pages::content_hash(physical(at), next - at) : 0});
            at = next;
        }
    });
}

struct Part { NSUInteger offset, row_bytes, picture_bytes; uint32_t level, layer, z, width, height; };
template <typename Do> void each_part(const TextureInfo &i, Do action)
{
    const FormatInfo f = format_info(i.format);
    const uint32_t levels = i.max_mip + 1u;
    for (uint32_t n = 0; n < levels; n++)
    {
        const LevelLayout l = level_layout(i, n);
        const NSUInteger row = (((NSUInteger)l.blocks_wide << f.log2_bytes) + 15) & ~(NSUInteger)15;
        for (uint32_t layer = 0; layer < i.layers; layer++)
            for (uint32_t z = 0; z < (i.dimension == DIM_3D ? l.depth : 1); z++)
                action(l, (l.in_mips ? i.mips : i.base) + l.offset + layer * l.slice_bytes, Part{0, row, row * l.blocks_high, n, layer, z, l.width, l.height});
    }
}

void copy_parts(id<MTLBlitCommandEncoder> blit, const Texture &t, id<MTLBuffer> from, const std::vector<Part> &parts)
{
    for (const Part &p : parts)
        [blit copyFromBuffer:from sourceOffset:p.offset sourceBytesPerRow:p.row_bytes sourceBytesPerImage:p.picture_bytes
                  sourceSize:MTLSizeMake(p.width, p.height, 1) toTexture:t.object destinationSlice:p.layer destinationLevel:p.level
           destinationOrigin:MTLOriginMake(0, 0, p.z)];
}

size_t parts_bytes(const TextureInfo &i)
{
    size_t total = 0;
    each_part(i, [&](const LevelLayout &, uint32_t, const Part &p) { total += p.picture_bytes; });
    return total;
}

void load_by_cpu(Texture &t)
{
    stats::add(stats::LOADS_CPU), stats::add(stats::LOADED_BYTES, parts_bytes(t.info));
    renew_checks(t, true);
    if (capture::active()) each_range(t.info, capture::touch);
    make_object(t);
    queue::Slice space = queue::allocate(parts_bytes(t.info));
    std::vector<Part> parts;
    size_t at = 0;
    each_part(t.info, [&](const LevelLayout &l, uint32_t address, Part p) {
        read_level(physical(address), t.info, l, p.z, space.data + at, p.row_bytes);
        if (is_depth(t.info.format))
            for (uint32_t *v = (uint32_t *)(space.data + at), *end = v + p.picture_bytes / 4; v < end; v++)
                *v = std::bit_cast<uint32_t>(t.info.format == TF_24_8 ? depth_from_unorm24(*v >> 8) : depth_from_float24(*v >> 8));
        p.offset = space.offset + at;
        parts.push_back(p);
        at += p.picture_bytes;
    });
    copy_parts(queue::upload(), t, space.buffer, parts);
    t.by_gpu = false;
}

// A queued resolve wrote (part of) it: the GPU has to read the memory at its turn.
void load_by_gpu(Texture &t)
{
    stats::add(stats::LOADS_GPU);
    renew_checks(t, false);
    if (capture::active()) each_range(t.info, capture::touch);
    each_range(t.info, edram::write_back);
    if (!t.object) make_object(t);                              // else in place: the main stream runs in order
    queue::Slice space = queue::allocate(parts_bytes(t.info));
    std::vector<Part> parts;
    size_t at = 0;
    id<MTLComputeCommandEncoder> c = queue::compute("untile");
    [c setComputePipelineState:shaders::kernel("untile")];
    [c setBuffer:queue::guest_memory() offset:0 atIndex:1];
    const uint32_t flags = (!t.info.tiled ? UNTILE_LINEAR : t.info.dimension == DIM_3D ? UNTILE_3D : 0) |
                           (t.info.format == TF_24_8 ? UNTILE_DEPTH : t.info.format == TF_24_8_FLOAT ? UNTILE_FLOAT_DEPTH : 0);
    each_part(t.info, [&](const LevelLayout &l, uint32_t address, Part p) {
        const UntileArguments a{address, l.pitch, l.rows, format_info(t.info.format).log2_bytes, t.info.endian, l.x, l.y, p.z,
                                {l.blocks_wide, l.blocks_high}, (uint32_t)p.row_bytes, flags};
        [c setBytes:&a length:sizeof a atIndex:0];
        [c setBuffer:space.buffer offset:space.offset + at atIndex:2];
        [c dispatchThreads:MTLSizeMake(l.blocks_wide, l.blocks_high, 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)];
        p.offset = space.offset + at;
        parts.push_back(p);
        at += p.picture_bytes;
    });
    copy_parts(queue::blit(), t, space.buffer, parts);
    t.by_gpu = true, t.written_in = queue::serial();
}

// ---- resolved pictures -----------------------------------------------------------------------------------------------------
id<MTLTexture> new_full(const ResolvedImage &i, uint32_t width, uint32_t rows)
{
    return make_texture(MTLTextureType2DArray, host_format(i.format).plain, width * (uint32_t)i.scale, rows * (uint32_t)i.scale, 1, 1, 1,
                        MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite | (i.format == TF_8_8_8_8 ? MTLTextureUsageRenderTarget : 0));   // edram.mm draws these
}

void drop_full(__strong id<MTLTexture> &full, TargetTexture &source)
{
    if (full && full != source.picture && full != source.swapped) textures::drop_views_of(full), queue::release(full);
    if (source.texture) edram::give_back(source);
    full = nil, source = {};
}

void make_full(const ResolvedImage &i, __strong id<MTLTexture> &full, const TargetTexture &source)      // a depth picture nobody asked for yet
{
    if (full) return;
    full = new_full(i, i.width, i.rows);
    const uint32_t format = i.format;
    id<MTLComputeCommandEncoder> c = queue::compute("depth_picture");
    [c setComputePipelineState:shaders::kernel("depth_picture")];
    [c setBytes:&format length:4 atIndex:0];
    [c setTexture:source.texture atIndex:0];
    [c setTexture:full atIndex:1];
    [c dispatchThreads:MTLSizeMake(full.width, full.height, 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)];
}

void copy_part(id<MTLTexture> from, id<MTLTexture> to, const Rect &r, int k)
{
    const uint32_t at[2] = {(uint32_t)(r.x0 * k), (uint32_t)(r.y0 * k)};        // not a blit: that would ignore the order of the view's components
    id<MTLComputeCommandEncoder> c = queue::compute("copy_picture");
    [c setComputePipelineState:shaders::kernel("copy_picture")];
    [c setBytes:at length:8 atIndex:0];
    [c setTexture:from atIndex:0];
    [c setTexture:to atIndex:1];
    [c dispatchThreads:MTLSizeMake((NSUInteger)(r.width() * k), (NSUInteger)(r.height() * k), 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)];
}

void complete(ResolvedImage &i)                                 // the rest of the surface never came: put both parts together
{
    if (!i.before && !i.before_source.texture) return;
    make_full(i, i.full, i.source), make_full(i, i.before, i.before_source);
    id<MTLTexture> all = new_full(i, i.width, i.rows);
    copy_part(i.before, all, {0, 0, (int)i.width, (int)i.rows}, i.scale), copy_part(i.full, all, i.covered, i.scale);
    drop_full(i.before, i.before_source), drop_full(i.full, i.source);
    i.full = all;
    if (i.scale == 1) i.guest = all;
}

size_t image_bytes(const ResolvedImage &i) { return (size_t)i.pitch * i.height << format_info(i.format).log2_bytes; }

void make_image_textures(ResolvedImage &i, uint32_t width, uint32_t rows)
{
    edram::write_back(i.base, (uint32_t)image_bytes(i));
    if (i.full || i.source.texture) complete(i), make_full(i, i.full, i.source);
    id<MTLTexture> full = i.full, guest = i.guest;
    const uint32_t old_width = i.width, old_rows = i.rows;
    const MTLPixelFormat format = host_format(i.format).plain;
    const MTLTextureUsage usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
    const uint32_t s = (uint32_t)i.scale;
    i.width = width, i.rows = rows, i.copied = {};
    i.full = new_full(i, width, rows);
    i.guest = s > 1 ? make_texture(MTLTextureType2DArray, format, width, rows, 1, 1, 1, usage) : i.full;
    if (!full) return;
    const Rect both{0, 0, (int)std::min(width, old_width), (int)std::min(rows, old_rows)};
    copy_part(full, i.full, both, (int)s);
    if (guest != full) copy_part(guest, i.guest, both, 1), textures::drop_views_of(guest), queue::release(guest);
    drop_full(full, i.source);
}

void drop_image(ResolvedImage &i)
{
    edram::write_back(i.base, (uint32_t)image_bytes(i));
    for (auto &[key, t] : cache) if (t->image == &i) t->image = nullptr, t->epoch = 0;
    if (i.scale > 1) textures::drop_views_of(i.guest), queue::release(i.guest);
    drop_full(i.before, i.before_source), drop_full(i.full, i.source);
    for (Owner &o : owners) if (o.image == i.number) o.image = NO_IMAGE;
}

// The picture that stands for this texture, when all of its pages were last written by it. missing: 32 x 32 blocks only the CPU wrote.
ResolvedImage *whole_image(const TextureInfo &t, std::vector<std::pair<uint32_t, uint32_t>> &missing)
{
    const uint32_t id = owners[t.base / PAGE].image;
    uint32_t candidate = id;
    if (candidate <= NO_IMAGE)                                  // the first page may be shared with something the CPU writes
        for (auto &i : images) if (i->base == t.base && i->pitch == t.pitch) candidate = i->number;
    if (candidate <= NO_IMAGE || t.dimension != DIM_2D || t.layers != 1 || t.max_mip || !t.tiled) return nullptr;
    ResolvedImage *i = image_by_id(candidate);
    if (!i || i->base != t.base || i->pitch != ((t.pitch + 31) & ~31u) || i->endian != t.endian || plain_format(i->format == TF_8_8_8_8_A ? TF_8_8_8_8 : i->format) != plain_format(t.format == TF_8_8_8_8_A ? TF_8_8_8_8 : t.format)) return nullptr;
    if (t.height > i->height || t.width > i->pitch) return nullptr;
    const uint32_t b = format_info(t.format).log2_bytes, tile_bytes = 1024u << b;
    bool inner = false, shared_edge = false;
    for (uint32_t y = 0; y < (t.height + 31) / 32; y++)
        for (uint32_t x = 0; x < (t.width + 31) / 32; x++)
        {
            const uint32_t start = t.base + (y * (i->pitch / 32) + x) * tile_bytes;
            for (uint32_t p = start / PAGE; p <= (start + tile_bytes - 1) / PAGE; p++)
            {
                const bool whole = (p & ~3u) * PAGE >= t.base && ((p | 3) + 1) * PAGE <= t.base + base_bytes(t);
                gpu_wrote(p);
                if (owners[p].image == i->number) inner |= whole;
                else if (owners[p].image) return nullptr;
                else if (whole && b < 2) return nullptr;        // several blocks in a page
                else if (whole) { if (missing.empty() || missing.back() != std::pair{x, y}) missing.push_back({x, y}); }
                else shared_edge = true;                        // a neighbour in the same 16 KB was written: not ours
            }
        }
    return (shared_edge || !missing.empty()) && !inner ? nullptr : i;
}

// A game may fill only a part of a picture and never touch the rest, like a shadow map for one person: the rest comes from memory.
void fill(ResolvedImage &i, Texture &t, const std::vector<std::pair<uint32_t, uint32_t>> &blocks)
{
    load_by_gpu(t), t.loaded = true, t.loaded_stamp = stamp;
    if (i.source.texture || i.before) make_image_textures(i, i.width, i.rows);
    const uint32_t tile_bytes = 1024u << format_info(i.format).log2_bytes;
    for (const auto &[x, y] : blocks)
    {
        for (int which = 0; which < (i.scale > 1 ? 2 : 1); which++)
        {
            const id<MTLTexture> to = which ? i.guest : i.full;
            const uint32_t scale = which ? 1 : (uint32_t)i.scale;
            const float factor = which ? 1 : 1 / i.factor;
            const struct { uint32_t at[2], scale; float factor; } a{{x * 32 * scale, y * 32 * scale}, scale, factor};
            const uint32_t w = std::min<uint32_t>(32 * scale, (uint32_t)to.width - std::min<uint32_t>(a.at[0], (uint32_t)to.width)), h = std::min<uint32_t>(32 * scale, (uint32_t)to.height - std::min<uint32_t>(a.at[1], (uint32_t)to.height));
            if (!w || !h) continue;
            id<MTLComputeCommandEncoder> c = queue::compute("fill_picture");
            [c setComputePipelineState:shaders::kernel("fill_picture")];
            [c setBytes:&a length:sizeof a atIndex:0];
            [c setTexture:t.view atIndex:0];
            [c setTexture:to atIndex:1];
            [c dispatchThreads:MTLSizeMake(w, h, 1) threadsPerThreadgroup:MTLSizeMake(16, 16, 1)];
        }
        const uint32_t start = i.base + (y * (i.pitch / 32) + x) * tile_bytes;
        pages::watch(start, tile_bytes);
        for (uint32_t p = start / PAGE; p <= (start + tile_bytes - 1) / PAGE; p++) own(p, i.number);
    }
}

// ---- finding ------------------------------------------------------------------------------------------------------------------
void refresh(Texture &t)
{
    const uint64_t epoch = pages::epoch();
    if (t.epoch == epoch && t.stamp == stamp && (t.loaded || t.image)) return;
    t.epoch = epoch, t.stamp = stamp;
    t.image = nullptr;

    bool owned = false, depth_owner = false;
    uint64_t newest = 0;
    each_range(t.info, [&](uint32_t start, uint32_t length) {
        for (uint32_t p = start / PAGE, end = (start + length - 1) / PAGE; p <= end; p++)
        {
            if (!owned_in[p / 4]) { p |= 3; continue; }
            if (!gpu_wrote(p)) continue;
            owned = true, newest = std::max(newest, owners[p].stamp);
            if (const ResolvedImage *i = is_depth(t.info.format) ? nullptr : image_by_id(owners[p].image)) depth_owner |= is_depth(i->format);
        }
    });
    if (depth_owner)
        X360_LOG_LIMIT("gpu", 5, "resolved depth at %08X is read as format %u: this may use the stencil byte", t.info.base, t.info.format);
    std::vector<std::pair<uint32_t, uint32_t>> missing;
    if (owned)
        if (ResolvedImage *i = whole_image(t.info, missing))
        {
            const bool exact = i->width == t.info.width && i->rows == t.info.height;
            if (exact || i->resizes < 8)
            {
                if (!exact) i->resizes++, make_image_textures(*i, t.info.width, t.info.height);
                if (!missing.empty()) fill(*i, t, missing);
                t.image = i;
                return;
            }
        }
    if (owned)
    {
        bool stale = !t.loaded || newest > t.loaded_stamp;
        for (const Check &c : t.checks) stale |= pages::generation(c.start >> pages::SHIFT) != c.generation;
        if (stale) load_by_gpu(t), t.loaded = true, t.loaded_stamp = stamp;
        return;
    }
    bool stale = !t.loaded;
    if (!stale)
        for (Check &c : t.checks)
        {
            if (pages::generation(c.start >> pages::SHIFT) == c.generation) continue;
            pages::watch(c.start, c.length);
            c.generation = pages::generation(c.start >> pages::SHIFT);
            if (!c.hash || pages::content_hash(physical(c.start), c.length) != c.hash) { stale = true; break; }
        }
    if (stale) load_by_cpu(t), t.loaded = true, t.loaded_stamp = stamp;
}

Texture *find(const uint32_t c[6])
{
    const uint32_t key[] = {c[0] & 0xFFC003FC, c[1], c[2], c[4] & 0x3FC, c[5] & 0xFFFFFE00};      // no clamp, filter, swizzle, border
    const uint64_t hash = pages::content_hash(key, sizeof key);
    auto &slot = cache[hash];
    if (!slot)
    {
        slot = std::make_unique<Texture>();
        Texture &t = *slot;
        t.info = decode_fetch_constant(c);
        t.host = host_format(t.info.format);
        const uint32_t n = components(t.info.format), all = (1u << n * 2) - 1;
        t.is_signed = (bits(c[0], 2, 8) & all) == (0x55 & all) && t.host.is_signed != MTLPixelFormatInvalid;
        t.usable = t.info.valid && t.host.plain != MTLPixelFormatInvalid && t.info.depth <= 2048 && !(t.info.dimension == DIM_CUBE && t.info.width != t.info.height);
        if (!t.usable && bits(c[0], 0, 2) == 2 && t.info.base)
            X360_LOG_LIMIT("gpu", 30, "texture not supported: format %u, %u x %u x %u, dimension %u, constant %08X %08X %08X %08X %08X %08X", t.info.format,
                           t.info.width, t.info.height, t.info.depth, t.info.dimension, c[0], c[1], c[2], c[3], c[4], c[5]);
    }
    return slot.get();
}

Texture *find_slot(const uint32_t c[6], int slot)
{
    Memo &m = memo[slot];
    if (!m.texture || memcmp(m.constant, c, sizeof m.constant)) memcpy(m.constant, c, sizeof m.constant), m.texture = find(c);
    return m.texture;
}

// ---- samplers -----------------------------------------------------------------------------------------------------------------
MTLSamplerAddressMode address_mode(uint32_t clamp)
{
    switch (clamp)
    {
    case 0: return MTLSamplerAddressModeRepeat;
    case 1: return MTLSamplerAddressModeMirrorRepeat;
    case 3: case 5: case 7: return MTLSamplerAddressModeMirrorClampToEdge;
    case 6: return MTLSamplerAddressModeClampToBorderColor;
    default: return MTLSamplerAddressModeClampToEdge;
    }
}

MTLResourceID sampler(const uint32_t c[6], const ShaderTextureUse &u, const TextureInfo &t)
{
    uint32_t mag = u.mag == 3 ? bits(c[3], 19, 2) : u.mag, min = u.min == 3 ? bits(c[3], 21, 2) : u.min, mip = u.mip == 3 ? bits(c[3], 23, 2) : u.mip;
    uint32_t aniso = u.aniso == 7 ? bits(c[3], 25, 3) : u.aniso;
    if (mag > 1) mag = 1;
    if (min > 1) min = 1;
    if (t.max_mip == 0) mip = 2;
    uint32_t ratio = aniso ? 1u << std::min(aniso - 1, 4u) : 1;
    if (gpu_options.anisotropy > 1 && min == 1 && t.max_mip && !is_depth(t.format)) ratio = std::max(ratio, (uint32_t)gpu_options.anisotropy);
    if (min == 0) ratio = 1;
    const uint32_t clamps = bits(c[0], 10, 9), border = bits(c[5], 0, 2);
    const uint64_t key = clamps | mag << 9 | min << 10 | mip << 11 | std::min(ratio, 16u) << 13 | border << 18 | (uint64_t)t.min_mip << 20 | (uint64_t)t.max_mip << 24;
    auto &s = samplers[key];
    if (s.state) return s.handle;
    for (int i = 0; i < 3; i++)
        if (const uint32_t m = clamps >> (i * 3) & 7; m == 4 || m == 5 || m == 7) X360_LOG_LIMIT("gpu", 3, "sampler clamp mode %u is only close", m);
    MTLSamplerDescriptor *d = [MTLSamplerDescriptor new];
    d.magFilter = mag ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
    d.minFilter = min ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
    d.mipFilter = mip == 0 ? MTLSamplerMipFilterNearest : mip == 1 ? MTLSamplerMipFilterLinear : MTLSamplerMipFilterNotMipmapped;
    d.sAddressMode = address_mode(clamps & 7), d.tAddressMode = address_mode(clamps >> 3 & 7), d.rAddressMode = address_mode(clamps >> 6 & 7);
    d.maxAnisotropy = std::clamp(ratio, 1u, 16u);
    d.borderColor = border == 1 ? MTLSamplerBorderColorOpaqueWhite : border ? MTLSamplerBorderColorOpaqueBlack : MTLSamplerBorderColorTransparentBlack;
    d.lodMinClamp = t.min_mip, d.lodMaxClamp = mip == 2 ? t.min_mip : t.max_mip;
    d.supportArgumentBuffers = YES;
    s.state = [queue::device() newSamplerStateWithDescriptor:d];
    if (!s.state) x360_fatal("gpu", "sampler %llx cannot be made", key);
    return s.handle = s.state.gpuResourceID;
}
} // namespace

bool start(std::string &error)
{
    if (!queue::device().supportsBCTextureCompression || !queue::device().supports32BitFloatFiltering) return error = "this Mac's GPU lacks texture formats", false;
    owners.assign(PAGES, {});
    owned_in.assign(PAGES / 4, 0);
    const MTLTextureUsage usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
    none_1d = make_texture(MTLTextureType1D, MTLPixelFormatRGBA8Unorm, 1, 1, 1, 1, 1, usage);
    none_2d = make_texture(MTLTextureType2DArray, MTLPixelFormatRGBA8Unorm, 1, 1, 1, 1, 1, usage);
    none_3d = make_texture(MTLTextureType3D, MTLPixelFormatRGBA8Unorm, 1, 1, 1, 1, 1, usage);
    none_cube = make_texture(MTLTextureTypeCube, MTLPixelFormatRGBA8Unorm, 1, 1, 1, 1, 1, usage);
    const queue::Slice zero = queue::allocate(256);
    memset(zero.data, 0, 256);
    for (id<MTLTexture> t : {none_1d, none_2d, none_3d, none_cube})
        for (NSUInteger face = 0; face < (t == none_cube ? 6u : 1u); face++)
            [queue::upload() copyFromBuffer:zero.buffer sourceOffset:zero.offset sourceBytesPerRow:4 sourceBytesPerImage:4 sourceSize:MTLSizeMake(1, 1, 1)
                                  toTexture:t destinationSlice:face destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
    none = {none_1d.gpuResourceID, none_2d.gpuResourceID, none_3d.gpuResourceID, none_cube.gpuResourceID};
    MTLSamplerDescriptor *d = [MTLSamplerDescriptor new];
    d.supportArgumentBuffers = YES;
    none_sampler.state = [queue::device() newSamplerStateWithDescriptor:d], none_sampler.handle = none_sampler.state.gpuResourceID;
    return true;
}

void stop()
{
    wardrobe.clear(), cache.clear(), images.clear(), samplers.clear(), owners.clear(), owned_in.clear();
    memset(memo, 0, sizeof memo);
    none_1d = none_2d = none_3d = none_cube = nil, none_sampler = {};
}

id<MTLTexture> nothing() { return none_2d; }

static void drop_texture(Texture &t)
{
    drop_views(t);
    queue::release(t.object);
    for (auto &s : t.spares) queue::release(s.object);
}

void begin_frame(uint32_t now)
{
    frame = now;
    if (now % 64) return;
    memset(memo, 0, sizeof memo);
    for (auto &[key, t] : cache) t->dressed_as = 0x688;         // asks again, which tells what is still used
    for (auto it = wardrobe.begin(); it != wardrobe.end();)
        if (now - it->second.last_frame > 128) queue::release(it->second.view), it = wardrobe.erase(it);
        else ++it;
    for (auto it = cache.begin(); it != cache.end();)
        if (now - it->second->last_frame > 600) drop_texture(*it->second), it = cache.erase(it);
        else ++it;
    for (size_t n = 0; n < images.size();)
        if (now - images[n]->last_frame > 600) drop_image(*images[n]), images.erase(images.begin() + (ptrdiff_t)n);
        else n++;
}

void drop_views_of(id<MTLTexture> texture)
{
    if (!texture) return;
    for (auto it = wardrobe.begin(); it != wardrobe.end();)
        if (it->first.first == (__bridge void *)texture) queue::release(it->second.view), it = wardrobe.erase(it);
        else ++it;
}

size_t held_bytes(bool pictures)
{
    size_t n = 0;
    if (pictures)
        for (auto &i : images)
        {
            const bool lent = i->source.texture && (i->full == i->source.picture || i->full == i->source.swapped);
            n += i->source.texture.allocatedSize + i->before.allocatedSize + (lent ? 0 : i->full.allocatedSize) + (i->guest != i->full ? i->guest.allocatedSize : 0);
        }
    else
        for (auto &[key, t] : cache)
        {
            n += t->object.allocatedSize;
            for (auto &s : t->spares) n += s.object.allocatedSize;
        }
    return n;
}

void forget_all()
{
    for (auto &[key, t] : cache) drop_texture(*t);
    cache.clear();
    memset(memo, 0, sizeof memo);
    for (auto &i : images) drop_image(*i);
    images.clear();
    owners.assign(PAGES, {});
    owned_in.assign(PAGES / 4, 0);
    stamp++;
}

HostTexture empty()
{
    HostTexture h{};
    h.t1 = none.t1, h.t2 = none.t2, h.t3 = none.t3, h.tc = none.tc;
    for (MTLResourceID &s : h.samplers) s = none_sampler.handle;
    h.size[0] = h.size[1] = h.size[2] = 1, h.exponent = 1, h.swizzle = 0x688;
    return h;
}

// The same texture with its components in the order the constant asks for: the GPU does that for nothing, a shader does not.
static id<MTLTexture> dressed(id<MTLTexture> t, uint32_t swizzle)
{
    Dressed &d = wardrobe[{(__bridge void *)t, swizzle}];
    d.last_frame = frame;
    if (d.view) return d.view;
    const MTLTextureSwizzleChannels own = t.swizzle;            // `t` may be such a view itself
    auto channel = [&](int n) {
        const uint32_t code = swizzle >> (n * 3) & 7;
        const MTLTextureSwizzle of[] = {own.red, own.green, own.blue, own.alpha};
        return code & 4 ? code & 1 ? MTLTextureSwizzleOne : MTLTextureSwizzleZero : of[code];
    };
    id<MTLTexture> root = t.parentTexture ?: t;
    d.original = t;
    d.view = [root newTextureViewWithPixelFormat:t.pixelFormat textureType:t.textureType levels:NSMakeRange(0, t.mipmapLevelCount)
                                          slices:NSMakeRange(0, t.textureType == MTLTextureTypeCube ? 6 : t.arrayLength)
                                         swizzle:MTLTextureSwizzleChannelsMake(channel(0), channel(1), channel(2), channel(3))];
    queue::add(d.view);
    return d.view;
}

bool describe(const uint32_t c[6], const std::vector<ShaderTextureUse> &uses, int slot, bool guest_size, HostTexture &out)
{
    out = empty();
    Texture *t = find_slot(c, slot);
    if (!t->usable) return false;
    refresh(*t);
    t->last_use = queue::serial(), t->last_frame = frame;
    const bool written = t->image || t->written_in > queue::completed();
    if (t->image)
    {
        t->image->last_frame = frame, t->image->read = true;
        if (guest_size && t->image->scale > 1) edram::write_back(t->image->base, (uint32_t)image_bytes(*t->image));
        out.t2 = (guest_size && t->image->scale > 1 ? t->image->guest : full_picture(*t->image)).gpuResourceID;
    }
    else out.t1 = t->handles.t1, out.t2 = t->handles.t2, out.t3 = t->handles.t3, out.tc = t->handles.tc;
    const TextureInfo &i = t->info;
    out.size[0] = (float)i.width, out.size[1] = (float)i.height, out.size[2] = (float)(i.dimension == DIM_3D ? i.depth : i.layers), out.size[3] = is_depth(i.format);
    out.lod_bias = (float)signed_bits(c[4], 12, 10) / 32.0f;
    out.swizzle = bits(c[3], 1, 12);
    out.signs = useful_signs(i.format, bits(c[0], 2, 8));
    enum : uint32_t { STACKED = 1, POINT = 2, MIP_POINT = 4, SIGNED_VIEW = 8, BORDER_X = 16 };       // XE_TEXTURE_*
    out.flags = (i.dimension == DIM_2D && bit(c[1], 10) ? STACKED : 0) | (bits(c[3], 19, 2) != 1 ? POINT : 0) | (bits(c[3], 23, 2) != 1 ? MIP_POINT : 0) | (t->is_signed ? SIGNED_VIEW : 0);
    for (int axis = 0; axis < 3; axis++) if (bits(c[0], 10 + axis * 3, 3) >= 6) out.flags |= BORDER_X << axis;
    out.exponent = std::ldexp(1.0f, signed_bits(c[3], 13, 6));
    if (t->image && !(guest_size && t->image->scale > 1)) out.exponent *= t->image->factor;
    if (out.signs || bit(c[3], 0) || out.exponent != 1)
        X360_LOG_LIMIT("gpu", 20, "texture with signs %02X, integer %u, exponent %d: constant %08X %08X %08X %08X", out.signs, c[3] & 1, signed_bits(c[3], 13, 6), c[0], c[1], c[2], c[3]);
    if (bit(c[5], 2)) X360_LOG_ONCE("gpu", "texture constant with the force-BC-alpha bit");
    for (const ShaderTextureUse &u : uses)
        if (u.constant == slot && u.sampler < 4) out.samplers[u.sampler] = sampler(c, u, i);
    if (out.swizzle == 0x688 || out.signs || out.exponent != 1) return written;      // these come before the order. A border goes through the view like a texel (tested)
    if (t->image) out.t2 = dressed(guest_size && t->image->scale > 1 ? t->image->guest : t->image->full, out.swizzle).gpuResourceID;
    else
    {
        if (t->dressed_as != out.swizzle)
        {
            t->dressed_as = out.swizzle, t->dressed = t->handles;
            const MTLResourceID view = dressed(t->view, out.swizzle).gpuResourceID;
            switch (i.dimension)
            {
            case DIM_1D: t->dressed.t1 = view; break;
            case DIM_3D: t->dressed.t3 = view; break;
            case DIM_CUBE: t->dressed.tc = view, t->dressed.t2 = dressed(t->view_2d, out.swizzle).gpuResourceID; break;
            default: t->dressed.t2 = view;
            }
        }
        out.t1 = t->dressed.t1, out.t2 = t->dressed.t2, out.t3 = t->dressed.t3, out.tc = t->dressed.tc;
    }
    out.swizzle = 0x688;
    return written;
}

id<MTLTexture> picture(const uint32_t c[6], int &scale)
{
    Texture *t = find(c);
    scale = 1;
    if (!t->usable) return nil;
    refresh(*t);
    t->last_use = queue::serial(), t->last_frame = frame;
    if (!t->image) return t->view;
    t->image->last_frame = frame;
    scale = t->image->scale;
    return full_picture(*t->image);
}

bool being_written(uint32_t start, uint32_t length)
{
    const uint64_t done = queue::completed();
    if (last_write <= done || !length) return false;
    for (uint32_t p = start / PAGE, end = (start + length - 1) / PAGE; p <= end; p++)
        if (!owned_in[p / 4]) p |= 3;
        else if (owners[p].image && owners[p].serial > done) return true;
    return false;
}

id<MTLTexture> full_picture(ResolvedImage &i)
{
    i.sampled |= !i.full;
    complete(i), make_full(i, i.full, i.source);
    return i.full;
}

bool share(ResolvedImage &i, const TargetTexture &texture, int width, int height, int scale, const Rect &part, bool swapped, bool rest_follows, float factor)
{
    const Rect all{0, 0, width, height};
    if (factor != 1 && (scale == 1 || i.format != TF_16_16_16_16_FLOAT || rest_follows || !(intersect(part, all) == all))) return false;
    if ((int)i.width != width || (int)i.rows != height || i.scale != scale || intersect(part, all).empty()) return false;
    const bool depth = is_depth(i.format);
    if (depth ? scale == 1 : !texture.picture || texture.picture.pixelFormat != host_format(i.format).plain) return false;
    const Rect now = intersect(part, all);
    // It will have to be made anyway. Made now, the surface stays free to be drawn to, without a copy of it.
    if (depth && i.sampled && now == all) return false;
    const id<MTLTexture> view = swapped ? texture.swapped : texture.picture;
    if (i.factor != 1 && !(now == all)) return false;           // parts keep one factor: prepare_write
    if (i.source.texture == texture.texture && i.factor == factor && (depth || i.full == view))   // the next part of it
    {
        if (!i.before && !i.before_source.texture) return true; // it has all already
        const Rect &c = i.covered;
        if (now.x0 != 0 || now.x1 != width || c.x0 != 0 || c.x1 != width || now.y0 > c.y1 || now.y1 < c.y0) return false;
        i.covered = {0, std::min(now.y0, c.y0), width, std::max(now.y1, c.y1)};
        if (i.covered == all) drop_full(i.before, i.before_source);
        return true;
    }
    if (!(now == all) && !rest_follows) return false;
    if (now == all) drop_full(i.before, i.before_source), drop_full(i.full, i.source);
    else complete(i), i.before = i.full, i.before_source = i.source;
    edram::hold(texture);
    i.factor = factor, i.source = texture, i.covered = now, i.full = depth ? nil : view;
    if (scale == 1) i.guest = i.full;
    return true;
}

void prepare_write(ResolvedImage &i, const Rect &part)
{
    const bool whole = part.x0 <= 0 && part.y0 <= 0 && part.x1 >= (int)i.width && part.y1 >= (int)i.rows;
    if (whole) i.factor = 1;
    if (!i.source.texture) return;
    if (!whole) return make_image_textures(i, i.width, i.rows);
    drop_full(i.before, i.before_source), drop_full(i.full, i.source);
    i.full = new_full(i, i.width, i.rows);
    if (i.scale == 1) i.guest = i.full;
}

ResolvedImage *image_for(uint32_t base, uint32_t pitch, uint32_t height, uint32_t format, uint32_t endian, const Rect &to, int scale, int &x, int &y)
{
    const HostFormat host = host_format(format);
    if (!host.writable) return nullptr;
    const uint32_t tile_bytes = 1024u << format_info(format).log2_bytes, tiles = pitch / 32;
    height = std::max((height + 31) & ~31u, (uint32_t)(to.y1 + 31) & ~31u);
    ResolvedImage *found = nullptr;
    for (auto &i : images)
    {
        if (i->pitch != pitch || i->format != format || i->endian != endian || base < i->base || (base - i->base) % tile_bytes) continue;
        const uint32_t n = (base - i->base) / tile_bytes;
        x = (int)(n % tiles * 32), y = (int)(n / tiles * 32);
        if (x + to.x1 > (int)pitch || (n && y + to.y1 > (int)i->height)) continue;
        found = i.get();
        if (!n) break;                                          // else a better one may follow
    }
    if (!found)
    {
        found = images.emplace_back(std::make_unique<ResolvedImage>()).get();
        found->number = next_image++, found->base = base, found->pitch = pitch, found->height = height;
        found->format = (uint8_t)format, found->endian = (uint8_t)endian, found->scale = scale;
        make_image_textures(*found, pitch, height);
        x = y = 0;
    }
    else
    {
        const uint32_t n = (base - found->base) / tile_bytes;
        x = (int)(n % tiles * 32), y = (int)(n / tiles * 32);
        if (found->scale != scale)
        {
            edram::write_back(found->base, (uint32_t)image_bytes(*found));
            for (auto &[key, t] : cache) if (t->image == found) t->image = nullptr, t->epoch = 0;
            if (found->scale > 1) textures::drop_views_of(found->guest), queue::release(found->guest);
            drop_full(found->before, found->before_source), drop_full(found->full, found->source);
            found->guest = nil, found->scale = scale, found->factor = 1;
            make_image_textures(*found, found->width, found->rows);
        }
        if (!n && height > found->height) found->height = height, make_image_textures(*found, found->width, std::max(found->rows, height));
    }
    found->last_frame = frame;
    return found;
}

bool still_there(const ResolvedImage &image, uint32_t base, uint32_t pitch, uint32_t log2_bytes, const Rect &to)
{
    const uint32_t tile_bytes = 1024u << log2_bytes, tiles = pitch / 32;
    for (int y = to.y0 / 32; y <= (to.y1 - 1) / 32; y++)
    {
        const uint32_t first = base + ((uint32_t)y * tiles + (uint32_t)to.x0 / 32) * tile_bytes, last = base + ((uint32_t)y * tiles + (uint32_t)(to.x1 - 1) / 32 + 1) * tile_bytes - 1;
        for (uint32_t p = first / PAGE; p <= last / PAGE && p < PAGES; p++) if (owners[p].image != image.number || !gpu_wrote(p)) return false;
    }
    return true;
}

void wrote(uint32_t base, uint32_t pitch, uint32_t log2_bytes, const Rect &to, const ResolvedImage *image)
{
    if (to.empty()) return;
    stamp++;
    const uint32_t tile_bytes = 1024u << log2_bytes, tiles = pitch / 32;
    for (int y = to.y0 / 32; y <= (to.y1 - 1) / 32; y++)
    {
        const uint32_t first = base + ((uint32_t)y * tiles + (uint32_t)to.x0 / 32) * tile_bytes, last = base + ((uint32_t)y * tiles + (uint32_t)(to.x1 - 1) / 32 + 1) * tile_bytes - 1;
        pages::watch(first, last - first + 1);
        for (uint32_t p = first / PAGE; p <= last / PAGE && p < PAGES; p++) own(p, image ? image->number : NO_IMAGE);
    }
}

void wrote_range(uint32_t start, uint32_t length)
{
    if (!length) return;
    stamp++;
    pages::watch(start, length);
    for (uint32_t p = start / PAGE; p <= (start + length - 1) / PAGE && p < PAGES; p++) own(p, NO_IMAGE);
}
} // namespace gpu::textures
