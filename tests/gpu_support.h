// SPDX-License-Identifier: MIT
// What the GPU part needs from the rest of the runtime, for tests that run without it.
#pragma once
#include "../engine/x360/x360.h"
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <thread>

inline int failures = 0;
inline void check(bool good, const char *file, int line, const char *what)
{
    if (!good) printf("FAIL %s:%d: %s\n", file, line, what), failures++;
}
inline void check_equal(long long is, long long wanted, const char *file, int line, const char *what)
{
    if (is != wanted) printf("FAIL %s:%d: %s is %lld (%llX), not %lld (%llX)\n", file, line, what, is, is, wanted, wanted), failures++;
}
#define CHECK(...) check((__VA_ARGS__), __FILE__, __LINE__, #__VA_ARGS__)
#define CHECK_EQUAL(is, wanted) check_equal((long long)(is), (long long)(wanted), __FILE__, __LINE__, #is)
