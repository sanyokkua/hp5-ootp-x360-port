// SPDX-License-Identifier: MIT
#include "xma.h"
#include "../../../third_party/ffmpeg/xma_library.h"
#include "../x360.h"
#include "../cpu/x360_memory.h"
#include "ppc_config.h"
#include "ppc_context.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <utility>

namespace
{
constexpr uint32_t STATUS_NO_MEMORY = 0xC0000017;
constexpr uint32_t PAYLOAD_BITS = XMA_PACKET_BITS - XMA_HEADER_BITS;
constexpr uint32_t LENGTH_BITS = 15, MAX_FRAME_BITS = 0x7F80;       // 0x7FFF: no more frames; what is close to it cannot be real

std::atomic<uint64_t> frames_decoded, frames_damaged, frames_dropped, dry_breaks;

// ---- the context in guest memory --------------------------------------------------------------------------------------
struct Field { uint8_t word, shift, width; };                        // shift counts from the least significant bit
constexpr Field LOOP_COUNT{0, 12, 8}, OUTPUT_BLOCKS{0, 22, 5}, OUTPUT_WRITE{0, 27, 5},
    LOOP_SUBFRAME_END{1, 14, 3}, LOOP_SUBFRAME_SKIP{1, 17, 3}, SUBFRAME_COUNT{1, 20, 4}, RATE_ID{1, 27, 2}, STEREO{1, 29, 1},
    OUTPUT_VALID{1, 31, 1}, READ_OFFSET{2, 0, 26}, LOOP_START{3, 0, 26}, LOOP_END{4, 0, 26}, CURRENT{4, 31, 1},
    OUTPUT_ADDRESS{7, 0, 32}, WORK_ADDRESS{8, 0, 32}, OUTPUT_READ{9, 0, 5};
constexpr Field INPUT_PACKETS[2] = {{0, 0, 12}, {1, 0, 12}}, INPUT_VALID[2] = {{0, 20, 1}, {0, 21, 1}}, INPUT_ADDRESS[2] = {{5, 0, 32}, {6, 0, 32}};

struct Context
{
    std::mutex lock;                    // held by every call on this context, so by a running decode too
    be32 *words = nullptr;
    bool used = false, enabled = false;

    XmaLibrary *library = nullptr;
    int library_rate = 0, library_channels = 0;
    uint32_t left_at = 0;               // the read offset after the last pass that a register started
    uint32_t skip_samples = 0;          // of the next frame, after a loop jump

    uint8_t pending[XMA_FRAME * 2 * 2];  // decoded, waits for room in the ring
    uint32_t pending_at = 0, pending_end = 0;

    bool starved = false;               // there is room, but no whole frame
    uint64_t poll_start = 0;            // see break_dry_wait
    uint32_t polls = 0;

