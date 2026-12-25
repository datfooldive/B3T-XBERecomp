#include "common/mouse_keyboard.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <utility>

#include "app/app.h"
#include "common/aspect.h"
#include "core/input.h"
#include "kernel/kernel.h"

namespace pc_input {

namespace {

constexpr intptr_t kKeyWasDown = 1 << 30;
constexpr uint64_t kTapMs = 80;

constexpr uint32_t kActiveModePtr = 0x004D5370;
constexpr uint32_t kFrontendMode = 0x004D4008;
constexpr uint32_t kCurrentScreenPtr = 0x00557A70;
constexpr uint32_t kTitleScreenObj = 0x0055C574;

constexpr uint16_t kDpadUp = 0x0001;
constexpr uint16_t kDpadDown = 0x0002;
constexpr uint16_t kDpadLeft = 0x0004;
constexpr uint16_t kDpadRight = 0x0008;
constexpr uint16_t kStart = 0x0010;
constexpr uint16_t kBack = 0x0020;
constexpr uint16_t kLeftThumb = 0x0040;

enum { kA = 0, kB = 1, kX = 2, kY = 3, kBlack = 4, kWhite = 5, kLT = 6, kRT = 7 };

std::atomic<bool> g_menu_open{false};
std::atomic<bool> g_in_menu{true};
std::atomic<bool> g_text_entry{false};
std::atomic<bool> g_keyboard_active{true};
std::atomic<bool> g_keys[256] = {};

std::mutex g_chars_lock;
std::u16string g_chars;
constexpr size_t kMaxChars = 64;

std::atomic<bool> g_lmb_clicked{false};
std::atomic<bool> g_rmb_clicked{false};
std::atomic<int> g_wheel_notches{0};

std::atomic<uint64_t> g_confirm_until{0};
std::atomic<uint64_t> g_back_until{0};
std::atomic<uint64_t> g_up_until{0};
std::atomic<uint64_t> g_down_until{0};
std::atomic<uint64_t> g_race_wheel_until{0};

uint64_t NowMs() {
    auto t = std::chrono::steady_clock::now().time_since_epoch();
    return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(t).count()) + 1;
}

void RefreshCursor() {
    HWND hwnd = static_cast<HWND>(app::Window());
    if (hwnd) PostMessageW(hwnd, WM_SETCURSOR, WPARAM(hwnd), MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
}

void SetKeyboardActive(bool active) {
    if (g_keyboard_active.exchange(active, std::memory_order_relaxed) != active) {
        RefreshCursor();
    }
}

void ClearInputState() {
    for (auto& k : g_keys) k.store(false, std::memory_order_relaxed);
    g_lmb_clicked.store(false, std::memory_order_relaxed);
    g_rmb_clicked.store(false, std::memory_order_relaxed);
    g_wheel_notches.store(0, std::memory_order_relaxed);
    g_confirm_until.store(0, std::memory_order_relaxed);
    g_back_until.store(0, std::memory_order_relaxed);
    g_up_until.store(0, std::memory_order_relaxed);
    g_down_until.store(0, std::memory_order_relaxed);
    g_race_wheel_until.store(0, std::memory_order_relaxed);
}

bool IsMenuActive() {
    if (!kernel::g_base) return true;
    uint32_t mode = kernel::R32(kActiveModePtr);
    uint32_t screen = kernel::R32(kCurrentScreenPtr);
    return screen != 0 || mode == 0 || mode == kFrontendMode;
}

bool IsTitleScreen() {
    if (!kernel::g_base) return false;
    return kernel::R32(kCurrentScreenPtr) == kTitleScreenObj;
}

bool IsAnyContinueKey(uintptr_t vk) {
    if (vk == VK_F10 || vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU ||
        vk == VK_LWIN || vk == VK_RWIN || vk == VK_SNAPSHOT || vk == VK_CAPITAL ||
        vk == VK_NUMLOCK || vk == VK_SCROLL) {
        return false;
    }
    return vk != 0 && vk < 256;
}

bool KeyDown(int vk, bool focused) {
    if (g_keys[vk & 0xFF].load(std::memory_order_relaxed)) return true;
    return focused && (GetAsyncKeyState(vk) & 0x8000) != 0;
}

bool MouseButtonDown(int vk, bool focused) {
    if (!focused) return false;
    if (g_keys[vk & 0xFF].load(std::memory_order_relaxed)) return true;
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

bool CursorInClient(HWND hwnd) {
    POINT pt{};
    if (!GetCursorPos(&pt)) return false;
    ScreenToClient(hwnd, &pt);
    RECT rc{};
    if (!GetClientRect(hwnd, &rc)) return false;
    return pt.x >= rc.left && pt.x < rc.right && pt.y >= rc.top && pt.y < rc.bottom;
}

bool PadHasRealInput(const input::Pad& p) {
    if (p.buttons != 0) return true;
    for (uint8_t a : p.analog) {
        if (a > 0x20) return true;
    }
    constexpr int16_t kDead = 16000;
    return p.lx > kDead || p.lx < -kDead || p.ly > kDead || p.ly < -kDead ||
           p.rx > kDead || p.rx < -kDead || p.ry > kDead || p.ry < -kDead;
}

void ToggleFullscreen() {
    app::Settings& s = app::Get();
    if (s.display_mode == app::DisplayMode::Windowed)
        s.display_mode = app::DisplayMode::Borderless;
    else
        s.display_mode = app::DisplayMode::Windowed;
    app::Save();
    app::ApplyDisplay();
}

}

bool MenuOpen() { return g_menu_open.load(std::memory_order_relaxed); }

void SetMenuOpen(bool open) {
    if (g_menu_open.exchange(open, std::memory_order_relaxed) != open) {
        if (open) ClearInputState();
        RefreshCursor();
    }
}

void SetInMenu(bool in_menu) {
    if (g_in_menu.exchange(in_menu, std::memory_order_relaxed) != in_menu) {
        g_lmb_clicked.store(false, std::memory_order_relaxed);
        g_rmb_clicked.store(false, std::memory_order_relaxed);
        g_wheel_notches.store(0, std::memory_order_relaxed);
        RefreshCursor();
    }
}

void SetTextEntry(bool on) {
    if (g_text_entry.exchange(on, std::memory_order_relaxed) == on) return;
    std::lock_guard lock(g_chars_lock);
    g_chars.clear();
}

std::u16string TakeChars() {
    std::lock_guard lock(g_chars_lock);
    return std::exchange(g_chars, {});
}

bool KeyboardActive() { return g_keyboard_active.load(std::memory_order_relaxed); }

bool Cursor(float& nx, float& ny, bool& lmb_click, bool& rmb_click) {
    lmb_click = g_lmb_clicked.exchange(false, std::memory_order_relaxed);
    rmb_click = g_rmb_clicked.exchange(false, std::memory_order_relaxed);

    if (g_menu_open.load(std::memory_order_relaxed) || !g_in_menu.load(std::memory_order_relaxed)) {
        lmb_click = rmb_click = false;
        return false;
    }

    HWND hwnd = static_cast<HWND>(app::Window());
    if (!hwnd || GetForegroundWindow() != hwnd) {
        lmb_click = rmb_click = false;
        return false;
    }

    if (!g_keyboard_active.load(std::memory_order_relaxed) && !lmb_click && !rmb_click) return false;

    POINT pt{};
    RECT rc{};
    if (!GetCursorPos(&pt) || !ScreenToClient(hwnd, &pt) || !GetClientRect(hwnd, &rc)) return false;
    if (rc.right <= 0 || rc.bottom <= 0) return false;

    float aspect = app::FrameAspect();
    if (!(aspect > 0.0f)) aspect = 4.0f / 3.0f;
    float w = float(rc.right);
    float h = float(rc.bottom);
    float vw = std::min(w, h * aspect);
    float vh = vw / aspect;
    nx = (float(pt.x) - (w - vw) * 0.5f) / vw;
    ny = (float(pt.y) - (h - vh) * 0.5f) / vh;
    return true;
}

int TakeWheel() { return g_wheel_notches.exchange(0, std::memory_order_relaxed); }

void TapConfirm() { g_confirm_until.store(NowMs() + kTapMs, std::memory_order_relaxed); }
void TapBack() { g_back_until.store(NowMs() + kTapMs, std::memory_order_relaxed); }
void TapUp() { g_up_until.store(NowMs() + kTapMs, std::memory_order_relaxed); }
void TapDown() { g_down_until.store(NowMs() + kTapMs, std::memory_order_relaxed); }

bool OnMessage(void* hwnd_ptr, uint32_t msg, uintptr_t wp, intptr_t lp, intptr_t* result) {
    HWND hwnd = static_cast<HWND>(hwnd_ptr);
    switch (msg) {
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN: {
            bool repeat = (lp & kKeyWasDown) != 0;
            if (!repeat && wp == VK_F10) {
                SetMenuOpen(!g_menu_open.load(std::memory_order_relaxed));
                if (result) *result = 0;
                return true;
            }
            if (!repeat && msg == WM_SYSKEYDOWN && wp == VK_RETURN && (lp & (1 << 29))) {
                ToggleFullscreen();
                if (result) *result = 0;
                return true;
            }
            if (g_menu_open.load(std::memory_order_relaxed)) {
                break;
            }
            if (wp < 256) g_keys[wp].store(true, std::memory_order_relaxed);
            if (!repeat && !g_menu_open.load(std::memory_order_relaxed) &&
                IsTitleScreen() && IsAnyContinueKey(wp)) {
                TapConfirm();
            }
            SetKeyboardActive(true);
            break;
        }
        case WM_CHAR:
            if (g_text_entry.load(std::memory_order_relaxed) && !g_menu_open.load(std::memory_order_relaxed) &&
                wp <= 0xFFFFu) {
                std::lock_guard lock(g_chars_lock);
                if (g_chars.size() < kMaxChars) g_chars += char16_t(wp);
                SetKeyboardActive(true);
                if (result) *result = 0;
                return true;
            }
            break;

        case WM_KEYUP:
        case WM_SYSKEYUP:
            if (wp < 256) g_keys[wp].store(false, std::memory_order_relaxed);
            break;

        case WM_SYSCOMMAND:
            if ((wp & 0xFFF0) == SC_KEYMENU) {
                if (result) *result = 0;
                return true;
            }
            break;

        case WM_MOUSEMOVE:
            if (!g_menu_open.load(std::memory_order_relaxed)) {
                SetKeyboardActive(true);
            }
            break;

        case WM_LBUTTONDOWN:
            if (!g_menu_open.load(std::memory_order_relaxed)) {
                g_keys[VK_LBUTTON].store(true, std::memory_order_relaxed);
                if (g_in_menu.load(std::memory_order_relaxed)) {
                    g_lmb_clicked.store(true, std::memory_order_relaxed);
                }
                SetKeyboardActive(true);
            }
            break;
        case WM_LBUTTONUP:
            g_keys[VK_LBUTTON].store(false, std::memory_order_relaxed);
            break;

        case WM_RBUTTONDOWN:
            if (!g_menu_open.load(std::memory_order_relaxed)) {
                g_keys[VK_RBUTTON].store(true, std::memory_order_relaxed);
                if (g_in_menu.load(std::memory_order_relaxed)) {
                    g_rmb_clicked.store(true, std::memory_order_relaxed);
                }
                SetKeyboardActive(true);
            }
            break;
        case WM_RBUTTONUP:
            g_keys[VK_RBUTTON].store(false, std::memory_order_relaxed);
            break;

        case WM_MBUTTONDOWN:
            if (!g_menu_open.load(std::memory_order_relaxed)) {
                g_keys[VK_MBUTTON].store(true, std::memory_order_relaxed);
                SetKeyboardActive(true);
            }
            break;
        case WM_MBUTTONUP:
            g_keys[VK_MBUTTON].store(false, std::memory_order_relaxed);
            break;

        case WM_XBUTTONDOWN:
            if (!g_menu_open.load(std::memory_order_relaxed)) {
                int vk = (HIWORD(wp) == XBUTTON1) ? VK_XBUTTON1 : VK_XBUTTON2;
                g_keys[vk].store(true, std::memory_order_relaxed);
                SetKeyboardActive(true);
            }
            break;
        case WM_XBUTTONUP: {
            int vk = (HIWORD(wp) == XBUTTON1) ? VK_XBUTTON1 : VK_XBUTTON2;
            g_keys[vk].store(false, std::memory_order_relaxed);
            break;
        }

        case WM_MOUSEWHEEL:
            if (!g_menu_open.load(std::memory_order_relaxed)) {
                short delta = GET_WHEEL_DELTA_WPARAM(wp);
                if (delta != 0) {
                    if (g_in_menu.load(std::memory_order_relaxed)) {
                        g_wheel_notches.fetch_add(delta > 0 ? 1 : -1, std::memory_order_relaxed);
                    } else {
                        g_race_wheel_until.store(NowMs() + kTapMs, std::memory_order_relaxed);
                    }
                    SetKeyboardActive(true);
                }
            }
            break;

        case WM_DISPLAYCHANGE:
            game::g_monitor_moves.fetch_add(1, std::memory_order_relaxed);
            return false;
        case WM_WINDOWPOSCHANGED: {
            static HMONITOR last_mon = nullptr;
            HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY);
            if (mon != last_mon) {
                last_mon = mon;
                game::g_monitor_moves.fetch_add(1, std::memory_order_relaxed);
            }
            return false;
        }
        case WM_KILLFOCUS:
            ClearInputState();
            break;
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) ClearInputState();
            break;

        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
                bool show = g_menu_open.load(std::memory_order_relaxed) ||
                            (g_in_menu.load(std::memory_order_relaxed) &&
                             g_keyboard_active.load(std::memory_order_relaxed));
                SetCursor(show ? LoadCursorW(nullptr, IDC_ARROW) : nullptr);
                if (result) *result = TRUE;
                return true;
            }
            break;
    }
    (void)hwnd;
    return false;
}

