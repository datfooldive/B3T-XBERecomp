#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "common/mouse_keyboard.h"
#include "xdk/hle.h"

namespace {

constexpr uint32_t kActiveModePtr = 0x004D5370;
constexpr uint32_t kFrontendMode = 0x004D4008;
constexpr uint32_t kStringMgrPtr = 0x004D532C;
constexpr uint32_t kBackbufW = 0x004D652C;
constexpr uint32_t kBackbufH = 0x004D6530;
constexpr uint32_t kInsetLeft = 0x004D6B20;
constexpr uint32_t kInsetY = 0x004D6B28;

constexpr uint32_t kUiRenderer2DPtr = 0x00557A34;
constexpr uint32_t kUiState = 0x00557A64;
constexpr uint32_t kCurrentScreenPtr = 0x00557A70;

constexpr uint32_t kWidgetDialog = 0x00550DA0;
constexpr uint32_t kWidgetKeyboard = 0x00550E70;
constexpr uint32_t kWidgetProfileMenu = 0x00556820;
constexpr uint32_t kWidgetMenuList = 0x005509F4;
constexpr uint32_t kWidgetSubMenuList = 0x00550ACC;
constexpr uint32_t kWidgetCrashNav = 0x0054FFA0;
constexpr uint32_t kWidgetScrollList = 0x00555A88;
constexpr uint32_t kWidgetCarSelect = 0x005560F0;

constexpr uint32_t kWidgetActiveOff = 0x0A;
constexpr uint32_t kFnVkbHighlight = 0x000CF0D0;
constexpr uint32_t kFnVkbTypeChar = 0x000CFA90;

enum class MenuAction : uint8_t {
    None = 0,
    Up,
    Down,
    Left,
    Right,
    Confirm,
    Back,
};

struct Aim {
    uint32_t widget = 0;
    int target = -1;
    bool confirm = false;
    int steps_left = 0;
};

MenuAction g_pending_action = MenuAction::None;
bool g_action_consumed = false;
bool g_real_input_seen = false;
Aim g_aim{};
uint32_t g_last_screen = 0;
float g_last_ui_x = -1e9f;
float g_last_ui_y = -1e9f;

bool ValidGuestPtr(uint32_t addr) {
    return addr >= 0x00010000u && addr < 0x84000000u;
}

void PatchTitlePrompt() {
    static uint32_t patched_table = 0;
    static uint32_t guest_str = 0;

    uint32_t mgr = ::kernel::R32(kStringMgrPtr);
    if (!ValidGuestPtr(mgr)) return;
    uint32_t table = ::kernel::R32(mgr + 0x0C);
    if (!ValidGuestPtr(table) || table == patched_table) return;

    if (!guest_str) {
        static constexpr char16_t kPrompt[] = u"Press ANY key to continue";
        guest_str = mem::AllocSystem(sizeof(kPrompt));
        if (!guest_str) return;
        std::memcpy(::kernel::HostPtr(guest_str), kPrompt, sizeof(kPrompt));
    }

    ::kernel::W32(table + 0, guest_str);
    patched_table = table;
}

bool ReadRawNodeRect(uint32_t node, float& x, float& y, float& w, float& h) {
    if (!ValidGuestPtr(node)) return false;
    x = ::kernel::G<float>(node + 0x00);
    y = ::kernel::G<float>(node + 0x04);
    w = ::kernel::G<float>(node + 0x08);
    h = ::kernel::G<float>(node + 0x0C);
    float a = ::kernel::G<float>(node + 0x1C);
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(w) || !std::isfinite(h) || !std::isfinite(a)) {
        return false;
    }
    return a > 0.05f && w > 0.5f && h > 0.5f && w < 2000.0f && h < 2000.0f;
}

bool ReadNodeRect(uint32_t node, float& x, float& y, float& w, float& h) {
    if (!ReadRawNodeRect(node, x, y, w, h)) return false;
    if (w > 1200.0f || h > 600.0f) return false;
    return x + w >= 0.0f && x <= 640.0f && y + h >= 0.0f && y <= 480.0f;
}

