#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "common/aspect.h"
#include "xdk/hle.h"

namespace {

constexpr uint32_t kRenderMgr = 0x004D6170;
constexpr uint32_t kWidescreenFlag = kRenderMgr + 0x0D;
constexpr uint32_t kVertSplitFlag = kRenderMgr + 0x0F;
constexpr uint32_t kViewCount = kRenderMgr + 0x50;
constexpr uint32_t kCam0 = kRenderMgr + 0x90;
constexpr uint32_t kCam1 = kRenderMgr + 0x130;
constexpr uint32_t kCamStride = 0xA0;
constexpr uint32_t kCamViewWidth = 0x70;
constexpr uint32_t kCamAspect = 0x74;

constexpr uint32_t kBackbufW = 0x004D652C;
constexpr uint32_t kUsableH = 0x004D6B1C;
constexpr uint32_t kInsetLeft = 0x004D6B20;
constexpr uint32_t kInsetRight = 0x004D6B24;
constexpr uint32_t kInsetY = 0x004D6B28;

constexpr uint32_t kFrontendUiMgr = 0x00557A20;
constexpr uint32_t kHudP1Mgr = 0x0054F914;
constexpr uint32_t kHudP2Mgr = 0x0054F984;
constexpr uint32_t kEaTraxMgr = 0x0045BAD0;
constexpr uint32_t kWidgetCrashNav = 0x0054FFA0;
constexpr float kLoadingPhotoHeight = 384.0f;
constexpr float kLoadingPhotoSquish = 1.2f;  // the game's own photos are this much too wide

constexpr uint32_t kCbBoostFlame = 0x0004AE40;
constexpr uint32_t kCbBoostBar = 0x0004B4D0;
constexpr uint32_t kCbHeaderBanner = 0x000C7FF0;
constexpr uint32_t kCbChromeGradTop = 0x000F9650;
constexpr uint32_t kCbChromeGradBot = 0x000F96A0;
constexpr uint32_t kCbChromeBanner = 0x000F9CE0;
constexpr uint32_t kCbChromeFrame = 0x000FA5F0;
constexpr uint32_t kCbChromeArc = 0x000FA840;
constexpr uint32_t kCbChromePanel = 0x000FAE00;
constexpr uint32_t kCbChromeBorder = 0x000FB900;
constexpr uint32_t kCbAnimMesh = 0x001C0790;
constexpr uint32_t kCbSolidQuad = 0x001C1930;
constexpr uint32_t kCbTexQuad = 0x001C1A60;
constexpr uint32_t kLineScale = 0x28;
constexpr uint32_t kLineGapStart = 0x30;
constexpr float kParkStart = -2.0f;
constexpr float kParkRamp = 10.0f;

uint32_t g_draw_mgr = 0;
uint32_t g_draw_start = 0;
uint32_t g_draw_count = 0;
uint32_t g_draw_root = 0;
uint32_t g_crash_map_node = 0;
float g_usable_w = 640.0f;
bool g_countdown = false;

bool ValidGuestPtr(uint32_t addr) {
    return addr >= 0x00010000u && addr < 0x84000000u;
}

bool IsRaceHudMgr(uint32_t mgr) {
    return mgr == kHudP1Mgr || mgr == kHudP2Mgr;
}

bool IsVertSplitHud(uint8_t* base, uint32_t mgr) {
    return IsRaceHudMgr(mgr) && ::kernel::R32(kViewCount) == 2 && base[kVertSplitFlag] != 0;
}

bool IsBoostHudCb(uint32_t cb) {
    return cb == kCbBoostFlame || cb == kCbBoostBar;
}

bool IsWidenableChrome(uint32_t cb) {
    return cb == kCbSolidQuad || cb == kCbTexQuad || cb == kCbAnimMesh ||
           cb == kCbHeaderBanner || cb == kCbChromeGradTop || cb == kCbChromeGradBot ||
           cb == kCbChromeBanner || cb == kCbChromeFrame || cb == kCbChromeArc ||
           cb == kCbChromePanel || cb == kCbChromeBorder;
}

void ApplyCameraAspect(uint8_t* base, uint32_t cam, bool split) {
    float a = game::Aspect();
    base[kWidescreenFlag] = game::Wide() ? 1 : 0;
    if (!split) {
        ::kernel::G<float>(cam + kCamAspect) = a;
        ::kernel::G<float>(cam + kCamViewWidth) = a * 0.75f;
        return;
    }
    bool vert = base[kVertSplitFlag] != 0;
    ::kernel::G<float>(cam + kCamAspect) = vert ? (a * 0.5f) : (a * 2.0f);
    ::kernel::G<float>(cam + kCamViewWidth) = (vert ? 0.55f : 1.35f) * (a * 0.75f);
}

// how far past the edge of the 4:3 screen an element sits, as the share of the side margin it must move out by
float ParkedShare(float outside) {
    return std::clamp((outside + kParkStart) / kParkRamp, 0.0f, 1.0f);
}

// the selection line scales its end caps and the gap around the selected text by its width times this factor
void KeepLineGap(uint32_t spr, float left, float width, float new_left, float new_width) {
    const float scale = width * ::kernel::G<float>(spr + kLineScale);
    if (!(scale > 1e-4f)) return;
    ::kernel::G<float>(spr + kLineScale) = scale / new_width;
    ::kernel::G<float>(spr + kLineGapStart) += (left - new_left) / scale;
}

void ShiftSubtreeX(uint32_t node, float dx, int depth = 0) {
    if (!ValidGuestPtr(node) || depth > 16) return;
    ::kernel::G<float>(node + 0x20) += dx;
    uint32_t entry = ::kernel::R32(node + 0x44);
    for (int guard = 0; ValidGuestPtr(entry) && guard < 256; guard++) {
        ShiftSubtreeX(entry + 8, dx, depth + 1);
        entry = ::kernel::R32(entry);
    }
}

void UnnarrowSubtreeX(uint32_t node, float half_spare, float inv_narrow, int depth = 0) {
    if (!ValidGuestPtr(node) || depth > 16) return;
    ::kernel::G<float>(node + 0x20) = (::kernel::G<float>(node + 0x20) - half_spare) * inv_narrow;
    ::kernel::G<float>(node + 0x28) *= inv_narrow;
    uint32_t entry = ::kernel::R32(node + 0x44);
    for (int guard = 0; ValidGuestPtr(entry) && guard < 256; guard++) {
        UnnarrowSubtreeX(entry + 8, half_spare, inv_narrow, depth + 1);
        entry = ::kernel::R32(entry);
    }
}

bool IsDescendantOf(uint32_t node, uint32_t ancestor) {
    if (!ValidGuestPtr(ancestor)) return false;
    for (int depth = 0; ValidGuestPtr(node) && depth < 16; depth++) {
        if (node == ancestor) return true;
        node = ::kernel::R32(node + 0x48);
    }
    return false;
}

uint32_t TopChildOf(uint32_t node, uint32_t root) {
    if (!ValidGuestPtr(node) || node == root) return root;
    uint32_t cur = node;
    for (int depth = 0; depth < 16; depth++) {
        uint32_t parent = ::kernel::R32(cur + 0x48);
        if (!ValidGuestPtr(parent) || parent == root) return cur;
        cur = parent;
    }
    return root;
}

void AnchorHudGroups(uint32_t mgr, uint32_t root, uint32_t start, uint32_t count, float usable_w, float narrow) {
    uint32_t layers = ::kernel::R32(mgr + 0x2C);
    if (!ValidGuestPtr(layers) || count == 0 || count > 64) return;

    float half_spare = 0.5f * usable_w * (1.0f - narrow);
    float inv_narrow = 1.0f / narrow;

    struct GroupBounds {
        uint32_t node;
        float min_ox;
        float max_ox;
        bool force_left;
    };
    static std::vector<GroupBounds> groups;
    groups.clear();

    for (uint32_t i = 0; i < count; i++) {
        uint32_t layer = layers + (start + i) * 0x10u;
        if (::kernel::G<uint8_t>(layer) & 1u) continue;
        uint32_t spr = ::kernel::R32(layer + 8);
        for (int guard = 0; ValidGuestPtr(spr) && guard < 512; guard++, spr = ::kernel::R32(spr)) {
            uint32_t parent = ::kernel::R32(spr + 0x40);
            if (!ValidGuestPtr(parent) || parent == root) continue;
            uint32_t top = TopChildOf(parent, root);
            if (!ValidGuestPtr(top) || top == root) continue;

            float psx = ::kernel::G<float>(parent + 0x28);
            float ptx = ::kernel::G<float>(parent + 0x20);
            float x0 = ::kernel::G<float>(spr + 0x08) * psx + ptx;
            float x1 = x0 + ::kernel::G<float>(spr + 0x10) * psx;
            if (!std::isfinite(x0) || !std::isfinite(x1)) continue;
            if (x0 > x1) std::swap(x0, x1);

            float ox0 = (x0 - half_spare) * inv_narrow;
            float ox1 = (x1 - half_spare) * inv_narrow;
            bool is_boost = IsBoostHudCb(::kernel::R32(spr + 0x44));

            bool found = false;
            for (auto& g : groups) {
                if (g.node == top) {
                    g.min_ox = std::min(g.min_ox, ox0);
                    g.max_ox = std::max(g.max_ox, ox1);
                    if (is_boost) g.force_left = true;
                    found = true;
                    break;
                }
            }
            if (!found) groups.push_back({top, ox0, ox1, is_boost});
        }
    }

    for (const auto& g : groups) {
        if (g.force_left) {
            ShiftSubtreeX(g.node, -half_spare);
            continue;
        }
        if (g.min_ox <= 16.0f && g.max_ox >= usable_w - 16.0f) continue;
        if (g.max_ox < usable_w * 0.55f && g.min_ox < usable_w * 0.25f) {
            ShiftSubtreeX(g.node, -half_spare);
        } else if (g.min_ox > usable_w * 0.45f && g.max_ox > usable_w * 0.75f) {
            ShiftSubtreeX(g.node, half_spare);
        }
    }
}

}

