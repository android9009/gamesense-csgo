#pragma once
#include "skeet/lagcomp/history.hpp"
#include "skeet/resolver_runtime/build_validation.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>

namespace skeet::lagcomp {
inline bool record_geometry_valid(const LagRecord& record) noexcept {
    if (!(record.header.flags & 4u) || !std::isfinite(record.header.animation_yaw) ||
        !std::isfinite(record.header.duck_amount) ||
        !resolver_runtime::complete_hitbox_matrices(19, record.matrices))
        return false;
    if (record.header.flags & 0x80u)
        for (const auto& alternative : record.alternatives)
            if (!resolver_runtime::complete_hitbox_matrices(19, alternative.matrices))
                return false;
    return true;
}
inline bool record_time_valid(const LagRecord& record, const HistoryTickTiming& input) noexcept {
    const auto timing = resolve_history_tick_timing(input);
    if (!(record.header.flags & 4u) || !(timing.interval > 0.0f) ||
        !std::isfinite(timing.interval) || !std::isfinite(timing.current_time) ||
        !std::isfinite(timing.latency_198) || !std::isfinite(timing.interpolation) ||
        timing.maximum_unlag_ms < 0)
        return false;
    for (float value : record.header.origin)
        if (!std::isfinite(value))
            return false;
    for (float value : record.header.velocity)
        if (!std::isfinite(value))
            return false;
    const double maximum = double(timing.maximum_unlag_ms) * 0.001;
    const double correction =
        std::clamp(double(timing.latency_198) + timing.interpolation, 0.0, maximum);
    const double sample = double(record.header.simulation_tick) * timing.interval;
    if (std::fabs((double(timing.current_time) - sample) - correction) > 0.2)
        return false;
    const auto clock_tick = std::int64_t(timing.tick_d4) + timing.tick_18c;
    const double clock = double(clock_tick) * timing.interval;
    // Keep fractional seconds. Truncating this clock to whole seconds admits
    // up to almost one extra second of history near a second boundary.
    return sample >= clock - maximum && sample <= clock + timing.interval;
}
// fix122: fatality-style defensive predict (lag_compensation.cpp
// valid_simtime / run_extrapolation, adapted to skeet timing inputs).
// latency is the one-way netchannel latency (latency_198), so the
// round-trip used for the possible-future allowance is 2*latency; the
// correction window itself stays latency+lerp, matching
// record_time_valid/history_tick_window in this engine.
struct DefensivePredictTiming {
    float current_time = 0.0f;
    float latency = 0.0f;
    float interpolation = 0.0f;
    float interval = 0.0f;
    std::int32_t maximum_unlag_ms = 0;
    std::int32_t last_server_tick = 0;
    bool double_tap_active = false;
};
inline std::int32_t defensive_predict_sub(std::int32_t first, std::int32_t second) noexcept {
    return std::bit_cast<std::int32_t>(std::uint32_t(first) - std::uint32_t(second));
}
inline std::int32_t defensive_predict_ticks_of(float time, float interval) noexcept {
    return std::int32_t(time / interval + 0.5f);
}
inline bool valid_defensive_simtime(float simtime, const DefensivePredictTiming& timing) noexcept {
    if (!(timing.interval > 0.0f) || !std::isfinite(timing.interval) ||
        !std::isfinite(simtime) || !std::isfinite(timing.current_time) ||
        !std::isfinite(timing.latency) || !std::isfinite(timing.interpolation) ||
        timing.maximum_unlag_ms < 0)
        return false;
    const float maximum_unlag = float(timing.maximum_unlag_ms) * 0.001f;
    const float rtt = 2.0f * timing.latency;
    const auto possible_future_tick =
        timing.last_server_tick + defensive_predict_ticks_of(rtt, timing.interval) + 8;
    const float deadtime = float(timing.last_server_tick) * timing.interval + rtt - maximum_unlag;
    if (simtime <= deadtime)
        return false;
    if (defensive_predict_ticks_of(simtime + timing.interpolation, timing.interval) >
        possible_future_tick)
        return false;
    const float correct = std::clamp(timing.latency + timing.interpolation, 0.0f, maximum_unlag);
    if (timing.double_tap_active) {
        const float delta1 = correct - (timing.current_time - timing.interval - simtime);
        const float delta2 = correct - (timing.current_time + timing.interval - simtime);
        return std::fabs(delta1) < 0.2f && std::fabs(delta2) < 0.2f;
    }
    return std::fabs(correct - (timing.current_time - simtime)) < 0.2f;
}
// How many ticks to extrapolate the newest record under defensive
// predict: ticks_behind rounded down to whole lag chunks (the enemy's
// update cadence), first chunk count whose future simtime validates,
// capped by the possible-future tick and 64. Falls back to the
// to-server-position amount (rtt ticks + ticks behind, chunk rounded)
// when no future simtime validates - fatality's server-position branch.
inline std::int32_t defensive_predict_ticks(std::int32_t newest_simulation_tick,
                                            std::int32_t previous_simulation_tick,
                                            const DefensivePredictTiming& timing) noexcept {
    if (!(timing.interval > 0.0f) || !std::isfinite(timing.interval))
        return 0;
    const auto lag = defensive_predict_sub(newest_simulation_tick, previous_simulation_tick);
    if (lag < 1 || lag >= 18)
        return 0;
    const auto ticks_behind =
        std::clamp(defensive_predict_sub(timing.last_server_tick, newest_simulation_tick), 0, 64);
    const float rtt = 2.0f * timing.latency;
    const auto possible_future_tick =
        timing.last_server_tick + defensive_predict_ticks_of(rtt, timing.interval) + 8;
    const auto max_future_ticks =
        possible_future_tick -
        defensive_predict_ticks_of(float(newest_simulation_tick) * timing.interval +
                                       timing.interpolation,
                                   timing.interval);
    if (max_future_ticks <= 0)
        return 0;
    const float newest_time = float(newest_simulation_tick) * timing.interval;
    for (std::int32_t i = 1; i <= max_future_ticks; ++i) {
        const auto amount = std::clamp(((i + ticks_behind) / lag) * lag, 0, 64);
        if (amount > max_future_ticks)
            continue;
        if (valid_defensive_simtime(newest_time + float(amount) * timing.interval, timing))
            return amount;
    }
    const auto server_position = std::clamp(
        ((defensive_predict_ticks_of(rtt, timing.interval) + ticks_behind) / lag) * lag, 0, 64);
    return server_position < max_future_ticks ? server_position : max_future_ticks;
}
// Breaking lag compensation (fatality is_breaking_lagcomp adapted):
// origin jump over 64 units squared, or simtime went backwards (tickbase
// shift) while either record moves faster than 250 u/s.
inline bool defensive_predict_breaking(const RecordRing& ring) noexcept {
    if (ring.count < 2)
        return false;
    const auto& newest = ring.at(0).header;
    const auto& previous = ring.at(1).header;
    float squared = 0.0f;
    for (unsigned axis = 0; axis < 3; ++axis) {
        const auto delta = newest.origin[axis] - previous.origin[axis];
        squared += delta * delta;
    }
    if (!std::isfinite(squared) || squared > 4096.0f)
        return true;
    if (defensive_predict_sub(newest.simulation_tick, previous.simulation_tick) > 0)
        return false;
    const auto speed2 = [](const Vector& velocity) noexcept {
        return velocity[0] * velocity[0] + velocity[1] * velocity[1];
    };
    return speed2(newest.velocity) > 250.0f * 250.0f ||
           speed2(previous.velocity) > 250.0f * 250.0f;
}
inline bool record_precedes_discontinuity(const RecordRing& history, std::int32_t tick) noexcept {
    if (history.count > history.records.size())
        return true;
    for (std::uint32_t age = 1; age < history.count; ++age) {
        const auto& newer = history.at(age - 1).header;
        const auto& older = history.at(age).header;
        if (newer.simulation_tick <= older.simulation_tick)
            return true;
        if (tick >= newer.simulation_tick)
            break;
        if (newer.flags & 0x200u)
            return true;
        float squared = 0.0f;
        for (unsigned axis = 0; axis < 3; ++axis) {
            const auto delta = newer.origin[axis] - older.origin[axis];
            squared += delta * delta;
        }
        if (!std::isfinite(squared) || squared > 4096.0f)
            return true;
    }
    return false;
}
}
