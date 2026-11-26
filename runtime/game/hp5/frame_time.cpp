// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Harry Potter and the Order of the Phoenix: Settings > Display > Gameplay
// Frame Rate (30, the game's own, or 60) and the [perf] line's world stats
// (game/frame_time.h). docs/PORTING.md section "60 fps" has the evidence.
//
// How the game keeps time (main thread, sub_8234F668's loop calls the
// scheduler sub_8236A1D0 once an iteration):
//   - Real time T: GetTickCount (KeTimeStampBundle, ms) as 48.16 fixed point,
//     a frame's gap clamped to 100 ms. Clocks at 0x828E7470: +0 T, +8 the
//     picture clock R, +16 the world clock L.
//   - The world: while L <= T, one step of [0x828E7468] = 50 ms (the 20 Hz
//     passed to the clock's init sub_8236A0E8, folded to a constant), at most
//     one a call, L snapped to T when behind. The listener's first slot sends
//     iMsgGSCRunningPreTick / GSCRunningTick / GSCRunningPostTick; every game
//     system reads its dt from that step (22 sites: (int + frac/65536) *
//     0.001 s), Havok too (sub_824176C8: hkWorld step sub_82514078 with it).
//   - The picture: when R + [0x828E7460] <= L, R advances by that step (and
//     is pulled up to the step before L when it fell behind); the game time
//     drawn is interpolated between the last two world steps (sub_82369748),
//     and the listener's second slot draws and presents (sub_82359120 ->
//     sub_824040D0). That step is vblanks-a-picture [0x827F40FC] / the
//     refresh [0x8278A318] * 1000 ms (sub_8236A0E8, sub_8236A440).
//   - [0x827F40FC] is 2 in the levels (sub_823585F8 at boot) and 1 while a
//     VP6 movie plays (sub_823781C0 sets it, sub_82378780 puts it back).
//     sub_824040D0 turns it into D3D's present interval (2 -> TWO, else ONE)
//     through SetRenderState_PresentInterval sub_82594318 (device +13444),
//     and D3D's swap scheduler (sub_825A70F8) holds each picture to its
//     vblank: that is the 30 fps lock.
//
// So 60 needs two values changed and nothing else: interval ONE instead of
// TWO, and a picture step of one vblank. The world, Havok and game time keep
// their 50 ms step. Only the levels' 2 is touched: a movie's 1 is left alone.
#include <stdafx.h>
#include <game/frame_time.h>
#include <user/settings.h>
#include <video/frame_rate.h>

#include <atomic>
#include <cmath>
#include <cstring>

namespace
{
    constexpr uint32_t kVblanksPerPicture = 0x827F40FC;  // int: 2 in levels, 1 for movies
    constexpr uint32_t kRefreshHz = 0x8278A318;          // float: the video mode's (60)
    constexpr uint32_t kPictureStep = 0x828E7460;        // 48.16 ms
    constexpr uint32_t kClockReal = 0x828E7470;          // 48.16 ms: T
    constexpr uint32_t kClockPicture = kClockReal + 8;   // R
    constexpr uint32_t kClockWorld = kClockReal + 16;    // L
    constexpr uint32_t kPresentIntervalTwo = 2;          // D3DPRESENT_INTERVAL_TWO
    constexpr uint32_t kPresentIntervalOne = 1;

    std::atomic<uint64_t> s_frames{ 0 }, s_noStep{ 0 }, s_multiStep{ 0 }, s_snapped{ 0 };
    std::atomic<int64_t> s_pictureClock{ 0 };  // R, 48.16 ms
    uint32_t s_stepsSincePicture = 0;          // main thread only

    // 60 fps pictures in the levels: the setting, while the guest vblank
    // runs at the display's 60 (video/frame_rate.h). With Frame Rate at 30
    // (one guest vblank every other refresh) interval ONE already gives 30.
    bool OneVblankPictures()
    {
        return video::FrameRate() == 30 || settings::GetInt(settings::Id::GameplayFrameRate) == 60;
    }

    float LoadFloat(uint8_t* base, uint32_t address)
    {
        uint32_t bits = PPC_LOAD_U32(address);
        float f;
        std::memcpy(&f, &bits, 4);
        return f;
    }

