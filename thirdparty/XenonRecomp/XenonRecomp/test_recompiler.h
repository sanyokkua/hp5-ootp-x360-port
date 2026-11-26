#pragma once
#include "recompiler.h"

struct TestRecompiler : Recompiler
{
    void Analyse(const std::string_view& testName);
    void Reset();
    
    // Returns how many test functions weren't recompiled (or had a fatal problem).
    static size_t RecompileTests(const char* srcDirectoryPath, const char* dstDirectoryPath);
};
