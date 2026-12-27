// SPDX-License-Identifier: MIT
#include "renderer.h"
#include "../x360.h"
#include "capture.h"
#include "command_processor.h"
#import "debug.h"
#include "draw_state.h"
#import "edram.h"
#include "guest_pages.h"
#include "kernel_arguments.h"
#import "metal_queue.h"
#import "occlusion.h"
#include "primitives.h"
#import "shaders.h"
#import "stats.h"
#import "textures.h"
#include <array>
#include <cmath>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace gpu::renderer
{
namespace
{
struct HostDraw                                 // XeDraw in shader_common.metal.inc
{
    float position_scale[4], position_offset[4];
    uint32_t vte_flags, index_mode, index_endian;
    int32_t index_offset;
    uint32_t index_first, primitive;
    float alpha_reference;
    uint32_t alpha_function;
    float pixel_scale[2], target_size[2];
    uint32_t edge_fix, vertex_count, small_float, alpha_to_mask;
};
static_assert(sizeof(HostDraw) == 96);
struct HostStream { uint32_t address, size_dwords, endian, stride; };

const Shader *vertex_shader, *pixel_shader;
uint32_t frame;
Rect first_tile;                                // bounds of the tile while the first pass over a tiled scene runs
bool in_first_tile;
uint32_t tiled_surface;                          // its RB_SURFACE_INFO

// ---- what the encoder has ---------------------------------------------------------------------------------------------------
struct Bound
{
    const Shader *rows_of;                      // whose layout is at buffer 9
    id<MTLRenderPipelineState> pipeline;
    __unsafe_unretained id<MTLBuffer> buffers[2][8];
    NSUInteger offsets[2][8];
    DepthStencil depth;
    bool depth_set;
    uint32_t stencil_references, blend_colour[4];
    int cull, winding, clamp;
    float slope, constant_slope;
    double z_near, z_far;
    Rect scissor;
    int64_t visibility;
} bound;

void reset_bound()
{
    bound = {};
    bound.cull = bound.winding = bound.clamp = -1;
    bound.stencil_references = ~0u, bound.blend_colour[0] = ~0u, bound.slope = NAN, bound.visibility = -1, bound.z_near = 0, bound.z_far = 1;
}

void bind(id<MTLRenderCommandEncoder> e, bool pixel, int index, id<MTLBuffer> buffer, NSUInteger offset)
{
    const bool same = bound.buffers[pixel][index] == buffer;
    if (same && bound.offsets[pixel][index] == offset) return;
    if (pixel) same ? [e setFragmentBufferOffset:offset atIndex:(NSUInteger)index] : [e setFragmentBuffer:buffer offset:offset atIndex:(NSUInteger)index];
    else same ? [e setVertexBufferOffset:offset atIndex:(NSUInteger)index] : [e setVertexBuffer:buffer offset:offset atIndex:(NSUInteger)index];
    bound.buffers[pixel][index] = buffer, bound.offsets[pixel][index] = offset;
}

// ---- blocks of data that often stay the same from draw to draw ---------------------------------------------------------------
struct Kept
{
    queue::Slice slice{};
    uint64_t serial = 0;
    size_t bytes = 0;
    uint32_t base = 0;
    bool holds(size_t wanted) const { return serial == queue::serial() && bytes >= wanted; }
    uint8_t *renew(size_t size) { slice = queue::allocate(size), serial = queue::serial(), bytes = size; return slice.data; }
};
uint32_t pending[2];                            // dirty constant flags, for each stage
PipelineKey last_key;
shaders::Pipeline *last_pipeline;
Kept constants[2], flow, texture_table[2], stream_table;
HostTexture last_textures[2][32];
HostStream last_streams[96];
uint32_t known_streams;                         // the first one of them in the current table

void keep(Kept &k, const void *data, void *last, size_t bytes)  // uploads only what differs
{
    if (k.holds(bytes) && !memcmp(data, last, bytes)) return;
    memcpy(k.renew(bytes), data, bytes);
    memcpy(last, data, bytes);
}

void upload_constants(State &s, bool pixel, uint32_t count)
{
    Kept &k = constants[pixel];
    const uint32_t base = bits(s.r[pixel ? SQ_PS_CONST : SQ_VS_CONST], 0, 9);
    const uint32_t touched = (base < 256 ? DIRTY_LOW_CONSTANTS : 0) | (base + count > 256 ? DIRTY_HIGH_CONSTANTS : 0);
    count = std::max(count, 1u);
    // One draw may use what is dirty for the other stage only: both keep their own flag.
    pending[0] |= s.dirty, pending[1] |= s.dirty;
    s.dirty &= ~(uint32_t)(DIRTY_LOW_CONSTANTS | DIRTY_HIGH_CONSTANTS);
    if (k.holds(count * 16) && k.base == base && !(pending[pixel] & touched)) return;
    uint8_t *to = k.renew((size_t)count * 16);
    const uint32_t there = std::min(count, 512 - std::min(base, 511u));
    memcpy(to, &s.r[ALU_CONSTANTS + base * 4], (size_t)there * 16);
    if (there < count) memset(to + there * 16, 0, (size_t)(count - there) * 16);
    k.base = base;
    // Clean only for this many vectors; more are asked for through holds().
    pending[pixel] &= ~touched;
}

// ---- vertices ------------------------------------------------------------------------------------------------------------------
struct Copied { uint32_t start, end; queue::Slice slice; };     // guest bytes already copied since the last fence
Copied copied[16];
uint32_t copied_count;
uint64_t copied_serial;
id<MTLBuffer> copies_buffer;

// Points every stream of the vertex shader at guest memory, or at a copy when the CPU keeps writing there. True: the GPU itself may still write it.
bool prepare_streams(const State &s, uint32_t lowest, uint32_t highest)
{
    HostStream table[96];
    const uint32_t count = vertex_shader->stream_count;
    uint32_t lowest_constant = std::max(count, 1u) - 1;         // Direct3D counts down from 95: most of the table is not used
    for (const ShaderStreamUse &use : vertex_shader->info.streams) lowest_constant = std::min<uint32_t>(lowest_constant, use.constant);
    memset(table + lowest_constant, 0, (std::max(count, 1u) - lowest_constant) * sizeof(HostStream));
    const int64_t shift = signed_bits(s.r[VGT_INDX_OFFSET], 0, 24);
    const uint64_t first = (uint64_t)std::max<int64_t>(0, (int64_t)lowest + shift), last = (uint64_t)std::max<int64_t>(0, (int64_t)highest + shift);

    struct Need { uint32_t constant, start, end, lead; } needs[96];
    uint32_t need_count = 0;
    size_t bytes = 0, lead = 0;
    for (const ShaderStreamUse &use : vertex_shader->info.streams)
    {
        const uint32_t *c = &s.r[FETCH_CONSTANTS + use.constant * 2];
        HostStream &h = table[use.constant];
        const uint32_t base = c[0] & 0x1FFFFFFC, size = (uint32_t)std::min<uint64_t>((uint64_t)bits(c[1], 2, 24) * 4, X360_PHYSICAL_SIZE - base);
        if (bits(c[0], 0, 2) != 3) { X360_LOG_LIMIT("gpu", 10, "vertex constant %u is none: %08X %08X", use.constant, c[0], c[1]); continue; }
        const uint64_t stride = (uint64_t)use.stride_dwords * 4;
        uint64_t from = first * stride, to = stride ? (last + 1) * stride : 1024;      // 0: one place, at any offset a vertex can have
        if (h.size_dwords && h.stride != use.stride_dwords) h.stride = 0;       // two over one constant: they are in the code then, but for 0
        // An offset may reach past the stride: a little more does not hurt.
        to = std::min<uint64_t>(to + 16, size);
        if (h.size_dwords || from >= to) { if (!h.size_dwords) h = {base / 4, size / 4, c[1] & 3, use.stride_dwords}; }
        else if (!h.size_dwords) h = {base / 4, size / 4, c[1] & 3, use.stride_dwords};
        if (from >= to) continue;
        if (capture::active()) capture::touch(base + (uint32_t)from, (uint32_t)(to - from));
        edram::write_back(base + (uint32_t)from, (uint32_t)(to - from));
        if (from > 64 << 20) { X360_LOG_ONCE("gpu", "vertex index too high to copy: %llu", from); continue; }
        Need n{use.constant, base + (uint32_t)from, base + (uint32_t)to, (uint32_t)from};
        for (uint32_t i = 0; i < need_count; i++)               // two strides over one constant: one range for both
            if (needs[i].constant == use.constant)
            {
                needs[i].start = std::min(needs[i].start, n.start), needs[i].end = std::max(needs[i].end, n.end), needs[i].lead = needs[i].start - base;
                n.end = 0;
            }
        if (n.end) needs[need_count++] = n;
    }
    // Which of them the GPU may read in place.
    uint32_t left = 0;
    bool written = false;
    for (uint32_t i = 0; i < need_count; i++)
        if (textures::being_written(needs[i].start, needs[i].end - needs[i].start))                     // a copy now would be of the old bytes
            written = true, pages::reads(needs[i].start, needs[i].end - needs[i].start, queue::serial());
        else if (!pages::settled(needs[i].start, needs[i].end - needs[i].start, frame, queue::serial())) needs[left++] = needs[i];

    if (copied_serial != queue::serial()) copied_count = 0, copied_serial = queue::serial();
    auto use_copy = [&](const Need &n, const queue::Slice &slice, uint32_t slice_start) {
        // The shader counts from the stream's start: point as far before the copy.
        const NSUInteger at = slice.offset + (n.start - slice_start) - n.lead;
        table[n.constant].address = 0x80000000 | (uint32_t)(at / 4);
        table[n.constant].size_dwords = std::min(table[n.constant].size_dwords, (n.lead + n.end - n.start) / 4);
        copies_buffer = slice.buffer;
    };
    bool all_known = left > 0 && left <= 4;
    const Copied *hits[4] = {};
    for (uint32_t i = 0; all_known && i < left; i++)
    {
        for (uint32_t k = 0; k < std::min(copied_count, 16u); k++)
            if (copied[k].start <= needs[i].start && copied[k].end >= needs[i].end && copied[k].slice.offset + (needs[i].start - copied[k].start) >= needs[i].lead &&
                (!i || copied[k].slice.buffer == hits[0]->slice.buffer)) { hits[i] = &copied[k]; break; }
        all_known = hits[i];
    }
    if (all_known) for (uint32_t i = 0; i < left; i++) use_copy(needs[i], hits[i]->slice, hits[i]->start);
    else if (left)
    {
        for (uint32_t i = 0; i < left; i++) bytes += (needs[i].end - needs[i].start + 15) & ~15u, lead = std::max<size_t>(lead, needs[i].lead);
        queue::Slice space = queue::allocate(bytes, 16);
        if (space.offset < lead)                                // not enough room before it
        {
            space = queue::allocate(bytes + lead, 16);
            const size_t skip = space.offset < lead ? (lead - space.offset + 15) & ~(size_t)15 : 0;
            space.offset += skip, space.data += skip;
        }
        size_t at = 0;
        stats::add(stats::COPIES, left), stats::add(stats::COPIED_BYTES, bytes);
        for (uint32_t i = 0; i < left; i++)
        {
            const uint32_t n = needs[i].end - needs[i].start;
            const queue::Slice part{space.buffer, space.offset + at, space.data + at};
            memcpy(part.data, physical(needs[i].start), n);
            use_copy(needs[i], part, needs[i].start);
            copied[copied_count++ % 16] = {needs[i].start, needs[i].end, part};
            at += (n + 15) & ~15u;
        }
    }
    // Only the used part counts; what lies before it in the buffer is not known.
    const size_t skip = lowest_constant * sizeof(HostStream), size = std::max(count, 1u) * sizeof(HostStream);
    if (stream_table.holds(size) && lowest_constant >= known_streams && !memcmp(table + lowest_constant, last_streams + lowest_constant, size - skip)) return written;
    memcpy(stream_table.renew(size) + skip, table + lowest_constant, size - skip);
    memcpy(last_streams + lowest_constant, table + lowest_constant, size - skip);
    known_streams = lowest_constant;
    return written;
}

// ---- occlusion ------------------------------------------------------------------------------------------------------------------
constexpr uint32_t VISIBILITY_SLOTS = 8192;
struct Counters { id<MTLBuffer> buffer; uint64_t serial; };
std::vector<Counters> counter_pool;
id<MTLBuffer> counters;                         // of the current work item
uint32_t counters_used;
uint64_t counters_serial;
struct Bracket { bool open = false; std::vector<uint32_t> slots; std::vector<std::pair<id<MTLBuffer>, uint32_t>> parts; double unit = 1; } bracket;
uint64_t bracket_pass;                          // encoder in which the last slot was taken
uint64_t encoder_number;

id<MTLBuffer> visibility_buffer()
{
    if (counters_serial == queue::serial() && counters) return counters;
    counters = nil;
    for (Counters &c : counter_pool)
        if (c.serial <= queue::completed()) { c.serial = queue::serial(), counters = c.buffer; break; }
    if (!counters)
    {
        counters = [queue::device() newBufferWithLength:VISIBILITY_SLOTS * 8 options:MTLResourceStorageModeShared | MTLResourceHazardTrackingModeUntracked];
        queue::add(counters);
        counter_pool.push_back({counters, queue::serial()});
    }
    memset(counters.contents, 0, VISIBILITY_SLOTS * 8);
    counters_used = 0, counters_serial = queue::serial();
    return counters;
}

// ---- pipeline key and fixed state -------------------------------------------------------------------------------------------------
id<MTLDepthStencilState> depth_state(const DepthStencil &d)
{
    static std::unordered_map<uint64_t, id<MTLDepthStencilState>> states;
    auto &s = states[(uint64_t)d.control << 32 | d.masks];
    if (s) return s;
    // The console's and Metal's codes for comparisons and stencil operations are the same.
    MTLDepthStencilDescriptor *n = [MTLDepthStencilDescriptor new];
    n.depthCompareFunction = (MTLCompareFunction)bits(d.control, 4, 3);
    n.depthWriteEnabled = bit(d.control, 2);
    if (d.control & 1)
    {
        auto face = [](uint32_t ops, uint32_t masks) {
            MTLStencilDescriptor *f = [MTLStencilDescriptor new];
            f.stencilCompareFunction = (MTLCompareFunction)bits(ops, 0, 3);
            f.stencilFailureOperation = (MTLStencilOperation)bits(ops, 3, 3);
            f.depthStencilPassOperation = (MTLStencilOperation)bits(ops, 6, 3);
            f.depthFailureOperation = (MTLStencilOperation)bits(ops, 9, 3);
            f.readMask = masks & 255, f.writeMask = masks >> 8 & 255;
            return f;
        };
        n.frontFaceStencil = face(bits(d.control, 8, 12), d.masks), n.backFaceStencil = face(bits(d.control, 20, 12), d.masks >> 16);
    }
    return s = [queue::device() newDepthStencilStateWithDescriptor:n];
}

void log_open_points(const State &s, uint32_t mode, uint32_t primitive)
{
    const uint32_t *r = s.r;
    if (mode == MODE_COLOUR_DEPTH && bits(r[RB_COLOR_INFO], 20, 6)) X360_LOG_LIMIT("gpu", 5, "colour target with exponent bias %d: not applied", signed_bits(r[RB_COLOR_INFO], 20, 6));
    if (bits(r[PA_SU_SC_MODE_CNTL], 3, 2)) X360_LOG_LIMIT("gpu", 5, "polygon mode is not implemented (PA_SU_SC_MODE_CNTL %08X)", r[PA_SU_SC_MODE_CNTL]);
    if (bit(r[PA_SU_SC_MODE_CNTL], 21) && (primitive == TRIANGLE_LIST || primitive == LINE_LIST)) X360_LOG_ONCE("gpu", "primitive restart in a list");
    if (bit(r[PA_SU_SC_MODE_CNTL], 11) && bit(r[PA_SU_SC_MODE_CNTL], 12) &&
        (r[PA_SU_POLY_OFFSET_FRONT_SCALE] != r[PA_SU_POLY_OFFSET_BACK_SCALE] || r[PA_SU_POLY_OFFSET_FRONT_OFFSET] != r[PA_SU_POLY_OFFSET_BACK_OFFSET]))
        X360_LOG_LIMIT("gpu", 5, "back faces have another polygon offset: %08X %08X, front %08X %08X", r[PA_SU_POLY_OFFSET_BACK_SCALE], r[PA_SU_POLY_OFFSET_BACK_OFFSET],
                       r[PA_SU_POLY_OFFSET_FRONT_SCALE], r[PA_SU_POLY_OFFSET_FRONT_OFFSET]);
    // Bits 0-15 are set for smooth interpolators. Direct3D's own clears set none, for the one colour of a rectangle.
    if (const uint32_t flat = vertex_shader->info.interpolators & (pixel_shader ? pixel_shader->info.interpolators : 0) & ~r[SQ_INTERPOLATOR_CNTL] & 0xFFFF; flat && mode == MODE_COLOUR_DEPTH && primitive != RECTANGLE_LIST)
        X360_LOG_LIMIT("gpu", 5, "interpolators %04X may be flat (SQ_INTERPOLATOR_CNTL %08X, primitive %u, pixel shader %016llx): not implemented", flat, r[SQ_INTERPOLATOR_CNTL], primitive, pixel_shader->hash);
    if (primitive == POINTS) X360_LOG_LIMIT("gpu", 3, "point sprites: size registers are not used");
    if (s.bin_select != ~0ull) X360_LOG_LIMIT("gpu", 2, "bins: mask %016llx, select %016llx, window offset %08X, scissor %08X-%08X", s.bin_mask, s.bin_select, r[PA_SC_WINDOW_OFFSET],
                                              r[PA_SC_WINDOW_SCISSOR_TL], r[PA_SC_WINDOW_SCISSOR_BR]);
}

TilePass classify(const State &s)
{
    TilePass pass = debug::switches.tiles ? TilePass::None : tile_pass(s.r, s.bin_select);
    if (pass == TilePass::First)
    {
        const uint32_t surface = s.r[RB_SURFACE_INFO];           // another one is another scene
        first_tile = first_tile_bounds(s.r, in_first_tile && surface == tiled_surface ? first_tile : Rect{});
        in_first_tile = true, tiled_surface = surface;
    }
    else in_first_tile = false;
    return pass;
}

void resolve(State &s)
{
    const uint32_t *c = &s.r[FETCH_CONSTANTS], base = c[0] & 0x1FFFFFFC;
    if (bits(c[0], 0, 2) != 3 || base + 24 > X360_PHYSICAL_SIZE) { X360_LOG_LIMIT("gpu", 5, "resolve without a rectangle: %08X %08X", c[0], c[1]); return; }
    if (capture::active()) capture::touch(base, 24);
    float corners[6];
    for (int i = 0; i < 6; i++)
    {
        uint32_t v;
        memcpy(&v, physical(base + (uint32_t)i * 4), 4);
        corners[i] = as_float(endian_swap(v, c[1] & 3));
    }
    const TilePass pass = debug::switches.tiles ? TilePass::None : tile_pass(s.r, s.bin_select);
    const ResolveInfo info = resolve_info(s.r, corners);

    if (debug::tracing())
        x360_log("gpu", "%u resolve %s%d base %u pitch %u %ux %s rect %d,%d-%d,%d offset %d,%d -> %08X +%d,%d pitch %u x %u format %u exponent %d endian %u clear %d%d %08X %08X control %08X", frame,
                 info.depth ? "depth" : "colour", info.source, info.surface.base, info.surface.pitch, 1u << info.surface.msaa, info.depth ? "" : edram::format_name(info.surface.format), info.rect.x0,
                 info.rect.y0, info.rect.x1, info.rect.y1, info.offset_x, info.offset_y, info.base, info.to_x, info.to_y, info.pitch, info.height, info.format, info.exponent, info.endian, info.clears_colour,
                 info.clears_depth, info.clear_colour, info.clear_depth, s.r[RB_COPY_CONTROL]);
    if (info.source > 4) X360_LOG_LIMIT("gpu", 5, "resolve from source %u", info.source);
    occlusion::before_resolve(s.r, info, pass, frame);
    edram::resolve(s.r, info, pass, first_tile);
}
} // namespace

bool start(void *device, const std::string &cache_dir, std::string &error)
{
    static_assert(MTLCompareFunctionLessEqual == 3 && MTLCompareFunctionAlways == 7 && MTLStencilOperationIncrementClamp == 3 && MTLStencilOperationDecrementWrap == 7);
    if (!queue::start((__bridge id<MTLDevice>)device, error) || !textures::start(error) || !shaders::start(cache_dir, error)) return false;
    shaders::play();
    edram::start();
    occlusion::start();
    stats::start(queue::device(), debug::switches.stats);
    pages::start();
    // Work items are counted from 1 again: nothing kept from an earlier start may look valid.
    reset_bound();
    for (Kept *k : {&constants[0], &constants[1], &flow, &texture_table[0], &texture_table[1], &stream_table}) *k = {};
    copied_count = 0, copied_serial = 0, counters_serial = 0, pending[0] = pending[1] = DIRTY_ALL;
    last_pipeline = nullptr, frame = 0;
    return true;
}

void load_shader(bool pixel, const uint8_t *guest, uint32_t dwords) { (pixel ? pixel_shader : vertex_shader) = shaders::load(pixel, guest, dwords); }
void fence() { copied_count = 0; }
void submit() { queue::submit(); }
void finish() { queue::wait(queue::serial()); }

void check_requests()
{
    if (pages::progress.submit_wanted.load(std::memory_order_relaxed) && pages::progress.submit_wanted.exchange(false)) queue::submit();
}

void forget_all()
{
    finish();
    occlusion::forget_all();
    textures::forget_all();
    edram::forget_all();
}

void draw(State &s)
{
    const uint32_t *r = s.r;
    const uint32_t initiator = r[VGT_DRAW_INITIATOR], primitive = bits(initiator, 0, 6), count = initiator >> 16, source = bits(initiator, 6, 2);
    const uint32_t mode = bits(r[RB_MODECONTROL], 0, 3), pitch = bits(r[RB_SURFACE_INFO], 0, 14);
    if (mode == MODE_COPY) return resolve(s);
    if (mode != MODE_COLOUR_DEPTH && mode != MODE_DEPTH_ONLY) return;
    if (!count || !pitch || culls_everything(r, primitive)) return;
    if ((r[PA_SC_VIZ_QUERY] & 0x81) == 0x81) return;
    if (!vertex_shader) { X360_LOG_LIMIT("gpu", 5, "draw without a vertex shader"); return; }
    if (source == 1) { X360_LOG_LIMIT("gpu", 5, "immediate indices are not implemented (%08X)", initiator); return; }
    const uint32_t known_primitives = 1u << POINTS | 1u << LINE_LIST | 1u << LINE_STRIP | 1u << TRIANGLE_LIST | 1u << TRIANGLE_FAN | 1u << TRIANGLE_STRIP | 1u << RECTANGLE_LIST |
                                      1u << LINE_LOOP | 1u << QUAD_LIST | 1u << QUAD_STRIP | 1u << POLYGON;
    if (primitive > 31 || !(known_primitives >> primitive & 1)) { X360_LOG_LIMIT("gpu", 5, "primitive %u is not implemented", primitive); return; }

    // What it writes. In depth-only mode the bound pixel shader and the alpha test are leftovers.
    const Shader *ps = mode == MODE_COLOUR_DEPTH ? pixel_shader : nullptr;
    uint32_t write_mask = 0, colours = 0;
    if (ps)
        for (int i = 0; i < 4; i++)
            if (const uint32_t m = bits(r[RB_COLOR_MASK], i * 4, 4); m && ps->info.colour_exports >> i & 1) write_mask |= m << (i * 4), colours |= 1u << i;
    const bool depth = uses_depth(r), depth_writes = writes_depth(r);
    if (!colours && !depth_writes && !bracket.open) return;

    TilePass pass = classify(s);
    if (pass == TilePass::Later) return;
    log_open_points(s, mode, primitive);
    const uint32_t number = debug::next_draw();
    if (debug::skips(number)) return;

    // Where it goes.
    edram::Target target;
    SurfaceLayout layouts[5];
    uint32_t rows = ~0u;
    int known_width = 0, known_height = 0;
    auto place = [&](const SurfaceLayout &l) {
        rows = std::min(rows, l.rows());
        int w, h;
        edram::size(edram::known(l), w, h);
        known_width = std::max(known_width, w), known_height = std::max(known_height, h);
        return l;
    };
    for (int i = 0; i < 4; i++) if (colours >> i & 1) layouts[i] = place(colour_layout(r, i));
    if (depth) layouts[4] = place(depth_layout(r));
    if (rows == ~0u) return;                                    // no target at all: nothing to see or count
    // A clear that opens a new target may leave its height open, and what is guessed here stays: the scene's own height, not a square.
    if (!known_height && pass == TilePass::None && pitch == gpu_scene_view.width) known_height = (int)gpu_scene_view.height;
    DrawArea area = draw_area(r, pass, first_tile, known_width, known_height, rows);
    if (area.clip.empty()) return;
    const bool simple = !ps || (!ps->texture_count && !ps->info.kills && !ps->info.exports_depth);
    const bool larger = colours <= 1 && edram::clears_larger(colours ? &layouts[0] : nullptr, depth ? &layouts[4] : nullptr,
                                                             primitive == RECTANGLE_LIST && source && simple && (uint32_t)s.bin_select == ~0u && !bracket.open);
    if (larger)                                                 // two pixels for one, both ways
    {
        pass = TilePass::None;
        int w = 0, h = 0;
        edram::size(edram::known(colours ? layouts[0] : layouts[4]), w, h);
        area.clip = {area.clip.x0 * 2, area.clip.y0 * 2, area.clip.x1 * 2, area.clip.y1 * 2};
        area.width = std::min(area.width * 2, w), area.height = std::min(area.height * 2, h);
    }
    for (int i = 0; i < 4; i++) if (colours >> i & 1) target.colour[i] = edram::surface(layouts[i], pass == TilePass::First, first_tile);
    if (depth) target.depth = edram::surface(layouts[4], pass == TilePass::First, first_tile);
    const int scale = edram::scale_for(colours ? layouts[__builtin_ctz(colours)] : layouts[4]);

    // Indices.
    const bool indexed = source == 0, rectangle = primitive == RECTANGLE_LIST;
    IndexSource in;
    in.count = count;
    if (indexed)
    {
        const uint32_t base = r[VGT_DMA_BASE] & 0x1FFFFFFF, size = r[VGT_DMA_SIZE];
        in.wide = bit(initiator, 11), in.endian = (uint8_t)(size >> 30);
        const uint32_t bytes = count << (in.wide ? 2 : 1);
        if (base + bytes > X360_PHYSICAL_SIZE) { X360_LOG_LIMIT("gpu", 5, "index list past the end of memory: %08X", base); return; }
        in.data = physical(base & (in.wide ? ~3u : ~1u));
        in.restart = bit(r[PA_SU_SC_MODE_CNTL], 21), in.restart_index = r[VGT_RESET_INDX] & 0xFFFFFF;
        if (capture::active()) capture::touch(base, bytes);
    }
    queue::Slice index_space{};
    const bool lists = indexed || !(primitive <= TRIANGLE_LIST || primitive == TRIANGLE_STRIP || rectangle);
    if (lists) index_space = queue::allocate(index_bytes(primitive, count), 16);
    const IndexResult indices = convert_indices(primitive, in, index_space.data);
    if (!indices.count || indices.lowest > indices.highest) return;

    // Data. Textures first: loading one may end the render pass.
    bool plain_textures = true, vertices_wait = false;
    Kept &vertex_textures = texture_table[0], &pixel_textures = texture_table[1];
    for (const Shader *shader : {vertex_shader, ps})
    {
        if (!shader || !shader->texture_count) continue;
        HostTexture table[32];
        const uint32_t n = std::min(shader->texture_count, 32u);
        uint32_t used = 0;
        for (const ShaderTextureUse &u : shader->info.textures) used |= 1u << (u.constant & 31);
        for (uint32_t i = 0; i < n; i++)
            if (used >> i & 1)
            {
                const bool written = textures::describe(&s.r[FETCH_CONSTANTS + i * 6], shader->info.textures, (int)i, scale == 1, table[i]);
                vertices_wait |= written && !shader->pixel;
                if (shader->pixel) plain_textures &= textures::is_plain(table[i]);
            }
            else table[i] = textures::empty();
        keep(shader->pixel ? pixel_textures : vertex_textures, table, last_textures[shader->pixel], n * sizeof(HostTexture));
    }
    vertices_wait |= prepare_streams(s, indices.lowest, indices.highest);
    if (vertices_wait) X360_LOG_ONCE("gpu", "vertex shaders read what the GPU wrote: those passes wait for it");
    queue::order_vertices(vertices_wait);
    upload_constants(s, false, vertex_shader->constant_count);
    if (ps) upload_constants(s, true, ps->constant_count);
    if (s.dirty & DIRTY_FLOW || !flow.holds(160)) memcpy(flow.renew(160), &s.r[BOOL_CONSTANTS], 160), s.dirty &= ~(uint32_t)DIRTY_FLOW;

    // Pipeline.
    const uint32_t alpha_function = bit(r[RB_COLORCONTROL], 3) ? bits(r[RB_COLORCONTROL], 0, 3) : 7;
    const bool alpha_to_mask = bit(r[RB_COLORCONTROL], 4), alpha_test = ps && (alpha_function != 7 || alpha_to_mask) && ps->info.colour_exports & 1;
    if (ps && !colours && !alpha_test && !ps->info.kills && !ps->info.exports_depth) ps = nullptr;       // only depth: faster without

    const edram::Pass &p = edram::open_pass(target, area.width, area.height, visibility_buffer());
    if (p.fresh) reset_bound(), encoder_number++;
    id<MTLRenderCommandEncoder> e = p.encoder;

    PipelineKey key;
    key.vertex = vertex_shader->hash, key.pixel = ps ? ps->hash : 0;
    key.depth = p.depth, key.samples = (uint8_t)p.samples, key.rectangle = rectangle, key.points = primitive == POINTS;
    key.clip_planes = (uint8_t)__builtin_popcount(bits(r[PA_CL_CLIP_CNTL], 0, 6));
    memcpy(key.colour_format, p.colour_format, sizeof key.colour_format);
    if (ps)
    {
        const uint32_t loaded = std::min(16u, bits(r[SQ_PROGRAM_CNTL], 8, 6) + 1);
        key.interpolators = vertex_shader->info.interpolators & ps->info.interpolators & ((1u << loaded) - 1);
        key.alpha_test = alpha_test, key.plain_textures = plain_textures;
        const uint32_t generated = bits(r[SQ_CONTEXT_MISC], 8, 8);
        if (bit(r[SQ_PROGRAM_CNTL], 18) && generated < 16) key.param_gen = 1, key.param_gen_register = (uint8_t)generated;
        key.colour_targets = (uint8_t)(colours | (ps->info.exports_depth && !p.depth ? NO_DEPTH_TARGET : 0)), key.write_mask = (uint16_t)write_mask;
        for (int i = 0; i < 4; i++) key.blend[i] = colours >> i & 1 ? blend_control(r, i) : NO_BLEND;
    }
    if (!last_pipeline || !(key == last_key)) last_pipeline = shaders::pipeline(key, *vertex_shader), last_key = key;
    const bool fills = rectangle;                               // clears and full-screen passes are never left out
    id<MTLRenderPipelineState> pipeline = shaders::state(last_pipeline, !debug::switches.async || fills);
    if (!pipeline) return;
    if (bound.pipeline != pipeline) [e setRenderPipelineState:pipeline], bound.pipeline = pipeline;

    // Fixed state.
    DepthStencil ds;
    ds.control = 0x770;
    if (depth) ds = depth_stencil(r);
    if (!bound.depth_set || !(bound.depth == ds)) [e setDepthStencilState:depth_state(ds)], bound.depth = ds, bound.depth_set = true;
    if (ds.control & 1)
    {
        const uint32_t front = r[RB_STENCILREFMASK] & 255, back = (bit(r[RB_DEPTHCONTROL], 7) ? r[RB_STENCILREFMASK_BF] : front) & 255;
        if (bound.stencil_references != (front | back << 8)) [e setStencilFrontReferenceValue:front backReferenceValue:back], bound.stencil_references = front | back << 8;
    }
    if (colours && memcmp(bound.blend_colour, &r[RB_BLEND_RED], 16))
    {
        [e setBlendColorRed:as_float(r[RB_BLEND_RED]) green:as_float(r[RB_BLEND_RED + 1]) blue:as_float(r[RB_BLEND_RED + 2]) alpha:as_float(r[RB_BLEND_RED + 3])];
        memcpy(bound.blend_colour, &r[RB_BLEND_RED], 16);
    }
    const uint32_t su = r[PA_SU_SC_MODE_CNTL];
    const int cull = rectangle ? 0 : (int)(su & 3), winding = bit(su, 2), clamp = bit(r[PA_CL_CLIP_CNTL], 16);
    if (bound.cull != cull) [e setCullMode:cull == 1 ? MTLCullModeFront : cull == 2 ? MTLCullModeBack : MTLCullModeNone], bound.cull = cull;
    if (bound.winding != winding) [e setFrontFacingWinding:winding ? MTLWindingClockwise : MTLWindingCounterClockwise], bound.winding = winding;
    if (bound.clamp != clamp) [e setDepthClipMode:clamp ? MTLDepthClipModeClamp : MTLDepthClipModeClip], bound.clamp = clamp;

    const int pixels = larger ? 2 : 1;                          // of the target for one of the draw
    Transform t = draw_transform(r, p.width / pixels, p.height / pixels, p.scale, gpu_options.first_sample_centred);
    if (rectangle && t.slope_bias != 0) t.slope_bias = 0;
    if (bound.slope != t.slope_bias) [e setDepthBias:0 slopeScale:t.slope_bias clamp:0], bound.slope = t.slope_bias;
    if (bound.z_near != t.z_near || bound.z_far != t.z_far)
        [e setViewport:{0, 0, (double)(p.width * p.scale), (double)(p.height * p.scale), t.z_near, t.z_far}], bound.z_near = t.z_near, bound.z_far = t.z_far;
    const Rect clip = intersect(area.clip, {0, 0, p.width, p.height});
    if (clip.empty()) return;
    if (!(bound.scissor == clip))
        [e setScissorRect:{(NSUInteger)(clip.x0 * p.scale), (NSUInteger)(clip.y0 * p.scale), (NSUInteger)(clip.width() * p.scale), (NSUInteger)(clip.height() * p.scale)}], bound.scissor = clip;

    // Occlusion: a slot for each stretch of draws inside one encoder.
    if (bracket.open)
    {
        if (bracket_pass != encoder_number || bracket.parts.empty())
        {
            if (counters_used == VISIBILITY_SLOTS) X360_LOG_ONCE("gpu", "too many occlusion counters");
            else bracket.parts.push_back({counters, counters_used++});
            bracket_pass = encoder_number;
        }
        if (!bracket.parts.empty() && bound.visibility != bracket.parts.back().second)
            [e setVisibilityResultMode:MTLVisibilityResultModeCounting offset:bracket.parts.back().second * 8], bound.visibility = bracket.parts.back().second;
        bracket.unit = (double)(1u << bits(r[RB_SURFACE_INFO], 16, 2)) / (double)(p.samples * p.scale * p.scale);
    }
    else if (bound.visibility != -1) [e setVisibilityResultMode:MTLVisibilityResultModeDisabled offset:0], bound.visibility = -1;

    HostDraw d{};
    memcpy(d.position_scale, t.scale, 12), memcpy(d.position_offset, t.offset, 12);
    d.vte_flags = r[PA_CL_VTE_CNTL], d.index_offset = signed_bits(r[VGT_INDX_OFFSET], 0, 24), d.primitive = primitive;
    d.alpha_reference = as_float(r[RB_ALPHA_REF]), d.alpha_function = alpha_function, d.alpha_to_mask = alpha_to_mask ? 0x100 | r[RB_COLORCONTROL] >> 24 : 0;
    d.pixel_scale[0] = d.pixel_scale[1] = (float)(p.scale * pixels), d.target_size[0] = (float)p.width / (float)pixels, d.target_size[1] = (float)p.height / (float)pixels;
    d.edge_fix = p.scale > 1 || p.samples > (larger ? 1 : 1 << bits(r[RB_SURFACE_INFO], 16, 2)), d.vertex_count = count;
    for (int i = 0; i < 4; i++) if (colours >> i & 1 && (layouts[i].format == CF_2_10_10_10_FLOAT || layouts[i].format == CF_2_10_10_10_FLOAT_AS_16)) d.small_float |= 1u << i;
    if (rectangle && !indices.direct) d.index_mode = 2;
    [e setVertexBytes:&d length:sizeof d atIndex:2];
    bind(e, false, 0, constants[0].slice.buffer, constants[0].slice.offset);
    bind(e, false, 1, flow.slice.buffer, flow.slice.offset);
    bind(e, false, 3, queue::guest_memory(), 0);
    bind(e, false, 4, copies_buffer ? copies_buffer : queue::guest_memory(), 0);
    bind(e, false, 5, stream_table.slice.buffer, stream_table.slice.offset);
    if (shaders::is_open(last_pipeline) && bound.rows_of != vertex_shader)
        [e setVertexBytes:vertex_shader->rows.data() length:vertex_shader->rows.size() * sizeof(FetchRow) atIndex:9], bound.rows_of = vertex_shader;
    if (key.clip_planes)
    {
        float planes[6][4];
        int n = 0;
        for (uint32_t i = 0; i < 6; i++) if (bit(r[PA_CL_CLIP_CNTL], i)) memcpy(planes[n++], &r[PA_CL_UCP_0_X + i * 4], 16);
        [e setVertexBytes:planes length:sizeof planes atIndex:8];
    }
    if (vertex_shader->texture_count) bind(e, false, 6, vertex_textures.slice.buffer, vertex_textures.slice.offset);
    if (d.index_mode) bind(e, false, 7, index_space.buffer, index_space.offset);
    else if (!bound.buffers[false][7]) bind(e, false, 7, queue::guest_memory(), 0);     // not read, but declared: Metal wants one
    if (ps)
    {
        [e setFragmentBytes:&d length:sizeof d atIndex:2];
        bind(e, true, 0, constants[1].slice.buffer, constants[1].slice.offset);
        bind(e, true, 1, flow.slice.buffer, flow.slice.offset);
        if (ps->texture_count) bind(e, true, 6, pixel_textures.slice.buffer, pixel_textures.slice.offset);
    }

    constexpr MTLPrimitiveType types[] = {MTLPrimitiveTypePoint, MTLPrimitiveTypeLine, MTLPrimitiveTypeLineStrip, MTLPrimitiveTypeTriangle, MTLPrimitiveTypeTriangleStrip};
    if (rectangle) { if (indices.count >= 3) [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:indices.count / 3 * 6]; }
    else if (indices.direct) [e drawPrimitives:types[indices.primitive] vertexStart:0 vertexCount:indices.count];
    else [e drawIndexedPrimitives:types[indices.primitive] indexCount:indices.count indexType:indices.wide ? MTLIndexTypeUInt32 : MTLIndexTypeUInt16
                      indexBuffer:index_space.buffer indexBufferOffset:index_space.offset];
    edram::drew(target, colours, writes_z(r), writes_stencil(r));
    stats::add(stats::DRAWS), stats::add(stats::INDICES, indices.count);

    if (ps && ps->hash == debug::switches.constants_of && frame % 30 == 0)
        for (uint32_t i = 0; i < 256; i = i == 31 ? 252 : i + 1)         // the last ones: the shader's own numbers
        {
            const float *c = (const float *)&r[ALU_CONSTANTS + (256 + i) * 4];
            x360_log("gpu", "%u constants of %016llx: c%u %g %g %g %g", frame, ps->hash, i, c[0], c[1], c[2], c[3]);
        }
    if (debug::tracing())
    {
        x360_log("gpu", "%u draw #%u prim %u count %u%s mode %u vs %016llx ps %016llx base %u/%u pitch %u %ux clip %d,%d-%d,%d mask %04X blend %08X depth %08X su %08X vte %03X tile %d colour info %08X control %08X interpolators %04X of %04X cntl %08X", frame, number, primitive,
                 count, indexed ? " indexed" : "", mode, vertex_shader->hash, ps ? ps->hash : 0, layouts[0].base, layouts[4].base, pitch, 1u << bits(r[RB_SURFACE_INFO], 16, 2), clip.x0, clip.y0, clip.x1,
                 clip.y1, write_mask, r[RB_BLENDCONTROL0], r[RB_DEPTHCONTROL], su, r[PA_CL_VTE_CNTL], (int)pass, r[RB_COLOR_INFO], r[RB_COLORCONTROL], ps ? ps->info.interpolators : 0,
                 vertex_shader->info.interpolators, r[SQ_INTERPOLATOR_CNTL]);
        for (const ShaderTextureUse &u : ps ? ps->info.textures : std::vector<ShaderTextureUse>{})
        {
            const uint32_t *c = &r[FETCH_CONSTANTS + u.constant * 6];
            const TextureInfo i = decode_fetch_constant(c);
            x360_log("gpu", "  texture %u: %08X %ux%u format %u signs %02X exponent %d, mips %u-%u, filter %u %u %u (instruction %u %u %u), bias %.2f, aniso %u (%u)", u.constant, i.base, i.width, i.height, i.format, bits(c[0], 2, 8), signed_bits(c[3], 13, 6), i.min_mip, i.max_mip,
                     bits(c[3], 19, 2), bits(c[3], 21, 2), bits(c[3], 23, 2), u.mag, u.min, u.mip, signed_bits(c[4], 12, 10) / 32.0, bits(c[3], 25, 3), u.aniso);
        }
    }
}

// ---- occlusion reports ---------------------------------------------------------------------------------------------------------------
// Eight little-endian dwords, pairs A and B: total, z fail, z pass, stencil fail. The end of a bracket is at +0 of a 64-byte
// block, its begin at +0x20. The reader may look at any moment: B lanes first, then z pass, then the others.
static void write_report(uint32_t address, uint32_t samples)
{
    memory_will_write(0xA0000000u + address, 32);
    volatile uint32_t *to = (volatile uint32_t *)physical(address);
    for (int lane = 1; lane < 8; lane += 2) to[lane] = 0;
    std::atomic_thread_fence(std::memory_order_release);
    to[4] = samples;
    std::atomic_thread_fence(std::memory_order_release);
    to[0] = samples;
    to[2] = 0;
    to[6] = 0;
}

void sample_report(uint32_t address)
{
    address &= 0x1FFFFFE0;
    if (address & 0x20)
    {
        bracket.open = true, bracket.parts.clear(), bracket_pass = 0;
        queue::when_done([=] { write_report(address, 0); });
        return;
    }
    bracket.open = false;
    queue::when_done([=, parts = std::move(bracket.parts), unit = bracket.unit] {
        double total = 0;
        for (const auto &[buffer, slot] : parts) total += (double)((const uint64_t *)buffer.contents)[slot];
        const double samples = std::min(total * unit, 16777215.0);
        write_report(address, total > 0 ? std::max(1u, (uint32_t)(samples + 0.5)) : 0);
    });
    bracket.parts.clear();
}

// ---- the front buffer ------------------------------------------------------------------------------------------------------------------
namespace
{
struct Output { id<MTLTexture> texture; uint32_t width, height; uint64_t frame; enum { FREE, DRAWN, NEWEST, SHOWN } use; };
std::mutex output_lock;
std::vector<Output> outputs;
uint64_t previous_swap;
std::array<size_t, 4> most_parts;
size_t most_memory;                                             // bytes of graphics memory, seen at the pictures
bool path_log() { static const bool on = x360_env("PICTURE_LOG"); return on; }                 // each picture's way to the screen
double milliseconds() { return (double)clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e6; }
} // namespace

bool swap(const uint32_t c[6], uint32_t width, uint32_t height, const GammaRamp &ramp, uint32_t now)
{
    int scale = 1;
    id<MTLTexture> source = textures::picture(c, scale);
    if (!source) X360_LOG_LIMIT("gpu", 5, "swap without a usable front buffer: %08X %08X %08X", c[0], c[1], c[2]);
    else
    {
        const uint32_t w = std::min<uint32_t>(width * (uint32_t)scale, (uint32_t)source.width), h = std::min<uint32_t>(height * (uint32_t)scale, (uint32_t)source.height);
        id<MTLTexture> out;
        size_t slot = 0;
        {
            std::lock_guard guard(output_lock);
            // The window may still draw the one it gave back last: take the oldest, out of at least five.
            slot = outputs.size();
            for (size_t i = 0; i < outputs.size(); i++)
                if (outputs[i].use == Output::FREE && (slot == outputs.size() || outputs[i].frame < outputs[slot].frame)) slot = i;
            if (outputs.size() < 5) slot = outputs.size();
            if (slot == outputs.size()) outputs.push_back({});
            Output &o = outputs[slot];
            if (!o.texture || o.width != w || o.height != h)
            {
                if (o.texture) queue::release(o.texture);
                MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:w height:h mipmapped:NO];
                d.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite, d.storageMode = MTLStorageModePrivate;
                o = {[queue::device() newTextureWithDescriptor:d], w, h, 0, Output::FREE};
                queue::add(o.texture);
            }
            o.use = Output::DRAWN, o.frame = now;
            out = o.texture;
        }
        const PresentArguments a{bits(c[3], 1, 12), ramp.ready, {w, h}};
        const queue::Slice table = queue::allocate(256 * 16);
        for (int i = 0; ramp.ready && i < 256; i++)
        {
            const uint32_t v = ramp.entry[i];
            const float rgb[4] = {(float)bits(v, 20, 10) / 1023, (float)bits(v, 10, 10) / 1023, (float)bits(v, 0, 10) / 1023, 1};
            memcpy(table.data + i * 16, rgb, 16);
        }
        id<MTLComputeCommandEncoder> e = queue::compute("present");
        [e setComputePipelineState:shaders::kernel("present")];
        [e setBytes:&a length:sizeof a atIndex:0];
        [e setBuffer:table.buffer offset:table.offset atIndex:1];
        [e setTexture:source atIndex:0];
        [e setTexture:out atIndex:1];
        [e dispatchThreads:MTLSizeMake(w, h, 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)];
        if (debug::switches.dump_every && now % debug::switches.dump_every == 0) debug::dump_texture(out, "swap", c[1] & 0xFFFFF000, false);
        queue::when_done([slot, now] {
            if (path_log()) x360_log("path", "picture %u done %.2f", now, milliseconds());
            {
                std::lock_guard guard(output_lock);
                for (Output &o : outputs) if (o.use == Output::NEWEST) o.use = Output::FREE;
                outputs[slot].use = Output::NEWEST;
            }
            picture_ready();
        });
    }
    const uint64_t mine = queue::serial();
    queue::submit();
    if (path_log()) x360_log("path", "picture %u handed %.2f", now, milliseconds());
    // One frame of work may wait behind the one being recorded: more only adds latency.
    if (previous_swap)
    {
        const stats::Timer timer(stats::SWAP_WAIT_NS);
        queue::wait(previous_swap);
    }
    previous_swap = mine;
    copied_count = 0;
    frame = now + 1;
    if (const size_t all = queue::device().currentAllocatedSize; all > most_memory + (64 << 20))
        most_memory = all, most_parts = {edram::held_bytes(), textures::held_bytes(true), textures::held_bytes(false), queue::held_bytes()};
    in_first_tile = false;
    textures::begin_frame(frame);
    edram::begin_frame(frame);
    debug::begin_frame(frame);
    stats::begin_frame(frame);
    return source != nil;
}

