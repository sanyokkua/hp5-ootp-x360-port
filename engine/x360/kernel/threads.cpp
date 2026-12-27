// SPDX-License-Identifier: MIT
// Guest threads: each one is a thread of the Mac with its own guest stack and thread block.
#include "binding.h"
#include "memory.h"
#include <algorithm>
#include <cinttypes>
#include <dispatch/dispatch.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <os/os_sync_wait_on_address.h>
#include <pthread.h>
#include <setjmp.h>
#include <unistd.h>

namespace kernel
{
void waits_stop(const std::vector<Thread *> &threads, KernelLock &lock);
std::string describe_wait(const Thread &thread);

std::atomic<bool> stopping{false};
static std::vector<Thread *> threads;                            // under the kernel lock; living threads
static uint32_t next_id = 1;
static thread_local Thread *current;
static std::atomic<bool> tls_used[Thread::TLS_SLOTS];

enum : uint32_t { ATTENTION_SUSPEND = 1, ATTENTION_PRIORITY = 2, ATTENTION_STOP = 4 };

// Fields of the thread block that games read without asking the kernel.
enum : uint32_t
{
    PCR_TLS = 0x000, PCR_THREAD = 0x100, PCR_PROCESSOR = 0x10C, PCR_SIZE = 0xAB0,
    THREAD_PROCESS = 0x084, THREAD_EXIT_STATUS = 0x140, THREAD_ID = 0x14C, THREAD_SIZE = 0x2E0,
    PROCESS_QUANTUM = 0x0C,
};

Thread *current_thread() { return current; }

static uint32_t process_block()
{
    static const uint32_t block = [] {
        const uint32_t p = allocate_guest_object(0x100);
        *guest<be32>(p + PROCESS_QUANTUM) = 60;
        return p;
    }();
    return block;
}

Thread::Thread() : Object(KIND, Dispatcher::Thread, 0, THREAD_SIZE)
{
    pcr = allocate_guest_object(PCR_SIZE);
    tls = allocate_guest_object(std::max(0x100u, config.tls_data_size + 0x20));
    if (config.tls_data && config.tls_raw_size) memcpy(guest(tls), guest(config.tls_data), std::min(config.tls_raw_size, config.tls_data_size));
    *guest<be32>(pcr + PCR_TLS) = tls;
    *guest<be32>(pcr + PCR_THREAD) = body;
    *guest<be32>(body + THREAD_PROCESS) = process_block();
    wake = 1;                                                    // not in a wait
    KernelLock lock;
    id = next_id++;
    *guest<be32>(body + THREAD_ID) = id;
    if (stopping) attention = ATTENTION_STOP;
    threads.push_back(this);
}

Thread::~Thread() {}                                             // what the thread itself used is freed at its end

static void apply_priority(Thread *thread)
{
    // The console's scheduler is strict. macOS gets a hint: everything the game runs belongs on fast cores, only
    // workers below normal may go elsewhere.
    if (thread->realtime) return;
    const int32_t p = thread->priority;
    if (p < 0) pthread_set_qos_class_self_np(QOS_CLASS_USER_INITIATED, std::max(p, -15));
    else pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, p >= 15 ? 0 : p > 0 ? -1 : -2);
}

void thread_make_realtime(uint64_t period_ns, uint64_t work_ns)
{
    mach_timebase_info_data_t info;
    mach_timebase_info(&info);
    auto ticks = [&](uint64_t ns) { return (uint32_t)(ns * info.denom / info.numer); };
    thread_time_constraint_policy_data_t policy = {ticks(period_ns), ticks(work_ns), ticks(std::min(period_ns, work_ns * 3)), TRUE};
    thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY, (thread_policy_t)&policy, THREAD_TIME_CONSTRAINT_POLICY_COUNT);
}

void thread_attention()
{
    Thread *thread = current;
    while (true)
    {
        const uint32_t attention = thread->attention.load(std::memory_order_acquire);
        if (attention & ATTENTION_STOP)
        {
            if (thread->exit_point) thread_exit(0);
            return;                                              // our own code sees kernel_running() and ends by itself
        }
        if (attention & ATTENTION_PRIORITY) { thread->attention &= ~ATTENTION_PRIORITY; apply_priority(thread); }
        if (!(attention & ATTENTION_SUSPEND) || thread->critical_region) return;
        {
            KernelLock lock;
            if (!thread->suspend_count) { thread->attention &= ~ATTENTION_SUSPEND; continue; }
            if (stopping) continue;
            thread->parked = 1;
        }
        while (thread->parked.load(std::memory_order_acquire)) os_sync_wait_on_address(&thread->parked, 1, 4, OS_SYNC_WAIT_ON_ADDRESS_NONE);
    }
}

