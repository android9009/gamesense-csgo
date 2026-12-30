#include "skeet/rage/scanning_chance.hpp"
#include "skeet/rage/spread.hpp"
#include <cmath>

namespace skeet::rage {
RageHitchance evaluate_scan_safe_hitchance(const ScanSafeHitchanceInput& input,
                                           std::span<const RageSpreadSample> samples,
                                           const CompleteSpread* complete,
                                           const RageBoxClipper& clipper) {
    const auto ray_safe = [&input, &clipper](const RageSpreadSample& sample) {
        RageVector direction;
        for (std::size_t axis = 0; axis != 3; ++axis)
            direction[axis] = (input.basis.first[axis] * sample.first + input.basis.center[axis]) +
                              input.basis.second[axis] * sample.second;
        const auto magnitude =
            std::sqrt((direction[0] * direction[0] + direction[1] * direction[1]) +
                      direction[2] * direction[2]);
        const auto inverse = 1.0f / (magnitude + 0x1p-23f);
        for (auto& value : direction) {
            value *= inverse;
            value *= input.range;
        }
        return rage_point_safe({input.origin, direction}, input.hitgroup,
                               input.minimum_hitgroup_multiplier, input.hypotheses, clipper);
    };
    std::uint32_t hits = 0;
    std::uint32_t seeds = 0;
    if (complete && complete->valid && complete->pellets > 1) {
        // fix73/fix74: shotgun seed counts when any pellet ray is safe; the
        // seed budget follows the caller's sample slice (128 quick scan).
        const unsigned limit = std::uint32_t(samples.size()) < CompleteSpread::seed_count
                                   ? std::uint32_t(samples.size())
                                   : CompleteSpread::seed_count;
        seeds = limit;
        for (unsigned seed = 0; seed < limit; ++seed)
            for (unsigned pellet = 0; pellet < complete->pellets; ++pellet)
                if (ray_safe(complete->rays[seed][pellet])) {
                    ++hits;
                    break;
                }
    } else {
        seeds = std::uint32_t(samples.size());
        for (const auto& sample : samples)
            if (ray_safe(sample))
                ++hits;
    }
    return {hits, seeds ? float(hits) / float(seeds) : 0.0f};
}
}
