#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

#include <imgui.h>

#include "app/app.h"
#include "audio/audio.h"
#include "common/aspect.h"
#include "common/mouse_keyboard.h"
#include "common/options.h"
#include "kernel/kernel.h"

namespace {

std::vector<app::Mode> EnumMonitorModes() {
    std::vector<app::Mode> modes;
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    HMONITOR mon = MonitorFromWindow(static_cast<HWND>(app::Window()), MONITOR_DEFAULTTOPRIMARY);
    const wchar_t* dev = GetMonitorInfoW(mon, &mi) ? mi.szDevice : nullptr;
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    for (DWORD i = 0; EnumDisplaySettingsW(dev, i, &dm); i++) {
        if (dm.dmBitsPerPel < 32 || dm.dmPelsWidth < 640) continue;
        app::Mode m{dm.dmPelsWidth, dm.dmPelsHeight};
        bool dup = std::any_of(modes.begin(), modes.end(),
                               [&](const app::Mode& o) { return o.width == m.width && o.height == m.height; });
        if (!dup) modes.push_back(m);
    }
    std::sort(modes.begin(), modes.end(), [](const app::Mode& a, const app::Mode& b) {
        return a.width != b.width ? a.width < b.width : a.height < b.height;
    });
    return modes;
}

void DrawFpsOverlay(double fps) {
    if (!game::g_options.fps_counter) return;
    ImGui::SetNextWindowPos(ImVec2(12.0f, 12.0f), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.55f);
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                        ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoInputs;
    if (ImGui::Begin("##fps_overlay", nullptr, kFlags)) {
        ImGui::Text("%.0f FPS", fps);
    }
    ImGui::End();
}

bool StepFocusedCombo(int& idx, int count) {
    if (!ImGui::IsItemFocused() || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) return false;
    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, true) && count > 0) {
        idx = (idx + count - 1) % count;
        return true;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, true) && count > 0) {
        idx = (idx + 1) % count;
        return true;
    }
    return false;
}

bool NavCombo(const char* label, int* idx, const char* const* items, int count) {
    bool changed = ImGui::Combo(label, idx, items, count);
    if (!changed && StepFocusedCombo(*idx, count)) changed = true;
    return changed;
}

bool NavSliderInt(const char* label, int* val, int min_v, int max_v, int step, const char* fmt) {
    bool changed = ImGui::SliderInt(label, val, min_v, max_v, fmt);
    if (!changed && ImGui::IsItemFocused() && !ImGui::IsItemActive()) {
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, true)) {
            *val = std::max(min_v, *val - step);
            changed = true;
        } else if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, true)) {
            *val = std::min(max_v, *val + step);
            changed = true;
        }
    }
    return changed;
}