static void unpark(Thread *thread, KernelLock &lock)
{
    if (thread->parked.exchange(0)) lock.wake(&thread->parked);
}

static void finish_thread(Thread *thread, uint32_t code)
{
    {
        KernelLock lock;
        thread->finished = true;
        *guest<be32>(thread->body + THREAD_EXIT_STATUS) = code;
        for (uint32_t mutant : std::exchange(thread->mutants, {}))
        {
            Dispatcher *h = guest<Dispatcher>(mutant);
            h->abandoned = 1;
            h->owner = 0;
            h->signal = 0;
            signal_add(mutant, 1, lock);
        }
        thread->apcs.clear();
        event_set(thread->body, lock);
        std::erase(threads, thread);
    }
    cpu_set_context(nullptr);
    current = nullptr;
    if (stopping) return;                                        // the program ends: a busy thread may still read this one's stack
    if (thread->stack_is_virtual) virtual_release(thread->stack);
    else memory_free(thread->stack);
    memory_free(thread->pcr);
    memory_free(thread->tls);
    object_release(thread);
}

void thread_exit(uint32_t code)
{
    current->ctx.r3.u64 = code;
    _longjmp(*(jmp_buf *)current->exit_point, 1);
}

static void *thread_main(void *argument)
{
    Thread *thread = (Thread *)argument;
    pthread_setname_np(thread->name.c_str());
    cpu_thread_setup();
    cpu_set_context(&thread->ctx);
    current = thread;
    thread->ctx.fpscr.loadFromHost();
    if (thread->realtime) thread_make_realtime(5000000, 1000000);
    else apply_priority(thread);
    if (thread->host_body) thread->host_body();
    else
    {
        jmp_buf end;
        thread->exit_point = &end;
        if (!_setjmp(end))
        {
            thread_attention();                                  // created suspended
            PPCContext &ctx = thread->ctx;
            uint8_t *base = x360_base;
            PPC_CALL_INDIRECT_FUNC(thread->start);
        }
    }
    finish_thread(thread, thread->ctx.r3.u32);
    return nullptr;
}

static bool launch(Thread *thread, size_t host_stack)
{
    const uint32_t top = thread->stack + thread->stack_size;
    thread->ctx.r1.u64 = top - 0x100;                            // room for a first frame; the back chain is 0
    thread->ctx.r13.u64 = thread->pcr;
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attributes, host_stack);
    pthread_t host;
    const int error = pthread_create(&host, &attributes, thread_main, thread);
    pthread_attr_destroy(&attributes);
    return error == 0;
}

static uint32_t create_guest_thread(uint32_t start, uint64_t r3, uint64_t r4, uint32_t stack_size, bool suspended, int processor, int32_t priority,
                                    size_t host_stack, Thread **result)
{
    Thread *thread = new Thread;
    // The translated code keeps the console's frames, so the size the game asks for is right.
    thread->stack_size = std::max((stack_size + 0xFFFF) & ~0xFFFFu, 0x10000u);
    thread->stack = virtual_reserve(0, thread->stack_size, 4, true, true);
    if (!thread->stack || !virtual_commit(thread->stack, thread->stack_size, 4)) x360_fatal("kernel", "no memory for the stack of a thread (%u bytes)", thread->stack_size);
    thread->stack_is_virtual = true;
    thread->start = start;
    thread->ctx.r3.u64 = r3;
    thread->ctx.r4.u64 = r4;
    thread->priority = priority;
    *guest(thread->pcr + PCR_PROCESSOR) = (uint8_t)processor;
    if (suspended) { thread->suspend_count = 1; thread->attention |= ATTENTION_SUSPEND; }
    char name[32];
    snprintf(name, sizeof name, "guest %u %08X", thread->id, start);
    thread->name = name;
    object_retain(thread);                                       // one for the caller, one for the running thread
    if (!launch(thread, host_stack)) x360_fatal("kernel", "no thread left on this Mac");
    *result = thread;
    return STATUS_SUCCESS;
}

