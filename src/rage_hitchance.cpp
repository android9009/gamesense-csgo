#include "skeet/rage_hitchance.hpp"
#include "rage_math.hpp"
#include <cmath>

namespace skeet {
namespace {
RageRay sample_ray(const RageHitchanceInput& input, const RageSpreadSample& sample) noexcept {
    RageVector direction;
    for (unsigned i = 0; i < 3; ++i)
        direction[i] = (sample.first * input.basis.first[i] + input.basis.center[i]) +
                       sample.second * input.basis.second[i];
    const float length = std::sqrt((direction[0] * direction[0] + direction[1] * direction[1]) +
                                   direction[2] * direction[2]);
    const float inverse = 1.0f / (length + 0x1p-23f);
    for (auto& component : direction)
        component *= inverse;
    const float normalized_length = std::sqrt(
        (direction[0] * direction[0] + direction[1] * direction[1]) + direction[2] * direction[2]);
    const float scale = input.distance / (normalized_length + 0x1p-23f);
    for (auto& component : direction)
        component *= scale;
    return {input.origin, direction};
}
}

bool rage_sample_hits(const RageHitchanceInput& input, const RageSpreadSample& sample,
                      const RageBoxClipper& box_clipper) {
    constexpr std::array<std::uint32_t, 15> hitbox_order{0,  2, 3, 4, 6,  15, 16, 17,
                                                         18, 7, 8, 9, 10, 11, 12};
    constexpr std::array<std::uint32_t, 16> hitgroup_rank{5, 0, 2, 1, 4, 4, 6, 6,
                                                          3, 5, 5, 5, 5, 5, 5, 5};
        const auto ray = sample_ray(input, sample);
        RageTrace trace;
        float nearest_fraction = 1.0f;
        std::uint32_t rank_limit = 0x7fffffffU;
        const RageScanHitbox* selected = nullptr;
        for (const auto index : hitbox_order) {
            if (index >= input.hitboxes.size())
                break;
            const auto& hitbox = input.hitboxes[index];
            if (hitgroup_rank[std::uint32_t(hitbox.hitgroup) & 15U] > rank_limit)
                break;
            trace.fraction = 1.0f;
            const int clipped = hitbox.capsule.radius > 0.0f
                                    ? clip_rage_ray_to_capsule(ray, hitbox.capsule, trace)
                                    : box_clipper.clip(box_clipper.context, ray, hitbox, trace);
            if (clipped < 0 || !(nearest_fraction > trace.fraction))
                continue;
            nearest_fraction = trace.fraction;
            selected = &hitbox;
            if (hitbox.hitgroup != 1)
                break;
            rank_limit = 2;
        }
    if (!selected)
        return false;
    const auto group = selected->hitgroup;
    if (input.record_count <= 1 && input.preferred_hitgroup != group &&
        !(rage_detail::hitgroup_multipliers[std::uint32_t(group) & 15U] >=
          input.minimum_hitgroup_multiplier))
        return false;
    return true;
}

RageHitchance evaluate_rage_hitchance(const RageHitchanceInput& input,
                                      std::span<const RageSpreadSample> samples,
                                      const RageBoxClipper& box_clipper) {
    std::uint32_t hits = 0;
    for (const auto& sample : samples)
        if (rage_sample_hits(input, sample, box_clipper))
            ++hits;
    return {hits, samples.size() ? float(hits) / float(samples.size()) : 0.0f};
}
} // namespace skeet