X86_EXTERN_FUNC(__imp__sub_0003D690);
X86_FUNC(sub_0003D690) {
    __imp__sub_0003D690(ctx, base);
    ::kernel::W32(kInsetY, 0);
    ::kernel::W32(kUsableH, 480);
}

X86_EXTERN_FUNC(__imp__sub_0003D9E0);
X86_FUNC(sub_0003D9E0) {
    ::kernel::W32(kInsetY, 0);
    ::kernel::W32(kUsableH, 480);
    __imp__sub_0003D9E0(ctx, base);
}

X86_EXTERN_FUNC(__imp__sub_0002F380);
X86_FUNC(sub_0002F380) {
    uint32_t mgr = ctx.edi;
    uint32_t slot = ::kernel::R32(ctx.esp + 4);
    __imp__sub_0002F380(ctx, base);
    if (mgr == kRenderMgr && slot < 4) {
        ApplyCameraAspect(base, kCam0 + slot * kCamStride, false);
    }
}

X86_EXTERN_FUNC(__imp__sub_0002F480);
X86_FUNC(sub_0002F480) {
    uint32_t mgr = ctx.esi;
    __imp__sub_0002F480(ctx, base);
    if (mgr == kRenderMgr) {
        ApplyCameraAspect(base, kCam0, true);
        ApplyCameraAspect(base, kCam1, true);
    }
}

