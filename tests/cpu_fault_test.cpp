// SPDX-License-Identifier: MIT
// The fault handler: unaligned ordered accesses, device registers, the window at 0xE0000000, watched pages, the clock.
#include "../engine/x360/cpu/cpu.h"
#include "../engine/x360/kernel/memory.h"
#include "x360_memory.h"
#include "ppc_config.h"
#include "ppc_context.h"
#include <arm_neon.h>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <sys/mman.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

static int failures, checks;
static void equal(const char *name, uint64_t got, uint64_t want)
{
    checks++;
    if (got == want) return;
    failures++;
    printf("FAIL %s: %llx, want %llx\n", name, (unsigned long long)got, (unsigned long long)want);
}
static uint32_t device_address, device_value;
static std::atomic<int> opened;

// A crash while other threads make misaligned accesses all the time: the report must come out whole.
static std::string crash_report()
{
    int out[2];
    if (pipe(out)) return "";
    const pid_t child = fork();
    if (!child)
    {
        dup2(out[1], 1), dup2(out[1], 2);
        cpu_install_fault_handler();
        std::atomic<int> running = 0;
        for (int i = 0; i < 4; i++)
            std::thread([&running, base = x360_base] { cpu_thread_setup(); running++; for (;;) PPC_LOAD_U64(0x1001E); }).detach();
        while (running < 4) usleep(100);
        *(volatile uint32_t *)(x360_base + 0x40) = 1;
        _exit(0);
    }
    close(out[1]);
    std::string text;
    char part[4096];
    for (ssize_t n; (n = read(out[0], part, sizeof part)) > 0;) text.append(part, n);
    close(out[0]);
    int status = 0;
    waitpid(child, &status, 0);
    return WIFSIGNALED(status) ? text : "";
}

