#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>

#include "app/app.h"

namespace game {

inline std::atomic<uint32_t> g_monitor_moves{0};

inline float Aspect() {
    static std::atomic<uint64_t> key{~0ull};
    static std::atomic<float> aspect{16.0f / 9.0f};
    const app::Settings& s = app::Get();
    constexpr int kMovesShift = 48;
    uint64_t size = (uint64_t(s.width) << 32) | s.height;
    uint64_t moves = uint64_t(g_monitor_moves.load(std::memory_order_relaxed)) << kMovesShift;
    uint64_t k = size ^ moves;
    if (key.exchange(k, std::memory_order_acq_rel) != k) {
        app::Mode m = app::Output();
        aspect.store(std::max(float(m.width) / std::max(m.height, 1u), 4.0f / 3.0f), std::memory_order_relaxed);
    }
    return aspect.load(std::memory_order_relaxed);
}

inline float Narrow() { return (4.0f / 3.0f) / Aspect(); }
inline bool Wide() { return Aspect() > 1.34f; }

}