X86_EXTERN_FUNC(__imp__sub_001C8A60);
X86_FUNC(sub_001C8A60) {
    uint32_t cam = ctx.edi;
    if (cam == kCam0 || cam == kCam1) {
        bool split = ::kernel::R32(kViewCount) == 2;
        ApplyCameraAspect(base, cam, split);
    }
    __imp__sub_001C8A60(ctx, base);
}

X86_EXTERN_FUNC(__imp__sub_001C67D0);
X86_FUNC(sub_001C67D0) {
    uint32_t prev_mgr = g_draw_mgr;
    uint32_t prev_start = g_draw_start;
    uint32_t prev_count = g_draw_count;
    uint32_t prev_root = g_draw_root;
    uint32_t prev_map = g_crash_map_node;

    g_draw_mgr = ctx.ecx;
    g_draw_start = ctx.eax;
    g_draw_count = ::kernel::R32(ctx.esp + 4);
    g_draw_root = ValidGuestPtr(g_draw_mgr) ? ::kernel::R32(g_draw_mgr + 0x14) : 0;
    g_crash_map_node = (g_draw_mgr == kFrontendUiMgr && base[kWidgetCrashNav + 0x0A] != 0)
                           ? ::kernel::R32(kWidgetCrashNav + 0x228)
                           : 0;

    __imp__sub_001C67D0(ctx, base);

    g_draw_mgr = prev_mgr;
    g_draw_start = prev_start;
    g_draw_count = prev_count;
    g_draw_root = prev_root;
    g_crash_map_node = prev_map;
}

