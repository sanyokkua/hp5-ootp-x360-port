// SPDX-License-Identifier: MIT
// Clocks, sleeping and timers. Everything counts in the console's time base, which stands still while the app is
// paused, so all clocks of the game stop and go on together.
#include "binding.h"
#include <algorithm>
#include <mach/mach_time.h>
#include <pthread.h>
#include <sched.h>
#include <time.h>
#include <unistd.h>

namespace kernel
{
static constexpr uint64_t UNIX_EPOCH = 116444736000000000;       // 1970 in 100 ns since 1601
static uint64_t boot_time;                                        // system time when the time base was 0

uint64_t interrupt_time() { return (uint64_t)((unsigned __int128)x360_timebase() * 80 / 399); }
uint64_t system_time() { return boot_time + interrupt_time(); }

uint64_t file_time(int64_t seconds, long nanoseconds)
{
    // The console's clock setting has no time zone here, so the game shows this time as it is: make it local.
    tm local;
    const time_t t = seconds;
    localtime_r(&t, &local);
    return UNIX_EPOCH + (uint64_t)(seconds + local.tm_gmtoff) * 10000000 + (uint64_t)nanoseconds / 100;
}

struct Timer : Object
{
    static constexpr Kind KIND = Kind::Timer;
    bool armed = false;
    uint64_t due = 0, period = 0;                                // time base
    uint32_t routine = 0, context = 0, thread = 0;
    explicit Timer(bool automatic);
    ~Timer() override;
};
static std::vector<Timer *> timers;                              // under the kernel lock; all that exist
static std::atomic<int> armed_timers{0};

Timer::Timer(bool automatic) : Object(KIND, automatic ? Dispatcher::AutoTimer : Dispatcher::ManualTimer, 0)
{
    KernelLock lock;
    timers.push_back(this);
}
Timer::~Timer()
{
    KernelLock lock;
    if (armed) armed_timers--;
    std::erase(timers, this);
}

static void arm(Timer *timer, bool armed)                        // under the kernel lock
{
    if (timer->armed != armed) armed_timers += armed ? 1 : -1;
    timer->armed = armed;
}

static void expire_timers()
{
    if (!armed_timers.load(std::memory_order_relaxed)) return;
    struct Due { uint32_t thread; Apc apc; };
    std::vector<Due> calls;
    {
        KernelLock lock;
        const uint64_t now = x360_timebase();
        for (Timer *timer : timers)
        {
            if (!timer->armed || timer->due > now) continue;
            const uint64_t time = system_time();
            if (timer->period) timer->due += (1 + (now - timer->due) / timer->period) * timer->period;   // from the due time, not from now
            else arm(timer, false);
            if (timer->routine) calls.push_back({timer->thread, {timer->routine, {timer->context, (uint32_t)time, time >> 32}}});
            event_set(timer->body, lock);
        }
    }
    for (const Due &due : calls)
        if (Ref<Thread> thread = thread_by_id(due.thread)) thread_queue_apc(thread.get(), due.apc);
}

// ---- the clock thread: what the console's 1 ms clock interrupt does ------------------------------------------------------------
static pthread_t clock_thread;
static std::atomic<bool> clock_runs{false};
static uint32_t bundle_address;

static void write_bundle()
{
    uint8_t *bundle = guest(bundle_address);
    const uint64_t since_boot = interrupt_time();
    x360_store<uint64_t>(bundle, since_boot);
    x360_store<uint64_t>(bundle + 8, boot_time + since_boot);
    x360_store<uint32_t>(bundle + 16, (uint32_t)(since_boot / 10000));
}

static void *clock_main(void *)
{
    pthread_setname_np("console clock");
    thread_make_realtime(1000000, 100000);
    mach_timebase_info_data_t info;
    mach_timebase_info(&info);
    const uint64_t step = 1000000ull * info.denom / info.numer;
    for (uint64_t next = mach_absolute_time(); clock_runs; )
    {
        write_bundle();
        expire_timers();
        next = std::max(next + step, mach_absolute_time());      // after a stall go on from now
        mach_wait_until(next);
    }
    return nullptr;
}

bool clock_start(uint32_t bundle)
{
    timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    boot_time = file_time(now.tv_sec, now.tv_nsec) - interrupt_time();
    bundle_address = bundle;
    write_bundle();
    clock_runs = true;
    return pthread_create(&clock_thread, nullptr, clock_main, nullptr) == 0;
}
void clock_stop()
{
    if (clock_runs.exchange(false)) pthread_join(clock_thread, nullptr);
}

// ---- Sleep(0) ----------------------------------------------------------------------------------------------------------------------
// Games poll with it. A plain yield would keep a core busy, so a thread that has done nothing else for half a
// millisecond sleeps 100 us at a time. If macOS oversleeps badly three times in a second, it only yields for the next one.
static void yield_now(Thread *thread)
{
    constexpr uint64_t US = X360_TIMEBASE_HZ / 1000000 + 1;
    const uint64_t now = x360_timebase();
    if (now - thread->yield_last > 300 * US) thread->yield_start = now;
    thread->yield_last = now;
    if (now - thread->yield_start < 500 * US || now < thread->yield_only_until) { sched_yield(); return; }
    usleep(100);
    const uint64_t after = x360_timebase();
    thread->yield_last = after;
    if (after - now < 2000 * US) return;
    if (after - thread->late_since > X360_TIMEBASE_HZ) { thread->late_since = after; thread->late_sleeps = 0; }
    if (++thread->late_sleeps == 3) thread->yield_only_until = after + X360_TIMEBASE_HZ;
}
} // namespace kernel

