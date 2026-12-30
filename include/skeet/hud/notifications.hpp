#pragma once
#include <chrono>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
namespace skeet::hud {
enum class NotificationKind { hit, miss, purchase };
struct NotificationPart { std::string text; bool colored = false; };
struct PurchaseEntry { std::string key; std::string name; int count = 1; };
struct Notification {
    std::vector<NotificationPart> parts;
    NotificationKind kind{};
    std::chrono::steady_clock::time_point time{};
    std::chrono::steady_clock::time_point reveal_started{};
    float reveal_from = 0;
    float last_width = 0;
    int merge_key = 0;
    std::string merge_weapon;
    int damage_total = 0;
    std::chrono::steady_clock::time_point meta_updated{};
    std::vector<PurchaseEntry> purchases;
    std::vector<std::u16string> cached_texts;
    std::vector<float> cached_widths;
    bool texts_dirty = true;
};
inline std::vector<Notification> notifications;
inline Notification& add_notification(NotificationKind kind, std::vector<NotificationPart> parts) {
    if (notifications.size() >= 12)
        notifications.erase(notifications.begin());
    Notification entry;
    entry.kind = kind;
    entry.parts = std::move(parts);
    entry.time = entry.reveal_started = std::chrono::steady_clock::now();
    notifications.push_back(std::move(entry));
    return notifications.back();
}
}