    uint32_t get(Field f) const { return (words[f.word] >> f.shift) & (uint32_t)((1ull << f.width) - 1); }
    void set(Field f, uint32_t value)
    {
        const uint32_t mask = (uint32_t)((1ull << f.width) - 1) << f.shift;
        words[f.word] = (words[f.word] & ~mask) | ((value << f.shift) & mask);
    }
    uint32_t ring_blocks() const { const uint32_t n = get(OUTPUT_BLOCKS); return n ? n : 32; }
    void restart()
    {
        if (library) xma_library_flush(library);
        skip_samples = pending_at = pending_end = polls = 0;
    }
};
Context *const contexts = new Context[XMA_CONTEXTS];                 // never destroyed: guest threads may outlive main
std::mutex &pool_lock = *new std::mutex;
uint32_t pool_address;

Context *context_at(uint32_t address)
{
    const uint32_t offset = to_physical(address) - to_physical(pool_address);
    if (!pool_address || offset >= XMA_CONTEXTS * 64 || offset % 64)
    {
        X360_LOG_LIMIT("xma", 5, "no context at %08X", address);
        return nullptr;
    }
    return &contexts[offset / 64];
}

// ---- reading the stream ------------------------------------------------------------------------------------------------
uint32_t read_bits(const uint8_t *data, uint32_t at, uint32_t count) // up to 24
{
    data += at >> 3;
    const uint32_t value = (uint32_t)data[0] << 24 | data[1] << 16 | data[2] << 8 | ((at & 7) + count > 24 ? data[3] : 0);
    return (value << (at & 7)) >> (32 - count);
}

// Appends bits to a bit string that ends at `at`; everything after `at` must be zero.
void append_bits(uint8_t *to, uint32_t &at, const uint8_t *from, uint32_t from_at, uint32_t count)
{
    while (count)
    {
        const uint32_t n = std::min(count, 8 - (at & 7));
        to[at >> 3] |= read_bits(from, from_at, n) << (8 - (at & 7) - n);
        at += n;
        from_at += n;
        count -= n;
    }
}

uint32_t first_frame(const uint8_t *packet) { return (packet[0] & 3) << 13 | packet[1] << 5 | packet[2] >> 3; }

// A packet by its index in the current input buffer; indexes past its end go on in the other one.
enum class Where { here, not_yet, never };
struct Packet { Where where; const uint8_t *data; };
Packet packet_at(const Context &c, uint32_t index)
{
    uint32_t buffer = c.get(CURRENT);
    if (const uint32_t count = c.get(INPUT_PACKETS[buffer]); index >= count)
    {
        index -= count;
        buffer ^= 1;
        if (!c.get(INPUT_VALID[buffer])) return {Where::not_yet, nullptr};
        if (index >= c.get(INPUT_PACKETS[buffer])) return {Where::never, nullptr};
    }
    return {Where::here, physical(c.get(INPUT_ADDRESS[buffer]) + index * XMA_PACKET)};
}

// Moves the read position, and hands used up input buffers back to the game.
void go_to(Context &c, uint32_t position)
{
    for (uint32_t buffer = c.get(CURRENT); c.get(INPUT_VALID[buffer]); buffer ^= 1)
    {
        const uint32_t size = c.get(INPUT_PACKETS[buffer]) * XMA_PACKET_BITS;
        if (position < size) break;
        position -= size;
        c.set(INPUT_VALID[buffer], 0);
        c.set(CURRENT, buffer ^ 1);
    }
    c.set(READ_OFFSET, std::max(position, XMA_HEADER_BITS));
}

// One frame, packed as a stream of its own: a packet with an empty header, and a second one when it needs more room.
struct Frame
{
    uint8_t data[2][XMA_PACKET];
    uint32_t bits, first_sample, end_sample;                         // of the frame's 512 samples, those a loop leaves
};

// Takes the next whole frame out of the input and moves on. False: the input has to grow first, nothing was changed.
bool take_frame(Context &c, Frame &frame)
{
    while (c.get(INPUT_VALID[c.get(CURRENT)]))
    {
        const uint32_t position = c.get(READ_OFFSET), index = position / XMA_PACKET_BITS;
        if (index >= c.get(INPUT_PACKETS[c.get(CURRENT)])) { go_to(c, position); continue; }
        const Packet packet = packet_at(c, index);
        const uint32_t next_index = index + 1 + (packet.data[3] == 0xFF ? 0 : packet.data[3]);
        const uint32_t next_position = next_index * XMA_PACKET_BITS + XMA_HEADER_BITS;

        uint32_t at = position % XMA_PACKET_BITS;
        if (at <= XMA_HEADER_BITS)
        {
            if (first_frame(packet.data) >= PAYLOAD_BITS) { go_to(c, next_position); continue; }
            at = XMA_HEADER_BITS + first_frame(packet.data);
        }

        // The length and the frame itself may go on in the stream's next packet.
        const uint32_t left = XMA_PACKET_BITS - at;
        Packet next{Where::here, nullptr};
        uint32_t length = read_bits(packet.data, at, std::min(left, LENGTH_BITS));
        if (left < LENGTH_BITS)
        {
            next = packet_at(c, next_index);
            if (next.where == Where::not_yet) return false;
            if (next.where == Where::never) { go_to(c, next_position); continue; }
            length = length << (LENGTH_BITS - left) | read_bits(next.data, XMA_HEADER_BITS, LENGTH_BITS - left);
        }
        if (length <= LENGTH_BITS || length > MAX_FRAME_BITS) { go_to(c, next_position); continue; }

        memset(frame.data, 0, sizeof frame.data);
        uint32_t written = XMA_HEADER_BITS, after;
        if (length <= left)
        {
            append_bits(frame.data[0], written, packet.data, at, length);
            const bool more = read_bits(packet.data, at + length - 1, 1);
            after = more ? index * XMA_PACKET_BITS + at + length : next_position;
        }
        else
        {
            const uint32_t rest = length - left;
            if (!next.data) next = packet_at(c, next_index);
            if (next.where == Where::not_yet) return false;
            // The header of the next packet says where its first own frame starts: right after our rest, or nowhere.
            const uint32_t next_first = next.data ? first_frame(next.data) : 0;
            if (next.where == Where::never || rest > PAYLOAD_BITS || (next_first < PAYLOAD_BITS && next_first != rest))
            {
                frames_dropped++;
                X360_LOG_LIMIT("xma", 5, "context %d: the rest of a frame is missing", int(&c - contexts));
                go_to(c, next_position);
                continue;
            }
            append_bits(frame.data[0], written, packet.data, at, left);
            // The payload of a packet starts and ends on a byte, so the rest goes on where the first part stopped.
            const uint32_t room = XMA_PACKET_BITS - written, here = std::min(room, rest);
            append_bits(frame.data[0], written, next.data, XMA_HEADER_BITS, here);
            if (here < rest)
            {
                written = XMA_HEADER_BITS;
                append_bits(frame.data[1], written, next.data, XMA_HEADER_BITS + here, rest - here);
                const uint32_t offset = rest - here;             // as its first frame offset
                frame.data[1][0] = offset >> 13;
                frame.data[1][1] = uint8_t(offset >> 5);
                frame.data[1][2] = uint8_t(offset << 3);
            }
            after = next_index * XMA_PACKET_BITS + XMA_HEADER_BITS + rest;
            if (next_first >= PAYLOAD_BITS) after = (next_index + 1 + (next.data[3] == 0xFF ? 0 : next.data[3])) * XMA_PACKET_BITS + XMA_HEADER_BITS;
        }
        // The last bit says that a frame follows. In the packet we made, none does.
        const uint32_t last = (length <= PAYLOAD_BITS ? length : length - PAYLOAD_BITS) + XMA_HEADER_BITS - 1;
        frame.data[length > PAYLOAD_BITS][last >> 3] &= ~(0x80 >> (last & 7));
        frame.bits = length;
        frame.first_sample = std::exchange(c.skip_samples, 0);
        frame.end_sample = XMA_FRAME;

        // The end of a loop: only the first part of this frame, then back to the start without a break in the decoder.
        const uint32_t start = index * XMA_PACKET_BITS + at, loop_end = std::max(c.get(LOOP_END), XMA_HEADER_BITS);
        if (const uint32_t count = c.get(LOOP_COUNT); count && (loop_end == position || (loop_end >= start && loop_end < start + length)))
        {
            frame.end_sample = std::min<uint32_t>(XMA_FRAME, (c.get(LOOP_SUBFRAME_END) + 1) * 128);
            c.skip_samples = std::min<uint32_t>(XMA_FRAME, c.get(LOOP_SUBFRAME_SKIP) * 128);
            if (count != 255) c.set(LOOP_COUNT, count - 1);
            after = c.get(LOOP_START);
        }
        go_to(c, after);
        return true;
    }
    return false;
}

// ---- decoding ------------------------------------------------------------------------------------------------------------
// The samples of one frame as the console stores them: 16 bits, big-endian, left and right in turn.
void decode(Context &c, const Frame &frame)
{
    static constexpr int RATES[4] = {24000, 32000, 44100, 48000};
    const int rate = RATES[c.get(RATE_ID)], channels = c.get(STEREO) + 1;
    if (!c.library || c.library_rate != rate || c.library_channels != channels)
    {
        xma_library_close(c.library);
        c.library = xma_library_open(rate, channels);
        c.library_rate = rate;
        c.library_channels = channels;
    }
    float samples[2][XMA_FRAME];
    float *const out[2] = {samples[0], samples[1]};
    int count = -1;
    if (c.library)
    {
        const uint32_t bytes = (frame.bits + XMA_HEADER_BITS + 7) / 8;
        count = xma_library_decode(c.library, frame.data[0], (int)std::min(bytes, XMA_PACKET), out, XMA_FRAME);
        if (count >= 0 && bytes > XMA_PACKET)   // some spare bytes: a frame must not end where its packet ends
            count = xma_library_decode(c.library, frame.data[1], (int)std::min(bytes - XMA_PACKET + XMA_HEADER_BITS / 8 + 8, XMA_PACKET), out, XMA_FRAME);
    }
    if (count != XMA_FRAME)
    {
        frames_damaged++;
        X360_LOG_LIMIT("xma", 5, "context %d: damaged frame of %u bits", int(&c - contexts), frame.bits);
        memset(samples, 0, sizeof samples);
    }
    frames_decoded++;

    uint8_t *to = c.pending;
    for (uint32_t i = frame.first_sample; i < frame.end_sample; i++)
        for (int ch = 0; ch < channels; ch++, to += 2)
        {
            const float value = std::min(1.0f, std::max(-1.0f, samples[ch][i])) * 32767.0f;
            const uint16_t word = __builtin_bswap16((uint16_t)(int16_t)lrintf(value));
            memcpy(to, &word, 2);
        }
    c.pending_at = 0;
    c.pending_end = uint32_t(to - c.pending);
}

// Moves decoded blocks into the output ring. False: it is full.
bool write_pending(Context &c)
{
    const uint32_t blocks = c.ring_blocks(), read = c.get(OUTPUT_READ) % blocks;
    uint8_t *ring = physical(c.get(OUTPUT_ADDRESS));
    while (c.pending_at < c.pending_end)
    {
        if (!c.get(OUTPUT_VALID)) return false;
        uint32_t write = c.get(OUTPUT_WRITE) % blocks;
        memcpy(ring + write * XMA_BLOCK, c.pending + c.pending_at, XMA_BLOCK);
        c.pending_at += XMA_BLOCK;
        write = (write + 1) % blocks;
        c.set(OUTPUT_WRITE, write);
        if (write == read) c.set(OUTPUT_VALID, 0);       // full; "write = read" with a valid buffer means empty
    }
    return c.get(OUTPUT_VALID);
}

void run(Context &c)
{
    c.polls = 0;
    if (!c.enabled || !c.get(OUTPUT_ADDRESS)) return;
    Frame frame;
    c.starved = false;
    while (write_pending(c) && !c.starved)
    {
        if (take_frame(c, frame)) decode(c, frame);
        else c.starved = true;
    }
}

// EA's mixer waits for a voice's samples by asking for the write position over and over, without giving the voice new
// input meanwhile. A stream that is shorter than its header says would stop the game there (no stream on the Most Wanted
// disc is). Then the ring is reported full: what is left, then silence.
void break_dry_wait(Context &c)
{
    constexpr uint32_t POLLS = 20000;
    const uint64_t now = x360_timebase();
    if (!c.polls || now - c.poll_start > X360_TIMEBASE_HZ / 5) { c.polls = 0; c.poll_start = now; }
    if (++c.polls < POLLS || !c.enabled || !c.get(OUTPUT_VALID) || !c.starved) return;
    const uint32_t blocks = c.ring_blocks(), read = c.get(OUTPUT_READ) % blocks;
    for (uint32_t b = c.get(OUTPUT_WRITE) % blocks; b != read; b = (b + 1) % blocks) memset(physical(c.get(OUTPUT_ADDRESS)) + b * XMA_BLOCK, 0, XMA_BLOCK);
    c.set(OUTPUT_WRITE, read);
    c.set(OUTPUT_VALID, 0);
    dry_breaks++;
    X360_LOG_LIMIT("xma", 5, "context %d: a stream ended before its samples did", int(&c - contexts));
}
} // namespace

