#include "skeet/resolver_runtime/view_jitter.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>

namespace skeet::resolver_runtime {
namespace {
float normalize(float value) noexcept {
    if (!std::isfinite(value))
        return 0.0f;
    return std::remainder(value, 360.0f);
}
float eye_yaw(const lagcomp::LagRecordHeader& header) noexcept {
    return std::bit_cast<float>(header.player_history_1ac);
}
bool finite(float value) noexcept {
    return std::isfinite(value);
}
bool continues(const lagcomp::LagRecordHeader& newer,
               const lagcomp::LagRecordHeader& older) noexcept {
    if ((newer.flags & 0x200u) != 0)
        return false;
    if (std::uint32_t(newer.simulation_tick) <= std::uint32_t(older.simulation_tick))
        return false;
    if (!finite(newer.origin[0]) || !finite(newer.origin[1]) || !finite(newer.origin[2]) ||
        !finite(older.origin[0]) || !finite(older.origin[1]) || !finite(older.origin[2]))
        return false;
    const float x = newer.origin[0] - older.origin[0];
    const float y = newer.origin[1] - older.origin[1];
    const float z = newer.origin[2] - older.origin[2];
    return std::sqrt((y * y + x * x) + z * z) <= 64.0f;
}
// nori ResolverLogic::follow(): один поворот или несколько в одну сторону -
// это человек осматривается, дрожание только возврат.
struct Tracker {
    int side = 0, last = 0;
    std::uint32_t since = 0, jumps = 0;
    float total = 0.0f;
    void follow(float jump) noexcept {
        if (std::fabs(jump) >= view_jitter_jump_degrees) {
            const int direction = jump > 0.0f ? 1 : -1;
            if (side != 0 || last == -direction)
                side = direction;
            last = direction;
            since = 0;
            total += std::fabs(jump);
            ++jumps;
        } else if (++since > view_jitter_quiet_ticks) {
            side = 0;
            last = 0;
        }
    }
};
// fix105: exact memoization. Detection reads only the fields below from
// the first `span` records; when the ring pointer, span and every key
// field match bitwise, the cached result is the result the scan below
// would produce. A hit therefore changes nothing, it only skips the
// std::remainder/std::sqrt work.
struct JitterKeyRecord {
    std::uint32_t tick = 0, flags = 0, eye_yaw = 0, animation_yaw = 0;
    std::uint32_t origin_x = 0, origin_y = 0, origin_z = 0;
    bool operator==(const JitterKeyRecord&) const noexcept = default;
};
struct JitterCacheEntry {
    const lagcomp::RecordRing* ring = nullptr;
    std::uint32_t span = 0;
    std::array<JitterKeyRecord, 32> records{};
    ViewJitter result{};
    bool valid = false;
};
} // namespace

ViewJitter detect_view_jitter(const lagcomp::RecordRing& ring, std::uint32_t ages) noexcept {
    ViewJitter result;
    if (ring.count < 2 || ring.count > ring.records.size() || ages == 0)
        return result;
    const auto span = std::min(ages, ring.count);
    std::array<JitterKeyRecord, 32> key{};
    for (std::uint32_t i = 0; i < span; ++i) {
        const auto& header = ring.at(i).header;
        key[i] = {std::uint32_t(header.simulation_tick), header.flags,
                  std::bit_cast<std::uint32_t>(header.player_history_1ac),
                  std::bit_cast<std::uint32_t>(header.animation_yaw),
                  std::bit_cast<std::uint32_t>(header.origin[0]),
                  std::bit_cast<std::uint32_t>(header.origin[1]),
                  std::bit_cast<std::uint32_t>(header.origin[2])};
    }
    static thread_local std::array<JitterCacheEntry, 8> cache{};
    static thread_local std::size_t next_slot = 0;
    for (const auto& entry : cache)
        if (entry.valid && entry.ring == &ring && entry.span == span &&
            std::equal(entry.records.begin(), entry.records.begin() + span, key.begin()))
            return entry.result;
    Tracker view, body;
    // От старых записей к новым: так же, как nori обрабатывает апдейты.
    for (std::uint32_t age = span - 1; age > 0; --age) {
        const auto& newer = ring.at(age - 1).header;
        const auto& older = ring.at(age).header;
        if (!continues(newer, older))
            break;
        const float newer_eye = eye_yaw(newer), older_eye = eye_yaw(older);
        if (!finite(newer_eye) || !finite(older_eye) || !finite(newer.animation_yaw) ||
            !finite(older.animation_yaw))
            break;
        view.follow(normalize(newer_eye - older_eye));
        body.follow(normalize(newer.animation_yaw - older.animation_yaw));
    }
    // Двух скачков мало: один поворот туда-обратно (флик прицела) тоже даёт
    // чередование, но это человек. Дрожание - минимум три скачка.
    result.jittering = view.side != 0 && view.jumps >= 3;
    result.side = std::int8_t(result.jittering ? view.side : 0);
    result.amplitude = view.jumps ? view.total / float(view.jumps) : 0.0f;
    result.jumps = view.jumps;
    result.body_jitters = body.side != 0 && body.jumps >= 3;
    const auto& newest = ring.at(0).header;
    const float delta = normalize(newest.animation_yaw - eye_yaw(newest));
    if (finite(delta) && std::fabs(delta) > body_side_deadzone_degrees)
        result.body_side = std::int8_t(delta > 0.0f ? 1 : -1);
    auto& slot = cache[next_slot];
    next_slot = (next_slot + 1) & 7u;
    slot = {&ring, span, key, result, true};
    return result;
}

std::uint8_t jitter_body_attempt(std::int8_t view_side) noexcept {
    // Взгляд влево -> тело вправо (попытка 1, -max); взгляд вправо -> тело влево.
    if (view_side > 0)
        return 1;
    if (view_side < 0)
        return 2;
    return 0;
}

std::uint8_t body_attempt_from_animation(float animation_yaw, float eye_yaw) noexcept {
    if (!finite(animation_yaw) || !finite(eye_yaw))
        return 0;
    const float delta = normalize(animation_yaw - eye_yaw);
    if (delta > body_side_deadzone_degrees)
        return 2;
    if (delta < -body_side_deadzone_degrees)
        return 1;
    return 0;
}

int lower_body_side(float eye_pitch, float lower_body_yaw, float eye_yaw, float speed) noexcept {
    if (!finite(eye_pitch) || !finite(lower_body_yaw) || !finite(eye_yaw) || !finite(speed))
        return 0;
    if (std::fabs(eye_pitch) < 60.0f || speed > 0.1f)
        return 0;
    const float body_delta = normalize(lower_body_yaw - eye_yaw);
    if (std::fabs(body_delta) <= 35.0f)
        return 0;
    // LBY отвернут от настоящей стороны: настоящая - с другой стороны от взгляда.
    return body_delta > 0.0f ? -1 : 1;
}

std::uint8_t lower_body_attempt(int side) noexcept {
    if (side > 0)
        return 2;
    if (side < 0)
        return 1;
    return 0;
}
} // namespace skeet::resolver_runtime