// SPDX-License-Identifier: MIT
// Events, semaphores, mutants, completion ports, critical sections and spin locks.
#include "binding.h"
#include <sched.h>
#include <unistd.h>

using namespace kernel;

namespace
{
struct Event : Object
{
    static constexpr Kind KIND = Kind::Event;
    Event(bool automatic, bool set) : Object(KIND, automatic ? Dispatcher::AutoEvent : Dispatcher::ManualEvent, set) {}
};
struct Semaphore : Object
{
    static constexpr Kind KIND = Kind::Semaphore;
    Semaphore(int32_t count, int32_t limit) : Object(KIND, Dispatcher::Semaphore, count) { header()->limit = (uint32_t)limit; }
};
struct Mutant : Object
{
    static constexpr Kind KIND = Kind::Mutant;
    Mutant() : Object(KIND, Dispatcher::Mutant, 1) {}
};

} // namespace

uint32_t kernel::event_create(bool automatic, bool set) { return handle_create(new Event(automatic, set)); }

uint32_t kernel::on_event(uint32_t handle, be32 *previous, int32_t (*action)(uint32_t, KernelLock &))
{
    int32_t before;
    {
        KernelLock lock;
        Object *object = handle_peek(handle, lock);
        if (!object) return STATUS_INVALID_HANDLE;
        if (object->kind != Kind::Event) return STATUS_OBJECT_TYPE_MISMATCH;
        before = action(object->body, lock);
    }
    if (previous) *previous = (uint32_t)before;
    return STATUS_SUCCESS;
}

namespace
{
bool add_to_semaphore(uint32_t body, int32_t amount, int32_t limit, int32_t &before, KernelLock &lock)
{
    before = (int32_t)load_shared(&guest<Dispatcher>(body)->signal);
    if (amount <= 0 || amount > limit - before) return false;
    signal_add(body, amount, lock);
    return true;
}

uint32_t release_mutant(uint32_t body, int32_t &before, KernelLock &lock)
{
    Dispatcher *h = guest<Dispatcher>(body);
    Thread *thread = current_thread();
    if (h->owner != thread->body) return STATUS_MUTANT_NOT_OWNED;
    before = (int32_t)h->signal.get();
    if (before == 0) { h->owner = 0; std::erase(thread->mutants, body); }
    signal_add(body, 1, lock);
    return STATUS_SUCCESS;
}

} // namespace

uint32_t kernel::wait_handles(uint32_t count, const be32 *handles, bool all, bool alertable, const be64 *timeout)
{
    if (!count || count > 64) return STATUS_INVALID_PARAMETER;
    // The references keep the objects alive when another thread closes a handle during the wait. A thread that ends in
    // the wait (only at quit) leaves them behind, which does not matter then.
    Ref<> objects[64];
    uint32_t bodies[64];
    for (uint32_t i = 0; i < count; i++)
    {
        objects[i] = handle_object(handles[i]);
        if (!objects[i]) return STATUS_INVALID_HANDLE;
        bodies[i] = objects[i]->body;
    }
    return wait_for(bodies, count, all, alertable, deadline_from(timeout));
}

// ---- by handle ---------------------------------------------------------------------------------------------------------------
EXPORT(uint32_t, NtCreateEvent, be32 *handle, uint32_t, uint32_t type, uint32_t set)
{
    *handle = event_create(type == 1, (uint8_t)set);
    return STATUS_SUCCESS;
}
EXPORT(uint32_t, NtSetEvent, uint32_t handle, be32 *previous) { return on_event(handle, previous, event_set); }
EXPORT(uint32_t, NtPulseEvent, uint32_t handle, be32 *previous) { return on_event(handle, previous, event_pulse); }
EXPORT(uint32_t, NtClearEvent, uint32_t handle)
{
    return on_event(handle, nullptr, [](uint32_t body, KernelLock &) { return event_reset(body); });
}

EXPORT(uint32_t, NtCreateSemaphore, be32 *handle, uint32_t, int32_t count, int32_t limit)
{
    if (limit <= 0 || count < 0 || count > limit) return STATUS_INVALID_PARAMETER;
    *handle = handle_create(new Semaphore(count, limit));
    return STATUS_SUCCESS;
}
EXPORT(uint32_t, NtReleaseSemaphore, uint32_t handle, int32_t amount, be32 *previous)
{
    int32_t before;
    {
        KernelLock lock;
        Object *object = handle_peek(handle, lock);
        if (!object) return STATUS_INVALID_HANDLE;
        if (object->kind != Kind::Semaphore) return STATUS_OBJECT_TYPE_MISMATCH;
        if (!add_to_semaphore(object->body, amount, (int32_t)object->header()->limit.get(), before, lock)) return STATUS_SEMAPHORE_LIMIT;
    }
    if (previous) *previous = (uint32_t)before;
    return STATUS_SUCCESS;
}