X86_EXTERN_FUNC(__imp__sub_001C17A0);
X86_FUNC(sub_001C17A0) {
    float narrow = game::Narrow();
    uint32_t mgr = ctx.edi;
    if (narrow >= 0.999f || IsVertSplitHud(base, mgr)) {
        __imp__sub_001C17A0(ctx, base);
        return;
    }

    uint32_t root = ValidGuestPtr(mgr) ? ::kernel::R32(mgr + 0x14) : 0;
    if (!ValidGuestPtr(root)) {
        __imp__sub_001C17A0(ctx, base);
        return;
    }

    int32_t usable_w_i = int32_t(::kernel::R32(kBackbufW)) - int32_t(::kernel::R32(kInsetLeft)) -
                         int32_t(::kernel::R32(kInsetRight));
    if (usable_w_i <= 0) usable_w_i = 640;
    float usable_w = float(usable_w_i);
    g_usable_w = usable_w;

    float half_spare = 0.5f * usable_w * (1.0f - narrow);
    float orig_tx = ::kernel::G<float>(root + 0x00);
    float orig_sx = ::kernel::G<float>(root + 0x08);
    ::kernel::G<float>(root + 0x08) = orig_sx * narrow;
    ::kernel::G<float>(root + 0x00) = (mgr == kEaTraxMgr) ? (orig_tx * narrow) : (orig_tx * narrow + half_spare);
    __imp__sub_001C17A0(ctx, base);
    ::kernel::G<float>(root + 0x00) = orig_tx;
    ::kernel::G<float>(root + 0x08) = orig_sx;

    if (IsRaceHudMgr(mgr) && mgr == g_draw_mgr) {
        AnchorHudGroups(mgr, root, g_draw_start, g_draw_count, usable_w, narrow);
    } else if (mgr == kFrontendUiMgr && ValidGuestPtr(g_crash_map_node)) {
        UnnarrowSubtreeX(g_crash_map_node, half_spare, 1.0f / narrow);
    }
}

