#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>

namespace skeet::rage {
// fix109: predictive R8 Revolver cocking (pure logic, host-testable).
//
// The legacy path held attack1 every command (cocking constantly) and
// pressed attack2 as soon as the cock finished, regardless of whether a
// shot was actually available on that tick - at low FPS / big choke gaps
// that released shots with stale angles into the ground or a wall.
//
// Instead, per-enemy tracks (motion from the latest lag record, last
// evaluated hitchance/damage/minimums from acquisition) are extrapolated
// over the cock duration (~0.23125s). Cocking starts only when a viable
// shot tick is predicted within the cock window, and the attack2 release
// is held (a few ticks) until the predicted opportunity tick instead of
// firing blindly. All timing is tick-based, so frame-rate gaps only widen
// the required hitchance margin (chance_penalty), they do not shift the
// deadline arithmetic.
inline constexpr float revolver_cock_delay_seconds = 0.23125f; // == EntityCommandState::revolver_delay
inline constexpr float revolver_gravity = 800.0f;
inline constexpr std::int32_t revolver_release_grace_ticks = 6;
// fix113: cocking starts this many ticks before the cock window would
// strictly require it, so the hammer is already cocked when the peek
// starts instead of only beginning to click at the peek moment.
inline constexpr std::int32_t revolver_cock_lead_ticks = 16;
inline constexpr float revolver_max_track_age_seconds = 1.0f;

struct RevolverTrack {
    bool valid = false;
    std::array<float, 3> origin{};   // last lag-record origin
    std::array<float, 3> velocity{}; // last lag-record velocity
    std::array<float, 3> point{};    // last evaluated aim point (world)
    bool has_point = false;
    std::int32_t sim_tick = 0;       // simulation tick of origin/velocity
    std::uint32_t player_flags = 0;  // record player_flags (bit0 = on ground)
    std::int32_t health = 0;
    float chance = -1.0f;            // last evaluated hitchance, -1 unknown
    std::int32_t damage = 0;
    bool has_damage = false;
    float min_chance = 0.5f;         // per-weapon minimums at last evaluation
    std::int32_t min_damage = 0;
    bool has_mins = false;
    std::int32_t seen_tick = -1000000; // tick_base when chance/damage were set
};

struct RevolverLocalSnapshot {
    bool valid = false;
    std::array<float, 3> origin{};
    std::array<float, 3> velocity{};
    std::int32_t tick = 0;
};

struct RevolverCockState {
    bool cocking = false;
    std::int32_t target_slot = -1; // tracks[] slot (entity_index & 63)
    std::int32_t start_tick = 0;
    std::int32_t deadline_tick = 0;
    std::int32_t ready_since = -1; // first tick the mechanical cock-complete condition held
    std::int32_t last_phase2_tick = -1000000;
    RevolverLocalSnapshot local{};
    std::array<RevolverTrack, 64> tracks{};
};

struct RevolverPrediction {
    bool any_track = false;
    std::int32_t opportunity_tick = -1;
    std::int32_t slot = -1;
};

inline std::int32_t revolver_cock_ticks(float interval) noexcept {
    if (!(interval > 0.0f) || !std::isfinite(interval))
        return 0;
    const float exact = revolver_cock_delay_seconds / interval;
    auto ticks = std::int32_t(exact);
    if (float(ticks) < exact)
        ++ticks;
    return ticks < 1 ? 1 : ticks;
}

inline std::array<float, 3> revolver_predict_point(const std::array<float, 3>& base,
                                                   const RevolverTrack& track,
                                                   float dt) noexcept {
    std::array<float, 3> result{base[0] + track.velocity[0] * dt,
                                base[1] + track.velocity[1] * dt, base[2]};
    if ((track.player_flags & 1u) == 0) {
        // Airborne: closed-form gravity arc (mirrors dormant prediction).
        result[2] += track.velocity[2] * dt - 0.5f * revolver_gravity * dt * dt;
    } else {
        result[2] += track.velocity[2] * dt;
    }
    return result;
}

// Is a shot on `track` viable at `tick`? Three cases:
//  A) the enemy was hittable at the last evaluation and the lethal /
//     minimum-damage + hitchance gates still pass at the predicted pose;
//  B) the enemy is peeking: moving toward the local player fast enough
//     that he will be in the open by then;
//  C) own peek: the local player is moving toward the predicted enemy
//     point and that point is inside the current view cone.
inline bool revolver_track_viable(const RevolverTrack& track, const RevolverLocalSnapshot& local,
                                  const std::array<float, 3>* view_dir, std::int32_t tick,
                                  float interval, float chance_penalty) noexcept {
    if (!track.valid || !local.valid || !(interval > 0.0f))
        return false;
    const std::int32_t enemy_dt_ticks = tick - track.sim_tick;
    if (enemy_dt_ticks < 0)
        return false;
    const float enemy_dt = float(enemy_dt_ticks) * interval;
    if (!(enemy_dt <= revolver_max_track_age_seconds))
        return false;
    for (float value : track.origin)
        if (!std::isfinite(value))
            return false;
    for (float value : track.velocity)
        if (!std::isfinite(value))
            return false;

    const auto enemy = revolver_predict_point(track.origin, track, enemy_dt);
    const auto point = track.has_point
                           ? revolver_predict_point(track.point, track, enemy_dt)
                           : std::array<float, 3>{enemy[0], enemy[1], enemy[2] + 48.0f};

    const float local_dt = float(tick - local.tick) * interval;
    if (local_dt < -0.1f || local_dt > revolver_max_track_age_seconds)
        return false;
    const float clamped_local_dt = local_dt < 0.0f ? 0.0f : local_dt;
    const std::array<float, 3> eye{local.origin[0] + local.velocity[0] * clamped_local_dt,
                                   local.origin[1] + local.velocity[1] * clamped_local_dt,
                                   local.origin[2] + local.velocity[2] * clamped_local_dt + 64.0f};
    const float dx = point[0] - eye[0];
    const float dy = point[1] - eye[1];
    const float dz = point[2] - eye[2];
    const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (!(dist > 20.0f && dist < 3000.0f))
        return false;

    // Damage gate: unknown damage (pure peek prediction) passes; known
    // damage must clear the per-weapon minimum from the last evaluation.
    if (track.has_damage && track.has_mins && track.damage < track.min_damage)
        return false;
    const bool lethal =
        track.has_damage && track.health > 0 && track.damage >= track.health;

    // Case A: recently hittable with passing hitchance. A lethal shot
    // ("выбить") tolerates a somewhat lower chance - one less miss to
    // re-cock through.
    if (track.chance >= 0.0f) {
        const std::int32_t seen_age = tick - track.seen_tick;
        if (seen_age >= 0 && seen_age <= 48) {
            float required = (track.has_mins ? track.min_chance : 0.5f) + chance_penalty;
            if (lethal)
                required -= 0.15f;
            if (required < 0.0f)
                required = 0.0f;
            if (track.chance >= required)
                return true;
        }
    }

    const float inv_dist = 1.0f / dist;
    const float ux = dx * inv_dist;
    const float uy = dy * inv_dist;
    const float speed = std::sqrt(track.velocity[0] * track.velocity[0] +
                                  track.velocity[1] * track.velocity[1]);
    const float closing = -(track.velocity[0] * ux + track.velocity[1] * uy);
    // Case B: enemy peeking toward the local player.
    if (speed > 40.0f && dist < 1500.0f) {
        if (closing > 0.45f * speed)
            return true;
    }
    // Case C: own peek into the view cone.
    const float view_cos =
        view_dir ? ((*view_dir)[0] * ux + (*view_dir)[1] * uy + (*view_dir)[2] * dz * inv_dist)
                 : 0.0f;
    if (view_dir) {
        const float own_closing = local.velocity[0] * ux + local.velocity[1] * uy;
        if (own_closing > 60.0f && view_cos > 0.951f && dist < 1800.0f)
            return true;
        // Case D (fix113): enemy peeking across a stationary crosshair.
        // Standing still holding an angle, cases A-C never fire until the
        // enemy is already hittable - by then the cock just started and
        // the peek is over. A moving enemy whose predicted point sits in
        // a tight cone around the view direction (and is not running
        // away) is the opportunity: release on the tick he crosses it.
        if (speed > 40.0f && view_cos > 0.996f && closing > -0.25f * speed)
            return true;
    }
    return false;
}

inline RevolverPrediction revolver_predict_opportunity(
    const RevolverCockState& state, std::int32_t from_tick, std::int32_t horizon_ticks,
    float interval, const std::array<float, 3>* view_dir, float chance_penalty) noexcept {
    RevolverPrediction out;
    if (!(interval > 0.0f))
        return out;
    for (const auto& track : state.tracks) {
        if (!track.valid)
            continue;
        const std::int32_t age = from_tick - track.sim_tick;
        if (age >= 0 && float(age) * interval <= revolver_max_track_age_seconds)
            out.any_track = true;
    }
    if (horizon_ticks < 0)
        horizon_ticks = 0;
    for (std::int32_t tick = from_tick; tick <= from_tick + horizon_ticks; ++tick) {
        for (std::int32_t slot = 0; slot < 64; ++slot) {
            if (revolver_track_viable(state.tracks[slot], state.local, view_dir, tick, interval,
                                      chance_penalty)) {
                out.opportunity_tick = tick;
                out.slot = slot;
                return out;
            }
        }
    }
    return out;
}

// Start cocking now when the predicted opportunity lands inside the cock
// window plus the fix113 lead: finishing the cock at now+cock_ticks must
// not be (much) later than the opportunity tick, so the shot is released
// on the first viable tick - the revolver is already cocked when the peek
// happens, with lead ticks to spare for prediction error.
inline bool revolver_should_start_cock(const RevolverPrediction& prediction, std::int32_t now,
                                       std::int32_t cock_ticks,
                                       std::int32_t lead_ticks = revolver_cock_lead_ticks) noexcept {
    return prediction.opportunity_tick >= 0 &&
           (prediction.opportunity_tick - cock_ticks - lead_ticks) <= now;
}

// Release checks the cocking target (or any track) at now / now+1: firing
// one tick ahead of a predicted peek beats firing a tick late into cover.
inline bool revolver_release_viable(const RevolverCockState& state, std::int32_t now,
                                    float interval, const std::array<float, 3>* view_dir,
                                    float chance_penalty) noexcept {
    for (std::int32_t tick = now; tick <= now + 1; ++tick) {
        if (state.target_slot >= 0 && state.target_slot < 64) {
            if (revolver_track_viable(state.tracks[state.target_slot], state.local, view_dir,
                                      tick, interval, chance_penalty))
                return true;
        } else {
            for (const auto& track : state.tracks)
                if (revolver_track_viable(track, state.local, view_dir, tick, interval,
                                          chance_penalty))
                    return true;
        }
    }
    return false;
}
} // namespace skeet::rage