void DrawUi(double fps) {
    DrawFpsOverlay(fps);
    static bool was_open = false;
    bool menu_open = pc_input::MenuOpen();
    if (!menu_open) {
        was_open = false;
        return;
    }

    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    if (!io.WantTextInput) {
        if (ImGui::IsKeyPressed(ImGuiKey_W, true)) io.AddKeyEvent(ImGuiKey_UpArrow, true), io.AddKeyEvent(ImGuiKey_UpArrow, false);
        if (ImGui::IsKeyPressed(ImGuiKey_S, true)) io.AddKeyEvent(ImGuiKey_DownArrow, true), io.AddKeyEvent(ImGuiKey_DownArrow, false);
        if (ImGui::IsKeyPressed(ImGuiKey_A, true) && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
            io.AddKeyEvent(ImGuiKey_LeftArrow, true), io.AddKeyEvent(ImGuiKey_LeftArrow, false);
        if (ImGui::IsKeyPressed(ImGuiKey_D, true) && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
            io.AddKeyEvent(ImGuiKey_RightArrow, true), io.AddKeyEvent(ImGuiKey_RightArrow, false);
    }

    bool just_opened = !was_open;
    was_open = true;

    ImGui::SetNextWindowSize(ImVec2(430.0f, 0.0f), ImGuiCond_FirstUseEver);
    if (just_opened) ImGui::SetNextWindowFocus();
    bool open = true;
    if (ImGui::Begin("Burnout 3: Takedown - Settings", &open, ImGuiWindowFlags_AlwaysAutoResize)) {
        app::Settings& s = app::Get();
        bool dirty = false;
        bool display_dirty = false;

        if (!ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) && !ImGui::IsAnyItemActive() &&
            ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            open = false;
        }

        ImGui::SeparatorText("Display");
        const char* kModes[] = {"Fullscreen", "Borderless", "Windowed"};
        int mode = int(s.display_mode);
        if (just_opened) ImGui::SetKeyboardFocusHere();
        if (NavCombo("Display Mode", &mode, kModes, 3)) {
            s.display_mode = app::DisplayMode(mode);
            dirty = display_dirty = true;
        }

        static std::vector<app::Mode> res_modes;
        if (res_modes.empty()) res_modes = EnumMonitorModes();
        app::Mode desk = app::Desktop();
        char cur_res[64];
        if (s.width == 0 || s.height == 0)
            std::snprintf(cur_res, sizeof(cur_res), "Desktop (%ux%u)", desk.width, desk.height);
        else
            std::snprintf(cur_res, sizeof(cur_res), "%ux%u", s.width, s.height);
        int res_idx = 0;
        for (int i = 0; i < int(res_modes.size()); i++) {
            if (s.width == res_modes[i].width && s.height == res_modes[i].height) {
                res_idx = i + 1;
                break;
            }
        }
        if (ImGui::BeginCombo("Resolution", cur_res)) {
            bool sel_desk = (s.width == 0 || s.height == 0);
            char desk_label[64];
            std::snprintf(desk_label, sizeof(desk_label), "Desktop (%ux%u)", desk.width, desk.height);
            if (ImGui::Selectable(desk_label, sel_desk)) {
                s.width = 0;
                s.height = 0;
                dirty = display_dirty = true;
            }
            for (const app::Mode& m : res_modes) {
                char label[32];
                std::snprintf(label, sizeof(label), "%ux%u", m.width, m.height);
                bool sel = (s.width == m.width && s.height == m.height);
                if (ImGui::Selectable(label, sel)) {
                    s.width = m.width;
                    s.height = m.height;
                    dirty = display_dirty = true;
                }
            }
            ImGui::EndCombo();
        } else if (StepFocusedCombo(res_idx, int(res_modes.size()) + 1)) {
            if (res_idx == 0) {
                s.width = 0;
                s.height = 0;
            } else {
                s.width = res_modes[res_idx - 1].width;
                s.height = res_modes[res_idx - 1].height;
            }
            dirty = display_dirty = true;
        }

        if (ImGui::Checkbox("V-Sync", &s.vsync)) dirty = display_dirty = true;
        ImGui::SameLine();
        if (ImGui::Checkbox("HDR Output", &s.hdr_output)) dirty = display_dirty = true;
        ImGui::SameLine();
        if (ImGui::Checkbox("FPS Counter", &game::g_options.fps_counter)) dirty = true;

        constexpr uint32_t kCaps[] = {30, 60};
        const char* const kCapNames[] = {"30", "60"};
        int cap_idx = s.fps_cap == 30 ? 0 : 1;
        if (NavCombo("Frame Rate Limit", &cap_idx, kCapNames, int(std::size(kCapNames)))) {
            s.fps_cap = kCaps[cap_idx];
            dirty = true;
        }

        ImGui::SeparatorText("Graphics");
        const char* kRenderers[] = {"Direct3D 11", "Direct3D 12", "Vulkan"};
        int rend = int(s.renderer);
        if (NavCombo("Renderer", &rend, kRenderers, 3)) {
            s.renderer = app::Renderer(rend);
            dirty = true;
        }

        int pct = int(s.render_percent);
        if (NavSliderInt("Render Resolution", &pct, 25, 400, 5, "%d%%")) {
            s.render_percent = uint32_t(pct);
            dirty = true;
        }

        const char* const kAaNames[] = {
            "Off", "FXAA", "SMAA", "MSAA 2x", "MSAA 4x", "MSAA 8x", "MSAA 2x + FXAA", "MSAA 4x + SMAA",
        };
        int aa_idx = int(std::min<uint32_t>(game::g_options.anti_aliasing, uint32_t(std::size(kAaNames) - 1)));
        if (NavCombo("Anti-Aliasing", &aa_idx, kAaNames, int(std::size(kAaNames)))) {
            game::g_options.anti_aliasing = uint32_t(aa_idx);
            dirty = true;
        }

        const char* const kFilterNames[] = {"Bilinear", "Nearest", "FidelityFX CAS", "FidelityFX FSR 1"};
        int flt_idx = int(std::min<uint32_t>(game::g_options.scaling_filter, uint32_t(std::size(kFilterNames) - 1)));
        if (NavCombo("Scaling Filter", &flt_idx, kFilterNames, int(std::size(kFilterNames)))) {
            game::g_options.scaling_filter = uint32_t(flt_idx);
            dirty = true;
        }

        if (game::g_options.scaling_filter >= 2) {
            int sharp = int(std::min<uint32_t>(game::g_options.sharpness, 100u));
            if (NavSliderInt("Sharpness", &sharp, 0, 100, 5, "%d%%")) {
                game::g_options.sharpness = uint32_t(sharp);
                dirty = true;
            }
        }

        constexpr uint32_t kAniso[] = {0, 2, 4, 8, 16};
        const char* const kAnisoNames[] = {"Game Default", "2x", "4x", "8x", "16x"};
        int aniso_idx = 0;
        for (int i = 0; i < int(std::size(kAniso)); i++) {
            if (s.aniso == kAniso[i]) {
                aniso_idx = i;
                break;
            }
        }
        if (NavCombo("Anisotropic Filtering", &aniso_idx, kAnisoNames, int(std::size(kAnisoNames)))) {
            s.aniso = kAniso[aniso_idx];
            dirty = true;
        }

        if (ImGui::Checkbox("Motion Blur", &game::g_options.motion_blur)) dirty = true;

        ImGui::SeparatorText("Audio");
        const char* kAudioNames[] = {"Automatic", "2.0 Stereo", "5.1 Surround", "Mono"};
        int aud = int(std::min(s.audio_output, audio::kOutputMono));
        if (NavCombo("Audio Output", &aud, kAudioNames, 4)) {
            s.audio_output = uint32_t(aud);
            audio::SetOutputMode(s.audio_output);
            dirty = true;
        }

        ImGui::SeparatorText("Textures");
        if (ImGui::Checkbox("Custom Textures", &s.custom_textures)) dirty = true;
        if (ImGui::Checkbox("Dump Textures", &s.dump_textures)) dirty = true;
        const char* kDumpFmt[] = {"PNG", "DDS"};
        int fmt = int(std::min(s.texture_dump_format, 1u));
        if (NavCombo("Dump Format", &fmt, kDumpFmt, 2)) {
            s.texture_dump_format = uint32_t(fmt);
            dirty = true;
        }

        ImGui::SeparatorText("General");
        if (ImGui::Checkbox("Skip Intros", &game::g_options.skip_intros)) dirty = true;
        if (ImGui::Checkbox("Skip Movies", &game::g_options.skip_movies)) dirty = true;
        if (ImGui::Checkbox("Mods Folder", &::kernel::g_use_mods)) dirty = true;
        int steps = int(std::min<uint32_t>(game::g_options.footstep_volume, 100u));
        if (NavSliderInt("Footstep Volume", &steps, 0, 100, 5, "%d%%")) {
            game::g_options.footstep_volume = uint32_t(steps);
            dirty = true;
        }

        ImGui::SeparatorText("Race");
        if (ImGui::Checkbox("Third-Person Rear View", &game::g_options.rear_view)) dirty = true;
        if (ImGui::Checkbox("Horn Sound", &game::g_options.horn)) dirty = true;
        const char* const kLightNames[] = {"Off", "With Horn", "Always"};
        int light_idx = int(std::min<uint32_t>(game::g_options.headlights, uint32_t(std::size(kLightNames) - 1)));
        if (NavCombo("Headlights", &light_idx, kLightNames, int(std::size(kLightNames)))) {
            game::g_options.headlights = uint32_t(light_idx);
            dirty = true;
        }
        if (ImGui::Checkbox("Disable Crash Camera", &game::g_options.no_crash_camera)) dirty = true;
        const char* const kUnitNames[] = {"Original", "km/h", "mph"};
        int unit_idx = int(std::min<uint32_t>(game::g_options.speed_unit, uint32_t(std::size(kUnitNames) - 1)));
        if (NavCombo("Speed Unit", &unit_idx, kUnitNames, int(std::size(kUnitNames)))) {
            game::g_options.speed_unit = uint32_t(unit_idx);
            dirty = true;
        }
        if (ImGui::Checkbox("Distance to Rivals", &game::g_options.rival_distance)) dirty = true;
        if (ImGui::Checkbox("AI Driver Names", &game::g_options.ai_names)) dirty = true;

        ImGui::SeparatorText("Cheats");
        if (ImGui::Checkbox("Unlock All Events", &game::g_options.unlock_all_events)) dirty = true;
        if (ImGui::Checkbox("Unlock All Cars", &game::g_options.unlock_all_cars)) dirty = true;

        ImGui::SeparatorText("System Link");
        char ip_buf[128] = {};
        std::strncpy(ip_buf, s.join_ip.c_str(), sizeof(ip_buf) - 1);
        if (ImGui::InputTextWithHint("Host Address", "IP or hostname", ip_buf, sizeof(ip_buf))) {
            s.join_ip = ip_buf;
            dirty = true;
        }

        if (dirty) app::Save();
        if (display_dirty) app::ApplyDisplay();
    }
    ImGui::End();
    if (!open) pc_input::SetMenuOpen(false);
}

void OnInit() {
    app::Settings& s = app::Get();
    if (s.fps_cap == 0 || s.fps_cap == app::kFpsCapRefresh || s.fps_cap > 60) {
        s.fps_cap = 60;
        app::Save();
    }
}

}

