// SPDX-License-Identifier: MIT
// What the parts of xam share: lists that the game reads in steps, the player, notifications.
#pragma once
#include "kernel.h"

namespace kernel
{
constexpr uint64_t LOCAL_XUID = 0xE000000000000001;              // E...: a profile that is not known online
constexpr uint32_t NOTIFY_SYSTEM_UI = 9;                         // value 1: opened, 0: closed

struct Enumerator : Object
{
    static constexpr Kind KIND = Kind::Enumerator;
    const uint32_t item_size, per_call;
    std::vector<std::vector<uint8_t>> items;
    size_t next = 0;
    Enumerator(uint32_t item_size, uint32_t per_call) : Object(KIND, Dispatcher::ManualEvent, 1), item_size(item_size), per_call(per_call) {}
};
uint32_t enumerator_next(uint32_t handle, uint8_t *out, uint32_t size, be32 *count, Overlapped *overlapped);
} // namespace kernel