void *picture(uint32_t &width, uint32_t &height, uint64_t &shown_frame)
{
    std::lock_guard guard(output_lock);
    Output *newest = nullptr, *shown = nullptr;
    for (Output &o : outputs)
        if (o.use == Output::NEWEST) newest = &o;
        else if (o.use == Output::SHOWN) shown = &o;
    if (newest)
    {
        if (shown) shown->use = Output::FREE;
        newest->use = Output::SHOWN;
        shown = newest;
    }
    if (!shown) return width = height = 0, shown_frame = 0, nullptr;
    width = shown->width, height = shown->height, shown_frame = shown->frame;
    return (__bridge void *)shown->texture;
}

void stop()
{
    if (most_memory) x360_log("gpu", "at most %zu MB of graphics memory in use: surfaces %zu, their pictures %zu, textures %zu, buffers %zu", most_memory >> 20,
                              most_parts[0] >> 20, most_parts[1] >> 20, most_parts[2] >> 20, most_parts[3] >> 20);
    most_memory = 0;
    pages::stop();
    queue::stop();
    shaders::stop();
    textures::stop();
    occlusion::stop();
    edram::stop();
    std::lock_guard guard(output_lock);
    outputs.clear(), counter_pool.clear(), counters = nil, copies_buffer = nil, bracket = {};
    vertex_shader = pixel_shader = nullptr, previous_swap = 0;
}
} // namespace gpu::renderer
