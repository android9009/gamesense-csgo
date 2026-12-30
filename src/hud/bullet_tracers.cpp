#include "skeet/hud/bullet_tracers.hpp"
#include <cmath>

namespace skeet::hud {
void BulletTracerState::record(const std::array<float, 3>& from,
                               const std::array<float, 3>& to) {
    if (entries.size() >= 512)
        entries.erase(entries.begin());
    entries.push_back(
        {from, to, std::chrono::steady_clock::now() + std::chrono::seconds(2)});
}
void BulletTracerState::draw(ui::RenderQueue& queue, const esp::Projection& projection,
                             std::uint32_t color) {
    const auto now = std::chrono::steady_clock::now();
    std::erase_if(entries, [now](const BulletTracerEntry& entry) { return now >= entry.expiry; });
    for (const auto& entry : entries) {
        // fix75: the segment starts at the eye (the camera origin), where the
        // projection w is ~0 and project_point rejects the point - so every
        // tracer was silently skipped. Start slightly down the segment.
        const auto delta_x = entry.to[0] - entry.from[0];
        const auto delta_y = entry.to[1] - entry.from[1];
        const auto delta_z = entry.to[2] - entry.from[2];
        const auto length =
            std::sqrt((delta_x * delta_x + delta_y * delta_y) + delta_z * delta_z);
        const auto advance = length > 32.0f ? 16.0f : length * 0.5f;
        const auto scale = length > 0.0f ? advance / length : 0.0f;
        const std::array<float, 3> start{entry.from[0] + delta_x * scale,
                                         entry.from[1] + delta_y * scale,
                                         entry.from[2] + delta_z * scale};
        Point first, second;
        if (!esp::project_point(projection, {entry.to[0], entry.to[1], entry.to[2]}, second))
            continue;
        if (!esp::project_point(projection, {start[0], start[1], start[2]}, first))
            continue;
        queue.line({first.x, first.y, second.x, second.y, color});
    }
}
} // namespace skeet::hud
