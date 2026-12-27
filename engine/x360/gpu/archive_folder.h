// SPDX-License-Identifier: MIT
// Copyright (c) 2026 sanyokkua and contributors
// The working folder Metal makes for each new MTLBinaryArchive, in the user's cache folder (an app's: in the folder of its bundle's name). Metal never deletes it: not with the archive, not at
// the program's end (macOS 27.2; 2 MB each, a preparation left hundreds). So whoever makes an archive removes its folder afterwards.
// Metal does not tell the folder's name, and other programs make theirs next to it. So the archive's first pipeline is a mark, a function with a
// name used once (prepare.mm): it makes the folder appear at once, and only the folder with that name in it is ours.
#pragma once
#include <CoreFoundation/CoreFoundation.h>
#include <unistd.h>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>

class ArchiveFolder
{
public:
    static inline std::atomic<int> removed{0};                  // for the tests

    explicit ArchiveFolder(std::string where = place()) : base(std::move(where)) {}
    ArchiveFolder(const ArchiveFolder &) = delete;
    ArchiveFolder &operator=(const ArchiveFolder &) = delete;
    ~ArchiveFolder() { remove(); }

    // Before the archive gets its mark, and after it: true when its folder was found.
    void before_mark() { before = list(); }
    bool find(const std::string &mark)
    {
        for (const std::string &name : list())
            if (!before.count(name) && holds(base + "/" + name + "/descriptor", mark)) return mine = name, true;
        return false;
    }
    // When the archive is gone.
    void remove()
    {
        std::error_code ec;
        if (!mine.empty() && std::filesystem::remove_all(base + "/" + mine, ec) > 0 && !ec) removed++;
        mine.clear();
    }

private:
    static std::string place()
    {
        char path[1024];
        const size_t n = confstr(_CS_DARWIN_USER_CACHE_DIR, path, sizeof path);
        if (!n || n > sizeof path) return "";
        std::string at = path;
        char name[256];
        if (CFStringRef id = CFBundleGetIdentifier(CFBundleGetMainBundle()); id && CFStringGetCString(id, name, sizeof name, kCFStringEncodingUTF8)) at += std::string(name) + "/";
        return at + "com.apple.gpuarchiver";
    }
    std::set<std::string> list() const
    {
        std::set<std::string> names;
        std::error_code ec;
        if (!base.empty())
            for (std::filesystem::directory_iterator at(base, ec), end; !ec && at != end; at.increment(ec))
                if (std::string name = at->path().filename(); name.starts_with("gpuarchiver-"))
                    if (std::error_code e; at->symlink_status(e).type() == std::filesystem::file_type::directory) names.insert(std::move(name));
        return names;
    }
    static bool holds(const std::string &folder, const std::string &mark)
    {
        std::error_code ec;
        for (std::filesystem::directory_iterator at(folder, ec), end; !ec && at != end; at.increment(ec))
        {
            std::ifstream f(at->path(), std::ios::binary);
            if (std::string(std::istreambuf_iterator<char>(f), {}).find(mark) != std::string::npos) return true;
        }
        return false;
    }
    std::string base, mine;
    std::set<std::string> before;
};