XmaStats xma_stats() { return {frames_decoded, frames_damaged, frames_dropped, dry_breaks}; }

// ---- kernel calls ----------------------------------------------------------------------------------------------------------
#define XMA_EXPORT(name) extern "C" __attribute__((visibility("default"))) void __imp__##name(PPCContext &__restrict ctx, uint8_t *base)

// A call on one context: the body sees it as `c`, locked; what the body returns goes to r3.
#define XMA_CALL(name, ...)                                                                                  \
    static uint32_t name##_body([[maybe_unused]] Context &c, [[maybe_unused]] uint32_t r4, [[maybe_unused]] uint32_t r5);     \
    XMA_EXPORT(name)                                                                                         \
    {                                                                                                        \
        (void)base;                                                                                          \
        uint32_t result = 0;                                                                                 \
        if (Context *c = context_at(ctx.r3.u32))                                                             \
        {                                                                                                    \
            std::lock_guard guard(c->lock);                                                                  \
            result = name##_body(*c, ctx.r4.u32, ctx.r5.u32);                                                \
        }                                                                                                    \
        ctx.r3.u64 = result;                                                                                 \
    }                                                                                                        \
    static uint32_t name##_body([[maybe_unused]] Context &c, [[maybe_unused]] uint32_t r4, [[maybe_unused]] uint32_t r5)

