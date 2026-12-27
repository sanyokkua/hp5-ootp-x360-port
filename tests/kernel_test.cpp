// SPDX-License-Identifier: MIT
// Calls the kernel through its exports, as translated code does, from guest threads. See kernel_test.sh.
#include "cpu.h"
#include "kernel/memory.h"
#include "x360_memory.h"
#include "ppc_config.h"
#include "ppc_context.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

// ---- the other parts of the runtime ------------------------------------------------------------------------------------------------------
static uint16_t rumble_low;
bool input_read(int user, PadState &state) { state = {7, 0x1000, 1, 2, -3, 4, 5, 6}; return user == 0; }
void input_rumble(int, uint16_t low, uint16_t) { rumble_low = low; }
void gpu_set_ring(uint32_t, uint32_t) {}
void gpu_set_read_pointer_writeback(uint32_t, uint32_t) {}
void gpu_set_interrupt_callback(uint32_t, uint32_t) {}
void gpu_start_vblank() {}
static uint32_t swap_seen[4];
void gpu_write_swap_packet(uint32_t *, uint32_t front, const uint32_t fetch[6], uint32_t width, uint32_t height)
{
    swap_seen[0] = front; swap_seen[1] = fetch[5]; swap_seen[2] = width; swap_seen[3] = height;
}
void port_title_exit() {}
std::string kernel_describe_threads();

// ---- helpers ---------------------------------------------------------------------------------------------------------------------------------
static std::atomic<int> failures{0}, checks{0};
#define CHECK(x) do { checks++; if (!(x)) { failures++; printf("FAILED line %d: %s\n", __LINE__, #x); } } while (0)
#define EQ(a, b) do { checks++; const uint64_t a_ = (uint64_t)(a), b_ = (uint64_t)(b); if (a_ != b_) { failures++; printf("FAILED line %d: %s is %llX, not %llX\n", __LINE__, #a, a_, b_); } } while (0)