X86_EXTERN_FUNC(__imp__sub_001C6500);
X86_FUNC(sub_001C6500) {
    float narrow = game::Narrow();
    if (narrow >= 0.999f || !ValidGuestPtr(g_draw_mgr) || IsVertSplitHud(base, g_draw_mgr)) {
        __imp__sub_001C6500(ctx, base);
        return;
    }

    uint32_t layer = ctx.eax;
    if (!ValidGuestPtr(layer)) {
        __imp__sub_001C6500(ctx, base);
        return;
    }

    float usable_w = g_usable_w;
    float half_spare = 0.5f * usable_w * (1.0f - narrow);
    float inv_narrow = 1.0f / narrow;
    bool is_hud = IsRaceHudMgr(g_draw_mgr);
    bool is_fe = (g_draw_mgr == kFrontendUiMgr);

    struct SavedSprite {
        uint32_t spr;
        float lx;
        float lw;
        float line_scale;
        float gap_start;
    };
    static std::vector<SavedSprite> saved;
    saved.clear();

    uint32_t spr = ::kernel::R32(layer + 8);
    for (int guard = 0; ValidGuestPtr(spr) && guard < 512; guard++, spr = ::kernel::R32(spr)) {
        uint32_t parent = ::kernel::R32(spr + 0x40);
        if (!ValidGuestPtr(parent)) continue;

        float psx = ::kernel::G<float>(parent + 0x28);
        if (!(std::fabs(psx) > 1e-4f)) continue;
        float ptx = ::kernel::G<float>(parent + 0x20);
        float lx = ::kernel::G<float>(spr + 0x08);
        float lw = ::kernel::G<float>(spr + 0x10);
        float x0 = lx * psx + ptx;
        float w = lw * psx;
        if (!std::isfinite(x0) || !std::isfinite(w)) continue;
        const bool on_map = is_fe && ValidGuestPtr(g_crash_map_node) && IsDescendantOf(parent, g_crash_map_node);
        float parked = 0.0f;
        if (is_fe && !on_map) {
            const float from = (std::min(x0, x0 + w) - half_spare) * inv_narrow;
            const float to = (std::max(x0, x0 + w) - half_spare) * inv_narrow;
            parked = half_spare * ParkedShare(from - usable_w);
            if (parked == 0.0f && std::fabs(w) > 0.5f) parked = -half_spare * ParkedShare(-to);
        }
        if (std::fabs(w) <= 0.5f) {
            if (parked != 0.0f) {
                saved.push_back({spr, lx, lw, ::kernel::G<float>(spr + kLineScale), ::kernel::G<float>(spr + kLineGapStart)});
                ::kernel::G<float>(spr + 0x08) = (x0 + parked - ptx) / psx;
            }
            continue;
        }
        float x1 = x0 + w;

        uint32_t cb = ::kernel::R32(spr + 0x44);

        if (is_hud) {
            float left = std::min(x0, x1);
            float right = std::max(x0, x1);
            float ox0 = (left - half_spare) * inv_narrow;
            float ox1 = (right - half_spare) * inv_narrow;
            float new_left = left;
            float new_right = right;
            if (IsWidenableChrome(cb) && ox0 <= 16.0f && ox1 >= usable_w - 16.0f) {
                new_left = ox0;
                new_right = ox1;
            } else if (parent != g_draw_root) {
                continue;
            } else if (IsBoostHudCb(cb)) {
                new_left -= half_spare;
                new_right -= half_spare;
            } else if (ox1 < usable_w * 0.55f && ox0 < usable_w * 0.25f) {
                new_left -= half_spare;
                new_right -= half_spare;
            } else if (ox0 > usable_w * 0.45f && ox1 > usable_w * 0.75f) {
                new_left += half_spare;
                new_right += half_spare;
            } else {
                continue;
            }
            float new_x0 = (w >= 0.0f) ? new_left : new_right;
            float new_w = (w >= 0.0f) ? (new_right - new_left) : (new_left - new_right);
            saved.push_back({spr, lx, lw, ::kernel::G<float>(spr + kLineScale), ::kernel::G<float>(spr + kLineGapStart)});
            ::kernel::G<float>(spr + 0x08) = (new_x0 - ptx) / psx;
            ::kernel::G<float>(spr + 0x10) = new_w / psx;
            if (cb == kCbChromeBorder && w > 0.0f && new_w > w + 0.5f) KeepLineGap(spr, left, w, new_left, new_w);
        } else if (is_fe && !on_map) {
            float left = std::min(x0, x1);
            float right = std::max(x0, x1);
            float ox0 = (left - half_spare) * inv_narrow;
            float ox1 = (right - half_spare) * inv_narrow;
            float new_left = left;
            float new_right = right;
            const bool loading_photo = cb == kCbTexQuad && ox1 - ox0 >= usable_w - 16.0f &&
                                       std::fabs(::kernel::G<float>(spr + 0x14) - kLoadingPhotoHeight) < 1.0f;
            const bool widen = IsWidenableChrome(cb) && !loading_photo;
            const bool to_left = widen && ox0 <= 16.0f;
            const bool to_right = widen && ox1 >= usable_w - 16.0f;
            if (!to_left && !to_right && !loading_photo && parked == 0.0f) continue;
            if (loading_photo) {
                const float trim = 0.5f * (right - left) * (1.0f - 1.0f / kLoadingPhotoSquish);
                new_left += trim;
                new_right -= trim;
            }
            if (to_left) new_left = ox0;
            if (to_right) new_right = ox1;
            new_left += parked;
            new_right += parked;
            float new_x0 = (w >= 0.0f) ? new_left : new_right;
            float new_w = (w >= 0.0f) ? (new_right - new_left) : (new_left - new_right);
            saved.push_back({spr, lx, lw, ::kernel::G<float>(spr + kLineScale), ::kernel::G<float>(spr + kLineGapStart)});
            ::kernel::G<float>(spr + 0x08) = (new_x0 - ptx) / psx;
            ::kernel::G<float>(spr + 0x10) = new_w / psx;
            if (cb == kCbChromeBorder && w > 0.0f && new_w > w + 0.5f) KeepLineGap(spr, left + parked, w, new_left, new_w);
        }
    }

    __imp__sub_001C6500(ctx, base);

    for (const auto& s : saved) {
        ::kernel::G<float>(s.spr + 0x08) = s.lx;
        ::kernel::G<float>(s.spr + 0x10) = s.lw;
        ::kernel::G<float>(s.spr + kLineScale) = s.line_scale;
        ::kernel::G<float>(s.spr + kLineGapStart) = s.gap_start;
    }
}

X86_EXTERN_FUNC(__imp__sub_0001A1E0);
X86_FUNC(sub_0001A1E0) {
    g_countdown = true;
    __imp__sub_0001A1E0(ctx, base);
    g_countdown = false;
}

// "Get Ready!" and "GO" are drawn outside the UI managers, so their text box is narrowed here, around its middle
X86_EXTERN_FUNC(__imp__sub_0005AC20);
X86_FUNC(sub_0005AC20) {
    if (g_countdown) {
        const uint32_t box = ::kernel::R32(ctx.esp + 4);
        const float narrow = game::Narrow();
        const float width = ::kernel::G<float>(box + 0x08);
        ::kernel::G<float>(box + 0x00) += 0.5f * width * (1.0f - narrow);
        ::kernel::G<float>(box + 0x08) = width * narrow;
    }
    __imp__sub_0005AC20(ctx, base);
}
