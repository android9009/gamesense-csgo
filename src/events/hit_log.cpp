#include "skeet/events/hit_log.hpp"
#include "skeet/hud/notifications.hpp"
#include "skeet/hud/window_settings.hpp"
#include <bit>
#include <cstdio>
#include <cstring>

namespace skeet::events {
std::array<char, 128> player_log_name(std::int32_t index, HitLogPlayerInfo& engine) {
    std::array<char, 128> result{};
    std::array<std::byte, 0x158> info{};
    if (engine.player_info(index, info)) {
        std::memcpy(result.data(), info.data() + 0x10, result.size());
        for (auto& character : result) {
            if (!character)
                break;
            if (character == '\a' || character == '\t' || character == '\n' || character == '\r')
                character = ' ';
        }
        result[20] = 0;
    } else {
        ::sprintf_s(result.data(), result.size(), "%d", index);
    }
    return result;
}
void HitLog::player_hurt(GameEventReader& event, HitLogPlayerInfo& players, misc::NormalLog& log) {
    if (!settings.damage.value)
        return;
    FieldValue attacker, victim, group, damage, health;
    if (event.read(0x455B4DBF, FieldType::integer, attacker))
        return;
    if (event.read(0x8361150E, FieldType::integer, victim))
        return;
    if (event.read(0xB8B40BAC, FieldType::integer, group))
        return;
    if (event.read(0x32130FCF, FieldType::integer, damage))
        return;
    if (event.read(0xF952B07E, FieldType::integer, health))
        return;
    const auto source = players.player_for_user_id(attacker.integer);
    if (source != players.local_player_index())
        return;
    const auto target = players.player_for_user_id(victim.integer);
    if (static_cast<std::uint32_t>(target) - 1 > 63)
        return;
    if (target == players.local_player_index())
        return;
    if (group.integer > 8)
        return;
    const auto name = player_log_name(target, players);
    const auto* const hitgroup = hitgroups[group.integer].begin;
    std::array<char, 54> decoded_format; // native ESP+62..+97
    misc::decode_native_text(format, decoded_format.data());
    if (hud::window_settings.logs && *hud::window_settings.logs) {
        using hud::NotificationPart;
        const auto hp = std::bit_cast<std::int32_t>(health.integer);
        const auto dmg = std::bit_cast<std::int32_t>(damage.integer);
        events::FieldValue weapon;
        std::string weapon_key;
        const char* weapon_label = nullptr;
        if (!event.read(0xFDF97DB0, events::FieldType::string, weapon) && weapon.string) {
            weapon_key = weapon.string;
            if (weapon_key.rfind("weapon_", 0) == 0)
                weapon_key.erase(0, 7);
            if (weapon_key == "inferno" || weapon_key == "molotov" || weapon_key == "incgrenade") {
                weapon_key = "molotov";
                weapon_label = "Molotov";
            } else if (weapon_key == "hegrenade") {
                weapon_label = "Grenade";
            } else if (weapon_key == "knife") {
                weapon_label = "Knife";
            } else {
                weapon_key.clear();
            }
        }
        if (weapon_label) {
            const auto now = std::chrono::steady_clock::now();
            for (auto& entry : hud::notifications) {
                if (entry.kind == hud::NotificationKind::hit && entry.merge_key == target &&
                    entry.merge_weapon == weapon_key &&
                    std::chrono::duration<float>(now - entry.meta_updated).count() <= 1.5f) {
                    entry.damage_total += dmg;
                    entry.meta_updated = entry.time = now;
                    entry.reveal_from = entry.last_width;
                    entry.reveal_started = now;
                    entry.parts = {{"Hit "}, {name.data(), true}, {" with "}, {weapon_label, true},
                                   {" for "}, {std::to_string(entry.damage_total), true}, {" damage ("},
                                   {std::to_string(hp), true}, {" health remaining)"}};
                    break;
                }
            }
            bool merged = false;
            for (auto& entry : hud::notifications)
                if (entry.kind == hud::NotificationKind::hit && entry.merge_key == target &&
                    entry.merge_weapon == weapon_key &&
                    std::chrono::duration<float>(now - entry.meta_updated).count() <= 1.5f) {
                    merged = true;
                    break;
                }
            if (!merged) {
                auto& entry = hud::add_notification(hud::NotificationKind::hit,
                    {{"Hit "}, {name.data(), true}, {" with "}, {weapon_label, true}, {" for "},
                     {std::to_string(dmg), true}, {" damage ("}, {std::to_string(hp), true},
                     {" health remaining)"}});
                entry.merge_key = target;
                entry.merge_weapon = weapon_key;
                entry.damage_total = dmg;
                entry.meta_updated = now;
            }
        } else {
            std::string group_text = hitgroup;
            if (group_text.rfind("the ", 0) == 0)
                group_text.erase(0, 4);
            hud::add_notification(hud::NotificationKind::hit,
                {{"Hit "}, {name.data(), true}, {" in the "}, {group_text, true}, {" for "},
                 {std::to_string(dmg), true}, {" damage ("}, {std::to_string(hp), true},
                 {" health remaining)"}});
        }
    }
    log.format(decoded_format.data(), name.data(), hitgroup,
               std::bit_cast<std::int32_t>(damage.integer),
               std::bit_cast<std::int32_t>(health.integer));
}
} // namespace skeet::events