static Ref<Thread> thread_from_body(uint32_t body)
{
    Ref<> object = object_from_body(body);
    return Ref<Thread>(object && object->kind == Kind::Thread ? static_cast<Thread *>(object.release()) : nullptr);
}
Ref<Thread> thread_by_id(uint32_t id)
{
    KernelLock lock;
    for (Thread *thread : threads)
        if (thread->id == id) { thread->references++; return Ref<Thread>(thread); }
    return {};
}
static uint8_t &processor_of(const Thread *thread) { return *guest(thread->pcr + PCR_PROCESSOR); }

void threads_run_main()
{
    Thread *thread;
    create_guest_thread(config.entry_point, 0, 0, config.stack_size, false, 0, 0, 64 << 20, &thread);
    object_release(thread);
}
bool threads_alive()
{
    KernelLock lock;
    return !threads.empty();
}
static std::atomic<dispatch_semaphore_t> deferred_signal;       // for the thread of KeInsertQueueDpc

void threads_stop()
{
    {
        KernelLock lock;
        stopping = true;
        for (Thread *thread : threads) { thread->attention |= ATTENTION_STOP; unpark(thread, lock); }
        waits_stop(threads, lock);
    }
    if (deferred_signal) dispatch_semaphore_signal(deferred_signal);
    // Threads in a long calculation only notice at their next kernel call: do not wait for those.
    for (int i = 0; i < 100 && threads_alive(); i++) usleep(2000);
}
} // namespace kernel

using namespace kernel;

void guest_thread_create(const char *name, int processor, bool realtime, std::function<void()> body)
{
    Thread *thread = new Thread;
    thread->stack_size = 0x40000;
    thread->stack = allocate_guest_object(thread->stack_size);
    thread->host_body = std::move(body);
    thread->realtime = realtime;
    thread->name = name;
    thread->priority = 15;
    processor_of(thread) = (uint8_t)processor;
    if (!launch(thread, 8 << 20)) x360_fatal("kernel", "no thread left on this Mac");
}

void kernel_set_processor(int processor) { processor_of(current_thread()) = (uint8_t)processor; }

// The return addresses on the thread's stack: every frame begins with the address of the one before, below which the caller's lies.
static std::string describe_calls(const Thread &thread)
{
    std::string text;
    uint32_t frame = thread.ctx.r1.u32;
    const uint32_t end = thread.stack + thread.stack_size;
    for (int i = 0; i < 12 && frame >= thread.stack && frame < end - 8 && !(frame & 7); i++)
    {
        const uint32_t before = guest<be32>(frame)->get();
        if (before <= frame || before >= end) break;
        char part[12];
        snprintf(part, sizeof part, " %08X", guest<be32>(before - 8)->get());
        text += part, frame = before;
    }
    return text;
}

std::string kernel_describe_threads()
{
    KernelLock lock;
    std::string text;
    for (const Thread *thread : threads)
    {
        char line[256];
        std::string state = describe_wait(*thread);
        if (thread->parked) state = "suspended";
        else if (state.empty()) state = "runs";
        snprintf(line, sizeof line, "thread %u \"%s\" on %u: ", thread->id, thread->name.c_str(), *guest(thread->pcr + PCR_PROCESSOR));
        text += line + state;
        snprintf(line, sizeof line, "; last kernel call %s from %08X, r1 %08X, called from", thread->last_call, thread->last_call_from, thread->ctx.r1.u32);
        text += line + describe_calls(*thread) + '\n';
    }
    return text;
}

// ---- exports ---------------------------------------------------------------------------------------------------------------
EXPORT(uint32_t, ExCreateThread, be32 *handle, uint32_t stack_size, be32 *id, uint32_t xapi_startup, uint32_t start, uint32_t context, uint32_t flags)
{
    Thread *thread;
    const uint32_t mask = flags >> 24;
    const int processor = mask ? __builtin_ctz(mask) : current_thread() ? processor_of(current_thread()) : 0;
    create_guest_thread(xapi_startup ? xapi_startup : start, xapi_startup ? start : context, xapi_startup ? context : 0,
                        stack_size ? stack_size : config.stack_size, flags & 1, processor, 0, 8 << 20, &thread);
    if (id) *id = thread->id;
    const uint32_t value = handle_create(thread);
    if (handle) *handle = value;
    else handle_close(value);
    return STATUS_SUCCESS;
}

