#include "skeet/hud/bullet_tracers.hpp"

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
        Point first, second;
        if (!esp::project_point(projection, {entry.from[0], entry.from[1], entry.from[2]}, first))
            continue;
        if (!esp::project_point(projection, {entry.to[0], entry.to[1], entry.to[2]}, second))
            continue;
        queue.line({first.x, first.y, second.x, second.y, color});
    }
}
} // namespace skeet::hud