static void make_pool()                                               // under the pool's lock
{
    if (pool_address) return;
    pool_address = memory_alloc_physical(XMA_CONTEXTS * 64, 4096);
    for (int i = 0; pool_address && i < XMA_CONTEXTS; i++) contexts[i].words = guest<be32>(pool_address + i * 64);
}

XMA_EXPORT(XMACreateContext)
{
    (void)base;
    std::lock_guard pool(pool_lock);
    make_pool();
    be32 *result = guest<be32>(ctx.r3.u32);
    *result = 0;
    ctx.r3.u64 = STATUS_NO_MEMORY;
    for (int i = 0; pool_address && i < XMA_CONTEXTS; i++)
    {
        Context &c = contexts[i];
        if (c.used) continue;
        std::lock_guard guard(c.lock);
        memset(c.words, 0, 64);
        c.used = true;
        c.enabled = false;
        c.restart();
        *result = pool_address + i * 64;
        ctx.r3.u64 = 0;
        return;
    }
    X360_LOG_ONCE("xma", "no free context");
}

XMA_EXPORT(XMAReleaseContext)
{
    (void)base;
    std::lock_guard pool(pool_lock);
    if (Context *c = context_at(ctx.r3.u32))
    {
        std::lock_guard guard(c->lock);
        memset(c->words, 0, 64);
        xma_library_close(c->library);
        c->library = nullptr;
        c->used = c->enabled = false;
    }
    ctx.r3.u64 = 0;
}

