#pragma once
#include "skeet/esp/projection.hpp"
#include "skeet/render_queue.hpp"
#include <array>
#include <chrono>
#include <cstdint>
#include <vector>

namespace skeet::hud {
// Bullet tracers redux (port of the Lua): server bullet_impact events
// whose userid resolves to the local player record an eye->impact segment
// that lives for two seconds; the effects HUD entry paints the queued
// segments as projected lines. Round start clears them.
struct BulletTracerEntry {
    std::array<float, 3> from{};
    std::array<float, 3> to{};
    std::chrono::steady_clock::time_point expiry{};
};
struct BulletTracerState {
    std::vector<BulletTracerEntry> entries;
    // Latest local eye position (origin + view offset), refreshed every
    // command tick; server bullet_impact recording starts its segment here,
    // like Lua's client.eye_position().
    std::array<float, 3> last_eye{};
    bool eye_valid = false;
    void note_eye(const std::array<float, 3>& eye) {
        last_eye = eye;
        eye_valid = true;
    }
    void record(const std::array<float, 3>& from, const std::array<float, 3>& to);
    void clear() noexcept {
        entries.clear();
    }
    void draw(ui::RenderQueue& queue, const esp::Projection& projection, std::uint32_t color);
};
inline BulletTracerState bullet_tracer_state;
} // namespace skeet::hud
