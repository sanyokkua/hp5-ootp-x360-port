// SPDX-License-Identifier: MIT
// Objects, handles and waits.
//
// A wait is always handed over by the thread that signals: it takes the event or the count for the oldest waiter, under
// the kernel lock, and then wakes just that thread. So nobody can overtake a thread that already waits, and no thread
// wakes up for nothing. The waiters of one object are found by its guest address; objects that the game makes in its
// own memory need no registration for that.
#include "binding.h"
#include <algorithm>
#include <os/os_sync_wait_on_address.h>
#include <unordered_map>

namespace kernel
{
// ---- the lock -------------------------------------------------------------------------------------------------------------
static os_unfair_lock kernel_lock = OS_UNFAIR_LOCK_INIT;

static void wake_word(std::atomic<uint32_t> *word) { os_sync_wake_by_address_any(word, 4, OS_SYNC_WAKE_BY_ADDRESS_NONE); }

KernelLock::KernelLock() { os_unfair_lock_lock(&kernel_lock); }
KernelLock::~KernelLock()
{
    os_unfair_lock_unlock(&kernel_lock);
    for (int i = 0; i < count_; i++) wake_word(words_[i]);
}
void KernelLock::wake(std::atomic<uint32_t> *word)
{
    if (count_ == 32) wake_word(word);
    else words_[count_++] = word;
}

// ---- objects ---------------------------------------------------------------------------------------------------------------
static std::unordered_map<uint32_t, Object *> bodies;

uint32_t allocate_guest_object(uint32_t size)
{
    const uint32_t address = memory_alloc(size, 64);
    if (!address) x360_fatal("kernel", "no memory for kernel objects (%u bytes)", size);
    return address;
}

Object::Object(Kind kind, Dispatcher::Type type, int32_t signal, uint32_t body_size) : kind(kind), body(allocate_guest_object(body_size))
{
    Dispatcher *h = header();
    h->type = type;
    h->size = (uint8_t)(body_size / 4);
    h->signal = (uint32_t)signal;
    h->next = h->previous = body + 8;
    KernelLock lock;
    bodies[body] = this;
}
Object::~Object() { memory_free(body); }

void object_retain(Object *object)
{
    KernelLock lock;
    object->references++;
}
void object_release(Object *object)
{
    {
        KernelLock lock;
        if (--object->references) return;
        bodies.erase(object->body);
    }
    delete object;
}

Ref<> object_from_body(uint32_t body)
{
    KernelLock lock;
    auto it = bodies.find(body);
    if (it == bodies.end()) return {};
    it->second->references++;
    return Ref<>(it->second);
}

// ---- handles ---------------------------------------------------------------------------------------------------------------
static constexpr uint32_t HANDLE_BASE = 0xF8000000, CURRENT_THREAD = 0xFFFFFFFE;
static std::vector<Object *> handles;
static std::deque<uint32_t> free_handles;    // oldest first: a stale handle is noticed instead of hitting a new object

uint32_t handle_create(Object *adopt)
{
    KernelLock lock;
    uint32_t index;
    if (free_handles.size() > 256) { index = free_handles.front(); free_handles.pop_front(); }
    else { index = (uint32_t)handles.size(); handles.push_back(nullptr); }
    handles[index] = adopt;
    return HANDLE_BASE + (index + 1) * 4;
}

Object *handle_peek(uint32_t handle, KernelLock &)
{
    if (handle == CURRENT_THREAD) return current_thread();
    const uint32_t index = (handle - HANDLE_BASE) / 4 - 1;
    return handle > HANDLE_BASE && !(handle & 3) && index < handles.size() ? handles[index] : nullptr;
}

Ref<> handle_object(uint32_t handle)
{
    KernelLock lock;
    Object *object = handle_peek(handle, lock);
    if (object) object->references++;
    return Ref<>(object);
}

bool handle_close(uint32_t handle)
{
    Object *object;
    {
        KernelLock lock;
        if (handle == CURRENT_THREAD || !(object = handle_peek(handle, lock))) return handle >= CURRENT_THREAD;
        const uint32_t index = (handle - HANDLE_BASE) / 4 - 1;
        handles[index] = nullptr;
        free_handles.push_back(index);
    }
    object_release(object);
    return true;
}

size_t handle_count()
{
    KernelLock lock;
    return handles.size() - free_handles.size();
}

// ---- waits -----------------------------------------------------------------------------------------------------------------
static constexpr uint32_t BUCKETS = 256, WAIT_STOPPED = 0xFFFF0000;
static struct { WaitBlock *first, *last; } buckets[BUCKETS];

static auto &bucket_of(uint32_t address) { return buckets[(address >> 2 ^ address >> 10) % BUCKETS]; }

static void link(WaitBlock &block)
{
    auto &bucket = bucket_of(block.address);
    block.next = nullptr;
    block.previous = bucket.last;
    (bucket.last ? bucket.last->next : bucket.first) = &block;
    bucket.last = &block;
}
static void unlink(Thread *thread)
{
    for (uint32_t i = 0; i < thread->wait_count; i++)
    {
        WaitBlock &block = thread->blocks[i];
        auto &bucket = bucket_of(block.address);
        (block.previous ? block.previous->next : bucket.first) = block.next;
        (block.next ? block.next->previous : bucket.last) = block.previous;
    }
    thread->wait_count = 0;
    thread->blocks = nullptr;
}

static bool is_signalled(uint32_t address, const Thread *thread)
{
    const Dispatcher *h = guest<Dispatcher>(address);
    return (int32_t)load_shared(&h->signal) > 0 || (h->type == Dispatcher::Mutant && h->owner == thread->body);
}

// Takes what a wait takes: the event, one count, the mutant. True for a mutant whose owner died.
static bool take(uint32_t address, Thread *thread)
{
    Dispatcher *h = guest<Dispatcher>(address);
    const int32_t state = (int32_t)load_shared(&h->signal);
    switch (h->type)
    {
    case Dispatcher::AutoEvent:
    case Dispatcher::AutoTimer: store_shared(&h->signal, 0); break;
    case Dispatcher::Semaphore:
    case Dispatcher::Queue: store_shared(&h->signal, (uint32_t)(state - 1)); break;
    case Dispatcher::Mutant:
        store_shared(&h->signal, (uint32_t)(state - 1));
        if (state == 1)
        {
            h->owner = thread->body;
            thread->mutants.push_back(address);
            return std::exchange(h->abandoned, 0) != 0;
        }
        break;
    default: break;
    }
    return false;
}

template <typename AddressOf> static bool all_signalled(uint32_t count, const Thread *thread, AddressOf address)
{
    for (uint32_t i = 0; i < count; i++)
        if (!is_signalled(address(i), thread)) return false;
    return true;
}

static void end_wait(Thread *thread, uint32_t result, KernelLock &lock)
{
    unlink(thread);
    thread->wait_result = result;
    if (thread->wake.exchange(1, std::memory_order_acq_rel) == 2) lock.wake(&thread->wake);
}

static void serve_waiters(uint32_t address, KernelLock &lock)
{
again:
    for (WaitBlock *block = bucket_of(address).first; block; block = block->next)
    {
        Thread *thread = block->thread;
        if (block->address != address || !is_signalled(address, thread)) continue;
        if (!thread->wait_all)
        {
            const uint32_t index = block->index;
            end_wait(thread, (take(address, thread) ? STATUS_ABANDONED : 0) + index, lock);
            goto again;
        }
        auto at = [&](uint32_t i) { return thread->blocks[i].address; };
        if (!all_signalled(thread->wait_count, thread, at)) continue;   // must not hold up the others
        bool abandoned = false;
        for (uint32_t i = 0; i < thread->wait_count; i++) abandoned |= take(at(i), thread);
        end_wait(thread, abandoned ? STATUS_ABANDONED : 0, lock);
        goto again;
    }
}

int32_t event_set(uint32_t body, KernelLock &lock)
{
    Dispatcher *h = guest<Dispatcher>(body);
    const int32_t before = (int32_t)load_shared(&h->signal);
    store_shared(&h->signal, 1);
    serve_waiters(body, lock);
    return before;
}
int32_t event_reset(uint32_t body)
{
    be32 *signal = &guest<Dispatcher>(body)->signal;
    return (int32_t)__builtin_bswap32(__atomic_exchange_n(&signal->raw, 0, __ATOMIC_ACQ_REL));
}
int32_t event_pulse(uint32_t body, KernelLock &lock)
{
    const int32_t before = event_set(body, lock);
    event_reset(body);
    return before;
}
int32_t signal_add(uint32_t body, int32_t amount, KernelLock &lock)
{
    Dispatcher *h = guest<Dispatcher>(body);
    const int32_t before = (int32_t)load_shared(&h->signal);
    store_shared(&h->signal, (uint32_t)(before + amount));
    serve_waiters(body, lock);
    return before;
}

void IoPort::post(const Packet &packet)
{
    KernelLock lock;
    packets.push_back(packet);
    signal_add(body, 1, lock);
}

Deadline deadline_in(uint64_t ticks) { return {Deadline::At, x360_timebase() + ticks}; }

Deadline deadline_from(const be64 *interval)
{
    if (!interval) return {};
    const int64_t value = (int64_t)interval->get();
    uint64_t units;                                             // 100 ns
    if (value < 0) units = 0 - (uint64_t)value;
    else
    {
        const uint64_t now = system_time();
        units = (uint64_t)value > now ? (uint64_t)value - now : 0;
    }
    if (!units) return {Deadline::Now};
    if (units > 1ull << 54) return {};                          // Sleep(INFINITE) and other centuries
    return deadline_in((units * 399 + 79) / 80);                // 49.875 MHz / 10 MHz
}

uint32_t wait_for(const uint32_t *addresses, uint32_t count, bool all, bool alertable, Deadline deadline, int spin)
{
    Thread *thread = current_thread();
    if (!thread) x360_fatal("kernel", "a host thread waits for guest objects");
    if (count > 64) return STATUS_INVALID_PARAMETER;
    WaitBlock blocks[64];
    bool run_apcs = false;
    {
        KernelLock lock;
        auto at = [&](uint32_t i) { return addresses[i]; };
        if (all && count && all_signalled(count, thread, at))
        {
            bool abandoned = false;
            for (uint32_t i = 0; i < count; i++) abandoned |= take(addresses[i], thread);
            return abandoned ? STATUS_ABANDONED : 0;
        }
        for (uint32_t i = 0; !all && i < count; i++)
            if (is_signalled(addresses[i], thread)) return (take(addresses[i], thread) ? STATUS_ABANDONED : 0) + i;
        alertable = alertable && !thread->critical_region;
        if (alertable && !thread->apcs.empty()) run_apcs = true;
        else if (deadline.kind == Deadline::Now) return STATUS_TIMEOUT;
        else
        {
            thread->wait_count = count;
            thread->wait_all = all;
            thread->wait_alertable = alertable;
            thread->blocks = blocks;
            for (uint32_t i = 0; i < count; i++) { blocks[i].thread = thread; blocks[i].address = addresses[i]; blocks[i].index = i; link(blocks[i]); }
            thread->wake.store(0, std::memory_order_relaxed);
            if (stopping.load()) end_wait(thread, WAIT_STOPPED, lock);
        }
    }
    if (!run_apcs)
    {
        for (int i = 0; i < spin && !thread->wake.load(std::memory_order_acquire); i++) __builtin_arm_yield();
        uint64_t last_left = 0;
        while (true)
        {
            uint32_t state = 0;
            if (!thread->wake.compare_exchange_strong(state, 2, std::memory_order_acq_rel) && state == 1) break;
            if (deadline.kind == Deadline::Never) { os_sync_wait_on_address(&thread->wake, 2, 4, OS_SYNC_WAIT_ON_ADDRESS_NONE); continue; }
            const uint64_t now = x360_timebase();
            if (now >= deadline.timebase)
            {
                KernelLock lock;
                if (thread->wake.load(std::memory_order_acquire) == 1) break;   // served at the last moment
                unlink(thread);
                thread->wake.store(1, std::memory_order_relaxed);
                thread->wait_result = STATUS_TIMEOUT;
                break;
            }
            const uint64_t left = deadline.timebase - now;
            // The game's clock may stand still while the app is paused: then look again only once a millisecond.
            const uint64_t ns = left == last_left ? 1000000 : (uint64_t)((unsigned __int128)left * 1000000000 / X360_TIMEBASE_HZ) + 1;
            last_left = left;
            os_sync_wait_on_address_with_timeout(&thread->wake, 2, 4, OS_SYNC_WAIT_ON_ADDRESS_NONE, OS_CLOCK_MACH_ABSOLUTE_TIME, ns);
        }
        if (thread->wait_result == WAIT_STOPPED)
        {
            if (thread->exit_point) thread_exit(0);
            return STATUS_TIMEOUT;
        }
        run_apcs = thread->wait_result == STATUS_USER_APC;
    }
    if (!run_apcs) return thread->wait_result;
    thread_run_apcs();
    return STATUS_USER_APC;
}

void thread_queue_apc(Thread *thread, const Apc &apc)
{
    KernelLock lock;
    if (thread->finished) return;
    thread->apcs.push_back(apc);
    if (thread->wait_alertable)
    {
        thread->wait_alertable = false;
        if (thread->wake.load(std::memory_order_relaxed) != 1) end_wait(thread, STATUS_USER_APC, lock);
    }
}

bool thread_run_apcs()
{
    Thread *thread = current_thread();
    for (bool any = false;; any = true)
    {
        Apc apc;
        {
            KernelLock lock;
            if (thread->apcs.empty()) return any;
            apc = thread->apcs.front();
            thread->apcs.pop_front();
        }
        guest_call(apc.routine, {apc.argument[0], apc.argument[1], apc.argument[2]});
    }
}

void waits_stop(const std::vector<Thread *> &threads, KernelLock &lock)
{
    for (Thread *thread : threads)
        if (!thread->finished && thread->wake.load(std::memory_order_relaxed) != 1) end_wait(thread, WAIT_STOPPED, lock);
}

std::string describe_wait(const Thread &thread)                  // under the kernel lock
{
    static const char *const names[] = {"event", "auto event", "mutant", "process", "queue", "semaphore", "thread", "gate", "timer", "auto timer"};
    if (thread.wake.load() == 1) return "";
    if (!thread.wait_count) return "sleeps";
    std::string text = thread.wait_all ? "waits for all of" : "waits for";
    for (uint32_t i = 0; i < thread.wait_count; i++)
    {
        const Dispatcher *h = guest<Dispatcher>(thread.blocks[i].address);
        char line[96];
        snprintf(line, sizeof line, " %s %08X (state %d", h->type < 10 ? names[h->type] : "object", thread.blocks[i].address, (int32_t)h->signal.get());
        text += line;
        if (h->type == Dispatcher::Mutant) { snprintf(line, sizeof line, ", owner %08X", h->owner.get()); text += line; }
        text += ")";
    }
    return text;
}
} // namespace kernel

