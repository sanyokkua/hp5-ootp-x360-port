// SPDX-License-Identifier: MIT
// The memory calls of the kernel. The page bookkeeping is in memory.cpp.
#include "memory.h"
#include "binding.h"
#include <algorithm>

using namespace kernel;

namespace
{
enum : uint32_t
{
    MEM_COMMIT = 0x1000, MEM_RESERVE = 0x2000, MEM_DECOMMIT = 0x4000, MEM_RELEASE = 0x8000, MEM_FREE = 0x10000,
    MEM_PRIVATE = 0x20000, MEM_RESET = 0x80000, MEM_TOP_DOWN = 0x100000, MEM_LARGE_PAGES = 0x20000000, MEM_16MB_PAGES = 0x80000000,
    PAGE_READONLY = 2, PAGE_READWRITE = 4,
    KERNEL_PAGES = 0x300,                                        // what the console's own system keeps for itself
};
constexpr uint32_t WINDOW = 0xA0000000;                          // the only window whose addresses are given out

uint32_t page_size_at(uint32_t address) { return address >= 0x40000000 ? 0x10000 : GUEST_PAGE; }
bool in_image(uint32_t address) { return address - config.image_base < config.image_size; }
} // namespace

EXPORT(uint32_t, NtAllocateVirtualMemory, be32 *base, be32 *size, uint32_t type, uint32_t protect, uint32_t)
{
    const uint32_t wanted = *base;
    const uint32_t bytes = (uint32_t)std::abs((int64_t)(int32_t)size->get());
    if (!bytes || !(type & (MEM_COMMIT | MEM_RESERVE | MEM_RESET))) return STATUS_INVALID_PARAMETER;
    if (type & MEM_RESET) return STATUS_SUCCESS;
    const bool large = type & (MEM_LARGE_PAGES | MEM_16MB_PAGES);
    const uint32_t page = wanted ? page_size_at(wanted) : large ? 0x10000 : GUEST_PAGE;
    uint32_t start = wanted & ~(page - 1);
    const uint32_t length = ((wanted + bytes + page - 1) & ~(page - 1)) - start;
    if (!wanted || (type & MEM_RESERVE))
    {
        const uint32_t at = virtual_reserve(start, length, protect, large, type & MEM_TOP_DOWN);
        if (!at) return STATUS_NO_MEMORY;
        const uint32_t end = wanted ? start + length : at + length;
        if ((type & MEM_COMMIT) && !virtual_commit(at, end - at, protect)) return STATUS_NO_MEMORY;
        *base = at;
        *size = end - at;
        return STATUS_SUCCESS;
    }
    if (!virtual_commit(start, length, protect)) return STATUS_NO_MEMORY;
    *base = start;
    *size = length;
    return STATUS_SUCCESS;
}

EXPORT(uint32_t, NtFreeVirtualMemory, be32 *base, be32 *size, uint32_t type, uint32_t)
{
    const uint32_t address = *base;
    if (!address) return STATUS_MEMORY_NOT_ALLOCATED;
    if (type & MEM_RELEASE)
    {
        const uint32_t freed = virtual_release(address);
        if (!freed) return STATUS_UNSUCCESSFUL;
        if (size) *size = freed;
        return STATUS_SUCCESS;
    }
    if (!(type & MEM_DECOMMIT)) return STATUS_INVALID_PARAMETER;
    const uint32_t page = page_size_at(address), start = address & ~(page - 1);
    uint32_t length = size ? size->get() : 0;
    if (length) length = ((address + length + page - 1) & ~(page - 1)) - start;
    else
    {
        VirtualRegion region;                                    // size 0: all of the allocation, piece by piece
        for (uint32_t at = start; virtual_query(at, region) && region.allocation_base == start; at += region.size) length = at + region.size - start;
    }
    if (!virtual_decommit(start, length)) return STATUS_UNSUCCESSFUL;
    *base = start;
    if (size) *size = length;
    return STATUS_SUCCESS;
}

EXPORT(uint32_t, NtQueryVirtualMemory, uint32_t address, be32 *info)
{
    const uint32_t page = address & ~(GUEST_PAGE - 1);
    auto fill = [&](uint32_t base, uint32_t allocation, uint32_t allocation_protect, uint32_t size, uint32_t state, uint32_t protect, uint32_t type) {
        uint32_t i = 0;
        for (uint32_t v : {base, allocation, allocation_protect, size, state, protect, type}) info[i++] = v;
        return (uint32_t)STATUS_SUCCESS;
    };
    if (in_image(address))
        return fill(page, config.image_base, PAGE_READWRITE, config.image_base + config.image_size - page, MEM_COMMIT, PAGE_READWRITE, MEM_PRIVATE);
    if (address >= WINDOW)
    {
        const uint32_t protect = physical_protect(to_physical(page));
        return fill(page, page, protect, GUEST_PAGE, protect ? MEM_COMMIT : MEM_FREE, protect, protect ? MEM_PRIVATE : 0);
    }
    VirtualRegion region;
    if (!virtual_query(address, region)) return STATUS_INVALID_PARAMETER;
    if (!region.reserved) return fill(region.base, 0, 0, region.size, MEM_FREE, 1, 0);
    return fill(region.base, region.allocation_base, region.allocation_protect, region.size, region.committed ? MEM_COMMIT : MEM_RESERVE,
                region.committed ? region.protect : 0, MEM_PRIVATE);
}