EXPORT(uint32_t, NtCreateMutant, be32 *handle, uint32_t, uint32_t owned)
{
    Mutant *mutant = new Mutant;
    const uint32_t body = mutant->body;
    *handle = handle_create(mutant);
    if ((uint8_t)owned) wait_for(&body, 1, false, false, {Deadline::Now});
    return STATUS_SUCCESS;
}
EXPORT(uint32_t, NtReleaseMutant, uint32_t handle, be32 *previous)
{
    int32_t before = 0;
    {
        KernelLock lock;
        Object *object = handle_peek(handle, lock);
        if (!object) return STATUS_INVALID_HANDLE;
        if (object->kind != Kind::Mutant) return STATUS_OBJECT_TYPE_MISMATCH;
        if (const uint32_t status = release_mutant(object->body, before, lock)) return status;
    }
    if (previous) *previous = (uint32_t)before;
    return STATUS_SUCCESS;
}

EXPORT(uint32_t, NtWaitForSingleObjectEx, uint32_t handle, uint32_t, uint32_t alertable, const be64 *timeout)
{
    be32 one;
    one = handle;
    return wait_handles(1, &one, false, (uint8_t)alertable, timeout);
}
EXPORT(uint32_t, NtWaitForMultipleObjectsEx, uint32_t count, const be32 *handles, uint32_t type, uint32_t, uint32_t alertable, const be64 *timeout)
{
    return wait_handles(count, handles, type == 0, (uint8_t)alertable, timeout);
}
EXPORT(uint32_t, NtSignalAndWaitForSingleObjectEx, uint32_t signal, uint32_t wait, uint32_t, uint32_t alertable, const be64 *timeout)
{
    {
        KernelLock lock;
        Object *object = handle_peek(signal, lock);
        if (!object || !handle_peek(wait, lock)) return STATUS_INVALID_HANDLE;
        int32_t before;
        if (object->kind == Kind::Event) event_set(object->body, lock);
        else if (object->kind == Kind::Semaphore)
        {
            if (!add_to_semaphore(object->body, 1, (int32_t)object->header()->limit.get(), before, lock)) return STATUS_SEMAPHORE_LIMIT;
        }
        else if (object->kind == Kind::Mutant)
        {
            if (const uint32_t status = release_mutant(object->body, before, lock)) return status;
        }
        else return STATUS_OBJECT_TYPE_MISMATCH;
    }
    be32 one;
    one = wait;
    return wait_handles(1, &one, false, (uint8_t)alertable, timeout);
}

// ---- by address (the object may be the game's own memory) ----------------------------------------------------------------------
EXPORT(uint32_t, KeSetEvent, uint32_t event, uint32_t, uint32_t)
{
    KernelLock lock;
    return (uint32_t)event_set(event, lock);
}
EXPORT(uint32_t, KePulseEvent, uint32_t event, uint32_t, uint32_t)
{
    KernelLock lock;
    return (uint32_t)event_pulse(event, lock);
}
EXPORT(uint32_t, KeResetEvent, uint32_t event) { return (uint32_t)event_reset(event); }

EXPORT(void, KeInitializeSemaphore, uint32_t semaphore, int32_t count, int32_t limit)
{
    Dispatcher *h = guest<Dispatcher>(semaphore);
    h->type = Dispatcher::Semaphore;
    h->abandoned = h->inserted = 0;
    h->size = 5;                                                 // in words: header and limit
    h->signal = (uint32_t)count;
    h->next = h->previous = semaphore + 8;
    h->limit = (uint32_t)limit;
}
EXPORT(uint32_t, KeReleaseSemaphore, uint32_t semaphore, uint32_t, int32_t amount, uint32_t)
{
    int32_t before;
    bool added;
    {
        KernelLock lock;
        added = add_to_semaphore(semaphore, amount, (int32_t)guest<Dispatcher>(semaphore)->limit.get(), before, lock);
    }
    if (!added) x360_log("kernel", "semaphore %08X released above its limit (%d + %d)", semaphore, before, amount);   // the console raises an exception
    return (uint32_t)before;
}

EXPORT(uint32_t, KeWaitForSingleObject, uint32_t object, uint32_t, uint32_t, uint32_t alertable, const be64 *timeout)
{
    return wait_for(&object, 1, false, (uint8_t)alertable, deadline_from(timeout));
}
EXPORT(uint32_t, KeWaitForMultipleObjects, uint32_t count, const be32 *objects, uint32_t type, uint32_t, uint32_t, uint32_t alertable, const be64 *timeout)
{
    if (!count || count > 64) return STATUS_INVALID_PARAMETER;
    uint32_t bodies[64];
    for (uint32_t i = 0; i < count; i++) bodies[i] = objects[i];
    return wait_for(bodies, count, type == 0, (uint8_t)alertable, deadline_from(timeout));
}

