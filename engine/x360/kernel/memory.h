// SPDX-License-Identifier: MIT
// Page bookkeeping of guest memory, for the kernel's memory calls. See x360.h for the address map.
#pragma once
#include "../x360.h"

constexpr uint32_t GUEST_PAGE = 0x1000;

struct VirtualRegion   // pages of one allocation in the same state
{
    uint32_t base, allocation_base, size;
    bool reserved, committed;
    uint32_t protect, allocation_protect, page_size;
};

// address 0: anywhere. Pages come in 4 KB (below 0x40000000) or 64 KB (0x40000000 up). 0 when there is no room.
uint32_t virtual_reserve(uint32_t address, uint32_t size, uint32_t protect, bool large_pages, bool top_down);
bool virtual_commit(uint32_t address, uint32_t size, uint32_t protect);   // new pages read as zero
bool virtual_decommit(uint32_t address, uint32_t size);
uint32_t virtual_release(uint32_t address);                               // the size that was freed, 0: no such allocation
bool virtual_protect(uint32_t address, uint32_t size, uint32_t protect, uint32_t *old_protect);
bool virtual_query(uint32_t address, VirtualRegion &region);
bool virtual_is_allocation(uint32_t address);

// Physical memory. Addresses here are physical (0 up to 512 MB); 0xFFFFFFFF when there is no room.
uint32_t physical_alloc(uint32_t size, uint32_t align, uint32_t lowest, uint32_t highest, uint32_t protect);
bool physical_free(uint32_t address);
uint32_t physical_allocation_size(uint32_t address);                      // 0: not the start of an allocation
uint32_t physical_protect(uint32_t address);                              // 0: free
void physical_set_protect(uint32_t address, uint32_t size, uint32_t protect);

struct MemoryUse { uint32_t physical_pages, physical_free, virtual_reserved, virtual_committed; };   // in 4 KB pages
MemoryUse memory_use();

// For the fault handler: true when the access can simply be tried again.
bool memory_handle_fault(uint32_t guest_address);
