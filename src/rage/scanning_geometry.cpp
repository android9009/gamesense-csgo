#include "skeet/rage/scanning_geometry.hpp"

namespace skeet::rage {
ScanIntersection intersect_scan_hitboxes(const RageRay& ray,
                                         std::span<const RageScanHitbox> hitboxes,
                                         const RageBoxClipper& clipper) {
    // fix132: nearest surface along the ray wins, exactly like the server
    // trace and the precise-damage path (intersect_damage_ray). The old
    // priority traversal broke on the first hitbox in a fixed order
    // (pelvis/stomach/chest before thighs/legs), so a stomach point whose
    // ray entered a nearer leg capsule first was admitted and labelled
    // "stomach" while the server registered the leg hit
    // (e.g. "right leg(stomach)" in hit logs). Scanning the same hitbox
    // set for the smallest fraction keeps the old tie behaviour (strictly
    // closer replaces) without the priority shortcut.
    constexpr std::uint32_t order[]{0, 2, 3, 4, 6, 15, 16, 17, 18, 7, 8, 9, 10, 11, 12};
    ScanIntersection result;
    RageTrace trace;
    for (const auto index : order) {
        if (index >= hitboxes.size())
            break;
        const auto& hitbox = hitboxes[index];
        trace.fraction = 1.0f;
        const int hit = hitbox.capsule.radius > 0.0f
                            ? clip_rage_ray_to_capsule(ray, hitbox.capsule, trace)
                            : clipper.clip(clipper.context, ray, hitbox, trace);
        if (hit < 0 || !(result.fraction > trace.fraction))
            continue;
        result = {index, trace.fraction, true};
    }
    return result;
}
}
