#include "skeet/rage_safety.hpp"
#include "rage_math.hpp"

namespace skeet {
bool rage_point_safe(const RageRay& ray, std::int32_t requested_hitgroup, float minimum_multiplier,
                     const RageResolverHitboxes& hypotheses, const RageBoxClipper& clipper) {
    if (requested_hitgroup != 1) {
        // fix132: occlusion-aware safe check. The old segment-distance test
        // accepted a hypothesis when ANY capsule with a sufficient damage
        // multiplier lay anywhere along the shot segment - a stomach point
        // passed with a thigh capsule in front of it, and the server
        // registered the leg (see intersect_scan_hitboxes). Now the first
        // capsule the ray actually enters in each hypothesis must meet the
        // multiplier, matching the server's nearest-surface trace.
        for (const auto& hitboxes : hypotheses) {
            float nearest = 1.0f;
            float nearest_multiplier = 0.0f;
            bool found = false;
            for (const auto& hitbox : hitboxes) {
                if (!(hitbox.capsule.radius > 0.0f))
                    continue;
                RageTrace trace;
                trace.fraction = 1.0f;
                if (clip_rage_ray_to_capsule(ray, hitbox.capsule, trace) < 0 ||
                    !(trace.fraction < nearest))
                    continue;
                nearest = trace.fraction;
                nearest_multiplier =
                    rage_detail::hitgroup_multipliers[std::uint32_t(hitbox.hitgroup) & 15U];
                found = true;
            }
            if (!found || !(nearest_multiplier >= minimum_multiplier))
                return false;
        }
        return true;
    }
    for (const auto& hitboxes : hypotheses) {
        RageTrace trace;
        if (clipper.clip(clipper.context, ray, hitboxes.front(), trace) < 0)
            return false;
        const float head_fraction = trace.fraction;
        for (const auto& hitbox : hitboxes) {
            if (!(hitbox.capsule.radius > 0.0f) || (hitbox.hitgroup != 2 && hitbox.hitgroup != 3))
                continue;
            trace.fraction = 1.0f;
            if (clipper.clip(clipper.context, ray, hitbox, trace) >= 0 &&
                head_fraction > trace.fraction)
                return false;
        }
    }
    return true;
}
}
