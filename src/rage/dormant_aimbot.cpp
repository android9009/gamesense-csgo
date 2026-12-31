#include "skeet/rage/dormant_aimbot.hpp"
#include "skeet/anti_aim/targets.hpp"
#include "skeet/client/player_state.hpp"
#include "skeet/lagcomp/update_timing.hpp"
#include "skeet/rage/targeting_commit.hpp"
#include "skeet/rage_damage.hpp"
#include "scanning_detail.hpp"
#include <bit>
#include <cmath>
#include <cstring>

namespace skeet::rage {
namespace {
template <class T> T field(const void* object, std::ptrdiff_t offset) noexcept {
    T value;
    std::memcpy(&value, static_cast<const std::byte*>(object) + offset, sizeof value);
    return value;
}
bool is_sniper(std::int32_t weapon_id) noexcept {
    // WEAPON_AWP, G3SG1, SCAR20, SSG08 item identifiers.
    return weapon_id == 9 || weapon_id == 38 || weapon_id == 39 || weapon_id == 40;
}
float dormant_point_scale(std::uint32_t hitbox) noexcept {
    switch (hitbox) {
    case 0:
        return 3.0f;
    case 3:
        return 5.0f;
    case 5:
        return 6.0f;
    default:
        return 4.0f;
    }
}
// Native quick-stop request, mirroring publish_stop() in
// post_firing_movement.cpp: setting scheduler bit 8 lets the movement
// pipeline counter-strafe to a full stop (minimal spread), exactly like
// a normal rage shot. The normal-path context gate (bit 0x80, a normal
// target was acquired) is intentionally not replicated - a dormant
// enemy never sets it.
bool publish_dormant_stop(const DormantAimbotBindings& b, float time) noexcept {
    const auto& settings = b.global;
    if (!settings.quick_stop.value ||
        !hotkey_active(settings.quick_stop_key.value.binding, b.input) ||
        b.frame.state_104 != 2)
        return false;
    auto policy = std::uint32_t(settings.quick_stop_options.value);
    if (b.frame.field_1d4 == 1)
        policy |= std::uint32_t(settings.double_tap_quick_stop.value);
    if ((policy & 8U) && !(b.frame.flags & 0x400U)) {
        if (b.weapon && engine::invoke<float>(b.weapon, 433, 0) > 1.0f)
            return false;
        if (field<float>(b.local_player, b.fire_offsets.fire_state.player_next_attack) - time >
            0.4f)
            return false;
    }
    b.scheduler_flags |= 8U;
    return true;
}
} // namespace

DormantIndicatorState& dormant_indicator_state() noexcept {
    static DormantIndicatorState state;
    return state;
}

void process_dormant_aimbot(const DormantAimbotBindings& b) noexcept {
    const auto& settings = b.settings;
    auto& indicator = dormant_indicator_state();
    if (!settings.dormant_aimbot.value) {
        indicator.active = false;
        return;
    }
    // Per-weapon key gate (mirrors delay shot in preamble.cpp): no key
    // assigned -> the checkbox alone decides.
    const auto& binding = settings.dormant_key.value.binding;
    if ((binding.packed >> 2) != 0 && !hotkey_active(binding, b.input)) {
        indicator.active = false;
        return;
    }
    indicator.active = true;
    indicator.now_command = b.rotation_key;
    if (!b.local_player) {
        indicator.any_dormant = false;
        return;
    }
    const auto& scanner = b.scanner;
    // fix116: publish "a dormant enemy exists" for the DA indicator BEFORE
    // the weapon/cooldown gates below, counting every dormant alive enemy -
    // not only owners with a frozen snapshot. Previously any_dormant came
    // from the firing-candidate count after those gates, so an enemy who
    // went dormant without ever entering the history (across the map), or
    // any tick spent in a weapon cooldown, left the indicator red forever
    // despite a dormant enemy existing. Firing candidates (frozen snapshot
    // + currently dormant) are collected in the same pass; the gates below
    // now only gate firing, not the indicator.
    struct Candidate {
        void* player;
        const client::PlayerState* owner;
    };
    std::array<Candidate, 64> candidates{};
    std::size_t count = 0;
    bool any_dormant = false;
    for (std::uint32_t index = 1; index <= 64; ++index) {
        auto* target = engine::invoke<void*>(scanner.targeting.entity_list, 3,
                                             std::int32_t(index));
        if (!target || engine::invoke<std::int32_t>(target, 122) <= 0)
            continue;
        if (!target_is_enemy(scanner.targeting, target))
            continue;
        // fix129: only a currently-dormant enemy counts toward the DA
        // indicator. The old unconditional owner->dormant_active clause
        // counted stale frozen snapshots (player already back in PVS,
        // dead or gone), leaving the row white ("dormant exists") when
        // nobody was dormant any more.
        const bool dormant_now =
            engine::invoke<bool>(static_cast<std::byte*>(target) + 8, 9);
        if (!dormant_now)
            continue;
        any_dormant = true;
        const auto* owner = scanner.players.find(index);
        if (owner && owner->dormant_active)
            candidates[count++] = {target, owner};
    }
    indicator.any_dormant = any_dormant;
    if (!b.allow_fire)
        return; // fix129: recorded-shot tick - indicator refreshed above
    if (!b.weapon)
        return;
    const auto definition = field<std::uint16_t>(b.weapon, scanner.weapon_item_offset);
    if (!lagcomp::history_weapon_is_firearm(definition))
        return;
    const auto weapon_id = b.frame.weapon_id_d8;
    if (weapon_id == 31 || weapon_id == 64) // taser / revolver keep their own paths
        return;
    const auto& fire = b.fire_offsets.fire_state;
    if (field<std::int32_t>(b.weapon, fire.ammunition) == 0)
        return;
    if (b.game_rules && *b.game_rules &&
        field<std::uint8_t>(*b.game_rules, fire.rule_d720aea6) != 0)
        return;
    const auto next_tick = std::bit_cast<std::int32_t>(
        std::uint32_t(field<std::int32_t>(b.local_player, b.fire_offsets.tick_base)) + 1u);
    const float time = float(next_tick) * b.interval;
    if (!(time >= field<float>(b.local_player, fire.player_next_attack)) ||
        !(time >= field<float>(b.weapon, fire.next_primary)) ||
        !(time >= field<float>(b.weapon, fire.next_secondary)))
        return;
    if (!count)
        return;
    const auto& chosen = candidates[std::uint32_t(b.rotation_key) % count];
    const auto& snapshot = chosen.owner->dormant_snapshot;
    if (!(snapshot.header.flags & 4u)) // matrices were built for the frozen record
        return;
    const auto& eye = scanner.origin;
    const auto& origin = snapshot.header.origin;
    // fix106: velocity prediction of the frozen pose (rxd dormant aimbot
    // logic, native): while dormancy is fresh (< 1s) extrapolate the last
    // velocity - slow targets 0.4s worth, fast targets 8 ticks - with
    // gravity integration when airborne. Older snapshots keep the static
    // pose. The bullet damage trace below still validates every shifted
    // point, so a prediction into a wall simply deals no damage.
    float shift_x = 0.0f, shift_y = 0.0f, shift_z = 0.0f;
    {
        const auto age_ticks =
            std::uint32_t(next_tick) - std::uint32_t(snapshot.header.simulation_tick);
        const float age = float(age_ticks) * b.interval;
        const auto& velocity = snapshot.header.velocity;
        const float vx = velocity[0], vy = velocity[1];
        const float speed = std::sqrt(vx * vx + vy * vy);
        if (age < 1.0f && b.interval > 0.0f && std::isfinite(speed) &&
            std::isfinite(velocity[2])) {
            std::int32_t ticks = speed < 90.0f ? std::int32_t(0.4f / b.interval) : 8;
            if (ticks > 64)
                ticks = 64;
            if (ticks > 0) {
                float vz = velocity[2];
                const bool on_ground = (snapshot.header.player_flags & 1u) != 0;
                for (std::int32_t i = 0; i < ticks; ++i) {
                    if (!on_ground)
                        vz -= b.gravity * b.interval;
                    shift_z += vz * b.interval;
                }
                shift_x = vx * b.interval * float(ticks);
                shift_y = vy * b.interval * float(ticks);
            }
        }
    }
    const float dx = origin[0] + shift_x - eye[0], dy = origin[1] + shift_y - eye[1],
              dz = origin[2] + shift_z - eye[2];
    if (dx * dx + dy * dy + dz * dz > 9000000.0f) // 3000u sanity bound
        return;

    const auto info = scanner.ballistics.entity_info(
        BallisticEntity(std::uintptr_t(chosen.player)));
    const auto minimum_damage = settings.dormant_minimum_damage.value;
    const auto base_query = prepare_target_bullet(b.weapon, scanner.weapon_item_offset,
                                                  scanner.allow_penetration);
    anti_aim::TargetTraceFilter native_filter(scanner.trace_filter_vtable,
                                              scanner.trace_entities, 0x600400bU, 0x600400bU,
                                              float(minimum_damage));
    const auto filter = native_filter.binding();
    BallisticClipSet clip{};

    // fix134: dormant candidates are judged against the frozen snapshot's
    // actual capsules, not a hardcoded hitbox->hitgroup table. The old
    // table labelled the neck as head and feet/forearms/hands as stomach,
    // and a stomach-center ray could enter a nearer thigh capsule first
    // while still being scored with the stomach multiplier. Build the
    // shifted snapshot geometry once and require the nearest capsule on
    // each candidate ray to be the intended hitbox's group.
    auto shifted_matrices = snapshot.matrices;
    for (auto& matrix : shifted_matrices) {
        matrix.rows[0][3] += shift_x;
        matrix.rows[1][3] += shift_y;
        matrix.rows[2][3] += shift_z;
    }
    const auto model = scan_detail::model(chosen.player, scanner.model_offsets);
    const auto geometry = prepare_rage_scan_hitboxes(model.hitboxes, shifted_matrices,
                                                     scanner.trigonometry);
    if (geometry.empty())
        return;

    // fix106: best-damage point wins (like rxd picking its max-damage
    // hitbox) instead of the first point that merely clears the minimum.
    bool locked = false;
    BallisticVector point{};
    float best_damage = 0.0f;
    for (std::uint32_t hitbox = 0; hitbox < 19; ++hitbox) {
        if (!(b.hitbox_mask & (1u << hitbox)))
            continue;
        const auto& matrix = snapshot.matrices[hitbox];
        const BallisticVector center{matrix.rows[0][3] + shift_x, matrix.rows[1][3] + shift_y,
                                     matrix.rows[2][3] + shift_z};
        if (!std::isfinite(center[0]) || !std::isfinite(center[1]) ||
            !std::isfinite(center[2]))
            continue;
        float right_x = -(center[1] - eye[1]);
        float right_y = center[0] - eye[0];
        const float length = std::sqrt(right_x * right_x + right_y * right_y);
        if (!(length > 1.0f))
            continue;
        right_x /= length;
        right_y /= length;
        const float scale = dormant_point_scale(hitbox);
        if (hitbox >= geometry.size())
            continue;
        const auto intended_hitgroup = geometry[hitbox].hitgroup;
        for (const float offset : {0.0f, scale, -scale}) {
            const BallisticVector candidate{center[0] + right_x * offset,
                                            center[1] + right_y * offset, center[2]};
            const RageVector delta{candidate[0] - eye[0], candidate[1] - eye[1],
                                   candidate[2] - eye[2]};
            const float ray_length = std::sqrt((delta[0] * delta[0] + delta[1] * delta[1]) +
                                               delta[2] * delta[2]);
            if (!(ray_length > 0.0f) || !std::isfinite(ray_length))
                continue;
            const float inverse = 1.0f / ray_length;
            const RageVector direction{delta[0] * inverse, delta[1] * inverse,
                                       delta[2] * inverse};
            const auto nearest = intersect_damage_ray(eye, direction, base_query.range,
                                                      geometry, scanner.box_clipper);
            if (!nearest.found || nearest.hitgroup != intended_hitgroup)
                continue;
            auto query = base_query;
            trace_ballistic_bullet(scanner.ballistics, scanner.source, eye, candidate, filter,
                                   query, &clip);
            if (!std::isfinite(query.damage) || !(query.damage > 0.0f))
                continue;
            const auto trace_hitgroup = query.trace.hitgroup;
            if (trace_hitgroup >= 1 && trace_hitgroup <= 7 &&
                trace_hitgroup != intended_hitgroup)
                continue;
            const auto damage = final_bullet_damage(
                query.damage, query.armor_ratio, std::bit_cast<std::int32_t>(query.reserved),
                weapon_id, intended_hitgroup, info.armor, info.helmet);
            if (damage >= minimum_damage && damage > best_damage) {
                best_damage = damage;
                locked = true;
                point = candidate;
            }
        }
    }
    if (!locked)
        return;
    indicator.last_lock_command = b.rotation_key;

    publish_dormant_stop(b, time);
    if (is_sniper(weapon_id) && !(b.frame.flags & 0x4000U))
        b.command.movement.buttons |= 0x800u; // scope now; the gate below decides firing

    // Dormant hit chance slider -> inaccuracy budget: 100% is stricter
    // than the Lua dormant 0.01 gate, 50% matches it roughly.
    float chance = float(settings.dormant_hit_chance.value) * 0.01f;
    if (chance < 0.0f)
        chance = 0.0f;
    if (chance > 1.0f)
        chance = 1.0f;
    const float budget = 0.002f + (1.0f - chance) * 0.02f;
    if (!(b.frame.inaccuracy_c4 <= budget))
        return;

    const float tx = point[0] - eye[0], ty = point[1] - eye[1], tz = point[2] - eye[2];
    constexpr float radians_to_degrees = 57.2957795130823208768f;
    const float yaw = std::atan2(ty, tx) * radians_to_degrees;
    const float pitch = -std::atan2(tz, std::sqrt(tx * tx + ty * ty)) * radians_to_degrees;
    b.command.angles = {pitch, yaw, 0.0f};
    b.command.movement.buttons |= 1u;
}
} // namespace skeet::rage