EXPORT(uint32_t, NtProtectVirtualMemory, be32 *base, be32 *size, uint32_t protect, be32 *old)
{
    const uint32_t address = *base, page = page_size_at(address), start = address & ~(page - 1);
    const uint32_t length = ((address + *size + page - 1) & ~(page - 1)) - start;
    VirtualRegion region;
    uint32_t before;
    if (!virtual_query(start, region) || !region.committed || !virtual_protect(start, length, protect, &before)) return STATUS_ACCESS_VIOLATION;
    *base = start;
    *size = length;
    if (old) *old = before;
    return STATUS_SUCCESS;
}

// ---- physical memory -----------------------------------------------------------------------------------------------------------
static uint32_t allocate_physical(uint32_t size, uint32_t protect, uint32_t lowest, uint32_t highest, uint32_t align)
{
    if (!size || !(protect & (PAGE_READONLY | PAGE_READWRITE))) return 0;
    const uint32_t page = protect & 0x80000000 ? 0x1000000 : protect & 0x20000000 ? 0x10000 : GUEST_PAGE;
    if (size > X360_PHYSICAL_SIZE) return 0;
    const uint32_t at = physical_alloc((size + page - 1) & ~(page - 1), std::max(align, page), lowest, highest, protect);
    if (at == ~0u)
    {
        x360_log("kernel", "no room for %u bytes of physical memory", size);
        return 0;
    }
    return WINDOW + at;
}
EXPORT(uint32_t, MmAllocatePhysicalMemoryEx, uint32_t, uint32_t size, uint32_t protect, uint32_t lowest, uint32_t highest, uint32_t align)
{
    return allocate_physical(size, protect, lowest, highest, align);
}
EXPORT(uint32_t, MmAllocatePhysicalMemory, uint32_t, uint32_t size, uint32_t protect) { return allocate_physical(size, protect, 0, 0xFFFFFFFF, 0); }
EXPORT(void, MmFreePhysicalMemory, uint32_t, uint32_t address)
{
    if (address && !physical_free(to_physical(address))) x360_log("kernel", "free of physical memory that is not allocated: %08X", address);
}
EXPORT(uint32_t, MmGetPhysicalAddress, uint32_t address) { return to_physical(address); }
// Memory by its physical address, for a device: the uncached window. Device registers have one address only.
EXPORT(uint32_t, MmMapIoSpace, uint32_t, uint32_t physical, uint32_t size, uint32_t)
{
    if (physical >= X360_PHYSICAL_SIZE) return physical;
    return size <= X360_PHYSICAL_SIZE - physical ? WINDOW + physical : 0;
}
EXPORT(uint32_t, MmQueryAllocationSize, uint32_t address)
{
    if (address >= WINDOW) return physical_allocation_size(to_physical(address));
    uint32_t size = 0;
    VirtualRegion region;
    for (uint32_t at = address; virtual_query(at, region) && region.allocation_base == address && address; at += region.size) size = at + region.size - address;
    return size;
}
EXPORT_FAST(uint32_t, MmQueryAddressProtect, uint32_t address)
{
    if (address >= WINDOW) return physical_protect(to_physical(address));
    if (address >= 0x7F000000) return PAGE_READWRITE;            // device registers, the image
    VirtualRegion region;
    return virtual_query(address, region) && region.committed ? region.protect : 0;
}
EXPORT(void, MmSetAddressProtect, uint32_t address, uint32_t size, uint32_t protect)
{
    if (address >= WINDOW) physical_set_protect(to_physical(address), size, protect);
    else virtual_protect(address, size, protect, nullptr);
}

EXPORT(uint32_t, MmQueryStatistics, be32 *out)
{
    if (out[0] != 104) return STATUS_BUFFER_TOO_SMALL;
    // The game sizes its main heap from the free pages, so only its own allocations may count.
    const MemoryUse use = memory_use();
    memset((void *)(out + 1), 0, 100);
    out[1] = use.physical_pages;
    out[2] = KERNEL_PAGES;
    out[3] = use.physical_free - std::min<uint32_t>(use.physical_free, KERNEL_PAGES);
    out[4] = 0x2FFF0000;
    out[5] = std::min<uint32_t>(use.virtual_reserved * GUEST_PAGE, 0x2FFF0000);
    out[6] = use.physical_pages - use.physical_free;
    out[7] = 0x10;
    for (int i = 8; i < 14; i++) out[i] = 0x100;
    out[25] = use.physical_pages - 1;
    return STATUS_SUCCESS;
}

// Scattered pages as one block, for reads without a buffer: not done, the caller gets "no memory" and the log tells.
EXPORT_ANSWER(MmLockAndMapSegmentArray, 0)
EXPORT_ANSWER(MmUnlockAndUnmapSegmentArray, 0)

// ---- pool ------------------------------------------------------------------------------------------------------------------------
static uint32_t allocate_pool(uint32_t size) { return memory_alloc(size, size >= GUEST_PAGE ? GUEST_PAGE : 16); }
EXPORT(uint32_t, ExAllocatePool, uint32_t size) { return allocate_pool(size); }
EXPORT(uint32_t, ExAllocatePoolWithTag, uint32_t size, uint32_t) { return allocate_pool(size); }
EXPORT(uint32_t, ExAllocatePoolTypeWithTag, uint32_t size, uint32_t, uint32_t) { return allocate_pool(size); }
EXPORT(void, ExFreePool, uint32_t address) { memory_free(address); }
EXPORT(uint32_t, XamAlloc, uint32_t, uint32_t size, be32 *address)
{
    *address = allocate_pool(size);
    return address->get() ? 0 : 14;                              // ERROR_OUTOFMEMORY
}
EXPORT(uint32_t, XamFree, uint32_t address)
{
    memory_free(address);
    return 0;
}
