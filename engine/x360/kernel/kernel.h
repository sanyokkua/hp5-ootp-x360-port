// SPDX-License-Identifier: MIT
// What the files of the kernel share: status codes, objects and handles, threads, waits, time.
#pragma once
#include "../x360.h"
#include "../cpu/cpu.h"
#include "../cpu/x360_memory.h"
#include "ppc_config.h"
#include "ppc_context.h"
#include <deque>
#include <memory>
#include <mutex>
#include <os/lock.h>
#include <string>
#include <tuple>
#include <vector>

namespace kernel
{
// ---- status codes -------------------------------------------------------------------------------------------------------
enum : uint32_t
{
    STATUS_SUCCESS = 0,
    STATUS_ABANDONED = 0x80,
    STATUS_USER_APC = 0xC0,
    STATUS_TIMEOUT = 0x102,
    STATUS_PENDING = 0x103,
    STATUS_BUFFER_OVERFLOW = 0x80000005,
    STATUS_NO_MORE_FILES = 0x80000006,
    STATUS_UNSUCCESSFUL = 0xC0000001,
    STATUS_NOT_IMPLEMENTED = 0xC0000002,
    STATUS_INVALID_INFO_CLASS = 0xC0000003,
    STATUS_INFO_LENGTH_MISMATCH = 0xC0000004,
    STATUS_ACCESS_VIOLATION = 0xC0000005,
    STATUS_INVALID_HANDLE = 0xC0000008,
    STATUS_INVALID_PARAMETER = 0xC000000D,
    STATUS_NO_SUCH_FILE = 0xC000000F,
    STATUS_END_OF_FILE = 0xC0000011,
    STATUS_NO_MEMORY = 0xC0000017,
    STATUS_ACCESS_DENIED = 0xC0000022,
    STATUS_BUFFER_TOO_SMALL = 0xC0000023,
    STATUS_OBJECT_TYPE_MISMATCH = 0xC0000024,
    STATUS_OBJECT_NAME_NOT_FOUND = 0xC0000034,
    STATUS_OBJECT_NAME_COLLISION = 0xC0000035,
    STATUS_OBJECT_PATH_NOT_FOUND = 0xC000003A,
    STATUS_MUTANT_NOT_OWNED = 0xC0000046,
    STATUS_SEMAPHORE_LIMIT = 0xC0000047,
    STATUS_DISK_FULL = 0xC000007F,
    STATUS_MEMORY_NOT_ALLOCATED = 0xC00000A0,
    STATUS_FILE_IS_A_DIRECTORY = 0xC00000BA,
    STATUS_NOT_A_DIRECTORY = 0xC0000103,
    STATUS_DLL_NOT_FOUND = 0xC0000135,
    STATUS_IO_DEVICE_ERROR = 0xC0000185,
};
enum : uint32_t   // Win32 codes, the answers of xam
{
    ERROR_FILE_NOT_FOUND = 2,
    ERROR_PATH_NOT_FOUND = 3,
    ERROR_ACCESS_DENIED = 5,
    ERROR_NO_MORE_FILES = 18,
    ERROR_WRITE_FAULT = 29,
    ERROR_INVALID_PARAMETER = 87,
    ERROR_INSUFFICIENT_BUFFER = 122,
    ERROR_ALREADY_EXISTS = 183,
    ERROR_NO_SUCH_USER = 0x525,
    ERROR_IO_PENDING = 997,
    ERROR_NOT_FOUND = 0x490,
    ERROR_DEVICE_NOT_CONNECTED = 0x48F,
    ERROR_CANCELLED = 1223,
    ERROR_FUNCTION_FAILED = 1627,
    ERROR_EMPTY = 0x10D2,
};

// ---- guest words that several threads touch -------------------------------------------------------------------------------
inline uint32_t load_shared(const be32 *p) { return __builtin_bswap32(__atomic_load_n(&p->raw, __ATOMIC_ACQUIRE)); }
inline void store_shared(be32 *p, uint32_t v) { __atomic_store_n(&p->raw, __builtin_bswap32(v), __ATOMIC_RELEASE); }

// ---- the kernel lock ------------------------------------------------------------------------------------------------------
// One short lock for handles, waits, threads and timers. Threads to wake are collected and woken after it is released.
struct Thread;
class KernelLock
{
public:
    KernelLock();
    ~KernelLock();
    KernelLock(const KernelLock &) = delete;
    void wake(std::atomic<uint32_t> *word);

private:
    std::atomic<uint32_t> *words_[32];
    int count_ = 0;
};

// ---- objects --------------------------------------------------------------------------------------------------------------
enum class Kind : uint8_t { Event, Semaphore, Mutant, Timer, Thread, File, IoPort, Listener, Enumerator };

// The first bytes of everything a thread can wait for. The guest makes events of its own and writes the state itself,
// so the state in guest memory is the only one there is.
struct Dispatcher
{
    enum Type : uint8_t { ManualEvent = 0, AutoEvent = 1, Mutant = 2, Queue = 4, Semaphore = 5, Thread = 6, ManualTimer = 8, AutoTimer = 9 };
    uint8_t type, abandoned, size, inserted;
    be32 signal;
    be32 next, previous;    // the guest's own list head; not used here
    be32 limit;             // semaphore
    be32 unused;
    be32 owner;             // mutant
};

struct Object
{
    const Kind kind;
    uint32_t body = 0;      // guest address, above 0x80000000: what ObReferenceObjectByHandle gives out
    int references = 1;     // under the kernel lock