static void set_loop(Context &c, uint32_t start, uint32_t end, uint32_t count, uint32_t subframe_end, uint32_t subframe_skip)
{
    c.set(LOOP_START, start);
    c.set(LOOP_END, end);
    c.set(LOOP_COUNT, count);
    c.set(LOOP_SUBFRAME_END, subframe_end);
    c.set(LOOP_SUBFRAME_SKIP, subframe_skip);
}

XMA_CALL(XMAInitializeContext)
{
    const be32 *init = guest<be32>(r4);
    memset(c.words, 0, 64);
    for (int i = 0; i < 2; i++)
    {
        c.set(INPUT_ADDRESS[i], to_physical(init[i * 2]));
        c.set(INPUT_PACKETS[i], init[i * 2 + 1]);
    }
    c.set(READ_OFFSET, std::max<uint32_t>(init[4], XMA_HEADER_BITS));
    c.set(OUTPUT_ADDRESS, to_physical(init[5]));
    c.set(OUTPUT_BLOCKS, init[6]);
    c.set(WORK_ADDRESS, to_physical(init[7]));
    c.set(SUBFRAME_COUNT, init[8]);
    c.set(STEREO, init[9]);
    c.set(RATE_ID, init[10]);
    const uint8_t *loop = (const uint8_t *)(init + 13);
    set_loop(c, init[11], init[12], loop[0], loop[1], loop[2]);
    c.restart();
    return 0;
}

XMA_CALL(XMAEnableContext) { c.enabled = true; run(c); return 0; }
XMA_CALL(XMADisableContext) { c.enabled = false; return 0; }     // having the lock means that no decode is running
XMA_CALL(XMABlockWhileInUse) { return 0; }

XMA_CALL(XMAGetOutputBufferWriteOffset) { break_dry_wait(c); return c.get(OUTPUT_WRITE); }
XMA_CALL(XMAGetInputBufferReadOffset) { return c.get(READ_OFFSET); }
XMA_CALL(XMAGetOutputBufferReadOffset) { return c.get(OUTPUT_READ); }
XMA_CALL(XMAIsOutputBufferValid) { return c.get(OUTPUT_VALID); }
XMA_CALL(XMAIsInputBuffer0Valid) { return c.get(INPUT_VALID[0]); }
XMA_CALL(XMAIsInputBuffer1Valid) { return c.get(INPUT_VALID[1]); }