bool PointInRect(float px, float py, float x, float y, float w, float h, float pad_x = 0.0f, float pad_y = 0.0f) {
    return px >= x - pad_x && px <= x + w + pad_x && py >= y - pad_y && py <= y + h + pad_y;
}

bool NormalizedToUi(float nx, float ny, float& ui_x, float& ui_y) {
    if (nx < 0.0f || nx > 1.0f || ny < 0.0f || ny > 1.0f) return false;
    uint32_t bb_w = ::kernel::R32(kBackbufW);
    uint32_t bb_h = ::kernel::R32(kBackbufH);
    uint32_t r2d = ::kernel::R32(kUiRenderer2DPtr);
    if (bb_w == 0 || bb_h == 0 || !ValidGuestPtr(r2d)) {
        ui_x = nx * 640.0f;
        ui_y = ny * 480.0f;
        return true;
    }
    float tx = ::kernel::G<float>(r2d + 0x20);
    float sx = ::kernel::G<float>(r2d + 0x28);
    float sy = ::kernel::G<float>(r2d + 0x2C);
    if (!(sx > 0.01f) || !(sy > 0.01f)) {
        tx = 0.0f;
        sx = ::kernel::G<float>(r2d + 0x08);
        sy = ::kernel::G<float>(r2d + 0x0C);
    }
    if (!(sx > 0.01f) || !(sy > 0.01f)) {
        ui_x = nx * 640.0f;
        ui_y = ny * 480.0f;
        return true;
    }
    float inset_l = float(int32_t(::kernel::R32(kInsetLeft)));
    float inset_y = float(int32_t(::kernel::R32(kInsetY)));
    ui_x = (nx * float(bb_w) - inset_l - tx) / sx;
    ui_y = (ny * float(bb_h) - inset_y) / sy;
    return true;
}

MenuAction HoverStepList(uint32_t widget, int current, int count, int hovered, bool moved, bool click) {
    if (moved || click) {
        if (hovered >= 0 && hovered < count) {
            if (click || g_aim.widget != widget || g_aim.target != hovered) {
                g_aim = {widget, hovered, click, count + 2};
            }
        } else if (moved && !g_aim.confirm) {
            g_aim = {};
        }
    }

    if (g_aim.widget != widget || g_aim.target < 0 || g_aim.target >= count) {
        if (g_aim.widget == widget) g_aim = {};
        return MenuAction::None;
    }

    if (current != g_aim.target) {
        if (g_aim.steps_left <= 0) {
            g_aim = {};
            return MenuAction::None;
        }
        g_aim.steps_left--;
        return (current > g_aim.target) ? MenuAction::Up : MenuAction::Down;
    }

    MenuAction act = g_aim.confirm ? MenuAction::Confirm : MenuAction::None;
    g_aim.confirm = false;
    return act;
}

MenuAction ClickStepList(uint32_t widget, int current, int count, int clicked_idx, MenuAction prev, MenuAction next) {
    if (clicked_idx >= 0 && clicked_idx < count) {
        if (clicked_idx == current) {
            g_aim = {};
            return MenuAction::Confirm;
        }
        g_aim = {widget, clicked_idx, false, count + 2};
    }

    if (g_aim.widget != widget || g_aim.target < 0 || g_aim.target >= count) {
        if (g_aim.widget == widget) g_aim = {};
        return MenuAction::None;
    }

    if (current == g_aim.target || g_aim.steps_left <= 0) {
        g_aim = {};
        return MenuAction::None;
    }

    g_aim.steps_left--;
    return (current > g_aim.target) ? prev : next;
}

bool HandleDialog(uint8_t* base, float ui_x, float ui_y, bool moved, bool click, MenuAction& out) {
    if (!base[kWidgetDialog + kWidgetActiveOff]) return false;

    uint8_t type = base[kWidgetDialog + 0x94];
    int count = (type == 8) ? 3 : int(::kernel::R16(kWidgetDialog + 0x0E));
    int sel = int(::kernel::R16(kWidgetDialog + 0x0C));
    if (count <= 0 || count > 8) return false;

    uint32_t nodes_base = (type == 8) ? (kWidgetDialog + 0x28) : (kWidgetDialog + 0x20);
    int visible = 0;
    int hovered = -1;
    for (int i = 0; i < count; i++) {
        float x, y, w, h;
        if (!ReadNodeRect(::kernel::R32(nodes_base + uint32_t(i) * 4), x, y, w, h)) continue;
        visible++;
        float pad_x = std::max(16.0f, (160.0f - w) * 0.5f);
        if (hovered < 0 && PointInRect(ui_x, ui_y, x, y, w, h, pad_x, 3.0f)) hovered = i;
    }
    if (visible == 0) return false;

    out = HoverStepList(kWidgetDialog, sel, count, hovered, moved, click);
    return true;
}

