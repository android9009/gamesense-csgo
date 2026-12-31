#pragma once
#include "skeet/client/command_frame.hpp"
#include "skeet/rage/command_phase2.hpp"
#include "skeet/rage/scanning.hpp"

namespace skeet::rage {
// fix100: dormant aimbot. The server stops updating enemies outside the
// PVS, but their server-side pose stays at the last valid record. When the
// normal rage path did not fire this tick, trace that frozen pose (one
// dormant enemy per command, round-robin) and fire when a point clears
// the dormant minimum damage and the current inaccuracy gate.
struct DormantAimbotBindings {
    const GlobalSettings& global;   // quick-stop settings for the stop request
    const AimbotSettings& settings; // per-weapon dormant settings
    const ScanContext& scanner;
    const client::CommandFrame& frame;
    void* local_player;
    void* weapon;
    client::Command& command;
    std::uint32_t hitbox_mask; // regular weapon hitbox selection
    const CommandPhase2Offsets& fire_offsets;
    void* const* game_rules;
    float interval;
    std::uint32_t& scheduler_flags; // native quick-stop request word
    InputBitmap input;
    std::int32_t rotation_key; // advancing command counter
    float gravity = 800.0f;    // standard sv_gravity for airborne prediction
    // fix129: false on ticks where the normal rage path already fired
    // (recorded shot). The pass still runs to refresh the HUD indicator
    // state, but must never trace/fire on top of the recorded shot.
    bool allow_fire = true;
};

void process_dormant_aimbot(const DormantAimbotBindings&) noexcept;

// fix102/106: HUD "DA" indicator state (Feature indicators bit 8192),
// updated by every dormant command pass. locked for display = a dormant
// point passed the damage gate within the last 32 commands.
struct DormantIndicatorState {
    bool active = false;
    bool any_dormant = false;
    std::int32_t now_command = 0;
    std::int32_t last_lock_command = -1000000;
};
DormantIndicatorState& dormant_indicator_state() noexcept;
} // namespace skeet::rage