// ---- completion ports ------------------------------------------------------------------------------------------------------------
EXPORT(uint32_t, NtCreateIoCompletion, be32 *handle, uint32_t, uint32_t, uint32_t)
{
    *handle = handle_create(new IoPort);
    return STATUS_SUCCESS;
}
EXPORT(uint32_t, NtSetIoCompletion, uint32_t handle, uint32_t key, uint32_t context, uint32_t status, uint32_t information)
{
    Ref<IoPort> port = handle_as<IoPort>(handle);
    if (!port) return STATUS_INVALID_HANDLE;
    port->post({key, context, status, information});
    return STATUS_SUCCESS;
}
EXPORT(uint32_t, NtRemoveIoCompletion, uint32_t handle, be32 *key, be32 *context, be32 *status_block, const be64 *timeout)
{
    Ref<IoPort> port = handle_as<IoPort>(handle);
    if (!port) return STATUS_INVALID_HANDLE;
    if (const uint32_t status = wait_for(&port->body, 1, false, false, deadline_from(timeout))) return status;
    IoPort::Packet packet;
    {
        KernelLock lock;                                         // the wait took one count, so one packet is ours
        packet = port->packets.front();
        port->packets.pop_front();
    }
    if (key) *key = packet.key;
    if (context) *context = packet.context;
    if (status_block) { status_block[0] = packet.status; status_block[1] = packet.information; }
    return STATUS_SUCCESS;
}

// ---- critical sections ------------------------------------------------------------------------------------------------------------
// Everything is in the guest's structure. The lock count is -1 when free and counts the owner's entries and the waiters;
// whoever leaves while others wait hands the section to the oldest one through the event at its start.
struct CriticalSection
{
    uint8_t type, spin, reserved[2];
    be32 signal, next, previous;
    be32 lock_count, recursion, owner;
};
static_assert(sizeof(CriticalSection) == 28);

