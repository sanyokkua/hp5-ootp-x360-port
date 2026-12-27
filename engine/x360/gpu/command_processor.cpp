// SPDX-License-Identifier: MIT
#include "command_processor.h"
#include "guest_pages.h"
#include "../x360.h"
#include "capture.h"
#include "debug.h"
#include "draw_state.h"
#include "stats.h"
#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <dispatch/dispatch.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <mach/mach.h>
#include <mutex>
#include <pthread.h>
#include <thread>
#include <unistd.h>
#include <vector>

GpuOptions gpu_options;

extern "C" void *objc_autoreleasePoolPush(void);                // the renderer's temporary Metal objects
extern "C" void objc_autoreleasePoolPop(void *);

namespace gpu
{
namespace
{
constexpr uint32_t MMIO_BASE = 0x7FC80000;
constexpr uint64_t SWAP_SIGNATURE = 0x53574150;

State st;
bool null_renderer, polls_block = true;
bool own_renderer;                                              // started and not stopped

// ---- shared with other threads -------------------------------------------------------------------------------------------------
std::atomic<uint32_t> ring_base, ring_dwords, write_pointer, writeback_address;
std::atomic<uint32_t> ring_set;                                 // counts settings of the ring, also at the same address; odd: in the middle of one
std::atomic<bool> quitting;
std::thread ring_thread;
dispatch_semaphore_t ring_signal;
std::atomic<bool> ring_waits;
std::atomic<uint32_t> callback_function, callback_argument;
std::atomic<uint64_t> swaps;
std::mutex listener_lock;
std::function<void()> swap_listener;

struct Interrupt { uint32_t source, processor; };
std::mutex interrupt_lock;
std::deque<Interrupt> interrupts;
dispatch_semaphore_t interrupt_signal;
std::atomic<bool> vblank_on, delivery_runs, delivery_started;
std::mutex vblank_lock;
std::condition_variable vblank_signal;
uint64_t vblanks;                                               // with vblank_lock

GammaRamp ramp;

struct Pool { void *p = objc_autoreleasePoolPush(); ~Pool() { objc_autoreleasePoolPop(p); } };

uint32_t load(uint32_t r) { return __atomic_load_n(&st.r[r], __ATOMIC_ACQUIRE); }
void store(uint32_t r, uint32_t v) { __atomic_store_n(&st.r[r], v, __ATOMIC_RELEASE); }

uint32_t read_guest(uint32_t physical_address)                  // as stored, not swapped
{
    return __atomic_load_n((const uint32_t *)physical(physical_address & ~3u), __ATOMIC_ACQUIRE);
}
void write_guest(uint32_t address, uint32_t raw)
{
    address &= X360_PHYSICAL_SIZE - 4;
    memory_will_write(0xA0000000u + address, 4);
    __atomic_store_n((uint32_t *)physical(address), raw, __ATOMIC_RELEASE);
}

// ---- registers -------------------------------------------------------------------------------------------------------------------
void write_ramp_entry(uint32_t v)
{
    const uint32_t index = st.r[DC_LUT_RW_INDEX] & 0x1FF, mask = st.r[DC_LUT_WRITE_EN_MASK];
    static uint32_t table[256], written;
    if (index == 0) written = 0;
    if (index < 256)
    {
        const uint32_t keep = (mask & 1 ? 0 : 0x3FF) | (mask & 2 ? 0 : 0x3FF << 10) | (mask & 4 ? 0 : 0x3FF << 20);
        table[index] = (table[index] & keep) | (v & 0x3FFFFFFF & ~keep);
        if (index == written) written++;
        if (written == 256)
        {
            if (!ramp.ready || memcmp(ramp.entry, table, sizeof table)) memcpy(ramp.entry, table, sizeof table), ramp.version++;
            ramp.ready = true, written = 0;
            if (static const bool log = x360_env("GAMMA_LOG"); log)
            {
                static uint32_t last;
                std::string text;
                for (int i = 0; i < 256; i += 5) text += " " + std::to_string((ramp.entry[i] >> 10 & 0x3FF) / 4);
                if (last != ramp.version) x360_log("gpu", "gamma ramp %u, green of 255 for 0, 5, 10 .. 255:%s", ramp.version, text.c_str());
                last = ramp.version;
            }
        }
    }
    store(DC_LUT_RW_INDEX, index + 1);
}

// Registers whose write does something. Everything from 0x2000 up is plain state.
void write_special(uint32_t r, uint32_t v)
{
    static int component;
    static uint32_t partial;
    switch (r)
    {
    case COHER_STATUS_HOST: store(r, v & 0x7FFFFFFF); return;   // our caches are always coherent
    case DC_LUT_RW_INDEX: component = 0, partial = 0; break;
    case DC_LUT_SEQ_COLOR:
        partial |= bits(v, 6, 10) << (20 - component * 10);     // red, green, blue
        if (++component == 3) write_ramp_entry(partial), component = 0, partial = 0;
        break;
    case DC_LUT_30_COLOR: write_ramp_entry(v); break;
    case DC_LUT_PWL_DATA: X360_LOG_ONCE("gpu", "piecewise linear gamma ramp: not implemented"); break;
    default:
        if (r - SCRATCH_REG0 < 8 && bit(st.r[SCRATCH_UMSK], (int)(r - SCRATCH_REG0)))
            write_guest(st.r[SCRATCH_ADDR] + (r - SCRATCH_REG0) * 4, __builtin_bswap32(v)), renderer::fence();
    }
}

inline void mark(uint32_t first, uint32_t count)
{
    const uint32_t end = first + count;
    if (end <= ALU_CONSTANTS || first >= CONSTANTS_END) return;
    if (first < ALU_CONSTANTS + 1024) st.dirty |= DIRTY_LOW_CONSTANTS;
    if (first < FETCH_CONSTANTS && end > ALU_CONSTANTS + 1024) st.dirty |= DIRTY_HIGH_CONSTANTS;
    if (first < BOOL_CONSTANTS && end > FETCH_CONSTANTS) st.dirty |= DIRTY_FETCH;
    if (end > BOOL_CONSTANTS) st.dirty |= DIRTY_FLOW;
}

void write_register(uint32_t r, uint32_t v)
{
    if (r >= REGISTER_COUNT) return;
    store(r, v);
    if (r < 0x2000) write_special(r, v);
    else mark(r, 1);
}

void write_registers(uint32_t first, const uint32_t *v, uint32_t count)
{
    if (first >= REGISTER_COUNT) return;
    count = std::min(count, REGISTER_COUNT - first);
    if (first < 0x2000) { for (uint32_t i = 0; i < count; i++) write_register(first + i, v[i]); return; }
    memcpy(&st.r[first], v, (size_t)count * 4);
    mark(first, count);
}

uint32_t constant_register(uint32_t target)                     // SET_CONSTANT and LOAD_ALU_CONSTANT
{
    constexpr uint32_t first[] = {ALU_CONSTANTS, FETCH_CONSTANTS, BOOL_CONSTANTS, LOOP_CONSTANTS, 0x2000};
    const uint32_t kind = bits(target, 16, 8);
    if (kind > 4) { X360_LOG_LIMIT("gpu", 5, "constant write to unknown target %u", kind); return REGISTER_COUNT; }
    return first[kind] + bits(target, 0, 11);
}

// ---- interrupts and vblank ---------------------------------------------------------------------------------------------------------
void raise(uint32_t source, uint32_t processor)
{
    { std::lock_guard guard(interrupt_lock); interrupts.push_back({source, processor}); }
    if (interrupt_signal) dispatch_semaphore_signal(interrupt_signal);
}

uint64_t mach_ticks(double seconds)
{
    static mach_timebase_info_data_t base;
    if (!base.denom) mach_timebase_info(&base);
    return (uint64_t)(seconds * 1e9 * base.denom / base.numer);
}

void make_realtime()                                            // an ordinary thread wakes up milliseconds late
{
    thread_time_constraint_policy_data_t p{(uint32_t)mach_ticks(1.0 / 60), (uint32_t)mach_ticks(0.0005), (uint32_t)mach_ticks(0.003), true};
    thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY, (thread_policy_t)&p, THREAD_TIME_CONSTRAINT_POLICY_COUNT);
}

void deliver(const Interrupt &i)
{
    const uint32_t function = callback_function.load(std::memory_order_acquire);
    if (!function || quitting) return;
    kernel_set_processor((int)i.processor);
    guest_call(function, {i.source, callback_argument.load(std::memory_order_acquire)});
}

// One guest thread for all interrupts: they never overlap, and the command stream goes on meanwhile.
void deliver_interrupts()
{
    make_realtime();
    const uint64_t period = mach_ticks(1.0 / 60);
    uint64_t next = 0;
    while (!quitting)
    {
        dispatch_time_t until = DISPATCH_TIME_FOREVER;
        if (vblank_on)
        {
            const uint64_t now = mach_absolute_time();
            if (!next) next = now + period;
            if (now >= next)
            {
                next += period;
                if (now > next + 6 * period) next = now + period;       // asleep or stopped: time slips, no burst
                {
                    std::lock_guard guard(vblank_lock);
                    vblanks++;
                }
                vblank_signal.notify_all();
                deliver({0, 2});
                continue;
            }
            until = next;                                       // dispatch_time_t counts mach ticks
        }
        if (dispatch_semaphore_wait(interrupt_signal, until)) continue;
        for (;;)
        {
            Interrupt i;
            {
                std::lock_guard guard(interrupt_lock);
                if (interrupts.empty()) break;
                i = interrupts.front(), interrupts.pop_front();
            }
            deliver(i);
        }
    }
    delivery_runs = false;
}

void start_delivery()
{
    if (delivery_started.exchange(true)) return;
    delivery_runs = true;
    guest_thread_create("gpu interrupts", 2, true, deliver_interrupts);
}

// ---- packets -----------------------------------------------------------------------------------------------------------------------
void run_list(uint32_t address, uint32_t dwords, int depth);

uint32_t poll_value(uint32_t info, uint32_t address)
{
    if (!bit(info, 4)) return load(address & (REGISTER_COUNT - 1));
    address &= 0x3FFFFFFF;
    if (capture::active()) capture::touch(address & 0x1FFFFFFC, 4);
    return endian_swap(read_guest(address & 0x1FFFFFFC), address & 3);
}

void wait_reg_mem(const uint32_t *p)
{
    const uint32_t info = p[0], address = p[1], reference = p[2], mask = p[3];
    auto met = [&] { return compare(info, poll_value(info, address) & mask, reference); };
    if (met() || !polls_block) return;
    // The CPU may be waiting for our work before it writes the value.
    if (!null_renderer) renderer::submit();
    const stats::Timer timer(stats::POLL_NS);
    const uint64_t start = mach_absolute_time();
    bool said = false;
    for (int i = 0; !met() && !quitting; i++)
    {
        if (i < 200) __builtin_arm_yield();
        else usleep(50);
        if (!null_renderer) renderer::check_requests();
        if (!said && i % 1000 == 999 && mach_absolute_time() - start > mach_ticks(2))
            said = true, x360_log("gpu", "waiting for %s %08X: is %08X, mask %08X, wanted %u %08X", bit(info, 4) ? "memory" : "register", address, poll_value(info, address), mask, info & 7, reference);
    }
}

void draw()
{
    if (!null_renderer) renderer::draw(st);
}

void finish_swap()
{
    const uint64_t n = swaps.fetch_add(1) + 1;
    if (capture::active()) capture::end();
    const debug::Switches &d = debug::switches;
    // A file named CAPTURE put into the dump folder asks for the next picture
    const bool asked = d.capture != ~0u && !d.dir.empty() && !remove((d.dir + "/CAPTURE").c_str());
    if ((asked || n == d.capture || (d.capture_step && n > d.capture && (n - d.capture) % d.capture_step == 0)) && !null_renderer && !d.dir.empty())
    {
        renderer::forget_all();                                 // so that everything the frame needs is read again
        capture::begin((d.dir + "/frame_" + std::to_string(n) + ".gpu").c_str(), st.r, st.bin_mask, st.bin_select);
    }
}

void event_store(uint32_t address, uint32_t value)              // a fence: earlier work counts as done
{
    if (gpu_options.wide_fence_wait && !null_renderer) renderer::finish();
    write_guest(address & 0x1FFFFFFC, endian_swap(value, address & 3));
    if (!null_renderer) renderer::fence();
}

void load_shader(uint32_t kind, const uint8_t *code, uint32_t dwords)
{
    if (kind > 1) { X360_LOG_LIMIT("gpu", 5, "shader of unknown kind %u", kind); return; }
    if (!null_renderer) renderer::load_shader(kind == 1, code, dwords);
}

// A packet that asks for its tiles is left out when this tile is none of them. But a tiled scene is drawn whole in its first tile, so a draw
// that touches only later ones belongs there too: when they come nothing is drawn. State with a mask is a tile's own (window offset, scissor,
// copy target) and stays left out, and so do copies.
bool left_out(uint32_t opcode)
{
    if (opcode == PM4_XE_SWAP) return true;
    if (st.bin_mask & st.bin_select) return false;
    const bool draws = opcode == PM4_DRAW_INDX || opcode == PM4_DRAW_INDX_2;
    return !draws || !st.bin_mask || bits(st.r[RB_MODECONTROL], 0, 3) == MODE_COPY || debug::switches.tiles || tile_pass(st.r, st.bin_select) != TilePass::First;
}

void packet3(uint32_t header, const uint32_t *p, uint32_t n, int depth)
{
    const uint32_t opcode = bits(header, 8, 7);
    if (bit(header, 0) && left_out(opcode)) return;
    auto needs = [&](uint32_t least) {
        if (n >= least) return true;
        X360_LOG_LIMIT("gpu", 10, "packet %02X is too short: %u", opcode, n);
        return false;
    };
    auto halves = [&](uint64_t &v, bool high) { v = high ? (v & 0xFFFFFFFF) | (uint64_t)p[0] << 32 : (v & ~0xFFFFFFFFull) | p[0]; };
    switch (opcode)
    {
    case PM4_NOP: case PM4_WAIT_FOR_IDLE: case PM4_INVALIDATE_STATE: case PM4_ME_INIT: case PM4_CONTEXT_UPDATE: break;
    case PM4_INDIRECT_BUFFER: case PM4_INDIRECT_BUFFER_PFD: if (needs(2)) run_list(p[0] & 0x1FFFFFFC, bits(p[1], 0, 20), depth + 1); break;

    case PM4_REG_RMW:
        if (needs(3))
        {
            const uint32_t r = bits(p[0], 0, 13), a = bit(p[0], 31) ? load(p[1] & (REGISTER_COUNT - 1)) : p[1], o = bit(p[0], 30) ? load(p[2] & (REGISTER_COUNT - 1)) : p[2];
            write_register(r, (load(r) & a) | o);
        }
        break;
    case PM4_SET_CONSTANT: if (needs(2)) write_registers(constant_register(p[0]), p + 1, n - 1); break;
    case PM4_SET_CONSTANT2: case PM4_SET_SHADER_CONSTANTS: if (needs(2)) write_registers(p[0] & 0xFFFF, p + 1, n - 1); break;
    case PM4_LOAD_ALU_CONSTANT:
        if (needs(3))
        {
            const uint32_t from = p[0] & 0x1FFFFFFC, size = std::min(bits(p[2], 0, 12), (X360_PHYSICAL_SIZE - from) / 4), first = constant_register(p[1]);
            uint32_t v[4096];
            if (capture::active()) capture::touch(from, size * 4);
            memcpy(v, physical(from), (size_t)size * 4);
            for (uint32_t i = 0; i < size; i++) v[i] = __builtin_bswap32(v[i]);
            write_registers(first, v, size);
        }
        break;

    case PM4_IM_LOAD:
        if (needs(2))
        {
            const uint32_t from = p[0] & 0x1FFFFFFC, size = p[1] & 0xFFFF;
            if (from + size * 4 > X360_PHYSICAL_SIZE) break;
            if (capture::active()) capture::touch(from, size * 4);
            load_shader(p[0] & 3, physical(from), size);
        }
        break;
    case PM4_IM_LOAD_IMMEDIATE:
        if (needs(2))
        {
            const uint32_t size = std::min(p[1] & 0xFFFF, n - 2);
            std::vector<uint32_t> code(p + 2, p + 2 + size);
            for (uint32_t &v : code) v = __builtin_bswap32(v);
            load_shader(p[0], (const uint8_t *)code.data(), size);
        }
        break;

    case PM4_DRAW_INDX: case PM4_DRAW_INDX_2:
    {
        const uint32_t skip = opcode == PM4_DRAW_INDX;           // the visibility dword
        if (!needs(skip + 1)) break;
        const uint32_t initiator = p[skip];
        store(VGT_DRAW_INITIATOR, initiator);
        if (bits(initiator, 6, 2) == 0)
        {
            if (!needs(skip + 3)) break;
            store(VGT_DMA_BASE, p[skip + 1]), store(VGT_DMA_SIZE, p[skip + 2]);
        }
        draw();
        break;
    }
    case PM4_VIZ_QUERY:
        if (needs(1))
            if (const uint32_t id = p[0] & 63; bit(p[0], 8)) store(PA_SC_VIZ_QUERY_STATUS_0 + id / 32, load(PA_SC_VIZ_QUERY_STATUS_0 + id / 32) | 1u << (id & 31));
        break;

    case PM4_WAIT_REG_MEM: if (needs(4)) wait_reg_mem(p); break;
    case PM4_REG_TO_MEM: if (needs(2)) write_guest(p[1] & 0x1FFFFFFC, endian_swap(load(p[0] & (REGISTER_COUNT - 1)), p[1] & 3)); break;
    case PM4_MEM_WRITE:
        for (uint32_t i = 1; i < n; i++) write_guest((p[0] & 0x1FFFFFFC) + (i - 1) * 4, endian_swap(p[i], p[0] & 3));
        break;
    case PM4_COND_WRITE:
        if (needs(6) && compare(p[0], poll_value(p[0], p[1]) & p[3], p[2]))
        {
            if (bit(p[0], 8)) write_guest(p[4] & 0x1FFFFFFC, endian_swap(p[5], p[4] & 3));
            else write_register(p[4] & (REGISTER_COUNT - 1), p[5]);
        }
        break;

    case PM4_EVENT_WRITE: if (needs(1)) store(VGT_EVENT_INITIATOR, p[0] & 63); break;
    case PM4_EVENT_WRITE_SHD:
        if (needs(3))
        {
            store(VGT_EVENT_INITIATOR, p[0] & 63);
            event_store(p[1], bit(p[0], 31) ? (uint32_t)(swaps + gpu_vblank_count()) : p[2]);
        }
        break;
    case PM4_EVENT_WRITE_EXT:
        if (needs(2))
        {
            store(VGT_EVENT_INITIATOR, p[0] & 63);
            const uint32_t to = p[1] & 0x1FFFFFFC;               // all of the screen: x and y in 8 pixels, z
            write_guest(to, __builtin_bswap32(0 << 16 | 1024)), write_guest(to + 4, __builtin_bswap32(0 << 16 | 1024)), write_guest(to + 8, __builtin_bswap32(0 << 16 | 1));
        }
        break;
    case PM4_EVENT_WRITE_ZPD:
        if (needs(1)) store(VGT_EVENT_INITIATOR, p[0] & 63);
        if (const uint32_t to = st.r[RB_SAMPLE_COUNT_ADDR] & 0x1FFFFFE0; !null_renderer) renderer::sample_report(to);
        else for (uint32_t i = 0; i < 8; i++) write_guest(to + (i ^ 1) * 4, 0);
        break;

    case PM4_INTERRUPT:
        if (needs(1)) for (uint32_t cpu = 0; cpu < 6; cpu++) if (bit(p[0], (int)cpu)) raise(1, cpu);
        break;
    case PM4_SET_BIN_MASK: if (needs(2)) st.bin_mask = (uint64_t)p[0] << 32 | p[1]; break;
    case PM4_SET_BIN_SELECT: if (needs(2)) st.bin_select = (uint64_t)p[0] << 32 | p[1]; break;
    case PM4_SET_BIN_MASK_LO: case PM4_SET_BIN_MASK_HI: if (needs(1)) halves(st.bin_mask, opcode == PM4_SET_BIN_MASK_HI); break;
    case PM4_SET_BIN_SELECT_LO: case PM4_SET_BIN_SELECT_HI: if (needs(1)) halves(st.bin_select, opcode == PM4_SET_BIN_SELECT_HI); break;

    case PM4_XE_SWAP:                                           // signature, front buffer, width, height, fetch constant
        if (needs(10) && p[0] == SWAP_SIGNATURE)
        {
            if (null_renderer || !renderer::swap(p + 4, p[2], p[3], ramp, (uint32_t)swaps + 1)) picture_ready();
        }
        break;
    default: X360_LOG_LIMIT("gpu", 20, "unknown packet %02X with %u dwords", opcode, n);
    }
}

// Runs one packet of a list in host order. Returns the dwords it took, 0 when it does not fit.
uint32_t run_packet(const uint32_t *d, uint32_t left, int depth)
{
    const uint32_t header = d[0], type = header >> 30;
    if (!header || type == 2) return 1;                         // filler
    const uint32_t n = type == 1 ? 2 : bits(header, 16, 14) + 1;
    if (n >= left) { X360_LOG_LIMIT("gpu", 10, "packet %08X reaches past its list", header); return 0; }
    const bool swap = type == 3 && bits(header, 8, 7) == PM4_XE_SWAP && !bit(header, 0);
    if (type == 0)
    {
        const uint32_t first = bits(header, 0, 15);
        if (bit(header, 15)) for (uint32_t i = 0; i < n; i++) write_register(first, d[1 + i]);
        else write_registers(first, d + 1, n);
    }
    else if (type == 1) write_register(bits(header, 0, 11), d[1]), write_register(bits(header, 11, 11), d[2]);
    else packet3(header, d + 1, n, depth);
    if (capture::active())
    {
        const uint32_t opcode = type == 3 ? bits(header, 8, 7) : 0;
        if (opcode != PM4_INDIRECT_BUFFER && opcode != PM4_INDIRECT_BUFFER_PFD) capture::packet(d, n + 1);     // nested packets are there by themselves
    }
    if (swap) finish_swap();
    return n + 1;
}

void run_list(uint32_t address, uint32_t dwords, int depth)
{
    if (!dwords) return;
    if (depth > 8 || (uint64_t)address + (uint64_t)dwords * 4 > X360_PHYSICAL_SIZE) { X360_LOG_LIMIT("gpu", 10, "bad command list %08X, %u dwords, depth %d", address, dwords, depth); return; }
    static std::vector<uint32_t> lists[9];                      // a copy in host order: the game may reuse the list
    std::vector<uint32_t> &list = lists[depth];
    list.resize(dwords);
    memcpy(list.data(), physical(address), (size_t)dwords * 4);
    for (uint32_t &v : list) v = __builtin_bswap32(v);
    if (!null_renderer) renderer::check_requests();
    for (uint32_t at = 0; at < dwords && !quitting;)
    {
        const uint32_t took = run_packet(&list[at], dwords - at, depth);
        if (!took) break;
        at += took;
    }
}

// ---- the ring ------------------------------------------------------------------------------------------------------------------------
void run_ring()
{
    pthread_setname_np("gpu commands");
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    pages::own_this_thread();
    uint32_t read = 0, base = 0, set = 0;
    std::vector<uint32_t> packet;
    int idle = 0;
    uint64_t idle_since = 0;
    while (!quitting)
    {
        const uint32_t times = ring_set.load(std::memory_order_acquire);
        const uint32_t size = ring_dwords.load(std::memory_order_acquire), now = ring_base.load(std::memory_order_acquire);
        const uint32_t end = size ? write_pointer.load(std::memory_order_acquire) % size : 0;
        if (times & 1 || ring_set.load(std::memory_order_acquire) != times) continue;
        if (times != set) set = times, base = now, read = 0;
        const uint32_t available = size ? (end + size - read) % size : 0;
        auto word = [&](uint32_t i) { return __builtin_bswap32(read_guest(base + (read + i) % size * 4)); };
        const uint32_t header = available ? word(0) : 0, type = header >> 30, n = !header || type == 2 ? 1 : type == 1 ? 3 : bits(header, 16, 14) + 2;
        if (available && n > available) X360_LOG_LIMIT("gpu", 10, "ring: packet %08X needs %u dwords, %u are there: waiting", header, n, available);
        if (n > available)                                      // nothing, or a packet that is not complete yet
        {
            if (!null_renderer) renderer::check_requests();
            if (!idle && stats::on) idle_since = stats::now();
            if (++idle < 2000) { __builtin_arm_yield(); continue; }
            ring_waits.store(true, std::memory_order_seq_cst);
            if (write_pointer.load(std::memory_order_seq_cst) % std::max(size, 1u) == end && !quitting)
                // Nothing for a while: let the GPU have what is recorded.
                if (dispatch_semaphore_wait(ring_signal, dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_MSEC)) && !null_renderer)
                {
                    const Pool pool;
                    renderer::submit();
                }
            ring_waits.store(false, std::memory_order_relaxed);
            continue;
        }
        if (idle && idle_since) stats::add(stats::IDLE_NS, stats::now() - idle_since);
        idle = 0;
        packet.resize(n);
        for (uint32_t i = 0; i < n; i++) packet[i] = word(i);
        read = (read + n) % size;
        // "Fetched up to here": D3D only looks for room.
        if (const uint32_t to = writeback_address.load(std::memory_order_relaxed)) write_guest(to, __builtin_bswap32(read));
        const Pool pool;
        run_packet(packet.data(), n, 0);
    }
}
} // namespace