bool HandleProfileMenu(uint8_t* base, float ui_x, float ui_y, bool moved, bool click, MenuAction& out) {
    if (!base[kWidgetProfileMenu + kWidgetActiveOff] || !base[kWidgetProfileMenu + 0x90]) return false;

    int sel = int(::kernel::R16(kWidgetProfileMenu + 0x0C));
    int count = int(::kernel::R16(kWidgetProfileMenu + 0x0E));
    if (count <= 0 || count > 6) return false;

    int visible = 0;
    int hovered = -1;
    for (int i = 0; i < count; i++) {
        float x, y, w, h;
        if (!ReadNodeRect(::kernel::R32(kWidgetProfileMenu + 0x38 + uint32_t(i) * 4), x, y, w, h)) continue;
        visible++;
        float pad_x = std::max(20.0f, (180.0f - w) * 0.5f);
        if (hovered < 0 && PointInRect(ui_x, ui_y, x, y, w, h, pad_x, 3.0f)) hovered = i;
    }
    if (visible == 0) return false;

    out = HoverStepList(kWidgetProfileMenu, sel, count, hovered, moved, click);
    return true;
}

bool HandleMenuList(uint8_t* base, uint32_t widget, float ui_x, float ui_y, bool moved, bool click, MenuAction& out) {
    if (!base[widget + kWidgetActiveOff]) return false;

    uint32_t ml = ::kernel::R32(widget + 0x0C);
    if (!ValidGuestPtr(ml)) return false;

    int sel = int(::kernel::R16(ml + 0x00));
    int count = int(::kernel::R16(ml + 0x02));
    if (count <= 0 || count > 9) return false;

    int visible = 0;
    int hovered = -1;
    for (int i = 0; i < count; i++) {
        float x, y, w, h;
        if (!ReadNodeRect(::kernel::R32(widget + 0x14 + uint32_t(i) * 4), x, y, w, h)) continue;
        visible++;
        if (hovered >= 0) continue;

        float ix, iy, iw, ih;
        if (ReadNodeRect(::kernel::R32(widget + 0x38 + uint32_t(i) * 4), ix, iy, iw, ih)) {
            float x2 = std::max(x + w, ix + iw);
            float y2 = std::max(y + h, iy + ih);
            x = std::min(x, ix);
            y = std::min(y, iy);
            w = x2 - x;
            h = y2 - y;
        }
        if (PointInRect(ui_x, ui_y, x, y, std::max(w, 160.0f), h, 14.0f, 1.0f)) hovered = i;
    }
    if (visible == 0) return false;

    out = HoverStepList(widget, sel, count, hovered, moved, click);
    return true;
}

