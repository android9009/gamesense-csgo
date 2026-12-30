#include "skeet/esp/frame.hpp"
#include "skeet/esp/world_engine.hpp"
#include "skeet/esp/player_engine.hpp"
#include "skeet/engine/interface_call.hpp"
#include "skeet/engine/debug_log.hpp"
#include "detail.hpp"
#include <cmath>
#include <cstring>

#pragma STDC FENV_ACCESS ON

namespace skeet::esp {
namespace {
// Screen-space precipitation. The client drives its own snowfall through
// CSnowFallManager particle systems; replicating that entity/particle
// plumbing for a menu toggle is disproportionate, so the weather toggle
// draws its own streaks/flakes in the HUD pass instead.
struct WeatherState {
    struct Drop { float x{}, y{}, speed{}, length{}; };
    struct Flake { float x{}, y{}, speed{}, phase{}, size{}; };
    std::array<Drop, 220> rain{};
    std::array<Flake, 170> snow{};
    bool seeded = false;
    float last_time = -1.0f;
};
thread_local WeatherState weather_state;
std::uint32_t weather_random(std::uint32_t& state) noexcept {
    state = state * 1664525u + 1013904223u;
    return state >> 8;
}
float weather_unit(std::uint32_t& state) noexcept {
    return float(weather_random(state) & 0xFFFFu) / 65535.0f;
}
void draw_weather(ui::RenderQueue& queue, const WorldEspConfig& config, float now) {
    auto& state = weather_state;
    const auto screen = queue.screen();
    const float width = float(screen.x), height = float(screen.y);
    if (width <= 0.0f || height <= 0.0f)
        return;
    if (!state.seeded) {
        std::uint32_t seed = 0x9E3779B9u;
        for (auto& drop : state.rain) {
            drop.x = weather_unit(seed) * width;
            drop.y = weather_unit(seed) * height;
            drop.speed = 680.0f + weather_unit(seed) * 420.0f;
            drop.length = 10.0f + weather_unit(seed) * 9.0f;
        }
        for (auto& flake : state.snow) {
            flake.x = weather_unit(seed) * width;
            flake.y = weather_unit(seed) * height;
            flake.speed = 32.0f + weather_unit(seed) * 58.0f;
            flake.phase = weather_unit(seed) * 6.2831853f;
            flake.size = (weather_random(seed) & 1u) ? 2.0f : 3.0f;
        }
        state.seeded = true;
    }
    float dt = 0.016f;
    if (state.last_time >= 0.0f && now >= state.last_time) {
        const auto elapsed = now - state.last_time;
        dt = elapsed > 0.05f ? 0.05f : elapsed;
    }
    state.last_time = now;
    std::uint32_t seed = 0x51F15EEDu ^ std::uint32_t(now * 1000.0f);
    if (config.weather_type.value == 1) {
        for (auto& flake : state.snow) {
            flake.y += flake.speed * dt;
            flake.x += std::sin(now * 0.9f + flake.phase) * 14.0f * dt;
            if (flake.y > height + 4.0f) {
                flake.y = -4.0f;
                flake.x = weather_unit(seed) * width;
            }
            if (flake.x < -6.0f) flake.x = width + 4.0f;
            if (flake.x > width + 6.0f) flake.x = -4.0f;
            const auto sway = std::sin(now * 1.7f + flake.phase * 2.0f) * 8.0f;
            const auto size = int(flake.size);
            queue.rectangle({int(flake.x + sway), int(flake.y), size, size, 0xCCE8EEF4u});
        }
    } else {
        const float slant = 0.16f + std::sin(now * 0.23f) * 0.05f;
        for (auto& drop : state.rain) {
            drop.y += drop.speed * dt;
            drop.x -= drop.speed * slant * dt;
            if (drop.y > height + 24.0f) {
                drop.y = -24.0f;
                drop.x = weather_unit(seed) * (width + 160.0f);
            }
            if (drop.x < -30.0f) drop.x = width + 20.0f;
            if (drop.x > width + 30.0f) drop.x = -20.0f;
            queue.line({int(drop.x), int(drop.y), int(drop.x + drop.length * slant),
                        int(drop.y - drop.length), 0x66A8C4DEu});
        }
    }
}
} // namespace

void draw_esp_frame(ui::RenderQueue& queue, EspFrameOwner& owner, std::int32_t& cursor,
                    const EspFrameContext& c) {
    begin_player_frame(owner.frame, c.player_config.activation.value.binding, c.keys,
                       c.players.absolute_frame_time());
    owner.frame.activation = owner.frame.activation && c.player_config.enabled.value;
    const bool team_activation = c.teammate_config
        ? c.teammate_config->enabled.value && hotkey_active(c.teammate_config->activation.value.binding, c.keys)
        : bool(owner.frame.activation);
    if (c.world_config.bomb.enabled.value && hotkey_active(c.world_config.bomb_key.value.binding, c.keys) && c.world_config.bomb_timer.value && owner.frame.timer > 0.0f &&
        owner.notice_entity != -1) {
        const auto site = c.entities.bomb_site(owner.notice_entity);
        const auto fraction =
            detail::sse_min(detail::sse_max((3.0f - owner.frame.timer) / 3.0f, 0.0f), 1.0f);
        if (c.draw.scripts)
            draw_indicator(*c.draw.scripts, queue, cursor, {&site, 1}, 0xFF69F3FCu,
                           c.indicator_layout, c.entities.indicator_texture(), fraction);
        else
            draw_indicator(queue, cursor, {&site, 1}, 0xFF69F3FCu, c.indicator_layout,
                           c.entities.indicator_texture(), fraction);
    }
    c.world_config.item_models.clear();
    auto* initial_view = effective_view_player(c.players);
    if (!initial_view)
        return;
    if (c.world_config.weather.value)
        draw_weather(queue, c.world_config, c.players.absolute_frame_time());
    WorldEntityScan collected, dropped_grenades;
    std::array<WorldEntity, 65> dropped_entities;
    const auto highest = c.entities.highest_entity_index();
    const auto world_maximum_players = c.entities.maximum_players();
    // Key state is one snapshot for the whole frame; resolve the dropped-weapon
    // scan once instead of once per world entity.
    const auto dropped_scan_options = c.world_config.dropped_weapon_enable.value &&
            hotkey_active(c.world_config.dropped_weapon_key.value.binding, c.keys)
        ? std::uint32_t(c.world_config.dropped_weapons.value)
        : 0u;
    for (auto index = world_maximum_players + 1; index < highest; ++index) {
        if (std::uint32_t(index) & 0xFFFF0000u)
            continue;
        auto* entity = c.entities.by_index(index);
        if (!entity)
            continue;
        if (c.entities.dormant(entity))
            continue;
        const auto class_index = c.entities.client_class_index(entity);
        const bool registered = class_index < owner.class_handlers.size() &&
                                owner.class_handlers[class_index] != EntityOverlayHandler::none;
        if (registered) {
            const auto handler = owner.class_handlers[class_index];
            if (handler == EntityOverlayHandler::hostage ||
                handler == EntityOverlayHandler::planted_bomb ||
                handler == EntityOverlayHandler::dropped_bomb) {
                c.world_config.item_models.add(handler != EntityOverlayHandler::hostage,
                                              reinterpret_cast<std::uintptr_t>(entity) + 4u);
                static int reg_logs = 0;
                if (reg_logs++ < 30)
                    engine::debug_log_line("esp: cp reg handler=%d ent=%p rend=%p",
                                           int(handler), entity,
                                           reinterpret_cast<const void*>(reinterpret_cast<std::uintptr_t>(entity) + 4u));
            }
            if (handler == EntityOverlayHandler::grenade_projectile)
                c.world_config.item_models.add_grenade(reinterpret_cast<std::uintptr_t>(entity) + 4u);
            c.entities.dispatch(queue, owner, cursor, c, *initial_view, entity, handler);
            continue;
        }
        // This branch already captured an absent class handler. The native
        // owner has no deferred specialized vector and does not look it up
        // again after the IsWeapon engine call.
        c.entities.collect_dropped(collected, dropped_grenades, dropped_entities, entity, index,
                                   dropped_scan_options, owner, c);
    }
    draw_dropped_entities(queue, collected, c.world_config, c.dropped, c.entities);
    draw_dropped_grenades(queue, dropped_grenades, c.world_config, c.dropped, c.entities);
    // Local ESP is independent of the enemy/teammate paths, which intentionally
    // reject the current view player. Draw only a live, actual local entity.
    const bool local_thirdperson = c.camera_input && *c.camera_input &&
        engine::invoke<std::int32_t>(*c.camera_input, 32, std::int32_t(-1)) != 0;
    if (local_thirdperson && c.local_config && c.local_config->enabled.value &&
        hotkey_active(c.local_config->activation.value.binding, c.keys)) {
        auto* local = c.players.local();
        if (local && local == initial_view && c.players.is_player(*local) &&
            c.players.life(*local) == 0 && !c.players.dormant(*local) &&
            !c.players.suppressed(*local)) {
            const auto index = c.players.index(*local);
            if (index > 0 && index <= 64) {
              if (auto* cached = owner.players.cache.get(std::uint32_t(index))) {
                auto& shared = *cached;
                auto& geometry = shared.geometry;
                update_player_geometry(geometry, *local, c.players, c.players.origin(*local));
                geometry.alpha = 1.0f;
                shared.cached_definition = 0;
                const auto handle = c.players.active_weapon(*local);
                if (handle != -1)
                    if (auto* weapon = c.players.weapon(handle))
                        shared.cached_definition = c.players.definition(*weapon);
                const PreparedPlayer prepared{PreparedPlayerStage::overlay, local, local, &geometry,
                                              index, false, true, &shared};
                const std::uint8_t no_money = 0;
                const PlayerDrawContext draw{c.draw.projection, c.draw.cache, c.draw.camera_fov,
                    no_money, c.draw.flags, c.draw.icons, c.draw.names, c.draw.scripts,
                    c.draw.script_flags};
                queue.set_alpha(1.0f);
                draw_live_prepared_player(queue, *c.local_config, c.world_config, prepared, draw, c.players);
              }
            }
        }
    }
    const auto maximum_players = c.players.maximum_players();
    for (std::int32_t slot = 1; slot < maximum_players; ++slot) {
        const bool blocked =
            c.player_adjustments.records[std::uint32_t(slot)].adjustments.disable_visuals != 0;
        auto* target = c.players.by_index(slot);
        if (target && target == c.players.local()) continue;
        const bool teammate = target && target != initial_view && c.players.is_player(*target) &&
            !(c.players.dormant(*target) ? dormant_enemy(initial_view, target, c.players)
                                        : live_enemy(initial_view, target, c.players));
        const auto& config = teammate && c.teammate_config ? *c.teammate_config : c.player_config;
        const auto prepared =
            prepare_live_player(queue, owner.players, config, c.world_config, c.players,
                                initial_view, slot, teammate ? team_activation : bool(owner.frame.activation), blocked);
        if (prepared.stage == PreparedPlayerStage::observer_panel) {
            draw_live_observer(queue, owner.frame, c.players, initial_view, prepared);
        } else if (prepared.stage == PreparedPlayerStage::overlay) {
            if (teammate && c.teammate_config) {
                // Money is a separate shared legacy descriptor; do not leak it into teammate ESP.
                const std::uint8_t no_money = 0;
                const PlayerDrawContext draw{c.draw.projection, c.draw.cache, c.draw.camera_fov,
                    no_money, c.draw.flags, c.draw.icons, c.draw.names, c.draw.scripts,
                    c.draw.script_flags};
                draw_live_prepared_player(queue, config, c.world_config, prepared, draw, c.players);
            } else {
                draw_live_prepared_player(queue, config, c.world_config, prepared, c.draw, c.players);
            }
        }
    }
}

} // namespace skeet::esp