static bool take_free(CriticalSection *cs, uint32_t self)
{
    uint32_t free = 0xFFFFFFFF;                                  // -1 and 0 look the same in both byte orders
    if (!__atomic_compare_exchange_n(&cs->lock_count.raw, &free, 0, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return false;
    cs->owner = self;
    cs->recursion = 1;
    return true;
}
static int32_t add_shared(be32 *p, int32_t amount)               // returns the new value
{
    uint32_t old = __atomic_load_n(&p->raw, __ATOMIC_RELAXED), value;
    do value = __builtin_bswap32(old) + (uint32_t)amount;
    while (!__atomic_compare_exchange_n(&p->raw, &old, __builtin_bswap32(value), true, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED));
    return (int32_t)value;
}

static void enter_contended(uint32_t address, CriticalSection *cs, uint32_t self)
{
    for (int i = 0; i < 200; i++)
    {
        if (__atomic_load_n(&cs->lock_count.raw, __ATOMIC_RELAXED) == 0xFFFFFFFF && take_free(cs, self)) return;
        __builtin_arm_yield();
    }
    if (add_shared(&cs->lock_count, 1) != 0)
    {
        // Most sections are held for microseconds: look for the hand-over a little before sleeping.
        cs->type = Dispatcher::AutoEvent;
        if (wait_for(&address, 1, false, false, {}, 1000) != STATUS_SUCCESS) return;    // the port quits
    }
    cs->owner = self;
    cs->recursion = 1;
}

namespace kernel
{
void initialize_critical_section(uint32_t address, uint32_t spin_count)
{
    CriticalSection *cs = guest<CriticalSection>(address);
    memset((void *)cs, 0, sizeof *cs);
    cs->type = Dispatcher::AutoEvent;
    cs->spin = (uint8_t)((spin_count + 255) >> 8);
    cs->next = cs->previous = address + 8;
    cs->lock_count = 0xFFFFFFFF;
}
} // namespace kernel

EXPORT_FAST(uint32_t, RtlInitializeCriticalSection, uint32_t address)
{
    initialize_critical_section(address, 0);
    return 0;
}
EXPORT_FAST(uint32_t, RtlInitializeCriticalSectionAndSpinCount, uint32_t address, uint32_t spin_count)
{
    initialize_critical_section(address, spin_count);
    return 0;
}

#define DIRECT_EXPORT(name) extern "C" __attribute__((visibility("default"))) void __imp__##name(PPCContext &__restrict ctx, uint8_t *)

DIRECT_EXPORT(RtlEnterCriticalSection)
{
    const uint32_t address = ctx.r3.u32, self = ctx.r13.u32;
    CriticalSection *cs = guest<CriticalSection>(address);
    ctx.r3.u64 = 0;
    if (take_free(cs, self)) return;
    if (cs->owner == self) { add_shared(&cs->lock_count, 1); cs->recursion = cs->recursion + 1; }
    else enter_contended(address, cs, self);
}
DIRECT_EXPORT(RtlTryEnterCriticalSection)
{
    const uint32_t self = ctx.r13.u32;
    CriticalSection *cs = guest<CriticalSection>(ctx.r3.u32);
    ctx.r3.u64 = 1;
    if (take_free(cs, self)) return;
    if (cs->owner == self) { add_shared(&cs->lock_count, 1); cs->recursion = cs->recursion + 1; }
    else ctx.r3.u64 = 0;
}
DIRECT_EXPORT(RtlLeaveCriticalSection)
{
    const uint32_t address = ctx.r3.u32;
    CriticalSection *cs = guest<CriticalSection>(address);
    ctx.r3.u64 = 0;
    const uint32_t recursion = cs->recursion - 1;
    cs->recursion = recursion;
    if (recursion) { add_shared(&cs->lock_count, -1); return; }
    cs->owner = 0;
    if (add_shared(&cs->lock_count, -1) < 0) return;
    KernelLock lock;
    cs->type = Dispatcher::AutoEvent;
    event_set(address, lock);
}

// ---- spin locks --------------------------------------------------------------------------------------------------------------------
static bool try_spin_lock(uint32_t *lock, uint32_t self)
{
    uint32_t free = 0;
    return __atomic_compare_exchange_n(lock, &free, __builtin_bswap32(self), false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}
static void spin_lock(PPCContext &ctx)
{
    uint32_t *lock = guest<uint32_t>(ctx.r3.u32);
    // On the console the holder cannot lose its processor; here it can, so give way after a while.
    for (uint32_t i = 0; !try_spin_lock(lock, ctx.r13.u32); i++)
    {
        if (i < 200) __builtin_arm_yield();
        else if (i < 1000) sched_yield();
        else
        {
            usleep(50);
            if (stopping && current_thread() && current_thread()->exit_point) thread_exit(0);
        }
    }
    ctx.r3.u64 = 0;
}
static void spin_unlock(PPCContext &ctx) { __atomic_store_n(guest<uint32_t>(ctx.r3.u32), 0, __ATOMIC_RELEASE); }

DIRECT_EXPORT(KfAcquireSpinLock) { spin_lock(ctx); }
DIRECT_EXPORT(KeAcquireSpinLockAtRaisedIrql) { spin_lock(ctx); }
DIRECT_EXPORT(KfReleaseSpinLock) { spin_unlock(ctx); }
DIRECT_EXPORT(KeReleaseSpinLockFromRaisedIrql) { spin_unlock(ctx); }
DIRECT_EXPORT(KeTryToAcquireSpinLockAtRaisedIrql) { ctx.r3.u64 = try_spin_lock(guest<uint32_t>(ctx.r3.u32), ctx.r13.u32); }
EXPORT_FAST(uint32_t, KeRaiseIrqlToDpcLevel) { return 0; }
EXPORT_FAST(void, KfLowerIrql, uint32_t) {}

// ---- lists without a lock ----------------------------------------------------------------------------------------------------------
// {first entry: 32, entries: 16, pushes: 16}, changed as one 64-bit word. Games carry the push in their own code: it counts the pushes
// up, so that a list that came back to the same first entry is told apart.
static uint64_t change_list(uint32_t list, uint64_t (*next)(uint64_t))
{
    uint64_t *const word = guest<uint64_t>(list);
    uint64_t seen = __atomic_load_n(word, __ATOMIC_ACQUIRE);
    for (;;)
    {
        const uint64_t old = __builtin_bswap64(seen);
        if (!(old >> 32)) return 0;
        if (__atomic_compare_exchange_n(word, &seen, __builtin_bswap64(next(old)), false, __ATOMIC_SEQ_CST, __ATOMIC_ACQUIRE)) return old >> 32;
    }
}
EXPORT(uint32_t, InterlockedPopEntrySList, uint32_t list)
{
    return (uint32_t)change_list(list, [](uint64_t old) { return (uint64_t)*guest<be32>((uint32_t)(old >> 32)) << 32 | (uint32_t)((uint32_t)old - 0x10000); });
}
EXPORT(uint32_t, InterlockedFlushSList, uint32_t list)
{
    return (uint32_t)change_list(list, [](uint64_t old) { return old & 0xFFFF; });
}