using namespace kernel;

// ---- exports ---------------------------------------------------------------------------------------------------------------
EXPORT(uint32_t, NtClose, uint32_t handle) { return handle_close(handle) ? STATUS_SUCCESS : STATUS_INVALID_HANDLE; }

EXPORT(uint32_t, NtDuplicateObject, uint32_t handle, be32 *duplicate, uint32_t options)
{
    Ref<> object = handle_object(handle);
    if (!object) return STATUS_INVALID_HANDLE;
    const uint32_t copy = handle_create(object.release());
    if (duplicate) *duplicate = copy;
    if (options & 1) handle_close(handle);
    return STATUS_SUCCESS;
}

EXPORT(uint32_t, ObReferenceObjectByHandle, uint32_t handle, uint32_t, be32 *body)
{
    Ref<> object = handle_object(handle);
    if (!object) return STATUS_INVALID_HANDLE;
    if (body) *body = object->body;
    object.release();                                            // the reference is the guest's now
    return STATUS_SUCCESS;
}

EXPORT(void, ObReferenceObject, uint32_t body) { object_from_body(body).release(); }
EXPORT(uint32_t, ObIsTitleObject, uint32_t) { return 1; }
EXPORT(void, ObDereferenceObject, uint32_t body)
{
    Ref<> object = object_from_body(body);
    if (object) object_release(object.get());
}

EXPORT(uint32_t, ObOpenObjectByPointer, uint32_t body, uint32_t, be32 *handle)
{
    Ref<> object = object_from_body(body);
    if (!object) return STATUS_INVALID_PARAMETER;
    *handle = handle_create(object.release());
    return STATUS_SUCCESS;
}
EXPORT_ANSWER(ObOpenObjectByName, STATUS_OBJECT_NAME_NOT_FOUND)
