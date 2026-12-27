// SPDX-License-Identifier: MIT
// Copyright (c) 2026 sanyokkua and contributors
// Test switch, off in play. HP5_TEST_CHAPTER=Hogwarts: every chapter of the story that would be loaded is this one.
#include "ppc_recomp_shared.h"
#include "x360.h"

#include <cstdlib>
#include <cstring>

PPC_FUNC_IMPL(__imp__sub_822C28A0);

PPC_FUNC(sub_822C28A0)                      // one step of loading a chapter; r3: the loader, [4]: its record (36: the chapter's name, 608: the step, first 1)
{
    static const char *const chapter = getenv("HP5_TEST_CHAPTER");
    const uint32_t record = *guest<be32>(ctx.r3.u32 + 4), step = *guest<be32>(record + 608);
    char *const name = guest<char>(record + 36);
    if (chapter && step <= 1 && strcmp(name, "LanguageSelect") && strcmp(name, "Frontend") && strcmp(name, chapter))
    {
        x360_log("test", "chapter %s instead of %s", chapter, name);
        strlcpy(name, chapter, 32);
    }
    __imp__sub_822C28A0(ctx, base);
}