using Export = void (*)(PPCContext &__restrict, uint8_t *);
template <typename... A> static uint64_t call(Export function, A... values)
{
    PPCContext &ctx = *guest_context();
    PPCRegister *const r[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
    const uint64_t list[] = {(uint64_t)values..., 0};
    for (size_t i = 0; i < sizeof...(A); i++)
        if (i < 8) r[i]->u64 = list[i];
        else *guest<be64>(ctx.r1.u32 + 0x50 + 8 * (uint32_t)(i - 8)) = list[i];
    function(ctx, x360_base);
    return ctx.r3.u64;
}
#define IMPORTS(X) X(NtCreateEvent) X(NtSetEvent) X(NtClearEvent) X(NtPulseEvent) X(NtClose) X(NtWaitForSingleObjectEx) X(NtWaitForMultipleObjectsEx) X(NtCreateSemaphore) \
    X(NtReleaseSemaphore) X(NtCreateMutant) X(NtReleaseMutant) X(NtSignalAndWaitForSingleObjectEx) X(KeSetEvent) X(KeResetEvent) X(KeWaitForSingleObject)            \
    X(KeWaitForMultipleObjects) X(ExCreateThread) X(ExTerminateThread) X(NtSuspendThread) X(NtResumeThread) X(NtQueueApcThread) X(KeDelayExecutionThread)            \
    X(NtCreateTimer) X(NtSetTimerEx) X(NtCancelTimer) X(RtlInitializeCriticalSection) X(RtlEnterCriticalSection) X(RtlLeaveCriticalSection)                          \
    X(RtlTryEnterCriticalSection) X(KeInitializeDpc) X(KeInsertQueueDpc) X(MmMapIoSpace) X(MmGetPhysicalAddress) X(KfAcquireSpinLock) X(KfReleaseSpinLock) X(KeTlsAlloc) X(KeTlsFree) X(KeTlsGetValue) X(KeTlsSetValue) X(ObReferenceObjectByHandle) \
    X(ObDereferenceObject) X(NtDuplicateObject) X(KeSetAffinityThread) X(KeSetBasePriorityThread) X(NtCreateIoCompletion) X(NtSetIoCompletion) X(NtRemoveIoCompletion) \
    X(NtAllocateVirtualMemory) X(NtFreeVirtualMemory) X(NtQueryVirtualMemory) X(MmAllocatePhysicalMemoryEx) X(MmFreePhysicalMemory) X(MmQueryStatistics)              \
    X(MmQueryAllocationSize) X(NtCreateFile) X(NtOpenFile) X(NtReadFile) X(NtWriteFile) X(NtQueryInformationFile) X(NtSetInformationFile)                             \
    X(NtQueryFullAttributesFile) X(NtQueryDirectoryFile) X(NtQueryVolumeInformationFile) X(XamContentCreate) X(XamContentClose) X(XamContentDelete)                   \
    X(XamContentCreateEnumerator) X(XamEnumerate) X(XamContentGetCreator) X(XamContentSetThumbnail) X(XamContentGetThumbnail) X(XamContentGetDeviceData)               \
    X(XamShowDeviceSelectorUI) X(XamNotifyCreateListener) X(XNotifyGetNext) X(XamUserReadProfileSettings) X(XamUserWriteProfileSettings) X(XamUserGetSigninState)     \
    X(XamInputGetState) X(XamInputSetState) X(RtlImageXexHeaderField) X(ExGetXConfigSetting) X(RtlNtStatusToDosError) X(RtlTimeToTimeFields)               \
    X(RtlTimeFieldsToTime) X(KeQuerySystemTime) X(XeCryptShaInit) X(XeCryptShaUpdate) X(XeCryptShaFinal) X(XeCryptRc4Key) X(XeCryptRc4Ecb) X(XeCryptAesKey)            \
    X(XeCryptAesEcb) X(VdSwap) X(KeEnterCriticalRegion) X(KeLeaveCriticalRegion) X(XMsgStartIORequest) X(NetDll_socket) X(NetDll_WSAGetLastError) X(NetDll_WSACleanup) X(NetDll_WSACreateEvent) \
    X(NetDll_WSACloseEvent) X(NetDll_WSASetEvent) X(NetDll_WSAResetEvent) X(NetDll_WSAWaitForMultipleEvents) \
    X(ObCreateSymbolicLink) X(ObDeleteSymbolicLink) X(XamTaskSchedule) X(XamTaskCloseHandle) X(XamUserGetSigninInfo) X(XamUserCreateAchievementEnumerator)             \
    X(XexGetModuleSection) X(XexGetProcedureAddress) X(XeKeysConsolePrivateKeySign) X(XeKeysConsoleSignatureVerification) X(XAudioGetSpeakerConfig) \
    X(KeInitializeSemaphore) X(KeReleaseSemaphore) X(KeResumeThread) X(RtlInitializeCriticalSectionAndSpinCount) X(RtlUpcaseUnicodeChar) X(RtlCompareStringN)          \
    X(RtlComputeCrc32) X(XeCryptSha) X(XexGetModuleHandle) X(NtDeviceIoControlFile) X(ObReferenceObject) X(ExAllocatePoolTypeWithTag) X(ExFreePool)                    \
    X(InterlockedPopEntrySList) X(InterlockedFlushSList) X(RtlInitUnicodeString) X(RtlUnicodeStringToAnsiString) X(RtlFreeAnsiString) \
    X(KeGetCurrentProcessType) X(KeSetCurrentProcessType) X(VdSetDisplayModeOverride)
#define X(name) extern "C" void __imp__##name(PPCContext &__restrict, uint8_t *); [[maybe_unused]] static constexpr Export name = __imp__##name;
IMPORTS(X)
#undef X
extern "C" void __imp__sprintf(PPCContext &__restrict, uint8_t *);
extern "C" void __imp___snprintf(PPCContext &__restrict, uint8_t *);

static uint32_t scratch(uint32_t size) { return memory_alloc(size, 16); }
static uint32_t word() { return scratch(16); }
static uint32_t get(uint32_t a) { return *guest<be32>(a); }
static uint32_t interval(double ms) { const uint32_t a = word(); *guest<be64>(a) = (uint64_t)(int64_t)(-ms * 10000); return a; }
static uint32_t text(const char *s) { const uint32_t a = scratch((uint32_t)strlen(s) + 1); strcpy(guest<char>(a), s); return a; }
static uint32_t attributes(const char *path)
{
    const uint32_t oa = scratch(32), p = text(path);
    be32 *w = guest<be32>(oa);
    w[0] = 0xFFFFFFFD; w[1] = oa + 16; w[2] = 0x40;
    *guest<be16>(oa + 16) = (uint16_t)strlen(path);
    *guest<be16>(oa + 18) = (uint16_t)(strlen(path) + 1);
    w[5] = p;
    return oa;
}
static double now_ms() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static void sleep_ms(double ms) { call(KeDelayExecutionThread, 1, 0, interval(ms)); }

// Guest functions: real addresses in the made-up program that lead to these.
static std::function<uint64_t(uint32_t)> bodies[64];
static std::atomic<int> body_count{0};
static constexpr uint32_t ENTRY = 0x82001000, TRAMPOLINES = 0x82001100, IMAGE = 0x82000000;
template <int N> static void trampoline(PPCContext &__restrict ctx, uint8_t *) { const uint64_t result = bodies[N](ctx.r3.u32); guest_context()->r3.u64 = result; }
static void test_main(PPCContext &__restrict ctx, uint8_t *);
template <size_t... N> static std::vector<PPCFuncMapping> make_mappings(std::index_sequence<N...>) { return {{ENTRY, test_main}, {TRAMPOLINES + 4 * N, trampoline<(int)N>}..., {0, nullptr}}; }
PPCFuncMapping PPCFuncMappings[66];
static const bool mapped = [] { auto m = make_mappings(std::make_index_sequence<64>()); std::copy(m.begin(), m.end(), PPCFuncMappings); return true; }();
static uint32_t guest_function(std::function<uint64_t(uint32_t)> body) { const int n = body_count++; bodies[n] = std::move(body); return TRAMPOLINES + 4 * (uint32_t)n; }
static uint32_t start_thread(std::function<uint64_t(uint32_t)> body, uint32_t flags = 0, uint32_t argument = 0)
{
    const uint32_t out = word();
    EQ(call(ExCreateThread, out, 0x10000, 0, 0, guest_function(std::move(body)), argument, flags), 0);
    return get(out);
}
static uint32_t wait(uint32_t handle, double ms = 5000) { return (uint32_t)call(NtWaitForSingleObjectEx, handle, 1, 0, interval(ms)); }
static uint32_t event(int automatic, int set) { const uint32_t h = word(); call(NtCreateEvent, h, 0, automatic, set); return get(h); }

const X360Import x360_imports[] = {{0x82000100, "KeTimeStampBundle", nullptr}, {0x82000104, "ExLoadedCommandLine", nullptr}, {0x82000108, "XexExecutableModuleHandle", nullptr},
                                   {0x82001F00, "KfLowerIrql", (void *)NtClose}};
const size_t x360_import_count = 4;
static std::string data_dir;
static bool second_run;

// ---- tests -------------------------------------------------------------------------------------------------------------------------------------
static void test_boot()
{
    EQ(get(0x82000200), 0x82001F00);                             // a function's pointer slot, from the header's import list
    const uint32_t module = get(get(0x82000108)), header = get(module + 0x58);
    EQ(call(RtlImageXexHeaderField, header, 0x10100), ENTRY);
    EQ(call(RtlImageXexHeaderField, header, 0x20401), 0);
    EQ(get((uint32_t)call(RtlImageXexHeaderField, header, 0x40006) + 12), 0x12345678);
    const uint32_t r13 = guest_context()->r13.u32, tls = get(r13);
    EQ(get(tls), 0xCAFE0001);                                    // the static thread data's first word
    CHECK(get(r13 + 0x100) >= 0x80000000);
    EQ(guest_context()->r1.u32 & 15, 0);
    const uint32_t bundle = get(0x82000100), ticks = get(bundle + 16);
    usleep(50000);
    const uint32_t passed = get(bundle + 16) - ticks;
    CHECK(passed >= 45 && passed <= 80);
    const uint32_t out = word();
    EQ(call(ExGetXConfigSetting, 3, 0xA, out, 4, 0), 0);
    EQ(get(out), 0x40000);
}

static void test_memory()
{
    const uint32_t base = word(), size = word(), info = scratch(32), stats = scratch(104);
    *guest<be32>(size) = 0x100000;
    EQ(call(NtAllocateVirtualMemory, base, size, 0x2000, 4, 0), 0);
    const uint32_t heap = get(base);
    *guest<be32>(base) = heap + 0x1800; *guest<be32>(size) = 0x2000;
    EQ(call(NtAllocateVirtualMemory, base, size, 0x1000, 4, 0), 0);
    EQ(get(base), heap + 0x1000); EQ(get(size), 0x3000);
    memset(guest(heap + 0x1000), 0xAA, 0x3000);
    EQ(call(NtQueryVirtualMemory, heap + 0x1000, info), 0);
    EQ(get(info + 4), heap); EQ(get(info + 12), 0x3000); EQ(get(info + 16), 0x1000);
    *guest<be32>(base) = heap + 0x2000; *guest<be32>(size) = 0x1000;
    EQ(call(NtFreeVirtualMemory, base, size, 0x4000, 0), 0);
    EQ(call(NtAllocateVirtualMemory, base, size, 0x1000, 4, 0), 0);
    EQ(*guest(heap + 0x1FFF), 0xAA); EQ(*guest(heap + 0x3000), 0xAA); EQ(*guest(heap + 0x2000), 0); EQ(*guest(heap + 0x2FFF), 0);
    *guest<be32>(base) = heap; *guest<be32>(size) = 0;
    EQ(call(NtFreeVirtualMemory, base, size, 0x8000, 0), 0);
    EQ(call(NtFreeVirtualMemory, base, size, 0x8000, 0), 0xC0000001);
    *guest<be32>(base) = 0; *guest<be32>(size) = 0;
    EQ(call(NtAllocateVirtualMemory, base, size, 0x1000, 4, 0), 0xC000000D);

    *guest<be32>(stats) = 104;
    EQ(call(MmQueryStatistics, stats), 0);
    const uint32_t before = get(stats + 12);
    const uint32_t p = (uint32_t)call(MmAllocatePhysicalMemoryEx, 0, 0x120000, 0x20000404, 0, 0xFFFFFFFF, 0);
    CHECK(p >= 0xA0000000 && p < 0xC0000000 && !(p & 0xFFFF));
    call(MmQueryStatistics, stats);
    EQ(before - get(stats + 12), 0x120);
    EQ(call(MmQueryAllocationSize, p), 0x120000);
    *guest(p + 5) = 77;
    EQ(*guest(p + 5 + 0x20000000), 77);
    call(MmFreePhysicalMemory, 0, p);
    EQ(call(MmAllocatePhysicalMemoryEx, 0, 0x1000, 0x400, 0, 0xFFFFFFFF, 0), 0);
}

static void test_events()
{
    const uint32_t manual = event(0, 1), automatic = event(1, 1);
    EQ(wait(manual, 0), 0); EQ(wait(manual, 0), 0);
    EQ(wait(automatic, 0), 0); EQ(wait(automatic, 0), 0x102);
    EQ(call(NtClearEvent, manual), 0);
    double t = now_ms();
    EQ(wait(manual, 20), 0x102);
    t = now_ms() - t;
    CHECK(t >= 19.9 && t < 40);
    const uint32_t list = scratch(16);
    guest<be32>(list)[0] = manual; guest<be32>(list)[1] = automatic;
    call(NtSetEvent, automatic, 0);
    EQ(call(NtWaitForMultipleObjectsEx, 2, list, 0, 1, 0, interval(5)), 0x102);   // all
    EQ(wait(automatic, 0), 0);                                   // was not eaten by the wait for all
    call(NtSetEvent, automatic, 0);
    EQ(call(NtWaitForMultipleObjectsEx, 2, list, 1, 1, 0, 0), 1);
    call(NtSetEvent, automatic, 0); call(NtSetEvent, manual, 0);
    EQ(call(NtWaitForMultipleObjectsEx, 2, list, 0, 1, 0, 0), 0);
    EQ(wait(automatic, 0), 0x102);
    EQ(call(NtClose, automatic), 0); EQ(call(NtClose, automatic), 0xC0000008); EQ(wait(automatic, 0), 0xC0000008);
    EQ(call(NtClose, 0xFFFFFFFF), 0);
    EQ(call(NtSetEvent, 0xFFFFFFFE, 0), 0xC0000024);

    // Events in the game's own memory, set up without the kernel: 20,000 hand-overs.
    const uint32_t a = scratch(16), b = scratch(16);
    for (uint32_t e : {a, b}) { *guest(e) = 1; guest<be32>(e)[2] = guest<be32>(e)[3] = e + 8; }
    const int rounds = 20000;
    const uint32_t other = start_thread([=](uint32_t) { for (int i = 0; i < rounds; i++) { call(KeWaitForSingleObject, a, 3, 1, 0, 0); call(KeSetEvent, b, 1, 0); } return 5; });
    t = now_ms();
    int bad = 0;
    for (int i = 0; i < rounds; i++) { bad += call(KeSetEvent, a, 1, 0) != 0; bad += call(KeWaitForSingleObject, b, 3, 1, 0, interval(2000)) != 0; }
    printf("  event hand-over and back: %.2f us\n", (now_ms() - t) * 1000 / rounds);
    EQ(bad, 0);
    EQ(wait(other), 0);
    EQ(get(a + 4), 0);

    // The same with a wait for any of two and with time limits that run out in between.
    const uint32_t c = event(1, 0), d = event(1, 0), done = event(1, 0), two = scratch(8);
    guest<be32>(two)[0] = c; guest<be32>(two)[1] = d;
    std::atomic<int> got{0};
    const uint32_t taker = start_thread([&, two](uint32_t) {
        const uint32_t limit = interval(0.05);
        while (got < rounds)
        {
            const uint64_t r = call(NtWaitForMultipleObjectsEx, 2, two, 1, 1, 0, limit);
            if (r < 2) { got++; call(NtSetEvent, done, 0); }
        }
        return 0; });
    bad = 0;
    for (int i = 0; i < rounds; i++) { call(NtSetEvent, i & 1 ? c : d, 0); bad += wait(done, 2000) != 0; }
    EQ(bad, 0); EQ(got.load(), rounds); EQ(wait(taker), 0);

    // Pulse lets those go who wait now, and nobody later.
    const uint32_t pulse = event(0, 0);
    std::atomic<int> through{0};
    std::vector<uint32_t> waiters;
    for (int i = 0; i < 3; i++) waiters.push_back(start_thread([&, pulse](uint32_t) { through += wait(pulse) == 0; return 0; }));
    sleep_ms(20);
    call(NtPulseEvent, pulse, 0);
    for (uint32_t w : waiters) EQ(wait(w), 0);
    EQ(through.load(), 3); EQ(wait(pulse, 0), 0x102);
}

static void test_semaphores_and_mutants()
{
    const uint32_t h = word(), previous = word();
    EQ(call(NtCreateSemaphore, h, 0, 1, 2), 0);
    const uint32_t semaphore = get(h);
    EQ(call(NtReleaseSemaphore, semaphore, 1, previous), 0); EQ(get(previous), 1);
    EQ(call(NtReleaseSemaphore, semaphore, 1, previous), 0xC0000047);
    EQ(wait(semaphore, 0), 0); EQ(wait(semaphore, 0), 0); EQ(wait(semaphore, 0), 0x102);

    // A thread that waits gets the count before the thread that releases it and waits again at once.
    std::atomic<bool> served{false};
    const uint32_t waiter = start_thread([&](uint32_t) { served = wait(semaphore) == 0; return 0; });
    sleep_ms(20);
    call(NtReleaseSemaphore, semaphore, 1, 0);
    EQ(wait(semaphore, 0), 0x102);
    EQ(wait(waiter), 0); CHECK(served);

    EQ(call(NtCreateMutant, h, 0, 1), 0);
    const uint32_t mutant = get(h);
    EQ(wait(mutant, 0), 0);                                      // again by the owner
    const uint32_t thief = start_thread([=](uint32_t) { EQ(call(NtReleaseMutant, mutant, 0), 0xC0000046); EQ(wait(mutant, 5), 0x102); return 0; });
    EQ(wait(thief), 0);
    EQ(call(NtReleaseMutant, mutant, 0), 0); EQ(call(NtReleaseMutant, mutant, 0), 0); EQ(call(NtReleaseMutant, mutant, 0), 0xC0000046);
    const uint32_t loser = start_thread([=](uint32_t) { return wait(mutant, 0); });
    EQ(wait(loser), 0);
    EQ(wait(mutant, 1000), 0x80);                                // its owner ended
    EQ(call(NtReleaseMutant, mutant, 0), 0);
    const uint32_t ping = event(1, 0), pong = event(1, 0);
    const uint32_t echo = start_thread([=](uint32_t) { EQ(wait(ping), 0); call(NtSetEvent, pong, 0); return 0; });
    EQ(call(NtSignalAndWaitForSingleObjectEx, ping, pong, 1, 0, interval(2000)), 0);
    EQ(wait(echo), 0);
}

static void test_threads()
{
    const uint32_t previous = word(), object = word();
    std::atomic<int> steps{0};
    std::atomic<bool> end{false};
    const uint32_t h = start_thread([&](uint32_t argument) { EQ(argument, 42); while (!end) { steps++; sleep_ms(1); } call(ExTerminateThread, 7); return 0; }, 1 | 4u << 24, 42);
    sleep_ms(20);
    EQ(steps.load(), 0);                                         // created suspended
    call(NtSuspendThread, h, previous); EQ(get(previous), 1);
    call(NtResumeThread, h, previous); EQ(get(previous), 2);
    sleep_ms(10); EQ(steps.load(), 0);
    call(NtResumeThread, h, previous); EQ(get(previous), 1);
    sleep_ms(30); CHECK(steps > 3);
    call(NtResumeThread, h, previous); EQ(get(previous), 0);
    call(NtSuspendThread, h, previous); EQ(get(previous), 0);
    sleep_ms(10);
    const int stopped_at = steps;
    sleep_ms(20); EQ(steps.load(), stopped_at);
    CHECK(kernel_describe_threads().find("suspended") != std::string::npos);
    CHECK(kernel_describe_threads().find("called from") != std::string::npos);
    call(NtResumeThread, h, previous);
    EQ(call(ObReferenceObjectByHandle, h, 0, object), 0);
    EQ(call(KeSetAffinityThread, get(object), 2, previous), 0); EQ(get(previous), 4);
    EQ(call(KeSetBasePriorityThread, get(object), 15), 0); EQ(call(KeSetBasePriorityThread, get(object), 1), 15);
    EQ(call(KeWaitForSingleObject, get(object), 3, 1, 0, interval(5)), 0x102);
    end = true;
    EQ(call(KeWaitForSingleObject, get(object), 3, 1, 0, interval(2000)), 0);
    EQ(get(get(object) + 0x140), 7);
    call(ObDereferenceObject, get(object));

    // A thread that stops itself.
    std::atomic<int> stage{0};
    const uint32_t self = start_thread([&](uint32_t) { stage = 1; call(NtSuspendThread, 0xFFFFFFFE, 0); stage = 2; return 0; });
    sleep_ms(20); EQ(stage.load(), 1);
    call(NtResumeThread, self, 0);
    EQ(wait(self), 0); EQ(stage.load(), 2);

    const uint32_t slot = (uint32_t)call(KeTlsAlloc);
    EQ(call(KeTlsSetValue, slot, 5), 1); EQ(call(KeTlsGetValue, slot), 5);
    const uint32_t looker = start_thread([=](uint32_t) { EQ(call(KeTlsGetValue, slot), 0); return 0; });
    EQ(wait(looker), 0);
    call(KeTlsFree, slot);
    EQ(call(KeTlsAlloc), slot); EQ(call(KeTlsGetValue, slot), 0);

    // User APCs: only in an alertable wait, never in a critical region, and with their three arguments.
    static std::atomic<uint32_t> seen{0};
    const uint32_t routine = guest_function([](uint32_t a) { const PPCContext &c = *guest_context(); seen = a * 100 + c.r4.u32 * 10 + c.r5.u32; return 0; });
    call(NtQueueApcThread, 0xFFFFFFFE, routine, 1, 2, 3);
    EQ(call(KeDelayExecutionThread, 1, 0, interval(1)), 0); EQ(seen.load(), 0);
    call(KeEnterCriticalRegion);
    EQ(call(KeDelayExecutionThread, 1, 1, interval(1)), 0); EQ(seen.load(), 0);
    call(KeLeaveCriticalRegion);
    EQ(call(KeDelayExecutionThread, 1, 1, interval(1000)), 0xC0); EQ(seen.load(), 123);
    const uint32_t sleeper = start_thread([&](uint32_t) { EQ(call(KeDelayExecutionThread, 1, 1, interval(5000)), 0xC0); return 0; });
    sleep_ms(20);
    double t = now_ms();
    call(NtQueueApcThread, sleeper, routine, 4, 5, 6);
    EQ(wait(sleeper), 0); CHECK(now_ms() - t < 100); EQ(seen.load(), 456);

    const uint32_t copy = word();
    EQ(call(NtDuplicateObject, 0xFFFFFFFE, copy, 0), 0);
    EQ(wait(get(copy), 0), 0x102);
    call(NtClose, get(copy));

    const uint32_t port = word(), key = word(), context = word(), io = word();
    call(NtCreateIoCompletion, port, 0, 0, 0);
    EQ(call(NtRemoveIoCompletion, get(port), key, context, io, interval(1)), 0x102);
    const uint32_t poster = start_thread([=](uint32_t) { for (uint32_t i = 0; i < 100; i++) call(NtSetIoCompletion, get(port), i, 9, 0, i * 2); return 0; });
    int bad = 0;
    for (uint32_t i = 0; i < 100; i++) { bad += call(NtRemoveIoCompletion, get(port), key, context, io, interval(1000)) != 0; bad += get(key) != i || get(io + 4) != i * 2; }
    EQ(bad, 0); EQ(wait(poster), 0);
}

static void test_locks()
{
    const uint32_t cs = scratch(32), spin = word();
    call(RtlInitializeCriticalSection, cs);
    call(RtlEnterCriticalSection, cs); call(RtlEnterCriticalSection, cs);
    EQ(call(RtlTryEnterCriticalSection, cs), 1);
    EQ(get(cs + 20), 3); EQ(get(cs + 16), 2);                    // the guest reads these itself
    const uint32_t outsider = start_thread([=](uint32_t) { EQ(call(RtlTryEnterCriticalSection, cs), 0); return 0; });
    EQ(wait(outsider), 0);
    for (int i = 0; i < 3; i++) call(RtlLeaveCriticalSection, cs);
    EQ(get(cs + 16), 0xFFFFFFFF); EQ(get(cs + 20), 0); EQ(get(cs + 24), 0);

    double t = now_ms();
    for (int i = 0; i < 1000000; i++) { call(RtlEnterCriticalSection, cs); call(RtlLeaveCriticalSection, cs); }
    printf("  critical section, free: %.1f ns\n", now_ms() - t);
    static int count, spun;
    std::vector<uint32_t> threads;
    t = now_ms();
    for (int n = 0; n < 4; n++)
        threads.push_back(start_thread([=](uint32_t) {
            for (int i = 0; i < 50000; i++)
            {
                call(RtlEnterCriticalSection, cs); count++; call(RtlLeaveCriticalSection, cs);
                call(KfAcquireSpinLock, spin); spun++; call(KfReleaseSpinLock, spin);
                if (i % 5000 == 0) { call(RtlEnterCriticalSection, cs); sleep_ms(0.2); call(RtlLeaveCriticalSection, cs); }
            }
            return 0; }));
    for (uint32_t h : threads) EQ(wait(h, 20000), 0);
    printf("  critical section, 4 threads: %.2f us each\n", (now_ms() - t) * 1000 / 200000);
    EQ(count, 200000); EQ(spun, 200000);
    EQ(get(cs + 16), 0xFFFFFFFF); EQ(get(cs + 4), 0);
}

static void test_timers()
{
    const uint32_t h = word(), manual = (call(NtCreateTimer, h, 0, 0), get(h)), automatic = (call(NtCreateTimer, h, 0, 1), get(h));
    double t = now_ms();
    for (int i = 0; i < 20; i++)                                 // the sound timer's way: one shot, set again after each wake
    {
        call(NtSetTimerEx, manual, interval(3), 0, 1, 0, 0, 0, 0);
        EQ(wait(manual, 1000), 0); EQ(wait(manual, 0), 0);
    }
    t = now_ms() - t;
    CHECK(t >= 58 && t < 110);
    t = now_ms();
    call(NtSetTimerEx, automatic, interval(5), 0, 1, 0, 0, 5, 0);
    for (int i = 0; i < 20; i++) EQ(wait(automatic, 1000), 0);
    t = now_ms() - t;
    CHECK(t > 97 && t < 115);
    call(NtCancelTimer, automatic, h); EQ(*guest(h), 1);
    wait(automatic, 0);
    EQ(wait(automatic, 20), 0x102);
    static std::atomic<uint32_t> context{0};
    const uint32_t routine = guest_function([](uint32_t c) { context = c; return 0; });
    call(NtSetTimerEx, manual, interval(2), routine, 1, 77, 0, 0, 0);
    EQ(call(KeDelayExecutionThread, 1, 1, interval(1000)), 0xC0); EQ(context.load(), 77);

    // While the app is paused, no clock of the game runs.
    const uint32_t due = interval(30);
    std::atomic<double> woke{0};
    const uint32_t sleeper = start_thread([&](uint32_t) { call(KeDelayExecutionThread, 1, 0, due); woke = now_ms(); return 0; });
    t = now_ms();
    usleep(5000);
    cpu_pause_clock(true);
    usleep(100000);
    cpu_pause_clock(false);
    EQ(wait(sleeper), 0);
    CHECK(woke - t > 120 && woke - t < 170);
}

static uint32_t open_file(const char *path, uint32_t access, uint32_t disposition, uint32_t options, uint32_t &handle, uint32_t *information = nullptr)
{
    const uint32_t h = word(), io = word();
    const uint32_t status = (uint32_t)call(NtCreateFile, h, access, attributes(path), io, 0, 0x80, 7, disposition, options);
    handle = get(h);
    if (information) *information = get(io + 4);
    return status;
}
static uint32_t position(uint64_t at) { const uint32_t a = word(); *guest<be64>(a) = at; return a; }

static void test_files()
{
    uint32_t h, information;
    const uint32_t io = word(), buffer = scratch(0x1000), done = event(1, 0);
    EQ(open_file("\\??\\d:\\nfs//zdir.BIN", 0x80100080, 1, 0x60, h, &information), 0); EQ(information, 1);
    EQ(call(NtReadFile, h, 0, 0, 0, io, buffer, 16, 0), 0); EQ(get(io + 4), 16); CHECK(!memcmp(guest(buffer), "0123456789ABCDEF", 16));
    EQ(call(NtReadFile, h, 0, 0, 0, io, buffer, 100, 0), 0); EQ(get(io + 4), 10);
    EQ(call(NtReadFile, h, 0, 0, 0, io, buffer, 100, 0), 0xC0000011); EQ(get(io + 4), 0);
    EQ(call(NtQueryInformationFile, h, io, buffer, 56, 34), 0); EQ(*guest<be64>(buffer + 40), 26); EQ(get(buffer + 48), 0x80);
    EQ(call(NtQueryVolumeInformationFile, h, io, buffer, 24, 3), 0); EQ(get(buffer + 16) * get(buffer + 20), 0x4000);
    call(NtClose, h);
    // Asynchronous: "pending", with the result ready. Into write-protected physical memory; past 4 GB.
    EQ(open_file("D:\\big.bin", 0x80100080, 1, 0x48, h), 0);
    const uint32_t physical_buffer = (uint32_t)call(MmAllocatePhysicalMemoryEx, 0, 0x10000, 4, 0, 0xFFFFFFFF, 0);
    memory_watch(to_physical(physical_buffer), 0x10000);
    EQ(call(NtReadFile, h, done, 0, 0x55, io, physical_buffer + 100, 0x8000, position(0x100000000ull)), 0x103);
    EQ(wait(done, 0), 0); EQ(get(io), 0); EQ(get(io + 4), 5); CHECK(!memcmp(guest(physical_buffer + 100), "after", 5));
    call(NtClose, h);
    EQ(open_file("d:\\none\\x", 0x80100080, 1, 0x60, h), 0xC000003A);
    EQ(open_file("d:\\none", 0x80100080, 1, 0x60, h), 0xC0000034);
    EQ(open_file("q:\\none", 0x80100080, 1, 0x60, h), 0xC0000034);
    EQ(open_file("d:\\..\\..\\nfs", 0x80100080, 1, 0x60, h), 0xC00000BA);
    EQ(open_file("d:\\big.bin", 0x80100080, 1, 0x21, h), 0xC0000103);
    EQ(open_file("d:\\big.bin", 0xC0100080, 1, 0x60, h), 0xC0000022);
    EQ(open_file("d:\\new.bin", 0x40100080, 5, 0x60, h), 0xC0000022);

    EQ(open_file("cache:\\A.txt", 0xC0100080, 5, 0x60, h, &information), 0); EQ(information, 2);
    strcpy(guest<char>(buffer), "hello world");
    EQ(call(NtWriteFile, h, 0, 0, 0, io, buffer, 11, 0), 0);
    EQ(call(NtWriteFile, h, 0, 0, 0, io, buffer, 5, position(~0ull)), 0);     // at the end
    EQ(call(NtSetInformationFile, h, io, position(14), 8, 20), 0);
    EQ(call(NtQueryInformationFile, h, io, buffer, 24, 5), 0); EQ(*guest<be64>(buffer + 8), 14);
    call(NtClose, h);
    // The old contents stay until a replacement is complete.
    EQ(open_file("cache:\\a.TXT", 0xC0100080, 5, 0x60, h, &information), 0); EQ(information, 3);
    strcpy(guest<char>(buffer), "new");
    call(NtWriteFile, h, 0, 0, 0, io, buffer, 3, 0);
    std::ifstream old(data_dir + "/cache/cache/A.txt");
    std::string line;
    std::getline(old, line);
    CHECK(line == "hello worldhel");
    call(NtClose, h);
    EQ(call(NtQueryFullAttributesFile, attributes("cache:\\A.txt"), buffer), 0); EQ(*guest<be64>(buffer + 40), 3);
    EQ(open_file("cache:\\a.txt", 0x40100080, 2, 0x60, h), 0xC0000035);
    // Delete: open, mark, close.
    EQ(open_file("cache:\\a.txt", 0x00110080, 1, 0x60, h), 0);
    *guest(buffer) = 1;
    EQ(call(NtSetInformationFile, h, io, buffer, 1, 13), 0);
    call(NtClose, h);
    EQ(call(NtQueryFullAttributesFile, attributes("cache:\\a.txt"), buffer), 0xC0000034);

    EQ(open_file("d:\\nfs", 0x00100001, 1, 0x4021, h), 0);
    const uint32_t pattern = attributes("*Z*.bin") + 16;
    auto next = [&] { const uint32_t s = (uint32_t)call(NtQueryDirectoryFile, h, 0, 0, 0, io, buffer, 328, pattern, 0); return s ? std::to_string(s) : std::string(guest<char>(buffer + 64), get(buffer + 60)); };
    CHECK(next() == "ZDIR.BIN"); EQ(*guest<be64>(buffer + 40), 26); CHECK(next() == "zzdata0.bin"); EQ(call(NtQueryDirectoryFile, h, 0, 0, 0, io, buffer, 328, 0, 0), 0x80000006);
    call(NtClose, h);
}

static uint32_t content_data(const char *name, const char *shown)
{
    const uint32_t d = scratch(308);
    guest<be32>(d)[0] = 1; guest<be32>(d)[1] = 1;
    for (int i = 0; shown[i]; i++) guest<be16>(d + 8)[i] = (uint8_t)shown[i];
    strcpy(guest<char>(d + 264), name);
    return d;
}

static void test_content()
{
    const uint32_t root = text("rmcsave"), out = word(), handle = word(), count = word(), item = scratch(308), io = word(), buffer = scratch(256);
    const uint32_t alice = content_data("ALICE", "Alice's career"), odd = content_data("a/b:c", "Odd");
    uint32_t h;
    auto list = [&] {
        std::string names;
        EQ(call(XamContentCreateEnumerator, 0, 1, 1, 0, 1, out, handle), 0); EQ(get(out), 308);
        while (!call(XamEnumerate, get(handle), 0, item, 308, count, 0)) { EQ(get(count), 1); names += (names.empty() ? "" : ",") + std::string(guest<char>(item + 264)); }
        EQ(call(XamEnumerate, get(handle), 0, item, 308, count, 0), 18);
        call(NtClose, get(handle));
        return names;
    };
    if (second_run)
    {
        CHECK(list() == "ALICE");
        EQ(call(XamContentCreate, 0, root, alice, 3, 0, 0, 0), 0);
        EQ(open_file("rmcsave:\\ALICE", 0x80100080, 1, 0x60, h), 0);
        EQ(call(NtReadFile, h, 0, 0, 0, io, buffer, 256, 0), 0); EQ(get(io + 4), 4); CHECK(!memcmp(guest(buffer), "save", 4));
        call(NtClose, h); call(XamContentClose, root, 0);
        *guest<be32>(out) = 256;
        EQ(call(XamContentGetThumbnail, 0, alice, buffer, out, 0), 0); EQ(get(out), 3);
        return;
    }
    CHECK(list().empty());
    EQ(call(XamContentCreate, 0, root, alice, 3, 0, 0, 0), 3);
    EQ(call(XamContentCreate, 0, root, alice, 2, out, 0, 0), 0); EQ(get(out), 1);
    EQ(open_file("rmcsave:\\ALICE", 0xC0100080, 5, 0x60, h), 0);
    strcpy(guest<char>(buffer), "save");
    EQ(call(NtWriteFile, h, 0, 0, 0, io, buffer, 4, 0), 0);
    call(NtClose, h);
    EQ(call(XamContentClose, root, 0), 0);
    EQ(open_file("rmcsave:\\ALICE", 0x80100080, 1, 0x60, h), 0xC0000034);
    EQ(call(XamContentCreate, 0, root, alice, 1, 0, 0, 0), 0xB7);
    EQ(call(XamContentSetThumbnail, 0, alice, buffer, 3, 0), 0);
    EQ(call(XamContentGetCreator, 0, alice, out, 0, 0), 0); EQ(get(out), 1);
    EQ(call(XamContentCreate, 0, root, odd, 2, 0, 0, 0), 0); call(XamContentClose, root, 0);
    CHECK(list() == "ALICE,a/b:c");
    EQ(call(XamContentDelete, 0, odd, 0), 0); EQ(call(XamContentDelete, 0, odd, 0), 2);
    CHECK(list() == "ALICE");
    EQ(call(XamContentGetDeviceData, 1, buffer), 0); CHECK(*guest<be64>(buffer + 16) >= 256u << 20);

    // The device selector: window opens, answer, window closes; result "pending".
    const uint32_t listener = (uint32_t)call(XamNotifyCreateListener, 1, 0), overlapped = scratch(28), device = word(), id = word(), value = word();
    EQ(call(XamShowDeviceSelectorUI, 0, 1, 0x200, 0x10000, device, overlapped), 997);
    EQ(get(device), 1); EQ(get(overlapped), 0);
    EQ(call(XNotifyGetNext, listener, 0, id, value), 1); EQ(get(id), 9); EQ(get(value), 1);
    EQ(call(XNotifyGetNext, listener, 0, id, value), 1); EQ(get(value), 0);
    EQ(call(XNotifyGetNext, listener, 0, id, value), 0);
    call(NtClose, listener);
    // A completion routine runs in the next alertable wait, not inside the call.
    static std::atomic<uint32_t> completed{0};
    guest<be32>(overlapped)[4] = guest_function([](uint32_t) { completed = guest_context()->r5.u32; return 0; });
    EQ(call(XamContentClose, root, overlapped), 997); EQ(completed.load(), 0); EQ(get(overlapped), 2);
    EQ(call(KeDelayExecutionThread, 1, 1, interval(100)), 0xC0); EQ(completed.load(), overlapped);
}

static void test_user()
{
    const uint32_t id = word(), size = word(), buffer = scratch(128), record = scratch(40);
    *guest<be32>(id) = 0x10040015; *guest<be32>(size) = 128;
    EQ(call(XamUserReadProfileSettings, 0, 0, 0, 0, 1, id, size, buffer, 0), 0);
    EQ(get(get(buffer + 4) + 16), 0x10040015); EQ(get(get(buffer + 4) + 32), second_run ? 1234 : 0);
    *guest<be32>(size) = 0;
    EQ(call(XamUserReadProfileSettings, 0, 0, 0, 0, 1, id, size, 0, 0), 0x7A); EQ(get(size), 48);
    *guest<be32>(record + 16) = 0x10040015; *guest(record + 24) = 1; *guest<be32>(record + 32) = 1234;
    EQ(call(XamUserWriteProfileSettings, 0, 0, 1, record, 0), 0);
    EQ(call(XamUserGetSigninState, 0), 1); EQ(call(XamUserGetSigninState, 1), 0);
    EQ(call(XamInputGetState, 0, 0, buffer), 0); EQ(get(buffer), 7); EQ(*guest<be16>(buffer + 8), 0xFFFD);
    EQ(call(XamInputGetState, 1, 0, buffer), 0x48F);
    *guest<be16>(buffer) = 500; call(XamInputSetState, 0, 0, buffer, 0, 0, 0); EQ(rumble_low, 500);
    guest<be32>(buffer)[0] = 2; guest<be32>(buffer)[1] = buffer + 64; guest<be32>(buffer)[16] = 9;
    EQ(call(XMsgStartIORequest, 0xFA, 0x70009, 0, buffer, 8), 0); EQ(get(buffer + 64), 0);
    EQ(call(NetDll_socket, 1, 2, 1, 6), 0xFFFFFFFF); EQ(call(NetDll_WSAGetLastError), 10050);
}

static void test_network_events()
{
    const uint32_t a = (uint32_t)call(NetDll_WSACreateEvent), b = (uint32_t)call(NetDll_WSACreateEvent), list = scratch(16);
    CHECK(a && b && a != b);
    guest<be32>(list)[0] = a; guest<be32>(list)[1] = b;
    double t = now_ms();
    EQ(call(NetDll_WSAWaitForMultipleEvents, 2, list, 0, 20, 0), 0x102);
    CHECK(now_ms() - t >= 19.9);
    const uint32_t waker = start_thread([=](uint32_t) { sleep_ms(20); return call(NetDll_WSASetEvent, b); });
    t = now_ms();
    EQ(call(NetDll_WSAWaitForMultipleEvents, 2, list, 0, 0xFFFFFFFF, 0), 1);              // sleeps until another thread wakes it
    CHECK(now_ms() - t >= 15);
    EQ(wait(waker), 0);
    EQ(call(NetDll_WSAWaitForMultipleEvents, 2, list, 0, 0, 0), 1);                         // stays set
    EQ(call(NetDll_WSAWaitForMultipleEvents, 2, list, 1, 0, 0), 0x102);                     // all
    EQ(call(NetDll_WSASetEvent, a), 1); EQ(call(NetDll_WSAWaitForMultipleEvents, 2, list, 1, 0, 0), 0);
    EQ(call(NetDll_WSAResetEvent, a), 1); EQ(call(NetDll_WSAWaitForMultipleEvents, 1, list, 0, 0, 0), 0x102);
    EQ(call(NetDll_WSACloseEvent, a), 1); EQ(call(NetDll_WSACloseEvent, a), 0); EQ(call(NetDll_WSAGetLastError), 6);
    EQ(call(NetDll_WSAWaitForMultipleEvents, 1, list, 0, 0, 0), 0xFFFFFFFF); EQ(call(NetDll_WSACloseEvent, b), 1);
}

static uint32_t counted(const char *s)                              // a string with its length, as the kernel takes names
{
    const uint32_t a = word();
    guest<be16>(a)[0] = guest<be16>(a)[1] = (uint16_t)strlen(s);
    guest<be32>(a)[1] = text(s);
    return a;
}
static void test_later_kernels()                                     // what games of 2007 and later import
{
    const uint32_t out = scratch(0x228), handle = word();
    EQ(call(ObCreateSymbolicLink, counted("\\??\\music:"), counted("\\Device\\Cdrom0\\NFS\\")), 0);
    EQ(call(NtQueryFullAttributesFile, attributes("music:\\zdir.bin"), out), 0);
    EQ(call(ObDeleteSymbolicLink, counted("\\??\\music:")), 0);
    CHECK(call(NtQueryFullAttributesFile, attributes("music:\\zdir.bin"), out) != 0);
    CHECK(call(ObCreateSymbolicLink, counted("music:"), counted("\\Device\\Nothing")) != 0);

    std::atomic<uint32_t> told{0};
    EQ(call(XamTaskSchedule, guest_function([&](uint32_t message) { told = message; return 0; }), 0x1234, 0, handle), 0);
    EQ(wait(get(handle)), 0); EQ(told.load(), 0x1234); call(XamTaskCloseHandle, get(handle));

    EQ(call(XamUserGetSigninInfo, 0, 0, out), 0); EQ(get(out + 12), 1); CHECK(!strcmp(guest<char>(out + 24), "Player"));
    CHECK(call(XamUserGetSigninInfo, 1, 0, out) != 0);
    EQ(call(XamUserCreateAchievementEnumerator, 0, 0, 0, 7, 0, 10, out, handle), 0); EQ(get(out), 5000);
    EQ(call(XamEnumerate, get(handle), 0, scratch(5000), 5000, out, 0), 18);

    const uint32_t digest = text("twenty bytes of data");
    EQ(call(XeKeysConsolePrivateKeySign, digest, out), 1); EQ(call(XeKeysConsoleSignatureVerification, digest, out, handle), 1); EQ(get(handle), 1);
    *guest(digest) ^= 1; EQ(call(XeKeysConsoleSignatureVerification, digest, out, handle), 0);
    EQ(call(XexGetModuleSection, 0, text("nothing"), out, out + 4), 0xC0000225); EQ(call(XexGetProcedureAddress, 0, 5, out), 0xC0000263);
    EQ(call(XAudioGetSpeakerConfig, out), 0); EQ(get(out), 0x10001);
}

static void test_library()
{
    EQ(call(RtlNtStatusToDosError, 0xC0000034), 2); EQ(call(RtlNtStatusToDosError, 0x80070005), 5); EQ(call(RtlNtStatusToDosError, 0xC0FFFFFF), 317);
    const uint32_t out = scratch(256), time = word(), fields = scratch(16);
    double f = 2.5;
    uint64_t bits;
    memcpy(&bits, &f, 8);
    call(__imp__sprintf, out, text("%s %05d %x %.2f %c|%-4u|%I64d %%"), text("abc"), -42ull & 0xFFFFFFFF, 255, bits, 'z', 7, -5ll);
    CHECK(!strcmp(guest<char>(out), "abc -0042 ff 2.50 z|7   |-5 %"));
    *guest<be64>(time) = 116444736000000000 + (951782400ull + 3661) * 10000000 + 1230000;      // 2000-02-29 01:01:01.123
    call(RtlTimeToTimeFields, time, fields);
    const uint16_t expected[8] = {2000, 2, 29, 1, 1, 1, 123, 2};
    for (int i = 0; i < 8; i++) EQ(guest<be16>(fields)[i], expected[i]);
    EQ(call(RtlTimeFieldsToTime, fields, time + 8), 1); EQ(*guest<be64>(time + 8), *guest<be64>(time));
    guest<be16>(fields)[0] = 2001; EQ(call(RtlTimeFieldsToTime, fields, time + 8), 0);

    const uint32_t state = scratch(300), in = text("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq");
    auto bytes = [&](uint32_t a, std::initializer_list<uint8_t> b) { return !memcmp(guest(a), b.begin(), b.size()); };
    call(XeCryptShaInit, state); call(XeCryptShaUpdate, state, in, 30); call(XeCryptShaUpdate, state, in + 30, 26); call(XeCryptShaFinal, state, out, 20);
    CHECK(bytes(out, {0x84, 0x98, 0x3E, 0x44, 0x1C, 0x3B, 0xD2, 0x6E, 0xBA, 0xAE, 0x4A, 0xA1, 0xF9, 0x51, 0x29, 0xE5, 0xE5, 0x46, 0x70, 0xF1}));
    strcpy(guest<char>(out), "Plaintext");
    call(XeCryptRc4Key, state, text("Key"), 3); call(XeCryptRc4Ecb, state, out, 9);
    CHECK(bytes(out, {0xBB, 0xF3, 0x16, 0xE8, 0xD9, 0x40, 0xAF, 0x0A, 0xD3}));
    const uint32_t key = word(), block = word();
    for (uint32_t i = 0; i < 16; i++) { *guest(key + i) = (uint8_t)i; *guest(block + i) = (uint8_t)(i * 17); }
    call(XeCryptAesKey, state, key); call(XeCryptAesEcb, state, block, out, 1);
    CHECK(bytes(out, {0x69, 0xC4, 0xE0, 0xD8, 0x6A, 0x7B, 0x04, 0x30, 0xD8, 0xCD, 0xB7, 0x80, 0x70, 0xB4, 0xC5, 0x5A}));

    const uint32_t fetch = scratch(24), front = word(), width = word(), height = word();
    guest<be32>(fetch)[5] = 99; *guest<be32>(front) = 0xA1000000; *guest<be32>(width) = 1280; *guest<be32>(height) = 720;
    call(VdSwap, out, fetch, 0, 0, 0, front, 0, 0, width, height);
    EQ(swap_seen[0], 0x01000000); EQ(swap_seen[1], 99); EQ(swap_seen[2], 1280); EQ(swap_seen[3], 720);
}

// What games made with later development kits ask for as well.
static void test_later_kits()
{
    const uint32_t semaphore = scratch(32), section = scratch(32), out = scratch(64), body = word();
    call(KeInitializeSemaphore, semaphore, 1, 2);
    EQ(call(KeWaitForSingleObject, semaphore, 3, 1, 0, interval(0)), 0);
    EQ(call(KeWaitForSingleObject, semaphore, 3, 1, 0, interval(2)), 0x102);
    std::atomic<int> through{0};
    for (int i = 0; i < 2; i++) start_thread([&](uint32_t) { EQ(call(KeWaitForSingleObject, semaphore, 3, 1, 0, 0), 0); through++; return 0; });
    sleep_ms(20); EQ(through.load(), 0);
    EQ(call(KeReleaseSemaphore, semaphore, 1, 1, 0), 0); sleep_ms(20); EQ(through.load(), 1);
    EQ(call(KeReleaseSemaphore, semaphore, 1, 2, 0), 0); sleep_ms(20); EQ(through.load(), 2);
    EQ(call(KeReleaseSemaphore, semaphore, 1, 5, 0), 1); EQ(call(KeReleaseSemaphore, semaphore, 1, 1, 0), 1);     // above the limit: nothing is added

    std::atomic<bool> ran{false};
    const uint32_t thread = start_thread([&](uint32_t) { ran = true; return 0; }, 1);
    EQ(call(ObReferenceObjectByHandle, thread, 0, body), 0);
    call(ObReferenceObject, get(body)); call(ObDereferenceObject, get(body));
    sleep_ms(10); CHECK(!ran);
    EQ(call(KeResumeThread, get(body)), 1); EQ(wait(thread), 0); CHECK(ran);
    call(ObDereferenceObject, get(body)); call(NtClose, thread);

    EQ(call(RtlInitializeCriticalSectionAndSpinCount, section, 4000), 0); EQ(*guest(section + 1), 16);
    EQ(call(RtlTryEnterCriticalSection, section), 1); call(RtlLeaveCriticalSection, section); EQ(get(section + 16), 0xFFFFFFFF);

    EQ(call(RtlUpcaseUnicodeChar, 'q'), 'Q'); EQ(call(RtlUpcaseUnicodeChar, 0xE9), 0xC9); EQ(call(RtlUpcaseUnicodeChar, 0xF7), 0xF7); EQ(call(RtlUpcaseUnicodeChar, '['), '[');
    EQ((int32_t)call(RtlCompareStringN, text("Track"), -1, text("tRACK"), -1, 1), 0); CHECK((int32_t)call(RtlCompareStringN, text("Track"), 5, text("tRACK"), 5, 0) < 0);
    EQ((int32_t)call(RtlCompareStringN, text("abcd"), 4, text("ab"), 2, 0), 2);

    const uint32_t list = word(), first = word(), second = word();          // second -> first, as two pushes leave it
    *guest<be32>(first) = 0, *guest<be32>(second) = first, *guest<be32>(list) = second, *guest<be32>(list + 4) = 0x00020007;
    EQ(call(InterlockedPopEntrySList, list), second); EQ(get(list), first); EQ(get(list + 4), 0x00010007);
    EQ(call(InterlockedPopEntrySList, list), first); EQ(get(list), 0); EQ(get(list + 4), 7);
    EQ(call(InterlockedPopEntrySList, list), 0); EQ(call(InterlockedFlushSList, list), 0); EQ(get(list + 4), 7);
    *guest<be32>(list) = second, *guest<be32>(list + 4) = 0x00020009;
    EQ(call(InterlockedFlushSList, list), second); EQ(get(list), 0); EQ(get(list + 4), 9); EQ(get(second), first);

    const uint32_t wide = scratch(16), counted = word(), narrow = word(), room = scratch(16);
    for (uint32_t i = 0; i < 5; i++) guest<be16>(wide)[i] = (uint16_t)"Edge"[i];
    call(RtlInitUnicodeString, counted, wide);
    EQ(call(RtlUnicodeStringToAnsiString, narrow, counted, 1), 0);
    EQ(get(narrow), 0x00040005); CHECK(!strcmp(guest<char>(get(narrow + 4)), "Edge"));
    call(RtlFreeAnsiString, narrow); EQ(get(narrow), 0); EQ(get(narrow + 4), 0);
    *guest<be32>(narrow) = 3, *guest<be32>(narrow + 4) = room;              // room for two letters
    EQ(call(RtlUnicodeStringToAnsiString, narrow, counted, 0), 0x80000005); CHECK(!strcmp(guest<char>(room), "Ed")); EQ(get(narrow), 0x00020003);
    EQ(call(RtlComputeCrc32, 0, text("123456789"), 9), 0xCBF43926);
    EQ(call(RtlComputeCrc32, call(RtlComputeCrc32, 0, text("1234"), 4), text("56789"), 5), 0xCBF43926);
    call(__imp___snprintf, out, 6, text("%d-%s"), 12, text("abcdef")); EQ(guest_context()->r3.u64, ~0ull); CHECK(!memcmp(guest(out), "12-abc", 6));
    EQ(call(__imp___snprintf, out, 60, text("%d-%s"), 12, text("abcdef")), 9); CHECK(!strcmp(guest<char>(out), "12-abcdef"));
    call(XeCryptSha, text("a"), 1, text("b"), 1, text("c"), 1, out, 20);
    const uint8_t abc[] = {0xA9, 0x99, 0x3E, 0x36, 0x47, 0x06, 0x81, 0x6A, 0xBA, 0x3E, 0x25, 0x71, 0x78, 0x50, 0xC2, 0x6C, 0x9C, 0xD0, 0xD8, 0x9D};
    CHECK(!memcmp(guest(out), abc, 20));
    EQ(call(XexGetModuleHandle, text("xam.xex"), out), 0xC0000135); EQ(get(out), 0);

    EQ(call(KeGetCurrentProcessType), 1); call(KeSetCurrentProcessType, 2); EQ(call(KeGetCurrentProcessType), 2);      // of this thread alone
    const uint32_t other = start_thread([&](uint32_t) { EQ(call(KeGetCurrentProcessType), 1); return 0; });
    EQ(wait(other), 0); call(NtClose, other); call(KeSetCurrentProcessType, 1); EQ(call(KeGetCurrentProcessType), 1);
    EQ(call(VdSetDisplayModeOverride, 0, 0), 0); EQ(call(NetDll_WSACleanup, 1), 0);

    const uint32_t memory = (uint32_t)call(ExAllocatePoolTypeWithTag, 100, 0x31323334, 0);
    CHECK(memory != 0); call(ExFreePool, memory);
    EQ(call(NtDeviceIoControlFile, 0x1234, 0, 0, 0, out, 0x70000, 0, 0, out + 16, 8), 0xC0000008);
}

// Calls that the kernel makes later, on the processor they are meant for, one after the other.
static void test_deferred_calls()
{
    const uint32_t first = scratch(28), second = scratch(28);
    std::atomic<int> runs{0}, inside{0}, together{0};
    std::atomic<uint32_t> seen[5]{};
    std::atomic<bool> hold{true};
    const uint32_t slow = guest_function([&](uint32_t dpc) {
        const PPCContext &c = *guest_context();
        seen[0] = dpc, seen[1] = c.r4.u32, seen[2] = c.r5.u32, seen[3] = c.r6.u32, seen[4] = *guest(c.r13.u32 + 0x10C);
        if (inside++) together++;
        while (hold) usleep(1000);
        inside--, runs++;
        return 0;
    });
    call(KeInitializeDpc, first, slow, 0x1111);
    EQ(*guest<be16>(first), 19); EQ(get(first + 12), slow); EQ(get(first + 16), 0x1111);
    *guest(first + 3) = 5;                                      // for processor 4
    EQ(call(KeInsertQueueDpc, first, 0x2222, 0x3333), 1);       // returns at once, though the call takes long
    for (int i = 0; i < 2000 && !inside; i++) usleep(1000);
    EQ(seen[0].load(), first); EQ(seen[1].load(), 0x1111); EQ(seen[2].load(), 0x2222); EQ(seen[3].load(), 0x3333); EQ(seen[4].load(), 4);
    call(KeInitializeDpc, second, slow, 0x4444);
    EQ(call(KeInsertQueueDpc, second, 0, 0), 1); EQ(call(KeInsertQueueDpc, second, 0, 0), 0);      // it waits already
    EQ(call(KeInsertQueueDpc, first, 0x5555, 0), 1);            // it runs, so it may wait again
    hold = false;
    for (int i = 0; i < 2000 && runs < 3; i++) usleep(1000);
    EQ(runs.load(), 3); EQ(together.load(), 0); EQ(seen[0].load(), first); EQ(seen[2].load(), 0x5555);
}

static void test_mapped_memory()
{
    const uint32_t memory = (uint32_t)call(MmAllocatePhysicalMemoryEx, 0, 4096, 4, 0, 0xFFFFFFFF, 0);
    const uint32_t mapped = (uint32_t)call(MmMapIoSpace, 2, call(MmGetPhysicalAddress, memory + 64), 64, 0x404);
    *guest<be32>(memory + 64) = 0x12345678; EQ(get(mapped), 0x12345678);
    EQ(call(MmMapIoSpace, 2, 0x7FEA1800, 64, 0x404), 0x7FEA1800);           // device registers have one place
    EQ(call(MmMapIoSpace, 2, 0x1FFFFFF0, 64, 0x404), 0);                    // past the end of memory
    call(MmFreePhysicalMemory, 0, memory);
    EQ(call(NetDll_WSACleanup, 1), 0);
}

static std::atomic<bool> tests_done{false};
static std::atomic<bool> quitting{false}, owner_waits{false};
static std::atomic<uint32_t> on_stack{0};                        // a word on the stack of a thread that waits for a worker
static std::atomic<int> stack_reads{0}, stack_lost{0};
static void test_main(PPCContext &__restrict, uint8_t *)
{
    struct { const char *name; void (*run)(); } const all[] = {
        {"boot", test_boot}, {"memory", test_memory}, {"events", test_events}, {"semaphores, mutants", test_semaphores_and_mutants}, {"threads", test_threads},
        {"locks", test_locks}, {"timers", test_timers}, {"files", test_files}, {"content", test_content}, {"user", test_user}, {"network events", test_network_events}, {"library", test_library}, {"later kernels", test_later_kernels},
        {"later kits", test_later_kits}, {"deferred calls", test_deferred_calls}, {"mapped memory", test_mapped_memory}};
    CHECK(!strcmp(guest<char>(get(0x82000104)), second_run ? "\"default.xex\" level?Name=x -FLAG" : "\"default.xex\""));
    for (const auto &test : all)
    {
        const bool quick = test.run == test_content || test.run == test_user;
        if (second_run && !quick) continue;
        const int before = failures;
        test.run();
        printf("%-20s %s\n", test.name, failures == before ? "ok" : "FAILED");
        fflush(stdout);
    }
    // Threads that would never end: quitting must not wait for them.
    start_thread([](uint32_t) { return call(KeDelayExecutionThread, 1, 0, 0); });
    start_thread([](uint32_t) { return wait(event(0, 0), 1e9); });
    start_thread([](uint32_t) { return wait(event(0, 0), 1e9); }, 1);
    start_thread([](uint32_t) { for (;;) sleep_ms(0); return 0; });
    // A thread waits for a worker that reads data on its stack. Quitting ends the waiting one first; the worker, busy, still reads.
    start_thread([](uint32_t) {
        on_stack = guest_context()->r1.u32 - 0x1000;
        *guest<be32>(on_stack) = 0x12345678;
        owner_waits = true;
        return wait(event(0, 0), 1e9);
    });
    start_thread([](uint32_t) {
        while (!owner_waits) sleep_ms(1);
        while (!quitting) usleep(100);
        for (const double end = now_ms() + 50; now_ms() < end; stack_reads++) if (get(on_stack) != 0x12345678) stack_lost++;
        return 0;
    });
    while (!owner_waits) sleep_ms(1);
    sleep_ms(20);
    if (!second_run) printf("%s", kernel_describe_threads().c_str());
    tests_done = true;
    call(KeDelayExecutionThread, 1, 0, 0);
}

static void put(std::vector<uint8_t> &file, size_t at, uint32_t value)
{
    if (file.size() < at + 4) file.resize(at + 4);
    for (int i = 0; i < 4; i++) file[at + (size_t)i] = (uint8_t)(value >> (24 - 8 * i));
}

int main(int argc, char **argv)
{
    if (argc < 3) return 2;
    data_dir = argv[1];
    second_run = !strcmp(argv[2], "second");
    if (second_run) setenv("X360_COMMAND_LINE", "level?Name=x -FLAG", 1);
    if (!second_run)
    {
        std::filesystem::create_directories(data_dir + "/game/NFS");
        std::ofstream(data_dir + "/game/NFS/ZDIR.BIN") << "0123456789ABCDEFGHIJKLMNOP";
        std::ofstream(data_dir + "/game/NFS/zzdata0.bin") << "x";
        std::ofstream(data_dir + "/game/NFS/other.txt") << "x";
        { std::ofstream big(data_dir + "/game/big.bin"); big.seekp(0x100000000ll); big << "after"; }
        std::vector<uint8_t> image(0x10000), xex;
        put(image, 0xD000, 0xCAFE0001);
        std::ofstream(data_dir + "/image.bin").write((char *)image.data(), (long)image.size());
        const uint32_t header[] = {0x58455832, 0, 0x400, 0, 0x100, 6, 0x10100, ENTRY, 0x10201, IMAGE, 0x20200, 0x20000, 0x20104, 0x200, 0x40006, 0x220, 0x103FF, 0x240};
        for (size_t i = 0; i < std::size(header); i++) put(xex, i * 4, header[i]);
        put(xex, 0x104, 0x10000);
        const uint32_t tls[] = {64, 0x8200D000, 8, 8};
        for (size_t i = 0; i < 4; i++) put(xex, 0x200 + i * 4, tls[i]);
        put(xex, 0x22C, 0x12345678);
        const uint32_t imports[] = {12 + 12 + 52, 12, 1, 0x61000000, 0, 0};                  // one library "a": a variable, then a function
        for (size_t i = 0; i < std::size(imports); i++) put(xex, 0x240 + i * 4, imports[i]);
        put(xex, 0x258, 52); put(xex, 0x258 + 36, 3); put(xex, 0x258 + 40, 0x82000100); put(xex, 0x258 + 44, 0x82000200); put(xex, 0x258 + 48, 0x82001F00);
        put(xex, 0x3FC, 0);
        std::ofstream(data_dir + "/program.xex").write((char *)xex.data(), (long)xex.size());
    }
    KernelConfig config;
    config.game_dir = data_dir + "/game";
    config.image_path = data_dir + "/image.bin";
    config.xex_header_path = data_dir + "/program.xex";
    config.save_dir = data_dir + "/saves";
    config.cache_dir = data_dir + "/cache";
    std::string error;
    cpu_install_fault_handler();
    if (!kernel_init(config, error)) { printf("kernel_init: %s\n", error.c_str()); return 1; }
    kernel_run();
    for (int i = 0; i < 5000 && !tests_done; i++) usleep(10000);
    if (!tests_done) { printf("FAILED: the tests hang\n%s", kernel_describe_threads().c_str()); _exit(1); }
    const double t = now_ms();
    quitting = true;
    kernel_stop();
    const double took = now_ms() - t;
    CHECK(took < 150);
    CHECK(!kernel_running());
    CHECK(stack_reads > 1000);
    EQ(stack_lost.load(), 0);
    printf("%s run: %d checks, %d failed; stopped in %.1f ms\n", second_run ? "second" : "first", checks.load(), failures.load(), took);
    fflush(stdout);
    _exit(failures != 0);
}
