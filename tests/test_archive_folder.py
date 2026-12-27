# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
"""The working folder Metal leaves behind (engine/x360/gpu/archive_folder.h): ours is removed, another program's never."""
import os
import subprocess
import tempfile
import unittest

ROOT = os.path.realpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
PROGRAM = r"""
#include "archive_folder.h"
#include <cstdio>
#include <fstream>
namespace fs = std::filesystem;
static int bad = 0;
#define CHECK(x) ((x) ? (void)0 : (void)(bad++, printf("line %d: %s\n", __LINE__, #x)))
int main(int, char **v)
{
    const std::string base = v[1];
    const auto make = [&](const char *name, const char *text) { fs::create_directories(base + "/" + name + "/descriptor"); std::ofstream(base + "/" + name + "/descriptor/a") << "x\\0y" << text << "z"; };
    const auto there = [&](const char *name) { return fs::exists(base + "/" + name); };
    { ArchiveFolder f(base + "/none"); f.before_mark(); CHECK(!f.find("mark_1")); }                 // no such place
    make("gpuarchiver-old", "mark_1");
    {
        ArchiveFolder f(base);
        f.before_mark();
        make("gpuarchiver-other", "mark_2"), make("gpuarchiver-1", "mark_1"), make("something", "mark_1");
        fs::create_directory(base + "/gpuarchiver-empty");
        fs::create_directory_symlink(base + "/gpuarchiver-old", base + "/gpuarchiver-link");
        CHECK(!f.find("mark_3") && f.find("mark_1"));
        f.remove();
        CHECK(!there("gpuarchiver-1") && ArchiveFolder::removed == 1);
        f.before_mark(), make("gpuarchiver-2", "mark_4");                                           // the next archive
        CHECK(f.find("mark_4") && there("gpuarchiver-2"));
    }
    CHECK(!there("gpuarchiver-2") && ArchiveFolder::removed == 2);
    for (const char *name : {"gpuarchiver-old/descriptor/a", "gpuarchiver-other/descriptor/a", "something/descriptor/a", "gpuarchiver-empty", "gpuarchiver-link"}) CHECK(there(name));
    return bad != 0;
}
"""


class ArchiveFolderTest(unittest.TestCase):
    def test_only_ours_is_removed(self):
        with tempfile.TemporaryDirectory() as folder:
            source = os.path.join(folder, "t.cpp")
            with open(source, "w") as f:
                f.write(PROGRAM)
            subprocess.run(["clang++", "-std=c++20", "-Wall", "-Werror", "-I", os.path.join(ROOT, "engine/x360/gpu"), source, "-framework", "CoreFoundation", "-o",
                            os.path.join(folder, "t")], check=True)
            os.mkdir(os.path.join(folder, "base"))
            run = subprocess.run([os.path.join(folder, "t"), os.path.join(folder, "base")], capture_output=True, text=True)
            self.assertEqual((run.returncode, run.stdout), (0, ""))


if __name__ == "__main__":
    unittest.main()