bool HandleCrashNavEventList(uint8_t* base, float ui_x, float ui_y, bool moved, bool click, MenuAction& out) {
    if (!base[kWidgetCrashNav + kWidgetActiveOff] || base[kWidgetCrashNav + 0x8E4] != 3) return false;

    uint32_t panel = ::kernel::R32(kWidgetCrashNav + 0x24C);
    if (!ValidGuestPtr(panel)) return false;
    float ptx = ::kernel::G<float>(panel + 0x00);
    float pty = ::kernel::G<float>(panel + 0x04);
    float psx = ::kernel::G<float>(panel + 0x08);
    float psy = ::kernel::G<float>(panel + 0x0C);
    if (!std::isfinite(ptx) || !std::isfinite(pty) || !(psx > 0.01f) || !(psy > 0.01f)) return false;

    int vis_sel = int(::kernel::R16(kWidgetCrashNav + 0x250));
    int vis_count = std::min(6, int(::kernel::R16(kWidgetCrashNav + 0x252)));
    if (vis_count <= 0) return false;

    auto read_panel_node = [&](uint32_t node, float& x, float& y, float& w, float& h) {
        if (!ReadRawNodeRect(node, x, y, w, h)) return false;
        x = ptx + x * psx;
        y = pty + y * psy;
        w *= psx;
        h *= psy;
        return x + w >= 0.0f && x <= 640.0f && y + h >= 0.0f && y <= 480.0f;
    };

    if (click) {
        float ax, ay, aw, ah;
        if (read_panel_node(::kernel::R32(kWidgetCrashNav + 0x220), ax, ay, aw, ah) &&
            PointInRect(ui_x, ui_y, ax, ay, aw, ah, 12.0f, 8.0f)) {
            g_aim = {};
            out = MenuAction::Up;
            return true;
        }
        if (read_panel_node(::kernel::R32(kWidgetCrashNav + 0x224), ax, ay, aw, ah) &&
            PointInRect(ui_x, ui_y, ax, ay, aw, ah, 12.0f, 8.0f)) {
            g_aim = {};
            out = MenuAction::Down;
            return true;
        }
    }

    int hovered = -1;
    for (int i = 0; i < vis_count; i++) {
        float x = 0, y = 0, w = 0, h = 0;
        bool has_label = read_panel_node(::kernel::R32(kWidgetCrashNav + 0xA4 + uint32_t(i) * 0x10), x, y, w, h);
        float ix = 0, iy = 0, iw = 0, ih = 0;
        bool has_icon = read_panel_node(::kernel::R32(kWidgetCrashNav + 0xA8 + uint32_t(i) * 0x10), ix, iy, iw, ih);
        if (!has_label && !has_icon) continue;
        if (has_label && has_icon) {
            float x2 = std::max(x + w, ix + iw);
            float y2 = std::max(y + h, iy + ih);
            x = std::min(x, ix);
            y = std::min(y, iy);
            w = x2 - x;
            h = y2 - y;
        } else if (has_icon) {
            x = ix;
            y = iy;
            w = iw;
            h = ih;
        }
        if (PointInRect(ui_x, ui_y, x, y, std::max(w, 190.0f), h, 10.0f, 3.0f)) {
            hovered = i;
            break;
        }
    }

    out = HoverStepList(kWidgetCrashNav, vis_sel, vis_count, hovered, moved, click);
    return true;
}

bool HandleCrashNavMap(uint8_t* base, float nx, float ny, bool click, MenuAction& out) {
    if (!base[kWidgetCrashNav + kWidgetActiveOff] || base[kWidgetCrashNav + 0x8E4] != 2) return false;

    uint32_t map = ::kernel::R32(kWidgetCrashNav + 0x228);
    if (!ValidGuestPtr(map)) return false;
    float tx = ::kernel::G<float>(map + 0x20);
    float ty = ::kernel::G<float>(map + 0x24);
    float sx = ::kernel::G<float>(map + 0x28);
    float sy = ::kernel::G<float>(map + 0x2C);
    if (!std::isfinite(tx) || !std::isfinite(ty) || !(sx > 0.01f) || !(sy > 0.01f)) return false;

    uint32_t bb_w = ::kernel::R32(kBackbufW);
    uint32_t bb_h = ::kernel::R32(kBackbufH);
    float scr_x = nx * float(bb_w ? bb_w : 640u) - float(int32_t(::kernel::R32(kInsetLeft)));
    float scr_y = ny * float(bb_h ? bb_h : 480u) - float(int32_t(::kernel::R32(kInsetY)));

    int cur_loc = int(::kernel::R32(kWidgetCrashNav + 0x27C));
    if (cur_loc < 0 || cur_loc >= 12) return false;

    int hit = -1;
    int max_idx = cur_loc + 1;
    for (int i = 0; i < 12; i++) {
        float x, y, w, h;
        if (!ReadRawNodeRect(::kernel::R32(kWidgetCrashNav + 0x18C + uint32_t(i) * 4), x, y, w, h)) continue;
        if (i + 1 > max_idx) max_idx = i + 1;
        if (!click || hit >= 0) continue;

        float px = tx + x * sx;
        float py = ty + y * sy;
        float pw = w * sx;
        float ph = h * sy;

        if (PointInRect(scr_x, scr_y, px, py, pw, ph, 12.0f, 12.0f)) {
            hit = i;
            continue;
        }

        float bx, by, bw, bh;
        if (ReadRawNodeRect(::kernel::R32(kWidgetCrashNav + 0x1C0 + uint32_t(i) * 4), bx, by, bw, bh) &&
            PointInRect(scr_x, scr_y, tx + bx * sx, ty + by * sy, bw * sx, bh * sy, 6.0f, 6.0f)) {
            hit = i;
            continue;
        }

        if (i == cur_loc && PointInRect(scr_x, scr_y, px + pw * 0.4f, py + ph * 0.15f, 195.0f, 62.0f, 6.0f, 6.0f)) {
            hit = i;
        }
    }

    out = ClickStepList(kWidgetCrashNav + 1, cur_loc, max_idx, hit, MenuAction::Left, MenuAction::Right);
    return true;
}

