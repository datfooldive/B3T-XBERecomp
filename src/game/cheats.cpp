#include <cstdint>
#include <cstring>

#include "common/options.h"
#include "xdk/hle.h"

namespace {

constexpr uint32_t kProfilePtr = 0x0044CFBC;

constexpr uint32_t kUnlockCars = 0x0044CFC8;
constexpr uint32_t kCarCount = 0x43;
constexpr uint32_t kUnlockCarsCount = 0x0044D154;

constexpr uint32_t kUnlockRaceEvents = 0x0044D01F;
constexpr uint32_t kRaceEventCount = 0x49;
constexpr uint32_t kUnlockRaceEventsCount = 0x0044D15C;

constexpr uint32_t kUnlockCrashEvents = 0x0044D068;
constexpr uint32_t kCrashEventCount = 0x64;
constexpr uint32_t kUnlockCrashEventsCount = 0x0044D160;

constexpr uint32_t kUnlockTracks = 0x0044D0CC;
constexpr uint32_t kTrackCount = 0x24;
constexpr uint32_t kUnlockTracksCount = 0x0044D164;

constexpr uint32_t kUnlockSeries = 0x0044D122;

constexpr uint32_t kUnlockSnapshot = 0x0044D4B8;
constexpr uint32_t kUnlockSnapshotSize = 0x162;

bool g_last_events = false;
bool g_last_cars = false;
bool g_synced = false;

void ApplyUnlockCheats(uint8_t* base) {
    if (game::g_options.unlock_all_cars) {
        std::memset(base + kUnlockCars, 1, kCarCount);
        ::kernel::W32(kUnlockCarsCount, kCarCount);
    }
    if (game::g_options.unlock_all_events) {
        std::memset(base + kUnlockRaceEvents, 1, kRaceEventCount);
        ::kernel::W32(kUnlockRaceEventsCount, kRaceEventCount);
        std::memset(base + kUnlockCrashEvents, 1, kCrashEventCount);
        ::kernel::W32(kUnlockCrashEventsCount, kCrashEventCount);
        std::memset(base + kUnlockTracks, 1, kTrackCount);
        ::kernel::W32(kUnlockTracksCount, kTrackCount);
        std::memset(base + kUnlockSeries + 1, 1, 4);
    }
}

}

X86_EXTERN_FUNC(__imp__sub_0001BE60);
X86_FUNC(sub_0001BE60) {
    __imp__sub_0001BE60(ctx, base);
    ApplyUnlockCheats(base);
    g_last_events = game::g_options.unlock_all_events;
    g_last_cars = game::g_options.unlock_all_cars;
    g_synced = true;
}

X86_EXTERN_FUNC(__imp__sub_00015570);
X86_FUNC(sub_00015570) {
    __imp__sub_00015570(ctx, base);

    bool cur_events = game::g_options.unlock_all_events;
    bool cur_cars = game::g_options.unlock_all_cars;
    if (g_synced && cur_events == g_last_events && cur_cars == g_last_cars) return;

    uint32_t profile = ::kernel::R32(kProfilePtr);
    if (profile == 0) return;

    X86Context saved = ctx;
    ctx.eax = profile;
    ctx.esp -= 4;
    ::kernel::W32(ctx.esp, 0);
    __imp__sub_0001BE60(ctx, base);
    ctx = saved;

    ApplyUnlockCheats(base);
    std::memcpy(base + kUnlockSnapshot, base + kUnlockCars, kUnlockSnapshotSize);

    g_last_events = cur_events;
    g_last_cars = cur_cars;
    g_synced = true;
}