// A context that is enabled goes on by itself when it gets input or room.
XMA_CALL(XMASetOutputBufferReadOffset) { c.set(OUTPUT_READ, r4); run(c); return 0; }
XMA_CALL(XMASetOutputBufferValid) { c.set(OUTPUT_VALID, 1); run(c); return 0; }
XMA_CALL(XMASetInputBuffer0Valid) { c.set(INPUT_VALID[0], 1); run(c); return 0; }
XMA_CALL(XMASetInputBuffer1Valid) { c.set(INPUT_VALID[1], 1); run(c); return 0; }

static uint32_t set_input(Context &c, int buffer, uint32_t address, uint32_t packets)
{
    c.set(INPUT_ADDRESS[buffer], to_physical(address));
    c.set(INPUT_PACKETS[buffer], packets);
    return 0;
}
XMA_CALL(XMASetInputBuffer0) { return set_input(c, 0, r4, r5); }
XMA_CALL(XMASetInputBuffer1) { return set_input(c, 1, r4, r5); }

XMA_CALL(XMASetInputBufferReadOffset)
{
    c.set(READ_OFFSET, std::max(r4, XMA_HEADER_BITS));
    c.restart();                                                 // a jump: what comes next does not continue the last frame
    return 0;
}

XMA_CALL(XMASetLoopData)
{
    const be32 *loop = guest<be32>(r4);
    const uint8_t *bytes = (const uint8_t *)(loop + 2);
    set_loop(c, loop[0], loop[1], bytes[0], bytes[1], bytes[2]);
    return 0;
}

// ---- the hardware's registers ----------------------------------------------------------------------------------------------
// XAudio of later kits writes the 64 bytes of a context itself and then sets the context's bit in one of these groups of ten
// registers. The device's words are little-endian.
namespace
{
constexpr uint32_t CONTEXTS_ADDRESS = 0x1800, CURRENT_CONTEXT = 0x1818, KICK = 0x1940, LOCK = 0x1A40, CLEAR = 0x1A80, GROUP = XMA_CONTEXTS / 8;

template <typename F> void each_context(uint32_t offset, uint32_t bits, F &&f)
{
    for (; bits; bits &= bits - 1)
    {
        Context &c = contexts[offset * 8 + (uint32_t)__builtin_ctz(bits)];
        std::lock_guard guard(c.lock);
        if (c.words) f(c);
    }
}
} // namespace

uint32_t xma_register_read(uint32_t address)
{
    const uint32_t offset = address - XMA_REGISTERS;
    uint32_t value = 0;
    if (offset == CONTEXTS_ADDRESS) value = to_physical(pool_address);       // no lock here: a load comes from the fault handler
    else if (offset == CURRENT_CONTEXT) value = 0xFFFF;              // none: a pass is over when its kick returns
    return __builtin_bswap32(value);
}

void xma_register_write(uint32_t address, uint32_t value)
{
    const uint32_t offset = address - XMA_REGISTERS, bits = __builtin_bswap32(value);
    if (offset & 3) return;                                          // no such register
    if (offset - KICK < GROUP)
        each_context(offset - KICK, bits, [](Context &c) {
            if (c.get(READ_OFFSET) != c.left_at) c.restart();       // moved by the game: not the rest of the last frame
            c.enabled = true;
            run(c);
            c.left_at = c.get(READ_OFFSET);
        });
    else if (offset - LOCK < GROUP) each_context(offset - LOCK, bits, [](Context &c) { c.enabled = false; });
    else if (offset - CLEAR < GROUP)
        each_context(offset - CLEAR, bits, [](Context &c) {
            c.set(INPUT_VALID[0], 0);
            c.set(INPUT_VALID[1], 0);
            c.set(OUTPUT_VALID, 0);
            c.set(OUTPUT_READ, 0);
            c.set(OUTPUT_WRITE, 0);
            c.set(READ_OFFSET, XMA_HEADER_BITS);
            c.restart();
        });
}

void xma_init()
{
    {
        std::lock_guard pool(pool_lock);
        make_pool();
    }
    cpu_add_mmio(XMA_REGISTERS, XMA_REGISTERS + 0xFFFF, xma_register_read, xma_register_write);
}
