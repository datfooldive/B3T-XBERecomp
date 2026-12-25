#pragma once
#include <cstdint>

namespace game {

struct Options {
    bool skip_intros = false;
    bool skip_movies = true;
    bool fps_counter = false;
    bool motion_blur = false;
    uint32_t anti_aliasing = 0;
    uint32_t scaling_filter = 0;
    uint32_t sharpness = 50;
    bool unlock_all_events = false;
    bool unlock_all_cars = false;
    bool rear_view = false;
    bool horn = false;
    uint32_t headlights = 0;
    bool no_crash_camera = false;
    uint32_t speed_unit = 0;
    bool rival_distance = false;
    bool ai_names = false;
    uint32_t footstep_volume = 60;
};

inline Options g_options;

}
