// SPDX-License-Identifier: MIT
// How the translated code reaches guest memory, other functions and the clock. Included before XenonRecomp's
// ppc_context.h, which takes every macro defined here instead of its own.
#pragma once
#include <cstddef>
#include <cstdint>

struct PPCContext;

extern "C" {
// A call to an address that has no translated function. Logs it once with the caller and returns.
void x360_bad_call(struct PPCContext &ctx, uint8_t *base, uint32_t target);
// The console's time base: 49.875 MHz since the start.
uint64_t x360_timebase(void);
// Stores the recompiler knows to be aimed at device registers (an eieio follows).
void x360_mmio_store(uint8_t *base, uint32_t address, uint32_t value);
}

// The console runs in order, so loads never overtake loads and games of its first years carry few barriers. ARM may
// reorder both. X360_ORDERED=1 gives every shared access the console's order (load-acquire, store-release).
// Unaligned ordered accesses that cross 16 bytes fault; the runtime's fault handler finishes those, at some thousand times the
// cost. Games copy matrices of words with ld and std, so eight bytes that are not aligned to eight go as two words (the
// console promises no single access there either).
#ifndef X360_ORDERED
#define X360_ORDERED 1
#endif

template <typename T> static inline T x360_swap(T v)
{
    if constexpr (sizeof(T) == 1) return v;
    else if constexpr (sizeof(T) == 2) return __builtin_bswap16(v);
    else if constexpr (sizeof(T) == 4) return __builtin_bswap32(v);
    else return __builtin_bswap64(v);
}

template <typename T> static inline T x360_load_plain(const uint8_t *p) { return x360_swap(*(const volatile T *)p); }
template <typename T> static inline void x360_store_plain(uint8_t *p, T v) { *(volatile T *)p = x360_swap(v); }

template <typename T> static inline T x360_load(const uint8_t *p)
{
#if X360_ORDERED
    if constexpr (sizeof(T) == 8)
        if (__builtin_expect((uintptr_t)p & 7, 0)) return (T)((uint64_t)x360_load<uint32_t>(p) << 32 | x360_load<uint32_t>(p + 4));
    return x360_swap(__atomic_load_n((const T *)p, __ATOMIC_ACQUIRE));
#else
    return x360_load_plain<T>(p);
#endif
}

template <typename T> static inline void x360_store(uint8_t *p, T v)
{
#if X360_ORDERED
    if constexpr (sizeof(T) == 8)
        if (__builtin_expect((uintptr_t)p & 7, 0)) return x360_store<uint32_t>(p, (uint32_t)(v >> 32)), x360_store<uint32_t>(p + 4, (uint32_t)v);
    __atomic_store_n((T *)p, x360_swap(v), __ATOMIC_RELEASE);
#else
    x360_store_plain<T>(p, v);
#endif
}

#define X360_AT(x) (base + (uint32_t)(x))

#define PPC_LOAD_U8(x)  x360_load<uint8_t>(X360_AT(x))
#define PPC_LOAD_U16(x) x360_load<uint16_t>(X360_AT(x))
#define PPC_LOAD_U32(x) x360_load<uint32_t>(X360_AT(x))
#define PPC_LOAD_U64(x) x360_load<uint64_t>(X360_AT(x))
#define PPC_STORE_U8(x, y)  x360_store<uint8_t>(X360_AT(x), (uint8_t)(y))
#define PPC_STORE_U16(x, y) x360_store<uint16_t>(X360_AT(x), (uint16_t)(y))
#define PPC_STORE_U32(x, y) x360_store<uint32_t>(X360_AT(x), (uint32_t)(y))
#define PPC_STORE_U64(x, y) x360_store<uint64_t>(X360_AT(x), (uint64_t)(y))

// The stack pointer is the base register: only this thread looks there.
#define PPC_STACK_LOAD_U8(x)  x360_load_plain<uint8_t>(X360_AT(x))
#define PPC_STACK_LOAD_U16(x) x360_load_plain<uint16_t>(X360_AT(x))
#define PPC_STACK_LOAD_U32(x) x360_load_plain<uint32_t>(X360_AT(x))
#define PPC_STACK_LOAD_U64(x) x360_load_plain<uint64_t>(X360_AT(x))
#define PPC_STACK_STORE_U8(x, y)  x360_store_plain<uint8_t>(X360_AT(x), (uint8_t)(y))
#define PPC_STACK_STORE_U16(x, y) x360_store_plain<uint16_t>(X360_AT(x), (uint16_t)(y))
#define PPC_STACK_STORE_U32(x, y) x360_store_plain<uint32_t>(X360_AT(x), (uint32_t)(y))
#define PPC_STACK_STORE_U64(x, y) x360_store_plain<uint64_t>(X360_AT(x), (uint64_t)(y))

#define PPC_MM_STORE_U32(x, y) x360_mmio_store(base, (uint32_t)(x), (uint32_t)(y))

#define PPC_BARRIER() __atomic_thread_fence(__ATOMIC_SEQ_CST)
#define PPC_TIMEBASE() x360_timebase()

#define PPC_MISSING_FUNC(address) x360_bad_call(ctx, base, address)

// One pointer per guest instruction, right after the image in guest space.
#define PPC_CALL_INDIRECT_FUNC(x)                                                                                    \
    do {                                                                                                             \
        const uint32_t target_ = (uint32_t)(x) & ~3u;                                                                \
        PPCFunc *function_ = target_ - (uint32_t)PPC_CODE_BASE < (uint32_t)PPC_CODE_SIZE                             \
                                 ? PPC_LOOKUP_FUNC(base, target_) : nullptr;                                         \
        if (__builtin_expect(function_ != nullptr, 1)) function_(ctx, base);                                         \
        else x360_bad_call(ctx, base, target_);                                                                      \
    } while (0)