// A task of xam: a thread that runs one function with the message as its argument.
EXPORT(uint32_t, XamTaskSchedule, uint32_t start, uint32_t message, const be32 *, be32 *handle)
{
    Thread *thread;
    const int processor = current_thread() ? processor_of(current_thread()) : 0;
    create_guest_thread(start, message, 0, config.stack_size, false, processor, 0, 8 << 20, &thread);
    const uint32_t value = handle_create(thread);
    if (handle) *handle = value;
    else handle_close(value);
    return 0;
}
EXPORT(uint32_t, XamTaskCloseHandle, uint32_t handle) { return handle_close(handle); }
EXPORT(uint32_t, XamTaskShouldExit, uint32_t) { return stopping; }

EXPORT(void, ExTerminateThread, uint32_t code)
{
    if (!current_thread()->exit_point) x360_fatal("kernel", "a callback ends its thread");
    thread_exit(code);
}

EXPORT(uint32_t, XexUnloadImageAndExitThread, uint32_t, uint32_t code) { thread_exit(code); }

EXPORT(uint32_t, NtSuspendThread, uint32_t handle, be32 *previous)
{
    Ref<Thread> thread = handle_as<Thread>(handle);
    if (!thread) return STATUS_INVALID_HANDLE;
    int count;
    {
        KernelLock lock;
        count = thread->suspend_count++;
        thread->attention |= ATTENTION_SUSPEND;
    }
    if (previous) *previous = count;
    return STATUS_SUCCESS;                                       // the current thread stops when this call ends
}

static uint32_t resume(Thread *thread)                           // returns the count before
{
    KernelLock lock;
    const int count = thread->suspend_count;
    if (count && !--thread->suspend_count) unpark(thread, lock);
    return (uint32_t)count;
}
EXPORT(uint32_t, NtResumeThread, uint32_t handle, be32 *previous)
{
    Ref<Thread> thread = handle_as<Thread>(handle);
    if (!thread) return STATUS_INVALID_HANDLE;
    const uint32_t count = resume(thread.get());
    if (previous) *previous = count;                             // the game's own wrapper returns it
    return STATUS_SUCCESS;
}
EXPORT(uint32_t, KeResumeThread, uint32_t body)
{
    Ref<Thread> thread = thread_from_body(body);
    return thread ? resume(thread.get()) : 0;
}

EXPORT(uint32_t, NtQueueApcThread, uint32_t handle, uint32_t routine, uint32_t a, uint32_t b, uint32_t c)
{
    Ref<Thread> thread = handle_as<Thread>(handle);
    if (!thread) return STATUS_INVALID_HANDLE;
    thread_queue_apc(thread.get(), {routine, {a, b, c}});
    return STATUS_SUCCESS;
}

EXPORT(uint32_t, KeSetAffinityThread, uint32_t body, uint32_t mask, be32 *previous)
{
    Ref<Thread> thread = thread_from_body(body);
    if (!thread || !(mask & 0x3F)) return STATUS_INVALID_PARAMETER;
    if (previous) *previous = 1u << processor_of(thread.get());
    processor_of(thread.get()) = (uint8_t)__builtin_ctz(mask);
    return STATUS_SUCCESS;
}

EXPORT(uint32_t, KeSetBasePriorityThread, uint32_t body, int32_t increment)
{
    Ref<Thread> thread = thread_from_body(body);
    if (!thread) return 0;
    const int32_t before = std::exchange(thread->priority, increment);
    thread->attention |= ATTENTION_PRIORITY;                     // macOS lets a thread change only itself
    return (uint32_t)before;
}
EXPORT(uint32_t, KeQueryBasePriorityThread, uint32_t body)
{
    Ref<Thread> thread = thread_from_body(body);
    return thread ? (uint32_t)thread->priority : 0;
}
EXPORT(uint32_t, KeSetDisableBoostThread, uint32_t, uint32_t) { return 0; }

