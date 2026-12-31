#include "skeet/esp/world_engine.hpp"
#include "skeet/engine/interface_call.hpp"
#include "skeet/engine/debug_log.hpp"
#include "skeet/esp/player_overlay.hpp"
#include "world_engine_detail.hpp"

#pragma STDC FENV_ACCESS ON

namespace skeet::esp {
using namespace world_detail;
void* WorldEntityEngine::by_index(std::int32_t index) const {
    return bindings_.queries.grenades().by_index(index);
}
bool WorldEntityEngine::dormant(void* entity) const {
    return engine::invoke<bool>(static_cast<std::byte*>(entity) + 8, 9);
}
std::uint32_t WorldEntityEngine::client_class_index(void* entity) const {
    const auto* type = engine::invoke<const void*>(static_cast<std::byte*>(entity) + 8, 2);
    return field<std::uint32_t>(type, 0x14);
}
bool WorldEntityEngine::is_weapon(void* entity) const {
    return engine::invoke<bool>(entity, 166);
}
std::int32_t WorldEntityEngine::highest_entity_index() const {
    return field<std::int32_t>(bindings_.queries.grenades().bindings().entity_list, 0x24);
}
std::int32_t WorldEntityEngine::game_type() const {
    return convar_integer(bindings_.game_type);
}
std::int32_t WorldEntityEngine::ammunition(const WorldEntity& entity) const {
    return field<std::int32_t>(reinterpret_cast<const void*>(entity.identity),
                               bindings_.offsets.ammunition);
}
std::int32_t WorldEntityEngine::ammunition_capacity(const WorldEntity& entity) const {
    return engine::invoke<std::int32_t>(reinterpret_cast<void*>(entity.identity), 375);
}
char WorldEntityEngine::bomb_site(std::int32_t index) const {
    if (std::uint32_t(index) & 0xFFFF0000u)
        return 'A';
    auto* entity = by_index(index);
    if (!entity)
        return 'A';
    auto* slot = bindings_.queries.grenades().bindings().player_resource_slot;
    if (!slot)
        return 'A';
    auto* resource = field<void*>(slot, 0);
    if (!resource)
        return 'A';
    // The two SDK calls precede every coordinate load, including the first
    // returned bounds vector. Their providers can mutate the same storage.
    const auto* maximum = engine::invoke<const Vector3*>(entity, 77);
    const auto* minimum = engine::invoke<const Vector3*>(entity, 76);
    const Vector3 center{(maximum->x - minimum->x) * 0.5f + minimum->x,
                         (maximum->y - minimum->y) * 0.5f + minimum->y,
                         (maximum->z - minimum->z) * 0.5f + minimum->z};
    const auto first = field<Vector3>(resource, bindings_.offsets.bomb_site_first);
    const auto second = field<Vector3>(resource, bindings_.offsets.bomb_site_second);
    return squared(center, first) > squared(center, second) ? 'B' : 'A';
}
void WorldEntityEngine::dispatch(ui::RenderQueue& queue, EspFrameOwner& owner, std::int32_t& cursor,
                                 const EspFrameContext& frame, RuntimePlayer& view, void* entity,
                                 EntityOverlayHandler handler) {
    switch (handler) {
    case EntityOverlayHandler::hostage:
        hostage(queue, frame, view, entity);
        break;
    case EntityOverlayHandler::dropped_bomb:
        if (hotkey_active(frame.world_config.bomb_key.value.binding, frame.keys))
            dropped_bomb(queue, owner, cursor, frame, entity);
        break;
    case EntityOverlayHandler::planted_bomb:
        if (hotkey_active(frame.world_config.bomb_key.value.binding, frame.keys))
            planted_bomb(queue, owner, cursor, frame, view, entity);
        break;
    case EntityOverlayHandler::grenade_projectile:
        grenade(queue, owner, frame, entity);
        break;
    case EntityOverlayHandler::inferno:
        inferno(queue, owner, frame, view, entity);
        break;
    case EntityOverlayHandler::defuse_kit:
        if (frame.world_config.dropped_weapon_enable.value &&
            hotkey_active(frame.world_config.dropped_weapon_key.value.binding, frame.keys))
            defuse_kit(queue, owner, frame, view, entity);
        break;
    case EntityOverlayHandler::none:
        break;
    }
}
void WorldEntityEngine::collect_dropped(WorldEntityScan& scan, WorldEntityScan& grenades,
                                        std::array<WorldEntity, 65>& frame_entities, void* entity,
                                        std::int32_t index, std::uint32_t options,
                                        const EspFrameOwner& owner, const EspFrameContext& frame) {
    const auto& config = frame.world_config;
    const bool grenade_enabled = config.grenade_dropped_enable.value &&
        hotkey_active(config.grenade_key.value.binding, frame.keys);
    // No early return when both ESP paths are off: dropped grenades must
    // still reach the cham cache below (grenade chams follow their own
    // toggle, not the grenade ESP enable).
    const auto& offsets = bindings_.offsets;
    std::uint16_t definition;
    // Slot 166 only. Fix32 widened this test with vslot 159, which also
    // matches non-weapon entities: they registered as dropped weapons
    // and draw_dropped_entities then called ammunition_capacity (vslot
    // 375) on a bogus identity, crashing inside the driver (debug-32).
    if (is_weapon(entity)) {
        if (field<std::int32_t>(entity, offsets.owner_handle) != -1)
            return;
        definition = field<std::uint16_t>(entity, offsets.definition);
        // Dropped-item chams are cache-only: carried items (belt/holster
        // attachments, held weapons, previews) share model names with
        // dropped ones, so name matching chammed a player's own belt
        // knife/grenade. Every unowned weapon entity registers here
        // regardless of the ESP toggles (grenades register below, the
        // dropped C4 through its registered bomb handler).
        if (!is_dropped_grenade(definition) && definition != 49)
            config.item_models.add_weapon(reinterpret_cast<std::uintptr_t>(entity) + 4u);
        if (ammunition_weapon(definition)) {
            const auto clip = field<std::int32_t>(entity, offsets.ammunition);
            if (clip < 0 ||
                detail::add(field<std::int32_t>(entity, offsets.reserve_ammunition), clip) <= 0)
                return;
        }
    } else {
        if (owner.defuse_kit_model == -1 ||
            field<std::int16_t>(entity, offsets.model_index) != owner.defuse_kit_model ||
            field<std::int32_t>(entity, offsets.owner_handle) != -1)
            return;
        definition = 55;
    }
    const bool grenade = is_dropped_grenade(definition);
    if (grenade ? !grenade_enabled : !options)
        return;
    Point screen;
    if (!project_point(frame.draw.projection, field<Vector3>(entity, offsets.origin), screen) ||
        definition >= 65)
        return;
    const auto distance = squared(bindings_.view_origin, field<Vector3>(entity, offsets.origin));
    auto& selected = (grenade ? grenades : scan).dropped[definition];
    if (selected.entity && !(distance < selected.distance_squared))
        return;
    auto& value = frame_entities[definition];
    value.identity = reinterpret_cast<std::uintptr_t>(entity);
    value.index = static_cast<std::uint32_t>(index);
    value.definition = definition;
    selected = {&value, distance, screen};
}
std::optional<Rectangle> WorldEntityEngine::bomb_box(ui::RenderQueue& queue, const EspFrameContext& frame,
                                                     void* entity) {
    const auto* minimum = engine::invoke<const Vector3*>(entity, 76);
    const auto* maximum = engine::invoke<const Vector3*>(entity, 77);
    const auto* origin = engine::invoke<const Vector3*>(entity, 10);
    if (!minimum || !maximum || !origin) return std::nullopt;
    // Slots 76/77 bound the planted C4 in world space (bomb_site() centers
    // them directly against world site origins), while weapon-class
    // entities report origin-relative bounds. world_bounds_box() adds the
    // origin it is given, so feeding it world bounds displaced the box by
    // the whole origin vector (the broken C4 box, drawn far from its
    // text). Pick whichever interpretation centers on the entity.
    const Vector3 center_world{(minimum->x + maximum->x) * 0.5f, (minimum->y + maximum->y) * 0.5f,
                               (minimum->z + maximum->z) * 0.5f};
    const Vector3 center_local{origin->x + center_world.x, origin->y + center_world.y,
                               origin->z + center_world.z};
    const bool world_space = squared(center_world, *origin) <= squared(center_local, *origin);
    Rectangle box{};
    if (!world_bounds_box(frame.draw.projection, world_space ? Vector3{0.0f, 0.0f, 0.0f} : *origin,
                          *minimum, *maximum, box))
        return std::nullopt;
    draw_box(queue, box, frame.world_config.bomb_box_color.value);
    return box;
}
void WorldEntityEngine::dropped_bomb(ui::RenderQueue& queue, EspFrameOwner& owner, std::int32_t& cursor,
                                     const EspFrameContext& frame, void* entity) {
    const auto& config = frame.world_config;
    {
        static int dropped_logs = 0;
        if (dropped_logs++ < 10)
            engine::debug_log_line("esp: cp bombesp dropped enabled=%d box=%d text=%d dist=%d ent=%p",
                                   config.bomb.enabled.value ? 1 : 0, config.bomb_box.value ? 1 : 0,
                                   config.bomb_text.value ? 1 : 0, config.bomb_distance.value ? 1 : 0, entity);
    }
    const bool bomb_feature = frame.feature_indicators &&
                              (std::uint32_t(frame.feature_indicators->value) & 16384u);
    if (!config.bomb.enabled.value ||
        !(config.bomb_box.value || config.bomb_text.value || config.bomb_distance.value ||
          bomb_feature))
        return;
    if (bindings_.game_rules && *bindings_.game_rules &&
        !field<std::uint8_t>(*bindings_.game_rules, bindings_.offsets.rules_allow_bomb))
        return;
    if (field<std::int32_t>(entity, bindings_.offsets.dropped_bomb_state))
        return;
    // Same layout as the planted C4: name above the box, distance below
    // it, never every line stacked on the origin point (the 0x14 glyphs
    // overlapped each other there).
    std::optional<Rectangle> rect;
    if (config.bomb_box.value) rect = bomb_box(queue, frame, entity);
    if (config.bomb_text.value || config.bomb_distance.value) {
        const auto origin = field<Vector3>(entity, bindings_.offsets.origin);
        Point screen{};
        if (project_point(frame.draw.projection, origin, screen)) {
            const auto center_x = rect ? detail::add(rect->x, rect->width / 2) : screen.x;
            if (config.bomb_text.value)
                queue.text(center_x, rect ? detail::sub(rect->y, 5) : screen.y,
                           config.bomb_text_color.value, 0x14, 0, owner.dropped_bomb_label);
            if (config.bomb_distance.value)
                distance(queue,
                         {center_x,
                          rect ? detail::add(detail::add(rect->y, rect->height), 6)
                               : detail::add(screen.y, config.bomb_text.value ? 14 : 0)},
                         squared(bindings_.view_origin, origin), config.bomb_distance_color.value);
        }
    }
    if (bomb_feature) {
        if (frame.draw.scripts)
            draw_indicator(*frame.draw.scripts, queue, cursor, "C4", config.bomb_text_color.value,
                           frame.indicator_layout, bindings_.bomb_label_texture, -1.0f);
        else
            draw_indicator(queue, cursor, "C4", config.bomb_text_color.value, frame.indicator_layout,
                           bindings_.bomb_label_texture, -1.0f);
    }
}
void WorldEntityEngine::defuse_kit(ui::RenderQueue& queue, const EspFrameOwner& owner,
                                   const EspFrameContext& frame, RuntimePlayer& view,
                                   void* entity) {
    if (!frame.world_config.dropped_weapons.value ||
        field<std::int32_t>(view.engine_entity, bindings_.offsets.team) == 2)
        return;
    if (field<std::int16_t>(entity, bindings_.offsets.model_index) != owner.defuse_kit_model)
        return;
    Point screen;
    if (!project_point(frame.draw.projection, field<Vector3>(entity, bindings_.offsets.origin),
                       screen))
        return;
    queue.text(screen.x, screen.y, frame.world_config.dropped_weapon_color.value, 0x14, 0, u"KIT");
    if (frame.world_config.dropped_weapons.value & 16)
        distance(queue, {screen.x, detail::add(screen.y, 10)},
                 squared(bindings_.view_origin, field<Vector3>(entity, bindings_.offsets.origin)),
                 frame.world_config.dropped_weapon_color.value);
}
} // namespace skeet::esp
