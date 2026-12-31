// Host checks for fix131: backtrack choice prefers the newest record
// that is still safe/easy to hit (record_backtrack_score = safety
// penalty + freshness weight per tick from newest), instead of the
// purely safest record in the window (stale standing pose) or the
// purely newest record (sprint/fake-flick/manual-switch boundary).
// Selection must never discard the target - that stays fix130's
// segment fallback in the choice functions.
//
// Build and run:
//   g++ -std=c++20 -O2 -Iinclude tools/tests/record_backtrack_score_fix131.cpp src/rage/record_safety.cpp -o /tmp/record_backtrack_score_fix131
//   /tmp/record_backtrack_score_fix131
#include "skeet/rage/record_safety.hpp"
#include <array>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

namespace {
using skeet::lagcomp::LagRecord;
using skeet::lagcomp::RecordRing;
using skeet::rage::record_backtrack_score;
using skeet::rage::record_safety_penalty;

struct RingBuilder {
    std::array<LagRecord, 16> storage{};
    RecordRing ring{};
    RingBuilder() {
        for (std::uint32_t i = 0; i != storage.size(); ++i)
            ring.records[i] = &storage[i];
        ring.first = 0;
        ring.count = 0;
    }
    void push(std::int32_t tick, float yaw, float x = 0.0f, float speed_x = 0.0f) {
        auto& record = storage[ring.count];
        std::memset(&record, 0, sizeof record);
        record.header.simulation_tick = tick;
        record.header.receive_tick = tick;
        record.header.animation_yaw = yaw;
        record.header.origin = {x, 0.0f, 0.0f};
        record.header.velocity = {speed_x, 0.0f, 0.0f};
        ring.records[ring.count] = &record;
        ++ring.count;
    }
};

void test_score_composition() {
    // Dense stable ring: score - penalty is exactly age_ticks * weight.
    RingBuilder builder;
    for (int i = 0; i != 6; ++i)
        builder.push(100 - i, 0.0f);
    const auto& ring = builder.ring;
    assert(std::fabs((record_backtrack_score(ring, 0) - record_safety_penalty(ring, 0)) -
                     0.0f) < 0.01f);
    assert(std::fabs((record_backtrack_score(ring, 3) - record_safety_penalty(ring, 3)) -
                     3.0f * skeet::rage::record_backtrack_freshness_per_tick) < 0.01f);
    assert(record_backtrack_score(ring, 99) == std::numeric_limits<float>::max());
}

void test_fresh_sprint_vs_stale_standing() {
    // Ages 0..6 sprinting (250 u/s, 4u steps), ages 7..13 standing at
    // the sprint start point. Pure penalty prefers any standing record;
    // the combined score prefers the fresh standing record (age 7)
    // over the sprinting newest, but the newest sprinting record over
    // a stale standing record 12 ticks back.
    RingBuilder builder;
    for (int i = 0; i != 14; ++i) {
        const float x = i <= 6 ? 60.0f - 4.0f * float(i) : 36.0f;
        const float vx = i <= 6 ? 250.0f : 0.0f;
        builder.push(100 - i, 0.0f, x, vx);
    }
    const auto& ring = builder.ring;
    const float fresh_sprint = record_backtrack_score(ring, 0);
    const float fresh_standing = record_backtrack_score(ring, 7);
    const float stale_standing = record_backtrack_score(ring, 12);
    assert(fresh_sprint > 50.0f); // velocity + displacement terms
    assert(fresh_standing < fresh_sprint);
    assert(stale_standing > fresh_sprint);
    // Raw penalty alone would still pick the stale record - the score
    // is what brings freshness back in.
    assert(record_safety_penalty(ring, 12) < record_safety_penalty(ring, 0));
}

void test_manual_switch_settled_newest_wins() {
    // Newest -> oldest yaw: 60, 60, 60, 0, 0 - the enemy just manually
    // switched sides and settled. The settled newest record (face on
    // the new side, stable pose) beats both boundary ticks.
    RingBuilder builder;
    for (int i = 0; i != 5; ++i)
        builder.push(100 - i, i < 3 ? 60.0f : 0.0f);
    const auto& ring = builder.ring;
    const float newest = record_backtrack_score(ring, 0);
    assert(newest < record_backtrack_score(ring, 2)); // new-side boundary
    assert(newest < record_backtrack_score(ring, 3)); // old-side boundary
}

void test_fake_flick_still_avoided() {
    // One-tick yaw spike at age 2 between agreeing neighbours: bait
    // pose, must stay worst under the combined score too.
    RingBuilder builder;
    for (int i = 0; i != 5; ++i)
        builder.push(100 - i, i == 2 ? 90.0f : 0.0f);
    const auto& ring = builder.ring;
    assert(record_backtrack_score(ring, 2) > record_backtrack_score(ring, 1) + 50.0f);
    assert(record_backtrack_score(ring, 2) > record_backtrack_score(ring, 3) + 50.0f);
}
} // namespace

int main() {
    test_score_composition();
    test_fresh_sprint_vs_stale_standing();
    test_manual_switch_settled_newest_wins();
    test_fake_flick_still_avoided();
    std::printf("record backtrack score (fix131): all checks passed\n");
    return 0;
}
