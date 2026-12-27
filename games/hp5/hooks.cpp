// SPDX-License-Identifier: MIT
// Copyright (c) 2026 sanyokkua and contributors
// Places where this game needs the port's help. Addresses: default.xex, USA (see docs/PORTING-hp5.md).
#include "ppc_recomp_shared.h"
#include "host/host.h"
#include "x360.h"

#include "hp5.h"
#include "picture_step.h"

PPC_FUNC_IMPL(__imp__sub_82594318);
PPC_FUNC_IMPL(__imp__sub_8236A1D0);

// ---- pictures a second -------------------------------------------------------------------------------------------------------
// The game means a picture to stay for two refreshes in levels, for one in movies. "60" makes the two one; world, physics and the game's time
// keep their own steps.
static constexpr uint32_t REFRESHES = 0x827F40FC, PICTURE_STEP = 0x828E7460;

PPC_FUNC(sub_82594318)                      // Direct3D's present interval; r3: the device, r4: refreshes a picture stays
{
    if (ctx.r4.u32 == 2) ctx.r4.u64 = (uint32_t)hp5_level_refreshes;
    if (ctx.r4.u32 == 1 || ctx.r4.u32 == 2) host_settings.picture_vblanks = (int)ctx.r4.u32;
    __imp__sub_82594318(ctx, base);
}

PPC_FUNC(sub_8236A1D0)                      // one turn of the main loop: at most one world step, then a picture when its time has come
{
    static PictureStep picture;             // the main thread's only
    be64 *const step = guest<be64>(PICTURE_STEP);
    const uint64_t now = *step, wanted = picture.at(now, *guest<be32>(REFRESHES), hp5_level_refreshes == 1);
    if (now != wanted) *step = wanted;
    __imp__sub_8236A1D0(ctx, base);
}