State &state() { return st; }
void picture_ready()
{
    std::function<void()> listener;
    { std::lock_guard guard(listener_lock); listener = swap_listener; }
    if (listener) listener();
}

uint64_t swap_count() { return swaps; }

void execute(const uint32_t *d, uint32_t count)
{
    for (uint32_t at = 0; at < count;)
    {
        const uint32_t took = run_packet(d + at, count - at, 0);
        if (!took) break;
        at += took;
    }
}

static bool start_renderer(void *device, const std::string &cache_dir, std::string &error)
{
    debug::read_switches();
    debug::begin_frame(0);
    memset(st.r, 0, sizeof st.r);
    st.r[RB_EDRAM_TIMING] = 0x08100748, st.r[MEMORY_CONTROLLER] = 0x0000200E, st.r[D1_V_COUNTER] = 720, st.r[D1_VBLANK_STATUS] = 1, st.r[D1_VIEWPORT_SIZE] = 0x050002D0;
    st.r[DC_LUT_WRITE_EN_MASK] = 7;
    st.dirty = DIRTY_ALL, st.bin_mask = st.bin_select = ~0ull;
    swaps = 0, quitting = false, ramp = {};
    null_renderer = !device || debug::switches.null;
    own_renderer = !null_renderer;
    return null_renderer || renderer::start(device, cache_dir, error);
}