bool HandleScrollList(uint8_t* base, float ui_x, float ui_y, bool moved, bool click, MenuAction& out) {
    if (!base[kWidgetScrollList + kWidgetActiveOff]) return false;

    int count = int(::kernel::R32(kWidgetScrollList + 0x60));
    int sel = int(::kernel::R32(kWidgetScrollList + 0x64));
    if (count <= 0 || count > 12) return false;

    int visible = 0;
    int hovered = -1;
    for (int i = 0; i < count; i++) {
        float x, y, w, h;
        bool ok = ReadNodeRect(::kernel::R32(kWidgetScrollList + 0x34 + uint32_t(i) * 4), x, y, w, h) ||
                  ReadNodeRect(::kernel::R32(kWidgetScrollList + 0x68 + uint32_t(i) * 4), x, y, w, h);
        if (!ok) continue;
        visible++;
        if (hovered < 0 && PointInRect(ui_x, ui_y, x, y, std::max(w, 160.0f), h, 10.0f, 2.0f)) hovered = i;
    }
    if (visible == 0) return false;

    out = HoverStepList(kWidgetScrollList, sel, count, hovered, moved, click);
    return true;
}

bool HandleCarSelect(uint8_t* base, float ui_x, float ui_y, bool click, MenuAction& out) {
    if (!base[kWidgetCarSelect + kWidgetActiveOff]) return false;
    if (!click || ::kernel::R32(kWidgetCarSelect + 0x238) != 0) return true;

    float x, y, w, h;
    if (ReadNodeRect(::kernel::R32(kWidgetCarSelect + 0x220), x, y, w, h) &&
        PointInRect(ui_x, ui_y, x, y, w, h, 14.0f, 10.0f)) {
        out = MenuAction::Up;
        return true;
    }
    if (ReadNodeRect(::kernel::R32(kWidgetCarSelect + 0x224), x, y, w, h) &&
        PointInRect(ui_x, ui_y, x, y, w, h, 14.0f, 10.0f)) {
        out = MenuAction::Down;
        return true;
    }
    if (ReadNodeRect(::kernel::R32(kWidgetCarSelect + 0x228), x, y, w, h) &&
        PointInRect(ui_x, ui_y, x, y, w, h, 14.0f, 10.0f)) {
        out = MenuAction::Left;
        return true;
    }
    if (ReadNodeRect(::kernel::R32(kWidgetCarSelect + 0x22C), x, y, w, h) &&
        PointInRect(ui_x, ui_y, x, y, w, h, 14.0f, 10.0f)) {
        out = MenuAction::Right;
        return true;
    }

    constexpr uint32_t kSlots[] = {0x1ECu, 0x1F0u, 0x1F4u, 0x1F8u};
    float sx[4], sy[4], sw[4], sh[4];
    bool valid[4] = {};
    int center_idx = -1;
    float best_w = 0.0f;

    for (int i = 0; i < 4; i++) {
        if (!ReadNodeRect(::kernel::R32(kWidgetCarSelect + kSlots[i]), sx[i], sy[i], sw[i], sh[i])) continue;
        valid[i] = true;
        if (sw[i] > best_w) {
            best_w = sw[i];
            center_idx = i;
        }
    }
    if (center_idx < 0) return true;

    if (PointInRect(ui_x, ui_y, sx[center_idx], sy[center_idx], sw[center_idx], sh[center_idx], 6.0f, 4.0f)) {
        out = MenuAction::Confirm;
        return true;
    }

    float center_y = sy[center_idx] + sh[center_idx] * 0.5f;
    for (int i = 0; i < 4; i++) {
        if (!valid[i] || i == center_idx) continue;
        if (PointInRect(ui_x, ui_y, sx[i], sy[i], sw[i], sh[i], 6.0f, 4.0f)) {
            float mid_y = sy[i] + sh[i] * 0.5f;
            out = (mid_y < center_y) ? MenuAction::Up : MenuAction::Down;
            return true;
        }
    }
    return true;
}

