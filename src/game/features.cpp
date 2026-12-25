#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>

#include "common/options.h"
#include "xdk/hle.h"

X86_EXTERN_FUNC(__imp__sub_00017310);
X86_EXTERN_FUNC(__imp__sub_00059850);
X86_EXTERN_FUNC(__imp__sub_00059BD0);
X86_EXTERN_FUNC(__imp__sub_0011BE50);
X86_EXTERN_FUNC(__imp__sub_00137E20);
X86_EXTERN_FUNC(__imp__sub_00167CE0);
X86_EXTERN_FUNC(__imp__sub_00168380);
X86_EXTERN_FUNC(__imp__sub_0018F060);
X86_EXTERN_FUNC(__imp__sub_001C4EE0);
X86_EXTERN_FUNC(__imp__sub_001CD8D0);

namespace {

using ::kernel::R16;
using ::kernel::R32;
using ::kernel::W16;
using ::kernel::W32;

float RF(uint32_t va) { return std::bit_cast<float>(R32(va)); }

constexpr uint32_t kGame = 0x004A71A0;
constexpr uint32_t kRegion = 0x0045B9BC;

constexpr uint32_t kActionUpdate = 4;
constexpr uint32_t kActionEvent = 5;
constexpr uint32_t kEventLookBack = 0x08;
constexpr uint32_t kEventCrash = 0x15;
constexpr uint32_t kViewChase = 2;
constexpr uint32_t kViewChaseRear = 3;
constexpr uint32_t kActiveViews = 0xC20;
constexpr uint32_t kChosenView = 0xC3C;
constexpr uint32_t kLookBackHeld = 0x30;

constexpr uint32_t kCars = 0x0073A1D0;
constexpr uint32_t kCarSize = 0x27E0;
constexpr uint32_t kMaxCars = 8;
constexpr uint32_t kCarPhysics = 0x0064B38C;
constexpr uint32_t kCarController = 0x1920;
constexpr uint32_t kCarName = 0x1984;
constexpr uint32_t kCarNameChars = 16;

uint32_t g_speed_unit = 0;
bool g_horn_start = false;
uint32_t g_marker_text = 0;

void SetView(const X86Context& ctx, uint8_t* base, uint32_t manager, uint32_t view) {
    X86Context call = ctx;
    call.esi = manager;
    call.esp -= 8;
    W32(call.esp + 4, view);
    W32(call.esp, 0);
    __imp__sub_00167CE0(call, base);
}

bool InCrashMode(const X86Context& ctx, uint8_t* base) {
    X86Context call = ctx;
    call.eax = kGame;
    call.esp -= 4;
    W32(call.esp, 0);
    __imp__sub_00017310(call, base);
    return (call.eax & 0xFF) != 0;
}

bool LeavesRaceView(uint32_t event) {
    return event == 0x09 || event == 0x0B || event == 0x0E || event == 0x0F ||
           event == 0x12 || event == 0x14 || event == 0x15 || event == 0x16;
}

class RegionOverride {
public:
    explicit RegionOverride(uint32_t unit) : saved_(R32(kRegion)) {
        const bool mph = saved_ <= 1;
        if (unit == 1 && mph) W32(kRegion, 2);
        if (unit == 2 && !mph) W32(kRegion, 1);
    }
    ~RegionOverride() { W32(kRegion, saved_); }

private:
    uint32_t saved_;
};

float DistanceFromCar(uint32_t car, uint32_t point) {
    const uint32_t index = (car - kCars) / kCarSize;
    if (car < kCars || index >= kMaxCars) return -1.0f;
    const uint32_t physics = R32(kCarPhysics + index * 0x30);
    if (physics == 0) return -1.0f;
    const uint32_t frame = R32(physics + 0x204);
    if (frame == 0) return -1.0f;
    const float dx = RF(point) - RF(frame + 0x30);
    const float dy = RF(point + 4) - RF(frame + 0x34);
    const float dz = RF(point + 8) - RF(frame + 0x38);
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

void WriteMarkerText(uint32_t out, uint32_t car, float distance) {
    const auto& o = game::g_options;
    if (o.ai_names) {
        for (uint32_t i = 0; i < kCarNameChars; ++i) {
            const uint16_t c = R16(car + kCarName + i * 2);
            if (c == 0) break;
            W16(out, c);
            out += 2;
        }
    }
    if (o.rival_distance && distance >= 0.0f) {
        char text[16];
        std::snprintf(text, sizeof(text), o.ai_names ? "  %d m" : "%d m",
                      int(std::min(distance, 99999.0f)));
        for (const char* p = text; *p; ++p) {
            W16(out, uint16_t(*p));
            out += 2;
        }
    }
    W16(out, 0);
}

}

X86_FUNC(sub_00168380) {
    const uint32_t state = ctx.ecx;
    const uint32_t action = R32(ctx.esp + 4);
    const uint32_t manager = R32(ctx.esp + 8);
    const uint32_t event = R32(ctx.esp + 12);
    const auto& o = game::g_options;

    if (action == kActionEvent && event == kEventCrash && o.no_crash_camera &&
        !InCrashMode(ctx, base)) {
        ::kernel::Return(ctx, 0, 4);
        return;
    }

    if (action == kActionUpdate || action == kActionEvent) {
        const uint32_t views = R32(manager + kActiveViews);
        const bool chase = views & (1u << kViewChase);
        const bool rear = views & (1u << kViewChaseRear);

        if (action == kActionEvent && event == kEventLookBack && (rear || (chase && o.rear_view))) {
            base[state + kLookBackHeld] = 1;
            if (!rear) SetView(ctx, base, manager, kViewChaseRear);
            ::kernel::Return(ctx, 0, 4);
            return;
        }

        const bool released = action == kActionUpdate && !base[state + kLookBackHeld];
        const bool leaving = action == kActionEvent && LeavesRaceView(event);
        if (rear && (released || leaving)) {
            SetView(ctx, base, manager, R32(manager + kChosenView) == kViewChase ? kViewChase : 5);
        }
    }
    __imp__sub_00168380(ctx, base);
}

X86_FUNC(sub_00137E20) {
    g_horn_start = game::g_options.horn;
    __imp__sub_00137E20(ctx, base);
    g_horn_start = false;
}

X86_FUNC(sub_001CD8D0) {
    constexpr uint32_t kVolume = 0x1C;
    if (g_horn_start) W32(ctx.edi + kVolume, std::bit_cast<uint32_t>(1.0f));
    __imp__sub_001CD8D0(ctx, base);
}

X86_FUNC(sub_0011BE50) {
    constexpr uint32_t kPhysicsCar = 0x13F4;
    constexpr uint32_t kPhysicsButtons = 0x13FC;
    constexpr uint32_t kCarLights = 0x18FF;
    constexpr uint8_t kButtonHorn = 0x08;
    constexpr uint8_t kLightHead = 0x04;

    const uint32_t physics = ctx.ecx;
    const uint32_t mode = game::g_options.headlights;
    if (mode == 0 || (mode == 1 && !(base[physics + kPhysicsButtons] & kButtonHorn))) {
        __imp__sub_0011BE50(ctx, base);
        return;
    }
    const uint32_t lights = R32(physics + kPhysicsCar) + kCarLights;
    const uint8_t saved = base[lights];
    base[lights] = saved | kLightHead;
    __imp__sub_0011BE50(ctx, base);
    base[lights] = saved;
}

X86_FUNC(sub_00059850) {
    g_speed_unit = game::g_options.speed_unit;
    RegionOverride region(g_speed_unit);
    __imp__sub_00059850(ctx, base);
}

X86_FUNC(sub_00059BD0) {
    RegionOverride region(g_speed_unit);
    __imp__sub_00059BD0(ctx, base);
}

X86_FUNC(sub_001C4EE0) {
    if (g_marker_text) ctx.edx = g_marker_text;
    __imp__sub_001C4EE0(ctx, base);
}

X86_FUNC(sub_0018F060) {
    constexpr uint32_t kFrameBytes = 0x28;
    constexpr uint32_t kTextBytes = 0x60;

    const uint32_t esp = ctx.esp;
    const uint32_t car = R32(esp + 0x10);
    const uint32_t player = R32(esp + 0x14);
    const bool score_marker = base[esp + 0x20] != 0;
    const auto& o = game::g_options;
    if ((!o.ai_names && !o.rival_distance) || score_marker || car == 0 ||
        R32(car + kCarController) == 0) {
        __imp__sub_0018F060(ctx, base);
        return;
    }

    const uint32_t text = esp - kTextBytes;
    WriteMarkerText(text, car, DistanceFromCar(player, ctx.edx));

    const uint32_t frame = text - kFrameBytes;
    for (uint32_t i = 0; i < kFrameBytes; i += 4) W32(frame + i, R32(esp + i));

    const uint32_t controller = R32(car + kCarController);
    W32(car + kCarController, 0);
    g_marker_text = text;
    ctx.esp = frame;
    __imp__sub_0018F060(ctx, base);
    ctx.esp = esp + kFrameBytes;
    g_marker_text = 0;
    W32(car + kCarController, controller);
}
