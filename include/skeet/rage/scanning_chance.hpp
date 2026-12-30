#pragma once
#include "skeet/rage_safety.hpp"

namespace skeet::rage {
struct ScanSafeHitchanceInput {
    RageVector origin;
    RageSpreadBasis basis;
    float range;
    std::int32_t hitgroup;
    float minimum_hitgroup_multiplier;
    RageResolverHitboxes hypotheses;
};
struct CompleteSpread;
// Native4335F8FA..4335FEB9 safe branch. Each seed has one normalization;
// its ray then spans the weapon range and must qualify in all three records.
// fix73: 256 seeds; a shotgun seed counts when any pellet ray qualifies
// (complete carries the per-pellet rays, nullptr falls back to samples).
RageHitchance evaluate_scan_safe_hitchance(const ScanSafeHitchanceInput&,
                                           std::span<const RageSpreadSample>,
                                           const CompleteSpread* complete,
                                           const RageBoxClipper&);
}