void HandleVirtualKeyboard(X86Context& ctx, uint8_t* base, float ui_x, float ui_y, bool moved, bool click, MenuAction& out) {
    std::u16string typed = pc_input::TakeChars();
    if (!typed.empty()) {
        X86Context saved = ctx;
        for (char16_t ch : typed) {
            uint32_t code = 0;
            if (ch == u'\r' || ch == u'\n') code = 0x0Au;
            else if (ch == u'\b') code = 0x08u;
            else if (ch >= 0x20u && ch <= 0xFFu) code = uint32_t(ch);
            if (!code) continue;
            ctx.esi = kWidgetKeyboard;
            ::kernel::CallGuest(ctx, kFnVkbTypeChar, {code});
        }
        ctx = saved;
    }

    if (!moved && !click) return;

    uint32_t grid = ::kernel::R32(kWidgetKeyboard + 0x4C);
    if (!ValidGuestPtr(grid)) return;
    float gx = ::kernel::G<float>(grid + 0x20);
    float gy = ::kernel::G<float>(grid + 0x24);
    float gsx = ::kernel::G<float>(grid + 0x28);
    float gsy = ::kernel::G<float>(grid + 0x2C);
    if (!(gsx > 0.01f) || !(gsy > 0.01f)) return;

    float lx = (ui_x - gx) / gsx;
    float ly = (ui_y - gy) / gsy;

    int hit_row = -1;
    float y = 0.0f;
    for (int r = 0; r < 5; r++) {
        float gap = ::kernel::G<float>(kWidgetKeyboard + 0x50 + uint32_t(r) * 12);
        float h = ::kernel::G<float>(kWidgetKeyboard + 0x54 + uint32_t(r) * 12);
        y += gap;
        if (r >= 1 && ly >= y - 2.0f && ly <= y + h + 2.0f) {
            hit_row = r;
            break;
        }
        y += h;
    }
    if (hit_row < 1) return;

    int hit_col = -1;
    float x = 0.0f;
    for (int c = 0; c < 15; c++) {
        float gap = ::kernel::G<float>(kWidgetKeyboard + 0x8C + uint32_t(c) * 12);
        float w = ::kernel::G<float>(kWidgetKeyboard + 0x90 + uint32_t(c) * 12);
        x += gap;
        if (lx >= x - 2.0f && lx <= x + w + 2.0f) {
            hit_col = c;
            break;
        }
        x += w;
    }
    if (hit_col < 0) return;
    if (hit_col == 0) hit_col = 1;
    if (hit_row == 3 && hit_col >= 9 && hit_col < 12) hit_col = 9;
    if (hit_row == 4 && hit_col >= 2 && hit_col < 8) hit_col = 2;
    if (hit_row == 4 && hit_col >= 8 && hit_col < 12) hit_col = 8;

    if (!base[kWidgetKeyboard + 0x3080 + uint32_t(hit_row * 15 + hit_col)]) return;

    int cur_row = int(::kernel::R32(kWidgetKeyboard + 0x10));
    int cur_col = int(::kernel::R32(kWidgetKeyboard + 0x14));
    if (cur_row != hit_row || cur_col != hit_col) {
        X86Context saved = ctx;
        ctx.esi = kWidgetKeyboard;
        ctx.eax = 0;
        ::kernel::CallGuest(ctx, kFnVkbHighlight, {uint32_t(cur_row), uint32_t(cur_col)});
        ::kernel::W32(kWidgetKeyboard + 0x10, uint32_t(hit_row));
        ::kernel::W32(kWidgetKeyboard + 0x14, uint32_t(hit_col));
        ctx.esi = kWidgetKeyboard;
        ctx.eax = 1;
        ::kernel::CallGuest(ctx, kFnVkbHighlight, {uint32_t(hit_row), uint32_t(hit_col)});
        ctx = saved;
    }

    if (click) out = MenuAction::Confirm;
}

