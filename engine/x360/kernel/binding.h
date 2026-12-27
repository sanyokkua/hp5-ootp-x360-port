// SPDX-License-Identifier: MIT
// Turns a normal C++ function into a kernel export. Arguments come from r3..r10, then from the caller's stack
// (8 bytes each, from r1+0x50); floating-point ones from f1 up, but they use up an integer place too.
// Pointers arrive as host pointers (null for address 0); the result goes to r3.
//
//   EXPORT(uint32_t, NtClose, uint32_t handle) { ... }        a normal export
//   EXPORT_FAST(void, KfLowerIrql, uint32_t level) { ... }    called all the time: no trace, no record of the call
#pragma once
#include "kernel.h"
#include <string_view>
#include <type_traits>
#include <utility>

namespace kernel
{
extern bool trace_calls;    // X360_KTRACE=1
void trace_enter(const char *name, const PPCContext &ctx);
void trace_leave(const char *name, const PPCContext &ctx);

inline uint64_t argument_word(const PPCContext &ctx, const uint8_t *base, int index)
{
    switch (index)
    {
    case 0: return ctx.r3.u64;
    case 1: return ctx.r4.u64;
    case 2: return ctx.r5.u64;
    case 3: return ctx.r6.u64;
    case 4: return ctx.r7.u64;
    case 5: return ctx.r8.u64;
    case 6: return ctx.r9.u64;
    case 7: return ctx.r10.u64;
    default: return x360_load_plain<uint64_t>(base + ctx.r1.u32 + 0x50 + 8 * (index - 8));
    }
}

template <typename T> T argument(const PPCContext &ctx, uint8_t *base, int index, int float_index)
{
    if constexpr (std::is_floating_point_v<T>) return (T)(&ctx.f1)[float_index].f64;
    else if constexpr (std::is_pointer_v<T>)
    {
        const uint32_t address = (uint32_t)argument_word(ctx, base, index);
        return address ? (T)(base + address) : nullptr;
    }
    else return (T)argument_word(ctx, base, index);
}

template <typename... A, size_t... I>
std::tuple<A...> arguments(const PPCContext &ctx, uint8_t *base, std::index_sequence<I...>)
{
    constexpr bool is_float[] = {std::is_floating_point_v<A>..., false};
    auto floats_before = [&](size_t n) { int count = 0; for (size_t i = 0; i < n; i++) count += is_float[i]; return count; };
    return std::tuple<A...>{argument<A>(ctx, base, (int)I, floats_before(I))...};
}

// A thread that is suspended, or must end because the port quits, stops only in calls that no spin lock holder makes.
constexpr bool is_safe_point(std::string_view name)
{
    return name.starts_with("Nt") || name.starts_with("KeWait") || name.starts_with("KeDelay") || name.starts_with("KeLeave");
}

template <bool Fast, bool Safe, typename R, typename... A>
inline void invoke(R (*function)(A...), PPCContext &ctx, uint8_t *base, const char *name)
{
    if constexpr (!Fast)
    {
        if (Thread *thread = current_thread()) { thread->last_call = name; thread->last_call_from = (uint32_t)ctx.lr; }
        if (trace_calls) [[unlikely]] trace_enter(name, ctx);
    }
    auto values = arguments<A...>(ctx, base, std::index_sequence_for<A...>{});
    if constexpr (std::is_void_v<R>) std::apply(function, values);
    else ctx.r3.u64 = (uint64_t)std::apply(function, values);
    if constexpr (!Fast)
        if (trace_calls) [[unlikely]] trace_leave(name, ctx);
    if constexpr (Safe)
        if (Thread *thread = current_thread(); thread && thread->attention.load(std::memory_order_relaxed)) [[unlikely]] thread_attention();
}
} // namespace kernel

#define EXPORT_AS(fast, result, name, ...)                                                                       \
    static result name##_export(__VA_ARGS__);                                                                        \
    extern "C" __attribute__((visibility("default"))) void __imp__##name(PPCContext &__restrict ctx, uint8_t *base)  \
    {                                                                                                                \
        kernel::invoke<fast, !fast && kernel::is_safe_point(#name)>(name##_export, ctx, base, #name);                \
    }                                                                                                                \
    static result name##_export(__VA_ARGS__)

#define EXPORT(result, name, ...) EXPORT_AS(false, result, name __VA_OPT__(, ) __VA_ARGS__)
#define EXPORT_FAST(result, name, ...) EXPORT_AS(true, result, name __VA_OPT__(, ) __VA_ARGS__)

// An export with one fixed answer. Its first call is logged, as a hint when a game misbehaves.
#define EXPORT_ANSWER(name, value)                                                                                   \
    extern "C" __attribute__((visibility("default"))) void __imp__##name(PPCContext &__restrict ctx, uint8_t *)      \
    {                                                                                                                \
        static std::atomic<bool> seen{false};                                                                        \
        if (!seen.exchange(true)) kernel::log_unused(#name, ctx);                                                    \
        ctx.r3.u64 = (uint32_t)(value);                                                                              \
    }
