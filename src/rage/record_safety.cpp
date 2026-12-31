#include "skeet/rage/record_safety.hpp"
#include <cmath>
#include <limits>

namespace skeet::rage {
namespace {
bool same_segment(const lagcomp::LagRecordHeader& first,
                  const lagcomp::LagRecordHeader& second) noexcept {
    const float x = first.origin[0] - second.origin[0];
    const float y = first.origin[1] - second.origin[1];
    const float z = first.origin[2] - second.origin[2];
    const float distance = std::sqrt((y * y + x * x) + z * z);
    return std::isfinite(distance) && distance <= record_origin_cut_units;
}
} // namespace

float record_yaw_distance(float first, float second) noexcept {
    if (!std::isfinite(first) || !std::isfinite(second))
        return 180.0f;
    return std::fabs(std::remainder(first - second, 360.0f));
}

bool record_is_yaw_spike(const lagcomp::RecordRing& ring, std::uint32_t age) noexcept {
    if (ring.count > ring.records.size() || age == 0 || age + 1u >= ring.count)
        return false;
    const auto& record = ring.at(age).header;
    const auto& newer = ring.at(age - 1u).header;
    const auto& older = ring.at(age + 1u).header;
    if (!same_segment(record, newer) || !same_segment(record, older) ||
        !same_segment(newer, older))
        return false;
    if (record_yaw_distance(record.animation_yaw, newer.animation_yaw) <=
        record_yaw_spike_degrees)
        return false;
    if (record_yaw_distance(record.animation_yaw, older.animation_yaw) <=
        record_yaw_spike_degrees)
        return false;
    // Neighbours agree with each other: the pose existed for one tick only.
    return record_yaw_distance(newer.animation_yaw, older.animation_yaw) <=
           record_yaw_agree_degrees;
}

// fix87: «безопасность» рекорда для бэктрека — чем меньше штраф, тем легче
// попасть: стоячая стабильная поза (низкая скорость, малые сдвиги origin и
// yaw к соседям) выигрывает у свежего спринта и у джиттер-флипов. Возраст
// рекорда — только слабый тай-брейк в пользу свежести.
// fix98: фик-флик (yaw-спайк на один тик) штрафуется сам и не портит оценку
// соседних стабильных поз; разрыв origin и флип pitch тоже учитываются.
float record_safety_penalty(const lagcomp::RecordRing& ring, std::uint32_t age) noexcept {
    if (ring.count > ring.records.size() || age >= ring.count)
        return std::numeric_limits<float>::max();
    const auto& header = ring.at(age).header;
    const float vx = header.velocity[0], vy = header.velocity[1];
    float penalty = std::sqrt(vx * vx + vy * vy) * 0.15f;
    if (!std::isfinite(penalty))
        penalty = 1.0e6f;
    const auto newest = ring.at(0).header.simulation_tick;
    penalty += float(std::uint32_t(newest) - std::uint32_t(header.simulation_tick)) * 0.6f;
    // The record existed for a single tick between two identical poses: the
    // resolver's pose on it is bait (fake flick), never a preferred target.
    if (record_is_yaw_spike(ring, age))
        penalty += 100.0f;
    // simtime regression marker (fix89/fix90 dropped the term): the first
    // record after a tickbase shift is where the ghost pose lives.
    if ((header.flags & 0x200U) != 0)
        penalty += 30.0f;
    float displacement = -1.0f, yaw_instability = -1.0f, pitch_instability = -1.0f;
    const auto consider = [&](std::uint32_t neighbor_age) {
        const auto& other = ring.at(neighbor_age).header;
        // A teleport / choke-flush break ends the segment; the pose on the
        // other side says nothing about this record.
        if (!same_segment(header, other))
            return;
        // A fake flick next door is bait too: comparing against it would
        // penalize the stable pose the enemy actually held.
        if (record_is_yaw_spike(ring, neighbor_age))
            return;
        const float dx = other.origin[0] - header.origin[0];
        const float dy = other.origin[1] - header.origin[1];
        const float dz = other.origin[2] - header.origin[2];
        const float dist = std::sqrt((dy * dy + dx * dx) + dz * dz);
        if (std::isfinite(dist) && (displacement < 0.0f || dist < displacement))
            displacement = dist;
        const float yaw_delta = record_yaw_distance(header.animation_yaw, other.animation_yaw);
        if (yaw_instability < 0.0f || yaw_delta < yaw_instability)
            yaw_instability = yaw_delta;
        const float pitch_delta = std::fabs(header.eye_pitch - other.eye_pitch);
        if (std::isfinite(pitch_delta) &&
            (pitch_instability < 0.0f || pitch_delta < pitch_instability))
            pitch_instability = pitch_delta;
    };
    if (age > 0)
        consider(age - 1u);
    if (age + 1u < ring.count)
        consider(age + 1u);
    if (displacement >= 0.0f)
        penalty += displacement * 4.0f;
    if (yaw_instability >= 0.0f)
        penalty += yaw_instability * 1.2f;
    // Defensive pitch flip (aimtools-style correction: pitch snaps from one
    // sign to the other). Only large deltas are charged, ordinary look
    // movement stays free.
    if (pitch_instability > record_pitch_flip_degrees)
        penalty += (pitch_instability - record_pitch_flip_degrees) * 0.8f;
    return penalty;
}

float record_backtrack_score(const lagcomp::RecordRing& ring, std::uint32_t age) noexcept {
    const float penalty = record_safety_penalty(ring, age);
    if (penalty == std::numeric_limits<float>::max())
        return penalty;
    const auto newest = ring.at(0).header.simulation_tick;
    const auto age_ticks =
        std::uint32_t(newest) - std::uint32_t(ring.at(age).header.simulation_tick);
    return penalty + float(age_ticks) * record_backtrack_freshness_per_tick;
}
} // namespace skeet::rage