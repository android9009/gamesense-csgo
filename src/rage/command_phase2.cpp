#include "skeet/rage/command_phase2.hpp"
#include "skeet/rage/preamble.hpp"
#include "skeet/rage/targeting.hpp"
#include "skeet/client/player_state.hpp"
#include "skeet/engine/interface_call.hpp"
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
bool accuracy_mode(const void* object) noexcept {
    for (;;) {
        const auto* parent = field<const void*>(object, 0x1C);
        if (parent == object)
            break;
        object = parent;
    }
    return field<std::uint32_t>(object, 0x30) !=
           std::uint32_t(reinterpret_cast<std::uintptr_t>(object));
}
bool rule_blocks_fire(const CommandPhase2Bindings& bindings) noexcept {
    return bindings.game_rules && *bindings.game_rules &&
           field<std::uint8_t>(*bindings.game_rules, bindings.offsets.fire_state.rule_d720aea6) !=
               0;
}
// fix109: refresh the motion half of every enemy track from the newest
// lag record (chance/damage fields are owned by acquisition updates in
// process_rage_command). Eligibility reuses the targeting predicate, so
// teammates, dead and dormant players never enter the prediction.
void refresh_revolver_tracks(RevolverCockState& state, void* player,
                             const CommandPhase2Bindings& bindings) {
    if (!bindings.players || !bindings.entity_list || !bindings.targeting)
        return;
    auto targeting = *bindings.targeting;
    targeting.local_player = player;
    for (std::uint32_t index = 1; index <= 64; ++index) {
        const auto* owner = bindings.players->find(index);
        if (!owner || owner->history.count == 0)
            continue;
        const auto& header = owner->history.at(0).header;
        auto& track = state.tracks[index & 63u];
        if (track.valid && track.sim_tick == header.simulation_tick)
            continue;
        auto* entity = engine::invoke<void*>(bindings.entity_list, 3, std::int32_t(index));
        if (!entity || !target_is_eligible(targeting, entity)) {
            track.valid = false;
            continue;
        }
        track.valid = true;
        track.origin = header.origin;
        track.velocity = header.velocity;
        track.sim_tick = header.simulation_tick;
        track.player_flags = header.player_flags;
        const auto health = engine::invoke<std::int32_t>(entity, 122);
        if (health > 0)
            track.health = health;
    }
}
std::array<float, 3> view_direction(const std::array<float, 3>& angles) noexcept {
    constexpr float degrees_to_radians = 0.017453292519943295f;
    const float pitch = angles[0] * degrees_to_radians;
    const float yaw = angles[1] * degrees_to_radians;
    const float cosine = std::cos(pitch);
    // Command pitch is negative-up (see dormant aimbot), hence -sin(pitch).
    return {cosine * std::cos(yaw), cosine * std::sin(yaw), -std::sin(pitch)};
}
void prepare_revolver(PreambleState& state, void* player, void* weapon, client::Command& command,
                      const std::array<float, 3>& incoming_angles,
                      const CommandPhase2Bindings& bindings) {
    auto buttons = command.movement.buttons;
    if (buttons & 0x2000u)
        return;
    const auto& offsets = bindings.offsets.fire_state;
    if (field<std::uint8_t>(player, offsets.player_block_bcb263a5))
        return;
    if (accuracy_mode(bindings.accuracy_convar) || rule_blocks_fire(bindings))
        return;
    if (field<std::uint8_t>(player, offsets.player_state_a15c3105))
        return;
    if (field<std::int32_t>(weapon, offsets.ammunition) == 0)
        return;
    const auto next_tick = std::bit_cast<std::int32_t>(
        std::uint32_t(field<std::int32_t>(player, bindings.offsets.tick_base)) + 1u);
    const float time = float(next_tick) * bindings.interval;
    // COMISS/JB rejects unordered player timing. The later JBE branches
    // also distinguish equality and unordered values from ordered greater.
    if (!(time >= field<float>(player, offsets.player_next_attack)))
        return;

    // fix115: prediction only times the START of the legacy cock cycle.
    // Once the cycle is started, the mechanics below are the original
    // skeet ones verbatim (attack1 held while the hammer cocks, attack2
    // the moment the cock completes) - no custom release logic at all.
    // The prediction exists so that cycle begins early enough for the
    // cock to finish right at the predicted peek tick (32-tick lead, fix120),
    // instead of clicking constantly or only starting at the peek.
    auto& revolver = state.revolver;
    const float interval = bindings.interval;
    std::int32_t tick_gap = 1;
    if (revolver.last_phase2_tick > -1000000) {
        tick_gap = next_tick - revolver.last_phase2_tick;
        if (tick_gap < 0)
            tick_gap = 1;
    }
    revolver.last_phase2_tick = next_tick;
    float chance_penalty = 0.0f;
    if (tick_gap > 1) {
        chance_penalty = 0.05f * float(tick_gap - 1);
        if (chance_penalty > 0.20f)
            chance_penalty = 0.20f;
    }
    const auto cock_ticks = revolver_cock_ticks(interval);
    refresh_revolver_tracks(revolver, player, bindings);
    if (!revolver.cocking) {
        const auto view_dir = view_direction(incoming_angles);
        const bool has_data = revolver.local.valid && cock_ticks > 0 && interval > 0.0f;
        if (has_data) {
            // fix120: scan horizon widened by revolver_prediction_extra_ticks
            // (32) beyond cock+lead+24 - predict further ahead just in case.
            const auto prediction = revolver_predict_opportunity(
                revolver, next_tick,
                cock_ticks + revolver_cock_lead_ticks + 24 + revolver_prediction_extra_ticks,
                interval, &view_dir, chance_penalty);
            // fix119: suppress only for a concrete predicted opportunity
            // that is still further out than cock+lead. No predicted
            // opportunity at all (standing hold, enemies elsewhere on the
            // map) falls through to the legacy cycle below - the fix115
            // any_track gate blocked the click forever in that case.
            if (revolver_cock_suppressed(prediction, next_tick, cock_ticks))
                return; // peek is further out than cock+lead: do not click yet
            revolver.target_slot = prediction.slot;
        }
        // No prediction data (or the window is open): start the legacy
        // cock cycle right now, exactly like the original code did.
        revolver.cocking = true;
        revolver.start_tick = next_tick;
        revolver.deadline_tick = next_tick + cock_ticks;
        revolver.ready_since = -1;
    }
    // --- legacy skeet mechanics, unchanged ---
    if (time >= field<float>(weapon, offsets.next_primary) &&
        field<std::int32_t>(weapon, offsets.weapon_state_9e2078a1) == 208 &&
        time > field<float>(weapon, offsets.postpone_fire)) {
        if (!(field<float>(weapon, offsets.next_secondary) > time))
            return;
        buttons |= 0x800u;
        revolver.cocking = false;
        revolver.ready_since = -1;
        revolver.target_slot = -1;
    } else
        buttons |= 1u;
    command.movement.buttons = buttons;
    state.weapon_flags |= 1u;
}
} // namespace
void process_rage_command_phase2(PreambleState& state, void* player, void* weapon,
                                 client::Command& command, std::array<float, 3>& incoming_angles,
                                 std::uint8_t& send_packet, const CommandPhase2Bindings& bindings) {
    (void)send_packet;
    state.weapon_flags = 0;
    if (!bindings.settings.enabled.value ||
        !hotkey_active(bindings.settings.activation.value.binding, bindings.input) || !weapon)
        return;
    const auto& offsets = bindings.offsets.fire_state;
    const auto definition = field<std::uint16_t>(weapon, offsets.weapon_definition);
    if (definition == 64) {
        if (!bindings.field_4347c9ec)
            prepare_revolver(state, player, weapon, command, incoming_angles, bindings);
    } else {
        state.revolver.cocking = false;
    }
    if (field<std::int32_t>(weapon, offsets.ammunition) == 0 &&
        field<std::int32_t>(weapon, bindings.offsets.reserve_ammunition) > 0)
        command.movement.buttons = (command.movement.buttons & ~1u) | 0x2000u;
}
} //namespace skeet::rage