    Object(Kind kind, Dispatcher::Type type, int32_t signal, uint32_t body_size = 64);
    virtual ~Object();
    Dispatcher *header() const { return guest<Dispatcher>(body); }
};

void object_retain(Object *object);
void object_release(Object *object);

template <typename T = Object> class Ref
{
public:
    Ref() = default;
    explicit Ref(T *adopt) : p_(adopt) {}
    Ref(Ref &&o) : p_(std::exchange(o.p_, nullptr)) {}
    Ref &operator=(Ref &&o) { std::swap(p_, o.p_); return *this; }
    ~Ref() { if (p_) object_release(p_); }
    T *operator->() const { return p_; }
    T *get() const { return p_; }
    T *release() { return std::exchange(p_, nullptr); }
    explicit operator bool() const { return p_ != nullptr; }

private:
    T *p_ = nullptr;
};

uint32_t handle_create(Object *adopt);                       // the handle takes over the caller's reference
Ref<> handle_object(uint32_t handle);                        // also the pseudo handle of the current thread
bool handle_close(uint32_t handle);
Object *handle_peek(uint32_t handle, KernelLock &);          // valid while the lock is held
Ref<> object_from_body(uint32_t body);
size_t handle_count();

template <typename T> Ref<T> handle_as(uint32_t handle)
{
    Ref<> object = handle_object(handle);
    return Ref<T>(object && object->kind == T::KIND ? static_cast<T *>(object.release()) : nullptr);
}

struct IoPort : Object
{
    static constexpr Kind KIND = Kind::IoPort;
    struct Packet { uint32_t key, context, status, information; };
    std::deque<Packet> packets;
    IoPort() : Object(KIND, Dispatcher::Queue, 0) {}
    void post(const Packet &packet);
};

// ---- waits ------------------------------------------------------------------------------------------------------------------
struct Deadline
{
    enum { Never, Now, At } kind = Never;
    uint64_t timebase = 0;
};
Deadline deadline_from(const be64 *interval);                // the kernel's form: null, 0, negative (relative), positive (absolute)
Deadline deadline_in(uint64_t timebase_ticks);

struct WaitBlock
{
    WaitBlock *next, *previous;
    Thread *thread;
    uint32_t address, index;
};

uint32_t wait_for(const uint32_t *bodies, uint32_t count, bool all, bool alertable, Deadline deadline, int spin = 0);
// Changes a state and hands it to those who wait, oldest first. Returns the state before.
int32_t event_set(uint32_t body, KernelLock &);
int32_t event_reset(uint32_t body);
uint32_t event_create(bool automatic, bool set);             // a handle
uint32_t on_event(uint32_t handle, be32 *previous, int32_t (*action)(uint32_t body, KernelLock &));                 // both answer an NTSTATUS
uint32_t wait_handles(uint32_t count, const be32 *handles, bool all, bool alertable, const be64 *timeout);
int32_t event_pulse(uint32_t body, KernelLock &);
int32_t signal_add(uint32_t body, int32_t amount, KernelLock &);

// ---- threads ----------------------------------------------------------------------------------------------------------------
struct Apc { uint32_t routine; uint64_t argument[3]; };

struct Thread : Object
{
    static constexpr Kind KIND = Kind::Thread;
    static constexpr int TLS_SLOTS = 128;

