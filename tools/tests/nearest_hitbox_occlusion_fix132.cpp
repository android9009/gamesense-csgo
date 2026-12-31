// Host checks for fix132: scan projection / scan hitchance / safe-point
// gate must use the NEAREST hitbox along the ray (server-trace semantics),
// not the first hit in a fixed priority order. Regression case from the
// hit log "right leg(stomach)": a stomach point whose ray enters a nearer
// right-leg capsule first was admitted and labelled stomach (and counted
// as a hitchance hit), while the server registered the leg hit.
// Deterministic synthetic capsules; no game, no engine, no network.
//
// Build and run:
//   g++ -std=c++20 -O2 -Iinclude tools/tests/nearest_hitbox_occlusion_fix132.cpp src/rage/scanning_geometry.cpp src/rage_hitchance.cpp src/rage_safety.cpp src/rage_geometry.cpp src/math.cpp -o /tmp/nearest_hitbox_occlusion_fix132
//   /tmp/nearest_hitbox_occlusion_fix132
#include "skeet/rage/scanning_geometry.hpp"
#include "skeet/rage_safety.hpp"
#include <array>
#include <cassert>
#include <cstdio>

namespace {
using skeet::RageBoxClipper;
using skeet::RageCapsule;
using skeet::RageRay;
using skeet::RageScanHitbox;
using skeet::RageSpreadBasis;
using skeet::RageTrace;

int no_box_hit(void*, const RageRay&, const RageScanHitbox&, RageTrace&) {
    return -1;
}
const RageBoxClipper clipper{nullptr, &no_box_hit};

RageScanHitbox box(std::int32_t hitgroup, const RageCapsule& capsule) {
    RageScanHitbox result{};
    result.hitgroup = hitgroup;
    result.capsule = capsule;
    return result;
}

// 19 studio slots; only the ones the scenario uses are populated, the
// rest stay radius-0 and fall to the no-hit clipper stub.
struct Geometry {
    std::array<RageScanHitbox, 19> boxes{};
};

Geometry leg_in_front_of_stomach() {
    Geometry geometry;
    // Stomach capsule (studio 3, hitgroup 3) at x=100, vertical segment.
    geometry.boxes[3] = box(3, {{100, 0, -10}, {100, 0, 10}, 5.0f});
    // Right thigh (studio 7, hitgroup 7) nearer the shooter at x=80; its
    // top endpoint sits 5u under the ray axis, inside radius 6, so the
    // ray enters the leg capsule before the stomach capsule.
    geometry.boxes[7] = box(7, {{80, 0, -30}, {80, 0, -5}, 6.0f});
    return geometry;
}

Geometry stomach_in_front_of_leg() {
    Geometry geometry;
    geometry.boxes[3] = box(3, {{100, 0, -10}, {100, 0, 10}, 5.0f});
    geometry.boxes[7] = box(7, {{130, 0, -30}, {130, 0, -5}, 6.0f});
    return geometry;
}

const RageRay ray{{0, 0, 0}, {1000, 0, 0}};

void test_scan_projection_is_nearest() {
    const auto occluded = leg_in_front_of_stomach();
    const auto hit = skeet::rage::intersect_scan_hitboxes(ray, occluded.boxes, clipper);
    assert(hit.found);
    assert(hit.hitbox == 7); // leg surface is nearer than stomach
    assert(occluded.boxes[hit.hitbox].hitgroup == 7);

    const auto clear = stomach_in_front_of_leg();
    const auto clear_hit = skeet::rage::intersect_scan_hitboxes(ray, clear.boxes, clipper);
    assert(clear_hit.found);
    assert(clear_hit.hitbox == 3);
    assert(clear.boxes[clear_hit.hitbox].hitgroup == 3);
    std::printf("scan projection nearest: ok\n");
}

void test_head_blocked_by_torso() {
    Geometry geometry;
    geometry.boxes[0] = box(1, {{100, 0, -4}, {100, 0, 4}, 5.0f});   // head
    geometry.boxes[4] = box(2, {{80, 0, -10}, {80, 0, 10}, 6.0f});   // chest, nearer
    const auto hit = skeet::rage::intersect_scan_hitboxes(ray, geometry.boxes, clipper);
    assert(hit.found);
    assert(hit.hitbox == 4);
    std::printf("scan projection head/torso: ok\n");
}

void test_scan_hitchance_uses_nearest() {
    const RageSpreadBasis basis{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    const skeet::RageSpreadSample center{0.0f, 0.0f};

    const auto occluded = leg_in_front_of_stomach();
    const skeet::RageHitchanceInput occluded_input{
        {0, 0, 0}, basis, 1000.0f, occluded.boxes, 1, 3, 1.0f};
    // Nearest surface is the leg (multiplier 0.75 < 1.0 required): the old
    // priority traversal reported "stomach" here and counted a hit.
    assert(!skeet::rage_sample_hits(occluded_input, center, clipper));

    const auto clear = stomach_in_front_of_leg();
    const skeet::RageHitchanceInput clear_input{
        {0, 0, 0}, basis, 1000.0f, clear.boxes, 1, 3, 1.0f};
    assert(skeet::rage_sample_hits(clear_input, center, clipper));
    std::printf("scan hitchance nearest: ok\n");
}

void test_safe_point_is_occlusion_aware() {
    const auto occluded = leg_in_front_of_stomach();
    const skeet::RageResolverHitboxes occluded_views{occluded.boxes, occluded.boxes,
                                                     occluded.boxes};
    // Stomach requested with multiplier 1.0 required; the leg (0.75) is the
    // first capsule entered in every hypothesis -> not safe for stomach.
    assert(!skeet::rage_point_safe(ray, 3, 1.0f, occluded_views, clipper));
    // With a 0.7 floor the leg itself qualifies -> safe (damage floor logic
    // stays with the caller, occlusion order is what changed).
    assert(skeet::rage_point_safe(ray, 3, 0.7f, occluded_views, clipper));

    const auto clear = stomach_in_front_of_leg();
    const skeet::RageResolverHitboxes clear_views{clear.boxes, clear.boxes, clear.boxes};
    assert(skeet::rage_point_safe(ray, 3, 1.0f, clear_views, clipper));
    std::printf("safe point occlusion: ok\n");
}
} // namespace

int main() {
    test_scan_projection_is_nearest();
    test_head_blocked_by_torso();
    test_scan_hitchance_uses_nearest();
    test_safe_point_is_occlusion_aware();
    std::printf("nearest hitbox occlusion (fix132): all checks passed\n");
    return 0;
}