void UpdateMenuCursorPre(X86Context& ctx, uint8_t* base) {
    PatchTitlePrompt();

    uint32_t screen = ::kernel::R32(kCurrentScreenPtr);
    uint32_t mode = ::kernel::R32(kActiveModePtr);
    bool in_menu = (screen != 0 || mode == 0 || mode == kFrontendMode);
    bool vkb_open = in_menu && screen != 0 && ::kernel::R32(kUiState) == 5 &&
                    base[kWidgetKeyboard + kWidgetActiveOff] != 0 &&
                    base[kWidgetDialog + kWidgetActiveOff] == 0;
    pc_input::SetInMenu(in_menu);
    pc_input::SetTextEntry(vkb_open);

    g_pending_action = MenuAction::None;
    g_action_consumed = false;

    if (screen != g_last_screen) {
        g_last_screen = screen;
        g_aim = {};
    }

    if (g_real_input_seen) {
        g_real_input_seen = false;
        g_aim = {};
    }

    int wheel = pc_input::TakeWheel();
    float nx = 0.0f, ny = 0.0f;
    bool lmb_click = false, rmb_click = false;
    bool has_cursor = pc_input::Cursor(nx, ny, lmb_click, rmb_click);

    if (!in_menu || screen == 0 || ::kernel::R32(kUiState) != 5) {
        g_aim = {};
        return;
    }

    if (rmb_click) {
        g_aim = {};
        g_pending_action = MenuAction::Back;
        return;
    }

    float ui_x = 0.0f, ui_y = 0.0f;
    bool on_stage = has_cursor && NormalizedToUi(nx, ny, ui_x, ui_y);
    bool moved = on_stage && (std::fabs(ui_x - g_last_ui_x) > 0.5f || std::fabs(ui_y - g_last_ui_y) > 0.5f);
    if (on_stage) {
        g_last_ui_x = ui_x;
        g_last_ui_y = ui_y;
    }

    MenuAction action = MenuAction::None;
    bool on_crash_map = false;
    if (vkb_open) {
        HandleVirtualKeyboard(ctx, base, ui_x, ui_y, on_stage && moved, on_stage && lmb_click, action);
    } else if (on_stage || g_aim.widget != 0) {
        bool click = on_stage && lmb_click;
        if (HandleDialog(base, ui_x, ui_y, moved, click, action)) {
        } else if (HandleProfileMenu(base, ui_x, ui_y, moved, click, action)) {
        } else if (HandleMenuList(base, kWidgetMenuList, ui_x, ui_y, moved, click, action)) {
        } else if (HandleMenuList(base, kWidgetSubMenuList, ui_x, ui_y, moved, click, action)) {
        } else if (HandleCrashNavEventList(base, ui_x, ui_y, moved, click, action)) {
        } else if (HandleCrashNavMap(base, nx, ny, click, action)) {
            on_crash_map = true;
        } else if (HandleScrollList(base, ui_x, ui_y, moved, click, action)) {
        } else if (HandleCarSelect(base, ui_x, ui_y, click, action)) {
        } else if (click) {
            action = MenuAction::Confirm;
        }
    }

    if (!vkb_open && action == MenuAction::None && wheel != 0) {
        g_aim = {};
        if (on_crash_map) {
            action = (wheel > 0) ? MenuAction::Left : MenuAction::Right;
        } else {
            action = (wheel > 0) ? MenuAction::Up : MenuAction::Down;
        }
    }

    g_pending_action = action;
}

