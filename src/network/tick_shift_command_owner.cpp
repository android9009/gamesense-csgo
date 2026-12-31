#include "skeet/network/tick_shift_command_owner.hpp"
#include "skeet/network/tick_shift_phase1.hpp"
#include "skeet/network/tick_shift_phase7.hpp"
#include "skeet/client/player_state.hpp"
#include "skeet/engine/interface_call.hpp"
#include "skeet/esp/entity_overlay.hpp"
#include "skeet/rage/targeting_commit.hpp"
#include <bit>
#include <cmath>
#include <cstring>

namespace skeet::network {
namespace {
template <class T> T field(const void* object, std::ptrdiff_t offset) noexcept {
    T value;
    std::memcpy(&value, static_cast<const std::byte*>(object) + offset, sizeof value);
    return value;
}
std::int32_t add(std::int32_t first, std::int32_t second) noexcept {
    return std::bit_cast<std::int32_t>(std::uint32_t(first) + std::uint32_t(second));
}
void* frame_weapon(const client::CommandFrame& frame) noexcept {
    return reinterpret_cast<void*>(std::uintptr_t(frame.weapon_address));
}
// fix64 defensive-peek prediction, port of the Lua "Fix defensive in peek":
// predict every living enemy 16 ticks ahead (origin + velocity * 16 ticks),
// temporarily move the enemy origin there (like Lua set_prop m_vecOrigin),
// and autowall-trace from the predicted local eye to the predicted head
// (origin + view offset). Any damageable head means the peek is about to
// happen, so the caller forces defensive for this command.
// fix110: if the live predicted pose is not damageable, recent lag
// records (backtrack) of the same enemy are traced from the same
// predicted eye - a damageable backtrack pose forces defensive too.
struct PeekTraceFilter {
    void* const* vtable;
    std::array<std::uint32_t, 5> fields_04{};
    std::uint32_t mask = 0x4600400Bu, exit_mask = 0x4600400Bu;
    float minimum_damage = 1.0f;
    BallisticFilter binding() noexcept {
        return {this, 0, mask, exit_mask, minimum_damage, BallisticFilterKind::supplied};
    }
};
template <class T> void store(void* object, std::ptrdiff_t offset, const T& value) noexcept {
    std::memcpy(static_cast<std::byte*>(object) + offset, &value, sizeof value);
}
bool enemy_peek_damageable(const TickShiftCommandOwner& owner, const client::CommandFrame& frame,
                           void* player, void* weapon) {
    const auto& bindings = owner.bindings;
    if (!weapon || !bindings.entity_list || !bindings.trace_filter_vtable)
        return false;
    if (!esp::ammunition_weapon(field<std::uint16_t>(weapon, bindings.firing.offsets.weapon_definition)))
        return false;
    const auto interval = *bindings.tick_interval;
    if (!(interval > 0.0f))
        return false;
    const auto horizon = interval * 16.0f; // Lua ticks_to_time(): tickinterval * 16
    const auto& offsets = bindings.offsets;
    const auto local_team = field<std::int32_t>(player, bindings.firing.offsets.team);
    std::array<float, 3> predicted_eye;
    for (std::size_t axis = 0; axis != 3; ++axis)
        predicted_eye[axis] = frame.origin_dc[axis] + frame.velocity_150[axis] * horizon;
    auto query = rage::prepare_target_bullet(weapon, bindings.firing.offsets.weapon_definition, true);
    PeekTraceFilter filter{bindings.trace_filter_vtable};
    const auto source = BallisticEntity(reinterpret_cast<std::uintptr_t>(player));
    for (std::int32_t index = 1; index <= 64; ++index) {
        auto* enemy = engine::invoke<void*>(bindings.entity_list, 3, index);
        if (!enemy || enemy == player)
            continue;
        if (field<std::uint8_t>(enemy, offsets.player_block_9d920e35))
            continue;
        if (field<std::int32_t>(enemy, offsets.player_health_9bb80163) <= 0)
            continue;
        if (field<std::int32_t>(enemy, bindings.firing.offsets.team) == local_team)
            continue;
        const auto origin = field<std::array<float, 3>>(enemy, offsets.origin_146c);
        const auto velocity = field<std::array<float, 3>>(enemy, offsets.velocity_1278);
        const auto view = field<std::array<float, 3>>(enemy, offsets.view_offset_14f8);
        // Trace one pose of this enemy from the predicted local eye: move
        // the live origin to the pose, autowall-trace to its head point,
        // always restore the live origin afterwards.
        const auto trace_pose = [&](const std::array<float, 3>& pose_origin,
                                    const std::array<float, 3>& head) {
            std::array<float, 3> delta;
            for (std::size_t axis = 0; axis != 3; ++axis)
                delta[axis] = head[axis] - predicted_eye[axis];
            const auto length2 = delta[0] * delta[0] + delta[1] * delta[1] + delta[2] * delta[2];
            if (!(length2 > 1.0f) || length2 > 9000000.0f)
                return std::int32_t(0);
            const auto inverse = 1.0f / std::sqrt(length2);
            const RageVector direction{delta[0] * inverse, delta[1] * inverse,
                                       delta[2] * inverse};
            store(enemy, offsets.origin_146c, pose_origin);
            const auto damage = rage::trace_target_direction(bindings.ballistics, source,
                                                             predicted_eye, direction,
                                                             filter.binding(), query);
            store(enemy, offsets.origin_146c, origin);
            return damage;
        };
        std::array<float, 3> predicted_origin, predicted_head;
        for (std::size_t axis = 0; axis != 3; ++axis) {
            predicted_origin[axis] = origin[axis] + velocity[axis] * horizon;
            predicted_head[axis] = predicted_origin[axis] + view[axis];
        }
        if (trace_pose(predicted_origin, predicted_head) > 0)
            return true;
        // fix110: backtrack peek records. The live predicted pose can
        // still sit behind the corner while a lag record from the
        // enemy's earlier peek line is damageable from the predicted
        // eye - a defensive DT shot at that backtrack record is exactly
        // what defensive double tap covers, so any recent record pose
        // that traces forces defensive too. Records are the enemy's
        // history ring (newest first); the live-model check above used
        // only current netvar origin/velocity.
        if (bindings.players) {
            const auto* cached = bindings.players->find(std::uint32_t(index));
            if (cached) {
                const auto tick_base = frame.tick_base_c8;
                for (std::uint32_t age = 0; age < cached->history.count; ++age) {
                    const auto& record = cached->history.at(age);
                    const auto& header = record.header;
                    const std::int32_t record_age = tick_base - header.simulation_tick;
                    if (record_age < -2 || record_age > 32)
                        continue;
                    bool finite = true;
                    for (float value : header.origin)
                        finite = finite && std::isfinite(value);
                    if (!finite)
                        continue;
                    std::array<float, 3> head{record.matrices[0].rows[0][3],
                                              record.matrices[0].rows[1][3],
                                              record.matrices[0].rows[2][3]};
                    bool head_ok = head[0] != 0.0f || head[1] != 0.0f || head[2] != 0.0f;
                    for (float value : head)
                        head_ok = head_ok && std::isfinite(value);
                    if (!head_ok) {
                        head = {header.origin[0] + view[0], header.origin[1] + view[1],
                                header.origin[2] + view[2]};
                    }
                    if (trace_pose(header.origin, head) > 0)
                        return true;
                }
            }
        }
    }
    return false;
}
TickShiftRuntimeSettings current_settings(const TickShiftCommandOwner& owner) {
    const auto& base = owner.settings;
    return {owner.controls,
            base.command_block,
            base.special_weapon_43467560,
            base.configured_budget_43469274,
            base.process_milliseconds_43468290,
            base.health_divisor_4346db30};
}
void refresh_timing(TickShiftCommandOwner& owner) {
    auto& bindings = owner.bindings;
    auto& timing = bindings.timing;
    timing.choked = *bindings.choked_commands;
    timing.last_outgoing = *bindings.last_outgoing;
    timing.process_milliseconds = owner.settings.process_milliseconds_43468290;
    timing.interval = *bindings.tick_interval;
    timing.current_time = *bindings.current_time;
    timing.latency = owner.timing.latency;
    timing.command_tick = owner.timing.command_tick;
    const auto acknowledged = owner.timing.acknowledged;
    const auto sent = owner.timing.sent;
    timing.have_ack = acknowledged != nullptr;
    timing.acknowledged = acknowledged ? *acknowledged : 0;
    timing.have_sent = sent != nullptr;
    timing.sent = sent ? *sent : 0;
}
}

void reset_tick_shift_command_owner(TickShiftCommandOwner& owner) noexcept {
    auto& runtime = owner.runtime;
    auto& state = runtime.network;
    state.available = 0;
    runtime.low_health_120 = 0;
    runtime.generated_commands.fill(-1);
    state.shot_tick = -1;
    runtime.transition_command_110 = 0x7FFFFFFF;
    owner.phases.recharge_ready_command_11c = 0x7FFFFFFF;
    state.shot_command = -1;
    owner.weapon_command_12c = -1;
    for (auto& entry : runtime.command_ticks)
        entry.command = -1;
    runtime.field_130 = 0;
    runtime.last_flush_command_134 = -1;
}

void tick_shift_owner_phase1(TickShiftCommandOwner& owner, void* player, void*, client::Command& command,
                          std::uint8_t& send_packet) {
    const auto settings = current_settings(owner);
    process_tick_shift_phase1(owner.runtime, owner.phases, player, command, send_packet, settings,
                           owner.bindings, owner.phase1, owner.command_flags);
}

void tick_shift_owner_phase2(TickShiftCommandOwner& owner, void*, void* weapon, client::Command& command,
                          std::uint8_t&, std::array<float, 3>&) {
    auto& state = owner.runtime.network;
    auto& bindings = owner.bindings;
    state.flags &= ~0x80U;
    if (state.mode == 0)
        return;
    if (!owner.settings.special_weapon_43467560) {
        if (weapon && engine::invoke<std::int32_t>(weapon, 455) == 9) {
            if ((command.movement.buttons & 0x801U) ||
                field<std::uint8_t>(weapon, bindings.offsets.weapon_byte_e1df7e9b) ||
                field<float>(weapon, bindings.offsets.weapon_time_3b93667b) > 0.0f ||
                owner.weapon_command_12c == *bindings.last_outgoing) {
                state.flags = (state.flags & ~2U) | 0x80U;
                owner.weapon_command_12c = *bindings.last_outgoing;
                return;
            }
        } else if (owner.weapon_command_12c == *bindings.last_outgoing) {
            state.flags = (state.flags & ~2U) | 0x80U;
            return;
        }
    }
    if ((state.flags & 2U) || !weapon)
        return;
    const auto identity = engine::invoke<std::int32_t>(static_cast<std::byte*>(weapon) + 8, 10);
    if (command.weapon_select && command.weapon_select != identity) {
        state.flags |= 2U;
        return;
    }
    auto number = *bindings.last_outgoing;
    for (std::uint32_t count = 0; count < 150; ++count) {
        number = add(number, 1);
        if (command.number <= number)
            return;
        const auto& historical = bindings.commands[std::uint32_t(number) % 150];
        if (historical.number == number && historical.weapon_select &&
            historical.weapon_select != identity) {
            state.flags |= 2U;
            return;
        }
    }
}

void tick_shift_owner_phase3(TickShiftCommandOwner& owner, client::CommandFrame& frame, void*,
                          client::Command&, std::uint8_t& send_packet) {
    apply_tick_shift_weapon_gate(owner.runtime.network, *owner.bindings.last_outgoing,
                              owner.settings.special_weapon_43467560, frame.weapon_kind_124,
                              frame.choked_15c, frame.secondary_flags, owner.command_flags,
                              send_packet);
}

void tick_shift_owner_phase4(TickShiftCommandOwner& owner, client::CommandFrame& frame, void* player,
                          client::Command& command, std::uint8_t&) {
    refresh_timing(owner);
    auto& timing = owner.bindings.timing;
    timing.player_next_attack = timing.weapon_next_attack = 0.0f;
    const auto& state = owner.runtime.network;
    if (state.mode != 0 && state.available >= state.limit && frame.weapon_address) {
        timing.player_next_attack =
            field<float>(player, owner.bindings.firing.offsets.player_next_attack);
        timing.weapon_next_attack =
            field<float>(frame_weapon(frame), owner.bindings.firing.offsets.next_primary);
    }
    timing.freeze_period = false;
    if (state.mode == 3 && state.available >= state.limit) {
        const auto rules = owner.bindings.game_rules ? *owner.bindings.game_rules : nullptr;
        timing.freeze_period =
            rules && field<std::uint8_t>(rules, owner.bindings.firing.offsets.rule_d720aea6);
    }
    TickShiftFrame projected{frame.flags,
                           frame.previous_command.movement.buttons,
                           frame.weapon_address != 0,
                           frame.command_number_ac,
                           frame.tick_base_c8,
                           std::bit_cast<std::int32_t>(frame.field_cc),
                           frame.weapon_id_d8,
                           frame.weapon_kind_124,
                           std::bit_cast<std::int32_t>(frame.field_1d4),
                           std::bit_cast<std::int32_t>(frame.field_1d8),
                           std::bit_cast<std::int32_t>(frame.field_1e0)};
    TickShiftCommand input{command.number, command.angles[0], command.angles[1],
                         command.movement.buttons};
    update_tick_shift_command(owner.runtime.network, projected, input, owner.bindings.timing,
                           owner.command_flags);
    frame.flags = projected.flags;
    frame.field_cc = std::uint32_t(projected.saved_tick_base);
    frame.field_1d4 = std::uint32_t(projected.tick_shift_mode);
    frame.field_1d8 = std::uint32_t(projected.next_tick);
    frame.field_1e0 = std::uint32_t(projected.choke_end);
    command.angles[0] = input.pitch;
    command.angles[1] = input.yaw;
    command.movement.buttons = input.buttons;
}

void tick_shift_owner_phase5(TickShiftCommandOwner& owner, client::CommandFrame& frame, void* player,
                          client::Command& command, std::uint8_t& send_packet) {
    refresh_timing(owner);
    // fix64/fix72/fix110: scheduler flag 0x80000 is the force-defensive
    // request consumed by process_tick_shift_runtime below. It has two
    // writers: a Lua setup_command cmd.force_defensive write (script
    // phase4, applied into this word) and the native peek prediction
    // (fix64 live-pose + fix110 backtrack records). Fix110: the Lua bit
    // is no longer cleared here - wiping it silently broke defensive
    // anti-aim in luas (e.g. aesthetic) at plain double tap, because
    // script phase4 runs before this phase5. Capture clears any stale
    // bit before each script dispatch, so a set bit on entry was
    // written by a script this very command (or is a native bit still
    // pending its charged flush in the runtime below). Lua writes are
    // honored as-is - scripts gate force_defensive themselves - and
    // the native peek check ORs in on top for non-Lua configs.
    const auto& tick_shift_settings = owner.controls.settings;
    if (tick_shift_settings.double_tap.value &&
        hotkey_active(tick_shift_settings.double_tap_key.value.binding, owner.controls.keys)) {
        const bool lua_forced = (owner.command_flags & 0x80000u) != 0;
        owner.command_flags &= ~0x80000u;
        if (lua_forced ||
            (player && enemy_peek_damageable(owner, frame, player, frame_weapon(frame))))
            owner.command_flags |= 0x80000u;
    }
    const auto settings = current_settings(owner);
    process_tick_shift_runtime(owner.runtime, frame, player, frame_weapon(frame), command, send_packet,
                            settings, owner.bindings, owner.command_flags);
}

void tick_shift_owner_phase7(TickShiftCommandOwner& owner, client::CommandFrame& frame, void* player,
                          client::Command& command, std::uint8_t& send_packet) {
    refresh_timing(owner);
    const auto settings = current_settings(owner);
    process_tick_shift_phase7(owner.runtime, owner.phases, frame, player, command, send_packet,
                           settings, owner.bindings, owner.phase7, owner.command_flags);
}
} // namespace skeet::network
