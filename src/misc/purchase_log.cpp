#include "skeet/misc/purchase_log.hpp"
#include "skeet/hud/notifications.hpp"
#include "skeet/hud/window_settings.hpp"
#include <array>
#include <cstdio>
#include <utility>
#include "skeet/engine/interface_call.hpp"

namespace skeet::misc {
namespace {
constexpr std::uint32_t purchase_hash = 0xD6CAA6ED;
}

void PurchaseLogRuntime::item_purchase(events::GameEventReader& event,
                                       events::EngineEventPlayers& players) {
    if (!settings.purchases.value)
        return;
    events::FieldValue user, weapon;
    if (event.read(0x8361150E, events::FieldType::integer, user))
        return;
    if (event.read(0xFDF97DB0, events::FieldType::string, weapon))
        return;
    const auto index = players.player_for_user_id(user.integer);
    if (static_cast<std::uint32_t>(index) - 1 > 63)
        return;
    if (index == players.local_player_index())
        return;
    auto* target = engine::invoke<void*>(entity_list, 3, index);
    if (!target)
        return;
    const auto filter = targets.capture(players.local_entity());
    if (!rage::target_is_enemy(filter, target))
        return; // complete4339EF8C
    if (!weapon.string || events::event_hash(weapon.string) == 0x4DC70629)
        return;
    const auto name = events::player_log_name(index, players);
    std::array<char, 16> decoded_format;
    decode_native_text(format, decoded_format.data());
    if (hud::window_settings.logs && *hud::window_settings.logs) {
        std::string key = weapon.string;
        if (key.rfind("weapon_", 0) == 0)
            key.erase(0, 7);
        std::string pretty = key;
        for (const auto& [raw, label] : std::array<std::pair<const char*, const char*>, 15>{
                 std::pair{"ssg08", "SSG08"}, {"awp", "AWP"}, {"scar20", "SCAR20"}, {"g3sg1", "G3SG1"},
                 {"deagle", "Deagle"}, {"revolver", "Revolver"}, {"flashbang", "Flash"},
                 {"hegrenade", "Grenade"}, {"smokegrenade", "Smoke"}, {"molotov", "Molotov"},
                 {"incgrenade", "Molotov"}, {"decoy", "Decoy"}, {"vest", "Kevlar"},
                 {"vesthelm", "Helmet"}, {"taser", "Taser"}})
            if (key == raw)
                pretty = label;
        const auto now = std::chrono::steady_clock::now();
        const auto build_parts = [&](const hud::Notification& entry) {
            std::vector<hud::NotificationPart> parts{{name.data(), true}, {" bought "}};
            for (std::size_t i = 0; i < entry.purchases.size(); ++i) {
                if (i)
                    parts.push_back({", "});
                std::string text = entry.purchases[i].name;
                if (entry.purchases[i].count > 1)
                    text += "[x" + std::to_string(entry.purchases[i].count) + "]";
                parts.push_back({text, true});
            }
            return parts;
        };
        hud::Notification* existing = nullptr;
        for (auto& entry : hud::notifications)
            if (entry.kind == hud::NotificationKind::purchase && entry.merge_key == index)
                existing = &entry;
        if (existing) {
            bool found = false;
            for (auto& item : existing->purchases)
                if (item.key == key) {
                    ++item.count;
                    found = true;
                }
            if (!found)
                existing->purchases.push_back({key, pretty, 1});
            existing->parts = build_parts(*existing);
            existing->texts_dirty = true;
            existing->time = now;
            existing->reveal_from = existing->last_width;
            existing->reveal_started = now;
        } else {
            auto& entry = hud::add_notification(hud::NotificationKind::purchase, {});
            entry.merge_key = index;
            entry.purchases.push_back({key, pretty, 1});
            entry.parts = build_parts(entry);
        }
    }
    output.format(decoded_format.data(), name.data(), weapon.string);
}

void PurchaseLogRuntime::purchase_listener(void* owner, events::GameEventReader& event,
                                           events::EventPlayerIndices& players) {
    static_cast<PurchaseLogRuntime*>(owner)->item_purchase(
        event, static_cast<events::EngineEventPlayers&>(players));
}
void PurchaseLogRuntime::damage_listener(void* owner, events::GameEventReader& event,
                                         events::EventPlayerIndices& players) {
    auto& runtime = *static_cast<PurchaseLogRuntime*>(owner);
    runtime.damage.player_hurt(event, static_cast<events::HitLogPlayerInfo&>(players),
                               runtime.output);
}
void PurchaseLogRuntime::bind_events(events::EventRegistry& registry) {
    registry.add({events::player_hurt_hash, this, damage_listener});
}
void PurchaseLogRuntime::configuration_changed(bool notify, events::EventRegistry& registry) {
    if (!notify)
        return;
    const auto enabled = settings.purchases.value;
    if (enabled == purchase_subscribed_)
        return;
    purchase_subscribed_ = enabled;
    const events::EventListener listener{purchase_hash, this, purchase_listener};
    if (enabled)
        registry.add(listener);
    else
        registry.remove(listener);
}
void PurchaseLogRuntime::disable_purchase_subscription(events::EventRegistry& registry) {
    if (purchase_subscribed_) {
        purchase_subscribed_ = 0;
        registry.remove({purchase_hash, this, purchase_listener});
    }
}
void PurchaseLogRuntime::unbind_events(events::EventRegistry& registry) {
    disable_purchase_subscription(registry);
    registry.remove({events::player_hurt_hash, this, damage_listener});
}
} // namespace skeet::misc