void UpdateMenuCursorPost() {
    if (g_pending_action != MenuAction::None && !g_action_consumed) {
        switch (g_pending_action) {
            case MenuAction::Confirm: pc_input::TapConfirm(); break;
            case MenuAction::Back: pc_input::TapBack(); break;
            case MenuAction::Up: pc_input::TapUp(); break;
            case MenuAction::Down: pc_input::TapDown(); break;
            default: break;
        }
    }
    g_pending_action = MenuAction::None;
    g_action_consumed = false;
}

bool ConsumeAction(MenuAction want) {
    if (g_pending_action == want && !g_action_consumed) {
        g_action_consumed = true;
        return true;
    }
    return false;
}

}

X86_EXTERN_FUNC(__imp__sub_000636D0);
X86_FUNC(sub_000636D0) {
    UpdateMenuCursorPre(ctx, base);
    __imp__sub_000636D0(ctx, base);
    UpdateMenuCursorPost();
}

X86_EXTERN_FUNC(__imp__sub_00017790);
X86_FUNC(sub_00017790) {
    uint32_t pad_mgr = ctx.esi;
    __imp__sub_00017790(ctx, base);
    if ((ctx.eax & 0xFFu) != 0) {
        g_real_input_seen = true;
        return;
    }
    if (ConsumeAction(MenuAction::Confirm)) {
        if (ValidGuestPtr(pad_mgr)) base[pad_mgr + 0xB38] = 0;
        ctx.eax = (ctx.eax & ~0xFFu) | 1u;
    }
}

X86_EXTERN_FUNC(__imp__sub_000177D0);
X86_FUNC(sub_000177D0) {
    uint32_t pad_mgr = ctx.esi;
    __imp__sub_000177D0(ctx, base);
    if ((ctx.eax & 0xFFu) != 0) {
        g_real_input_seen = true;
        return;
    }
    if (ConsumeAction(MenuAction::Confirm)) {
        if (ValidGuestPtr(pad_mgr)) base[pad_mgr + 0xB38] = 0;
        ctx.eax = (ctx.eax & ~0xFFu) | 1u;
    }
}

X86_EXTERN_FUNC(__imp__sub_00017810);
X86_FUNC(sub_00017810) {
    __imp__sub_00017810(ctx, base);
    if ((ctx.eax & 0xFFu) != 0) {
        g_real_input_seen = true;
        return;
    }
    if (ConsumeAction(MenuAction::Back)) {
        ctx.eax = (ctx.eax & ~0xFFu) | 1u;
    }
}

X86_EXTERN_FUNC(__imp__sub_00017850);
X86_FUNC(sub_00017850) {
    __imp__sub_00017850(ctx, base);
    if ((ctx.eax & 0xFFu) != 0) {
        g_real_input_seen = true;
        return;
    }
    if (ConsumeAction(MenuAction::Up)) {
        ctx.eax = (ctx.eax & ~0xFFu) | 1u;
    }
}

X86_EXTERN_FUNC(__imp__sub_00017890);
X86_FUNC(sub_00017890) {
    __imp__sub_00017890(ctx, base);
    if ((ctx.eax & 0xFFu) != 0) {
        g_real_input_seen = true;
        return;
    }
    if (ConsumeAction(MenuAction::Down)) {
        ctx.eax = (ctx.eax & ~0xFFu) | 1u;
    }
}

X86_EXTERN_FUNC(__imp__sub_000178D0);
X86_FUNC(sub_000178D0) {
    __imp__sub_000178D0(ctx, base);
    if ((ctx.eax & 0xFFu) != 0) {
        g_real_input_seen = true;
        return;
    }
    if (ConsumeAction(MenuAction::Left)) {
        ctx.eax = (ctx.eax & ~0xFFu) | 1u;
    }
}

X86_EXTERN_FUNC(__imp__sub_00017910);
X86_FUNC(sub_00017910) {
    __imp__sub_00017910(ctx, base);
    if ((ctx.eax & 0xFFu) != 0) {
        g_real_input_seen = true;
        return;
    }
    if (ConsumeAction(MenuAction::Right)) {
        ctx.eax = (ctx.eax & ~0xFFu) | 1u;
    }
}
