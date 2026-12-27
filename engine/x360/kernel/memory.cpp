// SPDX-License-Identifier: MIT
#include "memory.h"
#include <algorithm>
#include <cstring>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <map>
#include <mutex>
#include <sys/mman.h>
#include <vector>

uint8_t *x360_base;

namespace
{
constexpr uint32_t HOST_PAGE = 0x4000;
constexpr uint32_t VIRTUAL_START = 0x10000, VIRTUAL_LARGE = 0x40000000, VIRTUAL_END = 0x7F000000;
constexpr uint32_t SYSTEM_START = 0x90000000, SYSTEM_END = 0x98000000;   // our own objects: above 0x80000000 as in the console
constexpr uint32_t WINDOW_A = 0xA0000000, WINDOW_C = 0xC0000000;

std::mutex lock;

bool map(uint32_t start, uint32_t size)
{
    return mmap(x360_base + start, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_FIXED | MAP_NORESERVE, -1, 0) != MAP_FAILED;
}

// Makes the range read as zero again and gives whole host pages back.
void clear_pages(uint32_t start, uint32_t size)
{
    const uint32_t end = start + size, first = (start + HOST_PAGE - 1) & ~(HOST_PAGE - 1), last = end & ~(HOST_PAGE - 1);
    if (first >= last) { memset(x360_base + start, 0, size); return; }
    memset(x360_base + start, 0, first - start);
    memset(x360_base + last, 0, end - last);
    map(first, last - first);
}

struct Page { uint32_t allocation = 0; uint16_t protect = 0; bool committed = false; };   // allocation 0: free
struct Allocation { uint32_t size, protect; };
std::vector<Page> pages(VIRTUAL_END / GUEST_PAGE);
std::map<uint32_t, Allocation> allocations;

bool is_free(uint32_t address, uint32_t size)
{
    for (uint32_t p = address / GUEST_PAGE, e = (address + size) / GUEST_PAGE; p < e; p++)
        if (pages[p].allocation) return false;
    return true;
}

uint32_t find_free(uint32_t size, uint32_t start, uint32_t end, bool top_down)
{
    // The gaps between allocations, which the map keeps in order.
    uint32_t best = 0, at = start;
    auto look = [&](uint32_t gap_end) {
        if (gap_end < at || gap_end - at < size) return false;
        best = top_down ? (gap_end - size) & ~0xFFFFu : at;
        return best >= at && !top_down;
    };
    for (auto it = allocations.lower_bound(start); it != allocations.end() && it->first < end; ++it)
    {
        if (look(it->first)) return best;
        at = std::max(at, (it->first + it->second.size + 0xFFFF) & ~0xFFFFu);
    }
    look(end);
    return best;
}

struct Range { uint32_t size, protect; };
std::map<uint32_t, Range> physical_ranges;
std::map<uint32_t, uint32_t> system_used, system_free;

std::atomic<uint8_t> watched[X360_PHYSICAL_SIZE / HOST_PAGE];
std::atomic_flag watch_lock = ATOMIC_FLAG_INIT;   // also taken inside the fault handler: no other lock, no faults while held
std::atomic<WatchListener> watch_listener{nullptr};

struct WatchGuard
{
    WatchGuard() { while (watch_lock.test_and_set(std::memory_order_acquire)) __builtin_arm_yield(); }
    ~WatchGuard() { watch_lock.clear(std::memory_order_release); }
};

void protect_physical(uint32_t start, uint32_t length, int protect)
{
    mprotect(x360_base + WINDOW_A + start, length, protect);
    mprotect(x360_base + WINDOW_C + start, length, protect);
}

void open_watched(uint32_t start, uint32_t end)   // host page borders, physical
{
    uint32_t open_start = 0, open_end = 0;
    const WatchListener listener = watch_listener.load(std::memory_order_relaxed);
    // The listener may hold this writer back while the GPU still reads: not under the lock, every other writer needs that.
    if (listener)
        for (uint32_t a = start; a < end; a += HOST_PAGE)
            if (watched[a / HOST_PAGE].load(std::memory_order_relaxed)) listener(a, HOST_PAGE, false);
    {
        WatchGuard guard;
        for (uint32_t a = start; a < end; a += HOST_PAGE)
        {
            if (!watched[a / HOST_PAGE].load(std::memory_order_relaxed)) continue;
            watched[a / HOST_PAGE].store(0, std::memory_order_relaxed);
            if (open_end != a)
            {
                if (open_end > open_start) protect_physical(open_start, open_end - open_start, PROT_READ | PROT_WRITE);
                open_start = a;
            }
            open_end = a + HOST_PAGE;
            if (listener) listener(a, HOST_PAGE, true);
        }
        if (open_end > open_start) protect_physical(open_start, open_end - open_start, PROT_READ | PROT_WRITE);
    }
}
} // namespace