bool start_without_ring(void *device, std::string &error, const std::string &cache_dir)
{
    polls_block = false;
    return start_renderer(device, cache_dir, error);
}

void stop_without_ring()
{
    if (own_renderer) renderer::stop();
    own_renderer = false, polls_block = true;
}

void set_registers(const uint32_t *registers, uint64_t bin_mask, uint64_t bin_select)
{
    memcpy(st.r, registers, sizeof st.r);
    st.dirty = DIRTY_ALL, st.bin_mask = bin_mask, st.bin_select = bin_select;
}
} // namespace gpu

using namespace gpu;

bool gpu_init(void *metal_device, const std::string &cache_dir, std::string &error)
{
    if (!ring_signal) ring_signal = dispatch_semaphore_create(0), interrupt_signal = dispatch_semaphore_create(0);
    if (!start_renderer(metal_device, cache_dir, error)) return false;
    if (null_renderer) x360_log("gpu", "commands are read, nothing is drawn");
    static bool registers_known = false;
    if (!registers_known) registers_known = true, cpu_add_mmio(0x7FC80000, 0x7FCFFFFF, gpu_mmio_read, gpu_mmio_write);
    ring_base = 0, ring_dwords = 0, write_pointer = 0, writeback_address = 0;
    ring_thread = std::thread(run_ring);
    return true;
}

