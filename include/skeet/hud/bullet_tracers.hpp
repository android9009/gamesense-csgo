#pragma once
#include "skeet/esp/projection.hpp"
#include "skeet/render_queue.hpp"
#include <array>
#include <chrono>
#include <cstdint>
#include <vector>

namespace skeet::hud {
// Bullet tracers redux (port of the Lua): every local bullet impact records
// an eye->impact segment that lives for two seconds; the effects HUD entry
// paints the queued segments as projected lines. Round start clears them.
struct BulletTracerEntry {
    std::array<float, 3> from{};
    std::array<float, 3> to{};
    std::chrono::steady_clock::time_point expiry{};
};
struct BulletTracerState {
    std::vector<BulletTracerEntry> entries;
    void record(const std::array<float, 3>& from, const std::array<float, 3>& to);
    void clear() noexcept {
        entries.clear();
    }
    void draw(ui::RenderQueue& queue, const esp::Projection& projection, std::uint32_t color);
};
inline BulletTracerState bullet_tracer_state;
} // namespace skeet::hud