int main()
{
    std::string error;
    if (!memory_init(error)) { puts(error.c_str()); return 1; }
    cpu_install_fault_handler();
    uint8_t *base = x360_base;

    // Games copy matrices of words with eight ld and std: that must not cost a signal each.
    PPC_STORE_U64(0x1004C, 0x1112131415161718);
    equal("two words", PPC_LOAD_U64(0x1004C), 0x1112131415161718);
    equal("the first of two words", PPC_LOAD_U32(0x1004C), 0x11121314);
    equal("the second", PPC_LOAD_U32(0x10050), 0x15161718);
    equal("no fault for two words", cpu_fault_counts().unaligned, 0);

    PPC_STORE_U32(0x1000E, 0x11223344);
    PPC_STORE_U64(0x1001C, 0x0102030405060708);
    PPC_STORE_U16(0x1002F, 0xBEEF);
    equal("unaligned 32", PPC_LOAD_U32(0x1000E), 0x11223344);
    equal("unaligned 64", PPC_LOAD_U64(0x1001C), 0x0102030405060708);
    equal("unaligned 16", PPC_LOAD_U16(0x1002F), 0xBEEF);
    equal("unaligned bytes", base[0x10010], 0x33);
    PPC_STORE_U64(0x1006D, 0x2122232425262728);
    equal("odd 64", PPC_LOAD_U64(0x1006D), 0x2122232425262728);
    if (X360_ORDERED) equal("faults counted", cpu_fault_counts().unaligned >= 4, 1);

    cpu_add_mmio(0x7FC80000, 0x7FC8FFFF, [](uint32_t a) { device_address = a; return 0xCAFE0001u; }, [](uint32_t a, uint32_t v) { device_address = a; device_value = v; });
    equal("device read", PPC_LOAD_U32(0x7FC80714), 0xCAFE0001u);
    equal("device address", device_address, 0x7FC80714);
    PPC_STORE_U32(0x7FC80010, 0x1234ABCD);
    equal("device write", device_value, 0x1234ABCD);
    PPC_MM_STORE_U32(0x7FC80014, 7);
    equal("device store", device_value, 7);

    const uint32_t block = memory_alloc_physical(0x20000, 0x10000);
    equal("physical address", block >= 0xA0000000u && block < 0xC0000000u, 1);
    PPC_STORE_U32(block + 0x1000, 0x55AA55AA);
    equal("second window", PPC_LOAD_U32(block + 0x20000000 + 0x1000), 0x55AA55AA);
    equal("shifted window", PPC_LOAD_U32(0xE0000000 + to_physical(block)), 0x55AA55AA);
    PPC_STORE_U32(0xE0000004 + to_physical(block), 0x01020304);
    equal("shifted store", PPC_LOAD_U32(block + 0x1004), 0x01020304);

    memory_set_watch_listener([](uint32_t, uint32_t, bool now) { opened += now; });
    memory_watch(to_physical(block), 0x10000);
    equal("watched read", PPC_LOAD_U32(block + 0x1000), 0x55AA55AA);
    equal("read does not open", opened, 0);
    vst1q_u8(base + block + 0x20000000 + 0x20, vdupq_n_u8(9));
    equal("write opens", opened, 1);
    PPC_STORE_U32(block + 0x24, 3);
    equal("once", opened, 1);
    PPC_STORE_U32(block + 0x7FFE, 0xA1A2A3A4);      // crosses into the next watched page
    equal("both pages", opened, 3);
    equal("crossing value", PPC_LOAD_U32(block + 0x7FFE), 0xA1A2A3A4);
    memory_will_write(block, 0x10000);
    equal("the rest", opened, 4);
    memset(base + block, 0, 0x10000);

    const uint32_t a = virtual_reserve(0, 0x5000, 4, false, false), b = virtual_reserve(0, 0x20000, 4, true, false);
    equal("small pages", a && a < 0x40000000, 1);
    equal("large pages", b >= 0x40000000, 1);
    equal("commit", virtual_commit(a, 0x5000, 4), 1);
    memset(base + a, 7, 0x5000);
    equal("release", virtual_release(a), 0x5000);
    equal("again", virtual_reserve(a, 0x5000, 4, false, false), a);
    equal("zero again", base[a] | base[a + 0x4FFF], 0);
    const uint32_t p1 = physical_alloc(0x100000, 0x100000, 0, ~0u, 4), p2 = physical_alloc(0x1000, 0x1000, 0, 0x0FFFFFFF, 4);
    equal("aligned", p1 & 0xFFFFF, 0);
    equal("below", p2 < 0x10000000, 1);
    equal("size", physical_allocation_size(p1), 0x100000);
    equal("free", physical_free(p1), 1);
    const uint32_t h1 = memory_alloc(100), h2 = memory_alloc(100, 0x1000);
    memory_free(h1);
    equal("host heap reuse", memory_alloc(100), h1);
    equal("host heap align", h2 & 0xFFF, 0);

    PPCContext ctx = {};
    cpu_set_context(&ctx);
    ctx.r1.u64 = 0x20000;
    mmap(base + PPC_IMAGE_BASE, 0x20000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0);
    PPC_LOOKUP_FUNC(base, 0x82000100) = [](PPCContext &__restrict c, uint8_t *) { c.r3.u64 = c.r3.u64 * 1000 + c.r4.u64 * 100 + c.r5.u64 * 10 + (c.r1.u32 < 0x20000); c.r30.u64 = 9; };
    equal("guest call", guest_call(0x82000100, {1, 2, 3}), 1231);
    equal("guest call keeps the caller's registers", ctx.r30.u64 + ctx.r1.u64, 0x20000);

    int whole = 0;
    for (int i = 0; i < 5; i++)
    {
        const std::string report = crash_report();
        whole += report.find("crash: signal") != std::string::npos && report.find("stack:") != std::string::npos;
    }
    equal("crash reports beside busy threads", whole, 5);

    const uint64_t t = x360_timebase();
    usleep(100000);
    const uint64_t passed = x360_timebase() - t;
    equal("clock rate", passed > 4900000 && passed < 6500000, 1);
    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
