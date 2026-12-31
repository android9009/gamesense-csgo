#include "skeet/rage/jitter_log.hpp"
#include "skeet/rage/acquisition.hpp"
#include "skeet/rage/shot_feedback.hpp"
#include "skeet/misc/logs.hpp"
#include <bit>

namespace skeet::rage {
void log_jitter_fire(client::PlayerState& player, misc::NormalLog&,
                     const TargetCandidate&, const AcquisitionEvaluation& evaluation,
                     std::int32_t id, std::int32_t command, bool pending) {
    // fix108: the [jitter] FIRE console print was removed (shot spam in
    // the game console); the pending-shot tracking below is kept because
    // shot feedback matching depends on it.
    if (!pending)
        return;
    const auto& record = evaluation.record.header;
    const auto* evidence = player.jitter.find(record);
    const bool applied = evidence && evidence->applied_to(record);
    player.jitter.shots[player.jitter.next_shot++ % player.jitter.shots.size()] = {
        id, command, evaluation.requested_tick, true, applied};
}
namespace {
resolver_runtime::JitterLoggedShot* find_shot(client::PlayerStateCache& players,
                                              const ShotRecordView& shot) noexcept {
    const auto event = shot.script_shot();
    if (event.target < 1 || event.target > 64)
        return nullptr;
    auto* player = players.find(std::uint32_t(event.target));
    if (!player)
        return nullptr;
    for (auto& entry : player->jitter.shots)
        // words[3] is moved to the send command by choke reconciliation.
        // words[1] retains the original firing command used by FIRE.
        if (entry.id == event.id &&
            entry.command == std::bit_cast<std::int32_t>(shot.record.words[1]) &&
            entry.tick == event.tick)
            return &entry;
    return nullptr;
}
}
bool jitter_shot_used(client::PlayerStateCache& players, const ShotRecordView& shot) noexcept {
    const auto* entry = find_shot(players, shot);
    return entry && entry->resolved;
}
void log_jitter_result(client::PlayerStateCache& players, misc::NormalLog&,
                       const ShotRecordView& shot, bool, std::uint32_t,
                       std::int32_t, std::int32_t, std::int32_t) {
    // fix108: [jitter] HIT/MISS console prints removed (user request);
    // only the pending-shot state upkeep remains.
    auto* tracked = find_shot(players, shot);
    if (!tracked || !tracked->pending)
        return;
    tracked->pending = false;
}
}
