// Host checks for the predictive R8 cocking logic (fix109).
// Deterministic synthetic tracks; no game, no engine, no network.
//
// Build and run:
//   g++ -std=c++20 -O2 -Iinclude tools/tests/revolver_predict.cpp -o /tmp/revolver_predict
//   /tmp/revolver_predict
#include "skeet/rage/revolver_predict.hpp"
#include <cassert>
#include <cmath>
#include <cstdio>

namespace {
using namespace skeet::rage;

constexpr float interval64 = 1.0f / 64.0f;

RevolverLocalSnapshot local_at(std::array<float, 3> origin, std::array<float, 3> velocity,
                               std::int32_t tick) {
    return {true, origin, velocity, tick};
}

RevolverTrack track_at(std::array<float, 3> origin, std::array<float, 3> velocity,
                       std::int32_t sim_tick) {
    RevolverTrack track;
    track.valid = true;
    track.origin = origin;
    track.velocity = velocity;
    track.sim_tick = sim_tick;
    track.player_flags = 1; // on ground
    return track;
}

// Enemy standing in the open, last evaluation passed hitchance+damage:
// viable now, and cocking should start immediately (the shot lands one
// cock duration later at the predicted pose).
void test_hittable_stationary() {
    RevolverCockState state;
    state.local = local_at({0, 0, 0}, {0, 0, 0}, 1000);
    auto track = track_at({500, 0, 0}, {0, 0, 0}, 1000);
    track.has_point = true;
    track.point = {500, 0, 48};
    track.chance = 0.9f;
    track.damage = 80;
    track.has_damage = true;
    track.health = 100;
    track.min_chance = 0.5f;
    track.min_damage = 10;
    track.has_mins = true;
    track.seen_tick = 1000;
    state.tracks[5] = track;

    const auto prediction = revolver_predict_opportunity(state, 1000, 64, interval64, nullptr, 0.0f);
    assert(prediction.any_track);
    assert(prediction.opportunity_tick == 1000);
    assert(prediction.slot == 5);
    assert(revolver_should_start_cock(prediction, 1000, revolver_cock_ticks(interval64)));
}

// Known chance below the minimum and not lethal: never viable stationary.
void test_low_chance_rejected() {
    RevolverCockState state;
    state.local = local_at({0, 0, 0}, {0, 0, 0}, 1000);
    auto track = track_at({500, 0, 0}, {0, 0, 0}, 1000);
    track.chance = 0.3f;
    track.damage = 80;
    track.has_damage = true;
    track.health = 100;
    track.min_chance = 0.5f;
    track.min_damage = 10;
    track.has_mins = true;
    track.seen_tick = 1000;
    state.tracks[5] = track;
    const auto prediction = revolver_predict_opportunity(state, 1000, 64, interval64, nullptr, 0.0f);
    assert(prediction.opportunity_tick == -1);
}

// Lethal damage ("выбить") tolerates chance down to min-0.15, no lower.
void test_lethal_margin() {
    RevolverCockState state;
    state.local = local_at({0, 0, 0}, {0, 0, 0}, 1000);
    auto track = track_at({500, 0, 0}, {0, 0, 0}, 1000);
    track.damage = 100;
    track.has_damage = true;
    track.health = 100;
    track.min_chance = 0.5f;
    track.min_damage = 10;
    track.has_mins = true;
    track.seen_tick = 1000;
    state.tracks[5] = track;

    track.chance = 0.4f; // >= 0.5 - 0.15
    state.tracks[5] = track;
    assert(revolver_track_viable(track, state.local, nullptr, 1000, interval64, 0.0f));
    track.chance = 0.3f; // below even the lethal margin
    assert(!revolver_track_viable(track, state.local, nullptr, 1000, interval64, 0.0f));
}

// Low-FPS chance penalty: a marginal chance passes at gap=1 but is
// rejected once the tick gap penalty applies.
void test_low_fps_penalty() {
    RevolverCockState state;
    state.local = local_at({0, 0, 0}, {0, 0, 0}, 1000);
    auto track = track_at({500, 0, 0}, {0, 0, 0}, 1000);
    track.chance = 0.55f;
    track.damage = 80;
    track.has_damage = true;
    track.health = 100;
    track.min_chance = 0.5f;
    track.min_damage = 10;
    track.has_mins = true;
    track.seen_tick = 1000;
    assert(revolver_track_viable(track, state.local, nullptr, 1000, interval64, 0.0f));
    assert(!revolver_track_viable(track, state.local, nullptr, 1000, interval64, 0.10f));
}

// Damage below the per-weapon minimum rejects even at 100% chance.
void test_damage_gate() {
    RevolverCockState state;
    state.local = local_at({0, 0, 0}, {0, 0, 0}, 1000);
    auto track = track_at({500, 0, 0}, {0, 0, 0}, 1000);
    track.chance = 1.0f;
    track.damage = 5;
    track.has_damage = true;
    track.health = 100;
    track.min_chance = 0.5f;
    track.min_damage = 10;
    track.has_mins = true;
    track.seen_tick = 1000;
    assert(!revolver_track_viable(track, state.local, nullptr, 1000, interval64, 0.0f));
}

// Enemy peeking: strafing toward the local player from the side, no
// evaluation data yet. Predicted viable while closing; a stationary
// enemy off-view is not, and neither is one running away.
void test_enemy_peek() {
    RevolverCockState state;
    state.local = local_at({0, 0, 0}, {0, 0, 0}, 1000);

    // Enemy at (600, 400) running straight at the local player.
    auto closing_track = track_at({600, 400, 0}, {-180, -120, 0}, 1000);
    assert(revolver_track_viable(closing_track, state.local, nullptr, 1000, interval64, 0.0f));

    // Same position, running away.
    auto fleeing = track_at({600, 400, 0}, {180, 120, 0}, 1000);
    assert(!revolver_track_viable(fleeing, state.local, nullptr, 1000, interval64, 0.0f));

    // Stationary, no evaluation data, no view direction: nothing to go on.
    auto still = track_at({600, 400, 0}, {0, 0, 0}, 1000);
    assert(!revolver_track_viable(still, state.local, nullptr, 1000, interval64, 0.0f));
}

// Own peek: local player strafing toward a stationary enemy who sits
// inside the view cone - viable only while actually moving that way.
void test_own_peek() {
    const std::array<float, 3> view{1, 0, 0}; // looking +x
    auto still = track_at({800, 30, 0}, {0, 0, 0}, 1000);

    RevolverCockState moving;
    moving.local = local_at({0, 0, 0}, {200, 0, 0}, 1000);
    assert(revolver_track_viable(still, moving.local, &view, 1000, interval64, 0.0f));

    RevolverCockState idle;
    idle.local = local_at({0, 0, 0}, {0, 0, 0}, 1000);
    assert(!revolver_track_viable(still, idle.local, &view, 1000, interval64, 0.0f));

    // Moving the wrong way (counter-strafe away) is not a peek.
    RevolverCockState away;
    away.local = local_at({0, 0, 0}, {-200, 0, 0}, 1000);
    assert(!revolver_track_viable(still, away.local, &view, 1000, interval64, 0.0f));
}

// Stale tracks (record older than 1s) are neither viable nor counted.
void test_stale_track() {
    RevolverCockState state;
    state.local = local_at({0, 0, 0}, {0, 0, 0}, 2000);
    auto track = track_at({500, 0, 0}, {0, 0, 0}, 1000); // 1000 ticks old
    track.chance = 1.0f;
    track.seen_tick = 1000;
    state.tracks[5] = track;
    const auto prediction = revolver_predict_opportunity(state, 2000, 16, interval64, nullptr, 0.0f);
    assert(!prediction.any_track);
    assert(prediction.opportunity_tick == -1);
}

// Cock start timing: an opportunity one cock-duration out starts cocking
// now; one far beyond the horizon does not.
void test_cock_timing() {
    const std::int32_t cock_ticks = revolver_cock_ticks(interval64);
    assert(cock_ticks == 15); // ceil(0.23125 * 64) = 15
    assert(revolver_cock_ticks(1.0f / 128.0f) == 30);

    RevolverPrediction near;
    near.opportunity_tick = 1000 + cock_ticks;
    assert(revolver_should_start_cock(near, 1000, cock_ticks));

    RevolverPrediction far;
    far.opportunity_tick = 1000 + cock_ticks + 40; // beyond the 32-tick lead (fix120)
    assert(!revolver_should_start_cock(far, 1000, cock_ticks));

    RevolverPrediction none;
    assert(!revolver_should_start_cock(none, 1000, cock_ticks));

    // fix113: the lead - an opportunity up to cock+lead ticks out
    // already starts the cock; one tick further does not.
    // fix120 (user request): lead is now 32 ticks, plus a 32-tick wider
    // scan horizon (revolver_prediction_extra_ticks).
    assert(revolver_cock_lead_ticks == 32);
    assert(revolver_prediction_extra_ticks == 32);
    RevolverPrediction lead_edge;
    lead_edge.opportunity_tick = 1000 + cock_ticks + revolver_cock_lead_ticks;
    assert(revolver_should_start_cock(lead_edge, 1000, cock_ticks));
    RevolverPrediction lead_out;
    lead_out.opportunity_tick = lead_edge.opportunity_tick + 1;
    assert(!revolver_should_start_cock(lead_out, 1000, cock_ticks));

    // fix119: suppression only for a concrete future opportunity. No
    // opportunity predicted (standing still, enemies on the map but no
    // case A-D) must fall back to the legacy cock cycle, not block it.
    assert(!revolver_cock_suppressed(none, 1000, cock_ticks));
    assert(revolver_cock_suppressed(far, 1000, cock_ticks));
    assert(revolver_cock_suppressed(lead_out, 1000, cock_ticks));
    assert(!revolver_cock_suppressed(near, 1000, cock_ticks));
    assert(!revolver_cock_suppressed(lead_edge, 1000, cock_ticks));
}

// fix113 case D: stationary local player holding an angle; a moving enemy
// predicted inside the tight view cone is viable even with no evaluation
// data and no own movement. Running away inside the cone is not.
void test_peek_into_stationary_crosshair() {
    const std::array<float, 3> view{1, 0, 0};
    const RevolverLocalSnapshot local = local_at({0, 0, 0}, {0, 0, 0}, 1000);

    // Enemy at (800, 60) moving diagonally toward the player side.
    auto peek = track_at({800, 60, 0}, {-150, -100, 0}, 1000);
    assert(revolver_track_viable(peek, local, &view, 1000, interval64, 0.0f));

    // Same spot, running away from the player: not a peek.
    auto flee = track_at({800, 60, 0}, {150, 100, 0}, 1000);
    assert(!revolver_track_viable(flee, local, &view, 1000, interval64, 0.0f));

    // Stationary enemy predicted far outside the tight cone: nothing.
    auto wide = track_at({800, 400, 0}, {0, 0, 0}, 1000);
    assert(!revolver_track_viable(wide, local, &view, 1000, interval64, 0.0f));
}

// Airborne enemy: gravity arc prediction keeps the point sane (falls
// below the launch origin after half a second), still viable hittable.
void test_airborne_prediction() {
    RevolverTrack track = track_at({500, 0, 300}, {0, 0, 200}, 1000);
    track.player_flags = 0; // airborne
    const auto point = revolver_predict_point(track.origin, track, 0.5f);
    const float expected = 300.0f + 200.0f * 0.5f - 0.5f * 800.0f * 0.25f;
    assert(std::fabs(point[2] - expected) < 0.01f);
}

} // namespace

int main() {
    test_hittable_stationary();
    test_low_chance_rejected();
    test_lethal_margin();
    test_low_fps_penalty();
    test_damage_gate();
    test_enemy_peek();
    test_own_peek();
    test_stale_track();
    test_cock_timing();
    test_peek_into_stationary_crosshair();
    test_airborne_prediction();
    std::printf("revolver_predict: all checks passed\n");
    return 0;
}