bool memory_init(std::string &error)
{
    if (x360_base) return true;
    void *space = mmap(nullptr, 0x100000000ull + HOST_PAGE, PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
    if (space == MAP_FAILED) { error = "no 4 GB of address space"; return false; }
    x360_base = (uint8_t *)space;
    if (!map(VIRTUAL_START, VIRTUAL_END - VIRTUAL_START) || !map(SYSTEM_START, SYSTEM_END - SYSTEM_START) || !map(WINDOW_A, X360_PHYSICAL_SIZE))
    {
        error = "guest memory cannot be mapped";
        return false;
    }
    mach_vm_address_t second = (mach_vm_address_t)(x360_base + WINDOW_C);
    vm_prot_t now, most;
    if (mach_vm_remap(mach_task_self(), &second, X360_PHYSICAL_SIZE, 0, VM_FLAGS_FIXED | VM_FLAGS_OVERWRITE, mach_task_self(),
                      (mach_vm_address_t)(x360_base + WINDOW_A), FALSE, &now, &most, VM_INHERIT_NONE) != KERN_SUCCESS)
    {
        error = "physical memory cannot be mapped twice";
        return false;
    }
    system_free[SYSTEM_START] = SYSTEM_END - SYSTEM_START;
    physical_ranges[0] = {0x10000, 0};   // address 0 means "none" to games
    return true;
}

// ---- our own objects ---------------------------------------------------------------------------------------------------

uint32_t memory_alloc(uint32_t size, uint32_t align)
{
    size = std::max(16u, (size + 15) & ~15u);
    align = std::max(16u, align);
    std::lock_guard guard(lock);
    for (auto it = system_free.begin(); it != system_free.end(); ++it)
    {
        const uint32_t start = it->first, end = start + it->second, at = (start + align - 1) & ~(align - 1);
        if (at < start || at + size > end || at + size < at) continue;
        system_free.erase(it);
        if (at > start) system_free[start] = at - start;
        if (at + size < end) system_free[at + size] = end - at - size;
        system_used[at] = size;
        memset(x360_base + at, 0, size);
        return at;
    }
    return 0;
}

void memory_free(uint32_t address)
{
    std::lock_guard guard(lock);
    auto used = system_used.find(address);
    if (used == system_used.end()) return;
    uint32_t start = address, size = used->second;
    system_used.erase(used);
    auto next = system_free.lower_bound(start);
    if (next != system_free.end() && next->first == start + size) { size += next->second; next = system_free.erase(next); }
    if (next != system_free.begin())
    {
        auto before = std::prev(next);
        if (before->first + before->second == start) { before->second += size; return; }
    }
    system_free[start] = size;
}

// ---- virtual memory ----------------------------------------------------------------------------------------------------

uint32_t virtual_reserve(uint32_t address, uint32_t size, uint32_t protect, bool large_pages, bool top_down)
{
    std::lock_guard guard(lock);
    if (address)
    {
        const uint32_t end = (address + size + GUEST_PAGE - 1) & ~(GUEST_PAGE - 1);
        address &= ~0xFFFFu;
        size = end - address;
        if (address < VIRTUAL_START || end > VIRTUAL_END || end <= address || !is_free(address, size)) return 0;
    }
    else
    {
        const uint32_t unit = large_pages ? 0x10000 : GUEST_PAGE;
        size = (size + unit - 1) & ~(unit - 1);
        if (!size) return 0;
        address = large_pages ? find_free(size, VIRTUAL_LARGE, VIRTUAL_END, top_down) : find_free(size, VIRTUAL_START, VIRTUAL_LARGE, top_down);
        if (!address) return 0;
    }
    allocations[address] = {size, protect};
    for (uint32_t p = address / GUEST_PAGE, e = (address + size) / GUEST_PAGE; p < e; p++) pages[p] = {address, (uint16_t)protect, false};
    return address;
}

static bool in_one_allocation(uint32_t address, uint32_t size)
{
    if (address >= VIRTUAL_END || !size || size > VIRTUAL_END - address) return false;
    const uint32_t allocation = pages[address / GUEST_PAGE].allocation;
    if (!allocation) return false;
    for (uint32_t p = address / GUEST_PAGE; p <= (address + size - 1) / GUEST_PAGE; p++)
        if (pages[p].allocation != allocation) return false;
    return true;
}

bool virtual_commit(uint32_t address, uint32_t size, uint32_t protect)
{
    std::lock_guard guard(lock);
    if (!in_one_allocation(address, size)) return false;
    for (uint32_t p = address / GUEST_PAGE; p <= (address + size - 1) / GUEST_PAGE; p++) { pages[p].committed = true; pages[p].protect = (uint16_t)protect; }
    return true;
}

bool virtual_decommit(uint32_t address, uint32_t size)
{
    std::lock_guard guard(lock);
    if (!in_one_allocation(address, size)) return false;
    const uint32_t first = address / GUEST_PAGE, last = (address + size - 1) / GUEST_PAGE;
    for (uint32_t p = first; p <= last; p++) pages[p].committed = false;
    clear_pages(first * GUEST_PAGE, (last - first + 1) * GUEST_PAGE);
    return true;
}

uint32_t virtual_release(uint32_t address)
{
    std::lock_guard guard(lock);
    auto it = allocations.find(address);
    if (it == allocations.end()) return 0;
    const uint32_t size = it->second.size;
    allocations.erase(it);
    for (uint32_t p = address / GUEST_PAGE, e = (address + size) / GUEST_PAGE; p < e; p++) pages[p] = {};
    clear_pages(address, size);
    return size;
}

bool virtual_protect(uint32_t address, uint32_t size, uint32_t protect, uint32_t *old_protect)
{
    std::lock_guard guard(lock);
    if (!in_one_allocation(address, size)) return false;
    if (old_protect) *old_protect = pages[address / GUEST_PAGE].protect;
    for (uint32_t p = address / GUEST_PAGE; p <= (address + size - 1) / GUEST_PAGE; p++) pages[p].protect = (uint16_t)protect;
    return true;
}

bool virtual_query(uint32_t address, VirtualRegion &region)
{
    if (address >= VIRTUAL_END) return false;
    std::lock_guard guard(lock);
    const uint32_t first = address / GUEST_PAGE;
    const Page page = pages[first];
    uint32_t p = first;
    while (p < pages.size() && pages[p].allocation == page.allocation && pages[p].committed == page.committed && pages[p].protect == page.protect) p++;
    region = {first * GUEST_PAGE, page.allocation, (p - first) * GUEST_PAGE, page.allocation != 0, page.committed,
              page.protect, page.allocation ? allocations[page.allocation].protect : 0, address >= VIRTUAL_LARGE ? 0x10000u : GUEST_PAGE};
    return true;
}

bool virtual_is_allocation(uint32_t address)
{
    std::lock_guard guard(lock);
    return allocations.count(address) != 0;
}

// ---- physical memory ---------------------------------------------------------------------------------------------------

uint32_t physical_alloc(uint32_t size, uint32_t align, uint32_t lowest, uint32_t highest, uint32_t protect)
{
    size = (size + GUEST_PAGE - 1) & ~(GUEST_PAGE - 1);
    align = std::max(align, GUEST_PAGE);
    highest = std::min(highest, X360_PHYSICAL_SIZE - 1);
    if (!size || size > X360_PHYSICAL_SIZE) return ~0u;
    std::lock_guard guard(lock);
    // From the top down, as the console's kernel does.
    uint64_t gap_end = (uint64_t)highest + 1;
    for (auto it = physical_ranges.rbegin();; ++it)
    {
        const uint64_t gap_start = it == physical_ranges.rend() ? 0 : (uint64_t)it->first + it->second.size;
        const uint64_t low = std::max<uint64_t>(gap_start, lowest);
        if (gap_end >= size + low)
        {
            const uint64_t at = (gap_end - size) & ~(uint64_t)(align - 1);
            if (at >= low)
            {
                physical_ranges[(uint32_t)at] = {size, protect};
                memory_will_write(WINDOW_A + (uint32_t)at, size);
                memset(physical((uint32_t)at), 0, size);
                return (uint32_t)at;
            }
        }
        if (it == physical_ranges.rend()) return ~0u;
        gap_end = std::min<uint64_t>(gap_end, it->first);
    }
}

bool physical_free(uint32_t address)
{
    std::lock_guard guard(lock);
    return address && physical_ranges.erase(address);
}

uint32_t physical_allocation_size(uint32_t address)
{
    std::lock_guard guard(lock);
    auto it = physical_ranges.find(address);
    return it == physical_ranges.end() ? 0 : it->second.size;
}

uint32_t physical_protect(uint32_t address)
{
    std::lock_guard guard(lock);
    auto it = physical_ranges.upper_bound(address);
    if (it == physical_ranges.begin()) return 0;
    --it;
    return address - it->first < it->second.size ? it->second.protect : 0;
}

void physical_set_protect(uint32_t address, uint32_t, uint32_t protect)
{
    std::lock_guard guard(lock);
    auto it = physical_ranges.upper_bound(address);
    if (it != physical_ranges.begin() && address - std::prev(it)->first < std::prev(it)->second.size) std::prev(it)->second.protect = protect;
}

uint32_t memory_alloc_physical(uint32_t size, uint32_t align)
{
    const uint32_t at = physical_alloc(size, align, 0, X360_PHYSICAL_SIZE - 1, 4);
    return at == ~0u ? 0 : WINDOW_A + at;
}

MemoryUse memory_use()
{
    std::lock_guard guard(lock);
    MemoryUse use{X360_PHYSICAL_SIZE / GUEST_PAGE, 0, 0, 0};
    uint32_t used = 0;
    for (const auto &[address, range] : physical_ranges) used += range.size / GUEST_PAGE;
    for (const auto &[address, allocation] : allocations) use.virtual_reserved += allocation.size / GUEST_PAGE;
    for (const Page &page : pages) use.virtual_committed += page.committed;
    // Virtual pages live in the same 512 MB on the console.
    use.physical_free = use.physical_pages - std::min(use.physical_pages, used + use.virtual_committed);
    return use;
}

// ---- write watch --------------------------------------------------------------------------------------------------------

void memory_set_watch_listener(WatchListener listener) { watch_listener = listener; }

void memory_watch(uint32_t start, uint32_t length)
{
    if (!length) return;
    const uint32_t first = start & ~(HOST_PAGE - 1), last = std::min<uint64_t>(((uint64_t)start + length + HOST_PAGE - 1) & ~(uint64_t)(HOST_PAGE - 1), X360_PHYSICAL_SIZE);
    WatchGuard guard;
    uint32_t run = first;
    for (uint32_t a = first; a <= last; a += HOST_PAGE)
    {
        const bool already = a < last && watched[a / HOST_PAGE].load(std::memory_order_relaxed);
        if (a < last && !already) { watched[a / HOST_PAGE].store(1, std::memory_order_relaxed); continue; }
        if (a > run) protect_physical(run, a - run, PROT_READ);
        run = a + HOST_PAGE;
    }
}

void memory_will_write(uint32_t guest_start, uint32_t length)
{
    if (guest_start < WINDOW_A || !length) return;
    const uint32_t start = to_physical(guest_start) & ~(HOST_PAGE - 1);
    const uint32_t end = std::min<uint64_t>(((uint64_t)to_physical(guest_start) + length + HOST_PAGE - 1) & ~(uint64_t)(HOST_PAGE - 1), X360_PHYSICAL_SIZE);
    open_watched(start, end);
}

bool memory_handle_fault(uint32_t address)
{
    if (address < WINDOW_A || address >= 0xE0000000u) return false;
    const uint32_t start = (address & (X360_PHYSICAL_SIZE - 1)) & ~(HOST_PAGE - 1);
    open_watched(start, start + HOST_PAGE);
    return true;   // when another thread opened it in between, the access works now as well
}
