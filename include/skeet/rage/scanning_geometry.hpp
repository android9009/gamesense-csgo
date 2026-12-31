#pragma once
#include "skeet/rage_hitchance.hpp"

namespace skeet::rage {
struct ScanIntersection {
    std::uint32_t hitbox = 0;
    float fraction = 1.0f;
    bool found = false;
};
// Scanner traversal over the native hitbox order. fix132: the nearest
// surface along the ray wins (server-trace semantics); the old priority
// break admitted points occluded by nearer hitboxes (stomach behind leg).
ScanIntersection intersect_scan_hitboxes(const RageRay&, std::span<const RageScanHitbox>,
                                         const RageBoxClipper&);
}