void gpu_shutdown()
{
    quitting = true;
    if (ring_signal) dispatch_semaphore_signal(ring_signal), dispatch_semaphore_signal(interrupt_signal);
    if (ring_thread.joinable()) ring_thread.join();
    for (int i = 0; delivery_runs && i < 500; i++) usleep(1000);        // it may be inside the game's code
    if (own_renderer) renderer::stop();
    own_renderer = false, delivery_started = false, vblank_on = false;
}

void gpu_set_ring(uint32_t physical_address, uint32_t size_bytes)
{
    ring_set++;
    write_pointer = 0;
    ring_dwords = size_bytes / 4;
    ring_base = physical_address & 0x1FFFFFFC;
    ring_set++;
}
void gpu_set_read_pointer_writeback(uint32_t physical_address, uint32_t) { writeback_address = physical_address & 0x1FFFFFFC; }
void gpu_set_interrupt_callback(uint32_t function, uint32_t argument)
{
    callback_argument.store(argument, std::memory_order_release);
    callback_function.store(function, std::memory_order_release);
    if (function) start_delivery();
}

uint32_t gpu_mmio_read(uint32_t address) { return load((address - MMIO_BASE) / 4 & (REGISTER_COUNT - 1)); }

void gpu_mmio_write(uint32_t address, uint32_t value)           // may run inside the fault handler
{
    const uint32_t r = (address - MMIO_BASE) / 4 & (REGISTER_COUNT - 1);
    store(r, r == COHER_STATUS_HOST ? value & 0x7FFFFFFF : value);
    if (r != CP_RB_WPTR) return;
    write_pointer.store(value, std::memory_order_seq_cst);
    if (ring_waits.load(std::memory_order_seq_cst)) dispatch_semaphore_signal(ring_signal);
}

