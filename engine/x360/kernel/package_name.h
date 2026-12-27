// SPDX-License-Identifier: MIT
// Copyright (c) 2026 sanyokkua and contributors
#pragma once
#include <cstddef>
#include <cstdio>
#include <string>

// The folder's name for a package (a save) of this file name, which ends at a 0 or after `size` bytes. Characters that mean something in a path
// are written as %XX, so different names stay different.
inline std::string package_folder_name(const char *file_name, size_t size)
{
    std::string name;
    for (size_t i = 0; i < size && file_name[i]; i++)
    {
        const unsigned char c = (unsigned char)file_name[i];
        if (c < 32 || c == '/' || c == '\\' || c == ':' || c == '%' || (c == '.' && !i)) { char hex[4]; snprintf(hex, sizeof hex, "%%%02X", c); name += hex; }
        else name += (char)c;
    }
    return name;
}
