// SPDX-License-Identifier: MIT
#include "cpu.h"
#include "../kernel/memory.h"
#include "x360_memory.h"
#include "ppc_config.h"
#include "ppc_context.h"
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <execinfo.h>
#include <mach/mach_time.h>
#include <mutex>
#include <pthread.h>
#include <signal.h>
#include <string>
#include <sys/mman.h>
#include <sys/ucontext.h>
#include <unistd.h>

// ---- log ----------------------------------------------------------------------------------------------------------------

static uint64_t nanoseconds()
{
    static const mach_timebase_info_data_t info = [] { mach_timebase_info_data_t i; mach_timebase_info(&i); return i; }();
    return (uint64_t)((unsigned __int128)mach_absolute_time() * info.numer / info.denom);
}
static const uint64_t start_time = nanoseconds();

static void write_line(const char *part, const char *format, va_list arguments)
{
    char line[2048];
    int n = snprintf(line, sizeof line, "[%9.3f] %-6s ", (nanoseconds() - start_time) / 1e9, part);
    n += vsnprintf(line + n, sizeof line - n - 1, format, arguments);
    n = std::min<int>(n, sizeof line - 2);
    line[n++] = '\n';
    (void)!write(STDERR_FILENO, line, n);
}

void x360_log(const char *part, const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    write_line(part, format, arguments);
    va_end(arguments);
}

void x360_fatal(const char *part, const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    write_line(part, format, arguments);
    va_end(arguments);
    cpu_report("fatal error");
    _exit(3);
}

bool x360_env(const char *name)
{
    const char *value = getenv((std::string("X360_") + name).c_str());
    return value && *value && strcmp(value, "0");
}

// ---- clock --------------------------------------------------------------------------------------------------------------

static std::atomic<uint64_t> clock_left_out{0}, clock_paused_at{0};

extern "C" uint64_t x360_timebase(void)
{
    const uint64_t paused = clock_paused_at.load(std::memory_order_acquire);
    const uint64_t now = (paused ? paused : nanoseconds()) - clock_left_out.load(std::memory_order_relaxed) - start_time;
    return (uint64_t)((unsigned __int128)now * X360_TIMEBASE_HZ / 1000000000) + X360_TIMEBASE_HZ;   // never 0 for the game
}

void cpu_pause_clock(bool paused)
{
    if (paused == (clock_paused_at.load() != 0)) return;
    if (paused) { clock_paused_at = nanoseconds(); return; }
    clock_left_out += nanoseconds() - clock_paused_at.load();
    clock_paused_at.store(0, std::memory_order_release);
}

// ---- calls --------------------------------------------------------------------------------------------------------------

static thread_local PPCContext *current;

PPCContext *guest_context() { return current; }
void cpu_set_context(PPCContext *context) { current = context; }