    PPCContext ctx{};
    uint32_t id = 0, pcr = 0, tls = 0, stack = 0, stack_size = 0;
    bool stack_is_virtual = false;
    uint32_t start = 0;                                       // guest entry, or
    std::function<void()> host_body;                          // our own code
    std::string name;
    bool realtime = false;

    std::atomic<uint32_t> attention{0};                       // suspended, new priority or the end: see thread_attention
    std::atomic<uint32_t> values[TLS_SLOTS] = {};             // KeTls*

    // under the kernel lock
    std::atomic<uint32_t> wake{0};                            // 0 waiting, 1 done, 2 asleep in the host kernel
    uint32_t wait_result = 0, wait_count = 0;
    bool wait_all = false, wait_alertable = false;
    WaitBlock *blocks = nullptr;
    std::deque<Apc> apcs;
    std::vector<uint32_t> mutants;                            // owned
    int suspend_count = 0;
    std::atomic<uint32_t> parked{0};
    int32_t priority = 0;
    bool finished = false;

    // of the thread itself
    int critical_region = 0;
    uint64_t yield_start = 0, yield_last = 0, yield_only_until = 0, late_since = 0;
    int late_sleeps = 0;
    void *exit_point = nullptr;                               // jmp_buf

    // for hang reports; read without a lock
    const char *last_call = "";
    uint32_t last_call_from = 0;

    Thread();
    ~Thread() override;
};

Thread *current_thread();
void thread_attention();                                      // parks a suspended thread, applies a priority, ends at quit
[[noreturn]] void thread_exit(uint32_t code);
Ref<Thread> thread_by_id(uint32_t id);
void thread_queue_apc(Thread *thread, const Apc &apc);
bool thread_run_apcs();                                       // of the current thread; false when there was none
void thread_make_realtime(uint64_t period_ns, uint64_t work_ns);
extern std::atomic<bool> stopping;

// ---- time -------------------------------------------------------------------------------------------------------------------
uint64_t interrupt_time();                                    // 100 ns since the start
uint64_t system_time();                                       // 100 ns since 1601, local time
uint64_t file_time(int64_t unix_seconds, long nanoseconds);
void initialize_critical_section(uint32_t address, uint32_t spin_count);
void threads_run_main();                                      // the game's first thread
bool threads_alive();
void threads_stop();                                          // ends all waits and all guest threads
bool clock_start(uint32_t time_stamp_bundle);
void clock_stop();

// ---- asynchronous answers of xam -----------------------------------------------------------------------------------------------
struct Overlapped
{
    be32 error, length, context, event, routine, routine_context, extended_error;
};
// With an overlapped: stores the result there and returns "pending"; the result itself without.
uint32_t complete(Overlapped *overlapped, uint32_t error, uint32_t length = 0, uint32_t extended_error = 0);

// ---- files -------------------------------------------------------------------------------------------------------------------
bool files_mount(const std::string &name, const std::string &host_dir, bool read_only);
bool files_unmount(const std::string &name);
bool write_file_atomically(const std::string &path, const void *data, size_t size);
bool read_whole_file(const std::string &path, std::vector<uint8_t> &data);

// ---- the rest ----------------------------------------------------------------------------------------------------------------
extern KernelConfig config;
void user_init();                                             // profile
void log_unused(const char *name, const PPCContext &ctx);
std::string format_guest(const char *format, const std::function<uint64_t()> &next);
uint32_t allocate_guest_object(uint32_t size);                // zeroed, or the end of the program
} // namespace kernel

std::string kernel_describe_threads();