void PollPad(int port, input::Pad& p) {
    if (port != 0) return;
    p.connected = true;

    if (PadHasRealInput(p)) {
        SetKeyboardActive(false);
    }

    if (g_menu_open.load(std::memory_order_relaxed)) {
        p.buttons = 0;
        for (uint8_t& a : p.analog) a = 0;
        p.lx = p.ly = p.rx = p.ry = 0;
        return;
    }

    HWND hwnd = static_cast<HWND>(app::Window());
    bool focused = hwnd && GetForegroundWindow() == hwnd;
    bool mouse_ok = focused && CursorInClient(hwnd);
    bool in_menu = IsMenuActive();
    SetInMenu(in_menu);
    uint64_t now = NowMs();

    bool up = KeyDown(VK_UP, focused) || KeyDown('W', focused);
    bool down = KeyDown(VK_DOWN, focused) || KeyDown('S', focused);
    bool left = KeyDown(VK_LEFT, focused) || KeyDown('A', focused);
    bool right = KeyDown(VK_RIGHT, focused) || KeyDown('D', focused);

    bool lmb = MouseButtonDown(VK_LBUTTON, mouse_ok);
    bool rmb = MouseButtonDown(VK_RBUTTON, mouse_ok);
    bool mmb = MouseButtonDown(VK_MBUTTON, mouse_ok);
    bool xb1 = MouseButtonDown(VK_XBUTTON1, mouse_ok);
    bool xb2 = MouseButtonDown(VK_XBUTTON2, mouse_ok);

    if (in_menu) {
        if (g_text_entry.load(std::memory_order_relaxed)) {
            if (KeyDown(VK_UP, focused)) p.buttons |= kDpadUp;
            if (KeyDown(VK_DOWN, focused)) p.buttons |= kDpadDown;
            if (KeyDown(VK_LEFT, focused)) p.buttons |= kDpadLeft;
            if (KeyDown(VK_RIGHT, focused)) p.buttons |= kDpadRight;
            if (KeyDown(VK_ESCAPE, focused) || now < g_back_until.load(std::memory_order_relaxed)) {
                p.analog[kB] = 0xFF;
            }
            if (now < g_confirm_until.load(std::memory_order_relaxed)) {
                p.analog[kA] = 0xFF;
            }
            return;
        }

        if (IsTitleScreen()) {
            bool any_pad = p.buttons != 0;
            for (uint8_t a : p.analog) {
                if (a > 0x40) any_pad = true;
            }
            if (any_pad) {
                p.buttons |= kStart;
                p.analog[kA] = 0xFF;
            }
        }

        if (up || now < g_up_until.load(std::memory_order_relaxed)) p.buttons |= kDpadUp;
        if (down || now < g_down_until.load(std::memory_order_relaxed)) p.buttons |= kDpadDown;
        if (left) p.buttons |= kDpadLeft;
        if (right) p.buttons |= kDpadRight;

        if (KeyDown(VK_RETURN, focused) || now < g_confirm_until.load(std::memory_order_relaxed)) {
            p.analog[kA] = 0xFF;
            p.buttons |= kStart;
        }
        if (KeyDown(VK_SPACE, focused) || KeyDown(VK_LSHIFT, focused)) p.analog[kA] = 0xFF;
        if (KeyDown('P', focused) || KeyDown(VK_TAB, focused)) p.buttons |= kStart;

        if (KeyDown(VK_ESCAPE, focused) || KeyDown(VK_BACK, focused) ||
            now < g_back_until.load(std::memory_order_relaxed)) {
            p.analog[kB] = 0xFF;
        }

        if (KeyDown('X', focused) || KeyDown(VK_LCONTROL, focused)) p.analog[kX] = 0xFF;
        if (KeyDown('Y', focused) || KeyDown('C', focused) || mmb) p.analog[kY] = 0xFF;
        if (KeyDown('E', focused) || xb1) p.analog[kBlack] = 0xFF;
        if (KeyDown('Q', focused) || xb2) p.analog[kWhite] = 0xFF;
        if (KeyDown('V', focused)) p.buttons |= kBack;
    } else {
        if (up) p.analog[kRT] = 0xFF;
        if (down) p.analog[kLT] = 0xFF;
        if (left && !right) p.lx = -32767;
        else if (right && !left) p.lx = 32767;

        if (KeyDown(VK_LSHIFT, focused) || KeyDown(VK_RSHIFT, focused) || KeyDown(VK_SPACE, focused) || lmb) {
            p.analog[kA] = 0xFF;
        }
        if (KeyDown('F', focused) || KeyDown(VK_BACK, focused) || rmb) {
            p.analog[kB] = 0xFF;
        }
        if (KeyDown(VK_LCONTROL, focused) || KeyDown('X', focused)) {
            p.analog[kX] = 0xFF;
        }
        if (KeyDown('C', focused) || KeyDown('Y', focused) || mmb) {
            p.analog[kY] = 0xFF;
        }
        if (KeyDown('E', focused) || KeyDown('R', focused) || xb1) {
            p.analog[kBlack] = 0xFF;
        }
        if (KeyDown('Q', focused) || KeyDown('N', focused) || xb2 ||
            now < g_race_wheel_until.load(std::memory_order_relaxed)) {
            p.analog[kWhite] = 0xFF;
        }
        if (KeyDown(VK_ESCAPE, focused) || KeyDown('P', focused)) {
            p.buttons |= kStart;
        }
        if (KeyDown(VK_TAB, focused) || KeyDown('V', focused)) {
            p.buttons |= kBack;
        }
        if (KeyDown('H', focused)) {
            p.buttons |= kLeftThumb;
        }
    }
}

}