uint64_t guest_call(uint32_t address, std::initializer_list<uint64_t> arguments)
{
    PPCContext &ctx = *current;
    uint8_t *base = x360_base;
    const PPCContext saved = ctx;
    ctx.r1.u64 = (saved.r1.u32 - 0x200) & ~0xFu;              // below what the interrupted function may still use
    PPC_STACK_STORE_U32(ctx.r1.u32, saved.r1.u32);
    PPCRegister *const registers[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
    int n = 0;
    for (uint64_t argument : arguments) registers[n++]->u64 = argument;
    PPC_CALL_INDIRECT_FUNC(address);
    const uint64_t result = ctx.r3.u64;
    const uint32_t fpscr = ctx.fpscr.csr;                     // the host's mode as the callee left it
    ctx = saved;
    ctx.fpscr.csr = fpscr;
    return result;
}

extern "C" void x360_bad_call(PPCContext &ctx, uint8_t *, uint32_t target)
{
    static std::atomic<int> count{0};
    if (count.fetch_add(1) < 50)
    {
        x360_log("cpu", "call to %08X, which is no function (lr %08X)", target, (uint32_t)ctx.lr);
        cpu_report("bad call");
    }
    ctx.r3.u64 = 0;
}

void cpu_report(const char *reason)
{
    if (const PPCContext *ctx = current)
    {
        x360_log("cpu", "%s; guest lr %08X ctr %08X", reason, (uint32_t)ctx->lr, ctx->ctr.u32);
        x360_log("cpu", "r0 %08X r1 %08X r3 %08X r4 %08X r5 %08X r6 %08X r7 %08X r8 %08X r9 %08X r10 %08X r11 %08X r12 %08X r13 %08X", ctx->r0.u32,
                 ctx->r1.u32, ctx->r3.u32, ctx->r4.u32, ctx->r5.u32, ctx->r6.u32, ctx->r7.u32, ctx->r8.u32, ctx->r9.u32, ctx->r10.u32, ctx->r11.u32,
                 ctx->r12.u32, ctx->r13.u32);
        x360_log("cpu", "r28 %08X r29 %08X r30 %08X r31 %08X", ctx->r28.u32, ctx->r29.u32, ctx->r30.u32, ctx->r31.u32);
    }
    else x360_log("cpu", "%s, on a host thread", reason);
    void *frames[48];
    const int n = backtrace(frames, 48);
    std::string line;
    for (int i = 1; i < n; i++)                               // translated functions carry their guest address as name
    {
        Dl_info info;
        const char *name = dladdr(frames[i], &info) && info.dli_sname ? info.dli_sname : "?";
        if (!strncmp(name, "__imp__", 7)) name += 7;
        line += std::string(" ") + name;
    }
    x360_log("cpu", "stack:%s", line.c_str());
}

// ---- faults -------------------------------------------------------------------------------------------------------------

namespace
{
struct Mmio { uint32_t first, last; MmioRead read; MmioWrite write; };
Mmio mmio[4];
std::atomic<int> mmio_count{0};
std::atomic<uint64_t> count_unaligned, count_mmio, count_watch, count_shifted;

struct Access
{
    bool write = false, vector = false, sign = false, sign_to_32 = false;
    int size = 0, rt = 0, pair = -1;
    int base = -1, write_back = 0;    // for the pre- and post-index forms
};

bool decode(uint32_t w, Access &a)
{
    a.rt = w & 31;
    const int size = w >> 30;
    if ((w & 0x3FFFFC00) == 0x38BFC000 || (w & 0x3FFFFC00) == 0x08DFFC00) { a.size = 1 << size; return true; }                 // ldapr, ldar
    if ((w & 0x3FFFFC00) == 0x089FFC00) { a.size = 1 << size; a.write = true; return true; }                                  // stlr
    if ((w & 0x3F200C00) == 0x19000000 || ((w & 0x3B000000) == 0x39000000) || ((w & 0x3B200000) == 0x38000000) ||
        ((w & 0x3B200C00) == 0x38200800))                                                                                    // stlur/ldapur, ldr/str
    {
        const int opc = (w >> 22) & 3;
        a.vector = (w & 0x3F200C00) != 0x19000000 && (w >> 26 & 1);
        if (a.vector) { a.size = opc & 2 ? 16 : 1 << size; a.write = !(opc & 1); }
        else
        {
            a.size = 1 << size;
            a.write = opc == 0;
            a.sign = opc >= 2;
            a.sign_to_32 = opc == 3;
            if (size == 3 && opc == 2) return false;      // prefetch
        }
        if ((w & 0x3B200000) == 0x38000000 && (w >> 10 & 1)) { a.base = (w >> 5) & 31; a.write_back = (int32_t)(w << 11) >> 23; }
        return true;
    }
    if ((w & 0x3A000000) == 0x28000000 && (w >> 23 & 3) != 0)                                                                 // ldp, stp
    {
        a.vector = w >> 26 & 1;
        a.size = a.vector ? 4 << size : (size == 2 ? 8 : 4);
        if (!a.vector && size == 1) return false;
        a.write = !(w >> 22 & 1);
        a.pair = (w >> 10) & 31;
        if (w >> 23 & 1) { a.base = (w >> 5) & 31; a.write_back = ((int32_t)(w << 10) >> 25) * a.size; }
        return true;
    }
    return false;
}

uint64_t *general(ucontext_t *uc, int n)
{
    auto &s = uc->uc_mcontext->__ss;
    return n < 29 ? &s.__x[n] : n == 29 ? &s.__fp : n == 30 ? &s.__lr : nullptr;
}

void store_register(ucontext_t *uc, const Access &a, int rt, const uint8_t *bytes)
{
    if (a.vector)
    {
        __uint128_t v = 0;
        memcpy(&v, bytes, a.size);
        uc->uc_mcontext->__ns.__v[rt] = v;
        return;
    }
    uint64_t v = 0;
    memcpy(&v, bytes, a.size);
    if (a.sign)
    {
        const int shift = 64 - 8 * a.size;
        v = (uint64_t)((int64_t)(v << shift) >> shift);
        if (a.sign_to_32) v = (uint32_t)v;
    }
    if (uint64_t *r = general(uc, rt)) *r = v;
}

void load_register(ucontext_t *uc, const Access &a, int rt, uint8_t *bytes)
{
    if (a.vector) { memcpy(bytes, &uc->uc_mcontext->__ns.__v[rt], a.size); return; }
    const uint64_t *r = general(uc, rt), v = r ? *r : 0;
    memcpy(bytes, &v, a.size);
}

// Does the access by hand at another host address, byte by byte.
void perform(ucontext_t *uc, const Access &a, uint8_t *at)
{
    for (int i = 0; i < (a.pair >= 0 ? 2 : 1); i++, at += a.size)
    {
        uint8_t bytes[16];
        if (a.write) { load_register(uc, a, i ? a.pair : a.rt, bytes); memcpy(at, bytes, a.size); }
        else { memcpy(bytes, at, a.size); store_register(uc, a, i ? a.pair : a.rt, bytes); }
    }
}

void finish(ucontext_t *uc, const Access &a)
{
    if (a.base >= 0) { if (uint64_t *r = general(uc, a.base)) *r += a.write_back; else uc->uc_mcontext->__ss.__sp += a.write_back; }
    uc->uc_mcontext->__ss.__pc += 4;
}

bool do_mmio(ucontext_t *uc, const Access &a, uint32_t address)
{
    for (int i = 0; i < mmio_count.load(std::memory_order_acquire); i++)
    {
        if (address < mmio[i].first || address > mmio[i].last || a.vector || a.pair >= 0) continue;
        uint8_t bytes[8] = {};
        if (a.write)
        {
            load_register(uc, a, a.rt, bytes);                // the code has swapped the value already
            uint32_t v;
            memcpy(&v, bytes, 4);
            if (a.size == 4) mmio[i].write(address, __builtin_bswap32(v));
            else x360_log("cpu", "device write of %d bytes at %08X", a.size, address);
        }
        else
        {
            const uint32_t v = __builtin_bswap32(mmio[i].read(address & ~3u));
            memcpy(bytes, (const uint8_t *)&v + (address & 3), a.size < 4 ? a.size : 4);
            store_register(uc, a, a.rt, bytes);
        }
        return true;
    }
    return false;
}

void on_fault(int number, siginfo_t *info, void *context)
{
    auto *uc = (ucontext_t *)context;
    const int saved_errno = errno;
    const uint64_t host = (uint64_t)info->si_addr, offset = host - (uint64_t)x360_base;
    const uint32_t *pc = (const uint32_t *)uc->uc_mcontext->__ss.__pc;
    if (x360_base && offset < 0x100000000ull)
    {
        const uint32_t address = (uint32_t)offset;
        Access access;
        const bool known = decode(*pc, access);
        const int bytes = access.size * (access.pair >= 0 ? 2 : 1);
        if (known && address >= 0x7F000000u && address < 0x80000000u && do_mmio(uc, access, address))
        {
            count_mmio.fetch_add(1, std::memory_order_relaxed);
            finish(uc, access);
            errno = saved_errno;
            return;
        }
        if (known && address >= 0xE0000000u && address < 0xFFFF0000u)
        {
            const uint32_t at = 0xA0000000u + to_physical(address);
            if (access.write) memory_will_write(at, bytes);
            perform(uc, access, x360_base + at);
            if (count_shifted.fetch_add(1, std::memory_order_relaxed) == 0) x360_log("cpu", "access to the window at E0000000: %08X", address);
            finish(uc, access);
            errno = saved_errno;
            return;
        }
        // An ordered access that crosses 16 bytes. The page itself may be watched as well.
        if (known && bytes <= 8 && (address & 15) + bytes > 16 && address >= 0x10000 && address < 0xE0000000u &&
            !(address >= 0x7F000000u && address < 0x82000000u))
        {
            if (access.write) memory_will_write(address, bytes);
            __atomic_thread_fence(__ATOMIC_SEQ_CST);
            perform(uc, access, x360_base + address);
            __atomic_thread_fence(__ATOMIC_SEQ_CST);
            count_unaligned.fetch_add(1, std::memory_order_relaxed);
            finish(uc, access);
            errno = saved_errno;
            return;
        }
        if (memory_handle_fault(address))
        {
            count_watch.fetch_add(1, std::memory_order_relaxed);
            errno = saved_errno;
            return;
        }
    }
    // The other threads go on meanwhile and still need this handler: the signals get their default action only after the report.
    static std::atomic<pthread_t> reporter;
    pthread_t nobody = nullptr;
    auto let_it_crash = [] { for (int n : {SIGSEGV, SIGBUS, SIGILL, SIGTRAP}) signal(n, SIG_DFL); };       // on return the access faults again
    if (!reporter.compare_exchange_strong(nobody, pthread_self()))
    {
        if (nobody == pthread_self()) { let_it_crash(); return; }
        for (;;) pause();                                     // a second crash: the first one ends the process
    }
    Dl_info at;
    const char *name = dladdr(pc, &at) && at.dli_sname ? at.dli_sname : "?";
    x360_log("cpu", "crash: signal %d at %s (host pc %p, instruction %08X), address %s%llX", number, name, (const void *)pc,
             number == SIGTRAP || number == SIGILL ? 0 : *pc, offset < 0x100000000ull ? "guest " : "host ", offset < 0x100000000ull ? offset : host);
    cpu_report("crash");
    let_it_crash();
}
} // namespace

void cpu_install_fault_handler()
{
    struct sigaction action = {};
    action.sa_sigaction = on_fault;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK;                // other signals stay blocked by default: none matter here
    for (int number : {SIGSEGV, SIGBUS, SIGILL, SIGTRAP}) sigaction(number, &action, nullptr);
    cpu_thread_setup();
}

void cpu_thread_setup()
{
    static thread_local bool done;
    if (done) return;
    done = true;
    constexpr size_t size = 128 * 1024;
    stack_t stack = {};
    stack.ss_sp = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    stack.ss_size = size;
    if (stack.ss_sp == MAP_FAILED) return;
    sigaltstack(&stack, nullptr);
    static pthread_key_t key = [] { pthread_key_t k; pthread_key_create(&k, [](void *p) {
        stack_t off = {}; off.ss_flags = SS_DISABLE; off.ss_size = size; sigaltstack(&off, nullptr); munmap(p, size); }); return k; }();
    pthread_setspecific(key, stack.ss_sp);
}

void cpu_add_mmio(uint32_t first, uint32_t last, MmioRead read, MmioWrite write)
{
    static std::mutex lock;
    std::lock_guard guard(lock);
    const int n = mmio_count.load();
    if (n == 4) x360_fatal("cpu", "too many device ranges");
    mmio[n] = {first, last, read, write};
    mmio_count.store(n + 1, std::memory_order_release);
}

extern "C" void x360_mmio_store(uint8_t *base, uint32_t address, uint32_t value)
{
    for (int i = 0; i < mmio_count.load(std::memory_order_acquire); i++)
        if (address >= mmio[i].first && address <= mmio[i].last) { mmio[i].write(address, value); return; }
    PPC_STORE_U32(address, value);
}

FaultCounts cpu_fault_counts() { return {count_unaligned, count_mmio, count_watch, count_shifted}; }