using namespace kernel;

EXPORT(uint32_t, KeDelayExecutionThread, uint32_t, uint32_t alertable, const be64 *interval)
{
    const Deadline deadline = deadline_from(interval);
    if (deadline.kind == Deadline::Never) X360_LOG_LIMIT("kernel", 5, "a thread sleeps for ever (%s)", current_thread()->name.c_str());
    const uint32_t status = wait_for(nullptr, 0, false, (uint8_t)alertable, deadline);
    if (status == STATUS_USER_APC) return status;
    if (deadline.kind == Deadline::Now) yield_now(current_thread());
    return STATUS_SUCCESS;
}
EXPORT(uint32_t, NtYieldExecution)
{
    yield_now(current_thread());
    return STATUS_SUCCESS;
}

EXPORT_FAST(uint64_t, KeQueryPerformanceFrequency) { return X360_TIMEBASE_HZ; }
EXPORT_FAST(void, KeQuerySystemTime, be64 *time) { *time = system_time(); }

EXPORT(uint32_t, NtCreateTimer, be32 *handle, uint32_t, uint32_t type)
{
    *handle = handle_create(new Timer(type == 1));
    return STATUS_SUCCESS;
}
EXPORT(uint32_t, NtSetTimerEx, uint32_t handle, const be64 *due, uint32_t routine, uint32_t, uint32_t context, uint32_t, uint32_t period_ms, uint8_t *previous)
{
    if (!due) return STATUS_INVALID_PARAMETER;
    const Deadline deadline = deadline_from(due);
    int32_t before;
    {
        KernelLock lock;
        Object *object = handle_peek(handle, lock);
        if (!object) return STATUS_INVALID_HANDLE;
        if (object->kind != Kind::Timer) return STATUS_OBJECT_TYPE_MISMATCH;
        Timer *timer = static_cast<Timer *>(object);
        before = event_reset(timer->body);                       // a timer that is set again starts unsignalled
        timer->period = period_ms * (X360_TIMEBASE_HZ / 1000);
        timer->routine = routine;
        timer->context = context;
        timer->thread = current_thread()->id;
        timer->due = deadline.kind == Deadline::Now ? x360_timebase() : deadline.timebase;
        arm(timer, deadline.kind != Deadline::Never);
    }
    if (previous) *previous = before > 0;
    return STATUS_SUCCESS;
}
EXPORT(uint32_t, NtCancelTimer, uint32_t handle, uint8_t *was_set)
{
    bool armed;
    {
        KernelLock lock;
        Object *object = handle_peek(handle, lock);
        if (!object) return STATUS_INVALID_HANDLE;
        if (object->kind != Kind::Timer) return STATUS_OBJECT_TYPE_MISMATCH;
        Timer *timer = static_cast<Timer *>(object);
        armed = timer->armed;
        arm(timer, false);
    }
    if (was_set) *was_set = armed;
    return STATUS_SUCCESS;
}