void gpu_write_swap_packet(uint32_t *to, uint32_t front_buffer, const uint32_t fetch[6], uint32_t width, uint32_t height)
{
    uint32_t d[64], n = 0;
    uint32_t constant[6];
    memcpy(constant, fetch, sizeof constant);
    constant[1] = (constant[1] & 0xFFF) | (front_buffer & 0x1FFFF000);  // it must name the physical address
    d[n++] = packet0(FETCH_CONSTANTS, 6);
    for (uint32_t v : constant) d[n++] = v;
    d[n++] = gpu::packet3(PM4_XE_SWAP, 10);
    d[n++] = SWAP_SIGNATURE, d[n++] = front_buffer, d[n++] = width, d[n++] = height;
    for (uint32_t v : constant) d[n++] = v;
    while (n < 64) d[n++] = PACKET2;
    for (uint32_t i = 0; i < 64; i++) to[i] = __builtin_bswap32(d[i]);
}

void gpu_start_vblank()
{
    vblank_on = true;
    start_delivery();
    dispatch_semaphore_signal(interrupt_signal);
}

uint64_t gpu_vblank_count()
{
    std::lock_guard guard(vblank_lock);
    return vblanks;
}

uint64_t gpu_wait_vblank(uint64_t count)
{
    std::unique_lock guard(vblank_lock);
    vblank_signal.wait_for(guard, std::chrono::milliseconds(200), [&] { return vblanks >= count || quitting; });
    return vblanks;
}

GpuPicture gpu_picture()
{
    GpuPicture p{};
    if (own_renderer) p.texture = renderer::picture(p.width, p.height, p.frame);
    return p;
}

void gpu_set_swap_listener(std::function<void()> listener)
{
    std::lock_guard guard(listener_lock);
    swap_listener = std::move(listener);
}
