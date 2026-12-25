#include <algorithm>
#include <bit>
#include <cstdint>

#include "common/options.h"
#include "core/input.h"
#include "xdk/hle.h"

namespace {

constexpr uint32_t kMoviePlayer = 0x004D4008;
constexpr uint32_t kMovieXmv = kMoviePlayer + 0x1D0;
constexpr uint32_t kMovieDone = kMovieXmv + 0x61;
constexpr uint32_t kMovieState = kMovieXmv + 0x4C;
constexpr uint32_t kMovieOpening = 2;
constexpr uint32_t kMovieIndex = kMoviePlayer + 0x240;

constexpr uint32_t kMovieFeMain = 26;
constexpr uint32_t kMovieTracksStart = 82;

bool SkipButtonDown() {
    input::Pad p = input::Poll(0);
    return (p.buttons & 0x0010) != 0 || p.analog[0] > 0x40 || p.analog[1] > 0x40;
}

}

// the PC has no graphics chip registers for DestroyTile to write to
X86_FUNC(sub_003568C5) {
    (void)base;
    ::kernel::Return(ctx, 0, 2);
}

// the '-ini' state puts DirtySock offline at once, with '~eth' it stalls for 15 seconds
X86_FUNC(sub_00214D40) {
    (void)base;
    ::kernel::Return(ctx, 0x2D696E69u, 0);
}

X86_EXTERN_FUNC(__imp__sub_001C93D0);
X86_FUNC(sub_001C93D0) {
    uint32_t xmv = ctx.esi;
    bool opening = ::kernel::R32(kMovieState) == kMovieOpening;
    __imp__sub_001C93D0(ctx, base);

    if (xmv != kMovieXmv) return;
    if (base[kMovieDone]) return;

    uint32_t id = ::kernel::R32(kMovieIndex);
    if (id == kMovieFeMain || id >= kMovieTracksStart) return;

    static uint32_t last_decoder = 0;
    static bool armed = false;
    static bool was_down = false;
    uint32_t decoder = ::kernel::R32(kMovieXmv + 0x50);
    bool down = SkipButtonDown();
    if (decoder != last_decoder) {
        last_decoder = decoder;
        armed = !down;
        was_down = down;
    } else if (!down) {
        armed = true;
    }
    bool pressed = armed && down && !was_down;
    was_down = down;

    // the title draws the first frame of a movie it has just opened, done or not
    if (opening) return;

    bool is_intro = id <= 9;
    if ((game::g_options.skip_intros && is_intro) || (game::g_options.skip_movies && pressed)) {
        base[kMovieDone] = 1;
    }
}

// both read the size of the current frame through a null pointer when the movie is already done
X86_EXTERN_FUNC(__imp__sub_001C57C0);
X86_FUNC(sub_001C57C0) {
    uint8_t& done = base[ctx.esi + 0x61];
    const uint8_t was_done = done;
    if (was_done) done = 0;
    __imp__sub_001C57C0(ctx, base);
    if (was_done) done = was_done;
}

X86_EXTERN_FUNC(__imp__sub_001C58A0);
X86_FUNC(sub_001C58A0) {
    uint8_t& done = base[ctx.esi + 0x61];
    const uint8_t was_done = done;
    if (was_done) done = 0;
    __imp__sub_001C58A0(ctx, base);
    if (was_done) done = was_done;
}

X86_EXTERN_FUNC(__imp__sub_00041480);
X86_FUNC(sub_00041480) {
    if (!game::g_options.motion_blur) {
        ::kernel::Return(ctx, 0, 0);
        return;
    }
    __imp__sub_00041480(ctx, base);
}

X86_EXTERN_FUNC(__imp__sub_00041EC0);
X86_FUNC(sub_00041EC0) {
    if (!game::g_options.motion_blur) {
        ::kernel::Return(ctx, 0, 0);
        return;
    }
    __imp__sub_00041EC0(ctx, base);
}

X86_EXTERN_FUNC(__imp__sub_000461C0);
X86_FUNC(sub_000461C0) {
    if (!game::g_options.motion_blur) {
        ::kernel::Return(ctx, 0, 0);
        return;
    }
    __imp__sub_000461C0(ctx, base);
}

X86_EXTERN_FUNC(__imp__sub_000474D0);
X86_FUNC(sub_000474D0) {
    if (!game::g_options.motion_blur) {
        ::kernel::Return(ctx, 0, 0);
        return;
    }
    __imp__sub_000474D0(ctx, base);
}

X86_EXTERN_FUNC(__imp__sub_0003E520);
X86_FUNC(sub_0003E520) {
    constexpr uint32_t kDropPreviousGlow = 12;
    if (!game::g_options.motion_blur) ::kernel::W32(ctx.esp + kDropPreviousGlow, 1);
    __imp__sub_0003E520(ctx, base);
}

// without the previous frames' glow the bloom would be darker, its strength makes up for their sum
X86_EXTERN_FUNC(__imp__sub_0003DA90);
X86_FUNC(sub_0003DA90) {
    if (game::g_options.motion_blur) {
        __imp__sub_0003DA90(ctx, base);
        return;
    }
    constexpr float kLargestKept = 0.9f;
    uint32_t glow = ::kernel::R32(ctx.esp + 4);
    uint32_t strength = ::kernel::R32(glow + 4);
    float kept = std::clamp(std::bit_cast<float>(::kernel::R32(glow + 8)) * 244.0f / 255.0f, 0.0f, kLargestKept);
    ::kernel::W32(glow + 4, std::bit_cast<uint32_t>(std::bit_cast<float>(strength) / (1.0f - kept)));
    __imp__sub_0003DA90(ctx, base);
    ::kernel::W32(glow + 4, strength);
}

// the game halves its frame rate while the player crashes; its fixed step must go too, or crashes run slow below 60
X86_EXTERN_FUNC(__imp__sub_00016EF0);
X86_FUNC(sub_00016EF0) {
    constexpr uint32_t kHalfRate = 0x004D538D;
    constexpr uint32_t kStepMode = 0x004D5390;
    if (base[kHalfRate]) {
        base[kHalfRate] = 0;
        if (::kernel::R32(kStepMode) == 0) ::kernel::W32(kStepMode, 1);
    }
    __imp__sub_00016EF0(ctx, base);
}
