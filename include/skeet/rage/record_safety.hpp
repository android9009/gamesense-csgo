#pragma once
#include "skeet/lagcomp/history.hpp"

namespace skeet::rage {
// Flick / fake-flick heuristics for backtrack records.
//
// Enemy defensive anti-aim shows up in the record ring as one of two shapes:
//  * fake flick / one-tick flick (Molarity-style: cmd.yaw snapped to a large
//    value for a single tick every N ticks) - the record's yaw differs from
//    BOTH neighbours while the neighbours agree with each other;
//  * defensive flip / sustained flick (Astral, Hysteria, Halflife: real yaw
//    side switched when shot at, or yaw swept over several ticks) - the yaw
//    changes between two runs of records, so no single record is a spike.
// The first shape is a pose that existed for one tick only and is bait; the
// second is a pose boundary that must not be interpolated across.
inline constexpr float record_yaw_spike_degrees = 30.0f;
inline constexpr float record_yaw_agree_degrees = 15.0f;
inline constexpr float record_pitch_flip_degrees = 30.0f;
inline constexpr float record_origin_cut_units = 64.0f;

// Absolute yaw difference in degrees, wrapped to [0, 180]. A non-finite input
// is reported as maximally different so it can never look like a stable pose.
float record_yaw_distance(float first, float second) noexcept;
// True when the record at `age` is a single-tick yaw spike between two
// agreeing neighbours (fake flick / flick tick). Both neighbours must be in the
// same continuous segment (no teleport / choke break).
bool record_is_yaw_spike(const lagcomp::RecordRing& ring, std::uint32_t age) noexcept;
// fix87: backtrack safety penalty of a history record (lower = easier
// safe-point hit). Shared by candidate selection and tick ordering.
float record_safety_penalty(const lagcomp::RecordRing& ring, std::uint32_t age) noexcept;
// fix131: backtrack choice score = safety penalty + freshness weight per
// tick from the newest record. Pure penalty preferred stale standing
// poses (up to the full 0.2s window) over the freshest record; pure
// recency ignores pose stability (fake flicks, manual-switch boundary
// ticks). The combined score picks the newest record that is still
// safe/easy to hit: a settled pose within a few ticks beats a fresh
// sprint/flick record, but a stale standing pose loses once its age
// charge outweighs the fresh record's instability. Lower is better.
inline constexpr float record_backtrack_freshness_per_tick = 4.0f;
float record_backtrack_score(const lagcomp::RecordRing& ring, std::uint32_t age) noexcept;
} // namespace skeet::rage