    // The picture step for this many 60 Hz vblanks, as sub_8236A440 works it
    // out (single precision: fdivs, fmuls 1000, fctiwz; the fraction * 65536
    // by fctidz), so the original 2 gives the game's own value bit for bit.
    uint64_t PictureStep(uint32_t vblanks, float hz)
    {
        float ms = float(vblanks) / hz * 1000.0f;
        int32_t whole = int32_t(ms);
        int64_t frac = int64_t((ms - float(whole)) * 65536.0f);
        return (uint64_t(int64_t(whole)) << 16) | uint64_t(frac);
    }
}

// D3D's SetRenderState(D3DRS_PRESENTINTERVAL) (stw r4,13444(r3)). The game's
// present (sub_824040D0) asks for TWO when [0x827F40FC] is 2.
PPC_FUNC_IMPL(__imp__sub_82594318);
PPC_FUNC(sub_82594318)
{
    if (ctx.r4.u32 == kPresentIntervalTwo && OneVblankPictures())
        ctx.r4.u64 = kPresentIntervalOne;
    __imp__sub_82594318(ctx, base);
}

// The scheduler (once a main-loop iteration): the levels' picture step set
// to the vblanks wanted before it runs, then what it did counted.
PPC_FUNC_IMPL(__imp__sub_8236A1D0);
PPC_FUNC(sub_8236A1D0)
{
    if (PPC_LOAD_U32(kVblanksPerPicture) == 2)
    {
        float hz = LoadFloat(base, kRefreshHz);
        if (!(hz > 1.0f))
            hz = 60.0f;
        // In 60 Hz vblanks: Frame Rate 30 makes each guest vblank two.
        const uint32_t vblanks = (OneVblankPictures() ? 1 : 2) * (video::FrameRate() == 30 ? 2 : 1);
        const uint64_t step = PictureStep(vblanks, hz);
        if (const uint64_t was = PPC_LOAD_U64(kPictureStep); was != step)
        {
            PPC_STORE_U64(kPictureStep, step);
            fprintf(stderr, "[frame time] level pictures every %u vblank(s): step %.4f ms (the game's was %.4f)\n",
                vblanks, double(step) / 65536.0, double(was) / 65536.0);
        }
    }

    const int64_t world0 = int64_t(PPC_LOAD_U64(kClockWorld));
    const int64_t picture0 = int64_t(PPC_LOAD_U64(kClockPicture));
    const int64_t pictureStep = int64_t(PPC_LOAD_U64(kPictureStep));
    __imp__sub_8236A1D0(ctx, base);
    const int64_t world1 = int64_t(PPC_LOAD_U64(kClockWorld));
    const int64_t picture1 = int64_t(PPC_LOAD_U64(kClockPicture));

    if (world1 != world0)
        s_stepsSincePicture++;
    if (picture1 != picture0)
    {
        s_frames.fetch_add(1, std::memory_order_relaxed);
        if (s_stepsSincePicture == 0)
            s_noStep.fetch_add(1, std::memory_order_relaxed);
        else if (s_stepsSincePicture >= 2)
            s_multiStep.fetch_add(1, std::memory_order_relaxed);
        if (picture1 - picture0 != pictureStep)
            s_snapped.fetch_add(1, std::memory_order_relaxed);  // pulled up: the pictures fell behind
        s_stepsSincePicture = 0;
        s_pictureClock.store(picture1, std::memory_order_relaxed);
    }
}

namespace game
{
    // frames: pictures (picture-clock ticks); noStep: pictures with no world
    // step since the one before (2 of 3 at 60 fps, 1 of 3 at 30: the world
    // runs at 20 Hz); multiStep: 2+ steps (the pictures fell a step behind);
    // snapped: the picture clock pulled up to the world's.
    FrameTimeStats GetFrameTimeStats()
    {
        return { s_frames.load(std::memory_order_relaxed), s_noStep.load(std::memory_order_relaxed),
            s_multiStep.load(std::memory_order_relaxed), s_snapped.load(std::memory_order_relaxed) };
    }

    double FrameClockMs()
    {
        return double(s_pictureClock.load(std::memory_order_relaxed)) / 65536.0;
    }
}