EXPORT(uint32_t, ObLookupThreadByThreadId, uint32_t id, be32 *body)
{
    Ref<Thread> thread = thread_by_id(id);
    if (!thread) return STATUS_INVALID_PARAMETER;
    *body = thread.release()->body;
    return STATUS_SUCCESS;
}

static thread_local uint32_t process_type = 1;                      // a title; a kit of 2011 changes it for a moment around a call
EXPORT_FAST(uint32_t, KeGetCurrentProcessType) { return process_type; }
EXPORT(void, KeSetCurrentProcessType, uint32_t type) { process_type = type; }

// ---- deferred calls -----------------------------------------------------------------------------------------------------------
// Direct3D asks for one when a list of commands is ready for the processor that waits for it. On the console they run between threads and
// never overlap on a processor; here one thread makes them all, in order.
struct DeferredCall
{
    be16 type;
    uint8_t importance, target;                                  // target: a processor's number + 1; 0: the caller's
    be32 next, previous, function, context, argument1, argument2;
};
static_assert(sizeof(DeferredCall) == 28);
struct WaitingCall { uint32_t address; int processor; };
static std::mutex deferred_lock;
static std::deque<WaitingCall> deferred;

static void make_deferred_calls()
{
    for (;;)
    {
        dispatch_semaphore_wait(deferred_signal, DISPATCH_TIME_FOREVER);
        if (stopping) return;
        WaitingCall call;
        uint32_t function, context, argument1, argument2;
        {
            std::lock_guard guard(deferred_lock);
            call = deferred.front(), deferred.pop_front();
            const DeferredCall &d = *guest<DeferredCall>(call.address);     // read before it may be queued again
            function = d.function, context = d.context, argument1 = d.argument1, argument2 = d.argument2;
        }
        kernel_set_processor(call.processor);
        guest_call(function, {call.address, context, argument1, argument2});
    }
}
EXPORT(void, KeInitializeDpc, DeferredCall *call, uint32_t function, uint32_t context)
{
    memset((void *)call, 0, sizeof *call);
    call->type = 19;
    call->function = function;
    call->context = context;
}
EXPORT(uint32_t, KeInsertQueueDpc, uint32_t address, uint32_t argument1, uint32_t argument2)
{
    DeferredCall &d = *guest<DeferredCall>(address);
    std::lock_guard guard(deferred_lock);
    for (const WaitingCall &waiting : deferred)
        if (waiting.address == address) return 0;
    d.argument1 = argument1;
    d.argument2 = argument2;
    const int processor = d.target ? d.target - 1 : processor_of(current_thread());
    deferred.push_back({address, processor});
    if (!deferred_signal)
    {
        deferred_signal = dispatch_semaphore_create(0);
        guest_thread_create("deferred calls", processor, true, make_deferred_calls);
    }
    dispatch_semaphore_signal(deferred_signal);
    return 1;
}

EXPORT(void, KeEnterCriticalRegion) { current_thread()->critical_region++; }
EXPORT(void, KeLeaveCriticalRegion) { current_thread()->critical_region--; }
EXPORT(void, KiApcNormalRoutineNop) {}
EXPORT(void, KeEnableFpuExceptions, uint32_t) {}
EXPORT_ANSWER(KeLockL2, 0)
EXPORT_ANSWER(KeUnlockL2, 0)

// ---- thread local storage ----------------------------------------------------------------------------------------------------
EXPORT(uint32_t, KeTlsAlloc)
{
    KernelLock lock;
    for (uint32_t i = 0; i < Thread::TLS_SLOTS; i++)
        if (!tls_used[i])
        {
            tls_used[i] = true;
            for (Thread *thread : threads) thread->values[i] = 0;
            return i;
        }
    return 0xFFFFFFFF;
}
EXPORT(uint32_t, KeTlsFree, uint32_t index)
{
    if (index >= Thread::TLS_SLOTS) return 0;
    tls_used[index] = false;
    return 1;
}
EXPORT_FAST(uint32_t, KeTlsGetValue, uint32_t index)
{
    return index < Thread::TLS_SLOTS ? current_thread()->values[index].load(std::memory_order_relaxed) : 0;
}
EXPORT_FAST(uint32_t, KeTlsSetValue, uint32_t index, uint32_t value)
{
    if (index >= Thread::TLS_SLOTS) return 0;
    current_thread()->values[index].store(value, std::memory_order_relaxed);
    return 1;
}