const app::GameInfo app::kGame = {
    .title = L"Burnout 3: Takedown",
    .short_title = L"Burnout 3",
    .name = L"B3T",
    .log = "b3t",
    .settings = "settings.toml",
    .splash = L"splash",
    .missing = L"Put Burnout 3: Takedown in the assets folder: its disc image (.iso), or default.xbe with its folders beside it.",
    .images = {{"default.xbe", "B3T"}},
    .options = {
        {"skip_intros", &game::g_options.skip_intros, nullptr},
        {"skip_movies", &game::g_options.skip_movies, nullptr},
        {"fps_counter", &game::g_options.fps_counter, nullptr},
        {"motion_blur", &game::g_options.motion_blur, nullptr},
        {"anti_aliasing", nullptr, &game::g_options.anti_aliasing},
        {"scaling_filter", nullptr, &game::g_options.scaling_filter},
        {"sharpness", nullptr, &game::g_options.sharpness},
        {"unlock_all_events", &game::g_options.unlock_all_events, nullptr},
        {"unlock_all_cars", &game::g_options.unlock_all_cars, nullptr},
        {"rear_view", &game::g_options.rear_view, nullptr},
        {"horn", &game::g_options.horn, nullptr},
        {"headlights", nullptr, &game::g_options.headlights},
        {"no_crash_camera", &game::g_options.no_crash_camera, nullptr},
        {"speed_unit", nullptr, &game::g_options.speed_unit},
        {"rival_distance", &game::g_options.rival_distance, nullptr},
        {"ai_names", &game::g_options.ai_names, nullptr},
        {"mods_folder", &::kernel::g_use_mods, nullptr},
        {"footstep_volume", nullptr, &game::g_options.footstep_volume},
    },
    .load = nullptr,
    .save = nullptr,
    .init = OnInit,
    .loaded = nullptr,
    .window = nullptr,
    .message = pc_input::OnMessage,
    .ui = DrawUi,
    .pad = pc_input::PollPad,
    .rumble = nullptr,
    .releases = {},
    .frame_aspect = game::Aspect,
};
