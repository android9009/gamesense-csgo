#include "skeet/effects/model_render.hpp"
#include "skeet/engine/interface_call.hpp"
#include "skeet/engine/debug_log.hpp"
#include <cstring>
#include <vector>

namespace skeet::effects {
namespace {
constexpr float byte_scale = 0.0039215688593685626983642578125f;
constexpr std::array<float, 4> night_color{0.35f, 0.34f, 0.36f, 1.0f}; //4346DBF0
template <class T> T read(const void* object, std::size_t offset) {
    T result;
    std::memcpy(&result, static_cast<const std::byte*>(object) + offset, sizeof result);
    return result;
}
template <class... Args> void original(void* object, std::size_t slot, Args... args) {
    auto** table = *static_cast<void***>(object);
    const auto* descriptor = read<void*>(reinterpret_cast<const std::byte*>(table) - 8, 0);
    auto** methods = read<void**>(descriptor, 8);
    reinterpret_cast<engine::MemberFunction<void, Args...>>(methods[slot])(object, args...);
}
std::array<float, 4> prop_color(std::uint32_t packed) {
    return {float(packed & 255) * byte_scale, float((packed >> 8) & 255) * byte_scale,
            float((packed >> 16) & 255) * byte_scale, 1.0f};
}
void multiply(void* record, const std::array<float, 4>& color) {
    auto* bytes = static_cast<std::byte*>(record);
    for (std::size_t channel = 0; channel < 3; ++channel) {
        const auto offset = 0x38 + channel * 4;
        const float result = read<float>(record, offset) * color[channel];
        std::memcpy(bytes + offset, &result, sizeof result);
    }
}
void set_record_color(void* record, const std::array<float, 4>& color) {
    auto* bytes = static_cast<std::byte*>(record);
    for (std::size_t channel = 0; channel < 3; ++channel) {
        const auto offset = 0x38 + channel * 4;
        std::memcpy(bytes + offset, &color[channel], sizeof(float));
    }
}
// Hostages never appear on the studio slot-29 hook (debug-28 gate2 has no
// hostage model at all), so they must arrive through one of the prop batch
// record paths below. The renderable pointer sits at a different offset in
// each record layout (known: +0x48 in 0x60 records), so scan the whole
// record for a cached hostage renderable instead of guessing offsets.
std::array<std::uintptr_t, 64> hostage_renderables(const esp::WorldEspConfig* world) {
    std::array<std::uintptr_t, 64> result{};
    if (world)
        for (std::size_t n = 0; n < result.size(); ++n)
            result[n] = world->item_models.hostages[n].load(std::memory_order_relaxed);
    return result;
}
bool record_carries_renderable(void* record, std::size_t stride,
                               const std::array<std::uintptr_t, 64>& targets) {
    for (std::size_t offset = 0; offset + sizeof(std::uintptr_t) <= stride;
         offset += sizeof(std::uintptr_t)) {
        const auto value = read<std::uintptr_t>(record, offset);
        for (const auto target : targets)
            if (target && target == value)
                return true;
    }
    return false;
}
}
void ModelRenderRuntime::draw_prop_records_50(void* renderer, std::uintptr_t argument,
                                              std::int32_t count, void* records,
                                              std::uintptr_t last,
                                              const esp::EffectsSettings& effects,
                                              bool suppressed) {
    const bool hostage_chams = !suppressed && world_items && settings.hostage_visible.enabled.value &&
                               hotkey_active(world_items->hostage_key.value.binding, item_keys);
    const bool prop_tint = settings.props.value || effects.brightness.value == 2;
    if (!suppressed && records && (prop_tint || hostage_chams)) {
        const auto color =
            settings.props.value ? prop_color(settings.props_color.value) : night_color;
        const auto hostage_color = prop_color(settings.hostage_visible.primary_color.value);
        const auto hostages = hostage_renderables(world_items);
        auto* record = static_cast<std::byte*>(records);
        for (std::int32_t n = 0; n < count; ++n, record += 0x50) {
            if (hostage_chams && record_carries_renderable(record, 0x50, hostages)) {
                set_record_color(record, hostage_color);
                static int hostage_logs = 0;
                if (hostage_logs++ < 10)
                    engine::debug_log_line("model_render: cp hostageprop50");
                continue;
            }
            if (prop_tint)
                multiply(record, color);
        }
    }
    original(renderer, 47, argument, count, records, last);
}
void ModelRenderRuntime::draw_prop_records_48(void* renderer, std::uintptr_t argument,
                                              std::int32_t count, void* records,
                                              std::int32_t stride, std::uintptr_t last,
                                              const esp::EffectsSettings& effects,
                                              bool suppressed) {
    const bool hostage_chams = !suppressed && world_items && settings.hostage_visible.enabled.value &&
                               hotkey_active(world_items->hostage_key.value.binding, item_keys);
    const bool prop_tint = settings.props.value || effects.brightness.value == 2;
    if (!suppressed && records && stride == 0x48) {
        if (prop_tint || hostage_chams) {
            const auto color =
                settings.props.value ? prop_color(settings.props_color.value) : night_color;
            const auto hostage_color = prop_color(settings.hostage_visible.primary_color.value);
            const auto hostages = hostage_renderables(world_items);
            auto* record = static_cast<std::byte*>(records);
            for (std::int32_t n = 0; n < count; ++n, record += 0x48) {
                if (hostage_chams && record_carries_renderable(record, 0x48, hostages)) {
                    set_record_color(record, hostage_color);
                    static int hostage_logs = 0;
                    if (hostage_logs++ < 10)
                        engine::debug_log_line("model_render: cp hostageprop48");
                    continue;
                }
                if (prop_tint)
                    multiply(record, color);
            }
        }
        if (effects.wall_transparency.value != 100) {
            const float alpha = float(effects.wall_transparency.value) * 0.01f;
            auto* record = static_cast<std::byte*>(records);
            for (std::int32_t n = 0; n < count; ++n, record += 0x48)
                std::memcpy(record + 0x44, &alpha, sizeof alpha);
        }
    }
    original(renderer, 49, argument, count, records, stride, last);
}
void ModelRenderRuntime::draw_prop_batches_60(void* renderer, std::uintptr_t argument,
                                              std::int32_t count, ModelPropBatch* batches,
                                              std::int32_t stride, std::uint32_t flags,
                                              void* ragdoll_renderable_vtable,
                                              const esp::EffectsSettings& effects,
                                              bool suppressed) {
    const bool hostage_chams = !suppressed && world_items && settings.hostage_visible.enabled.value &&
                               hotkey_active(world_items->hostage_key.value.binding, item_keys);
    const bool prop_tint = settings.props.value || effects.brightness.value == 2;
    if (!(flags & 0x200) && !suppressed && batches && stride == 0x60 &&
        (prop_tint || hostage_chams)) {
        const auto color =
            settings.props.value ? prop_color(settings.props_color.value) : night_color;
        const auto hostage_color = prop_color(settings.hostage_visible.primary_color.value);
        const auto hostages = hostage_renderables(world_items);
        // Debug-29: hostages DO arrive here (cp hostageprop60 hits), but the
        // vertex tint is invisible for a white cham color and never looks
        // like a flat cham. Classify batches by their first record (a batch
        // is one prop instance) so hostage batches can be drawn separately
        // with a real forced material override below.
        std::vector<char> hostage_batches;
        bool any_hostage_batch = false;
        if (hostage_chams && count > 0) {
            hostage_batches.assign(static_cast<std::size_t>(count), 0);
            for (std::int32_t batch = 0; batch < count; ++batch) {
                auto* first_record = static_cast<std::byte*>(batches[batch].vertices);
                if (first_record && batches[batch].count > 0 &&
                    record_carries_renderable(first_record, 0x60, hostages)) {
                    hostage_batches[static_cast<std::size_t>(batch)] = 1;
                    any_hostage_batch = true;
                }
            }
        }
        for (std::int32_t batch = 0; batch < count; ++batch) {
            auto* record = static_cast<std::byte*>(batches[batch].vertices);
            if (!record)
                continue;
            for (std::int32_t n = 0; n < batches[batch].count; ++n, record += 0x60) {
                void* renderable = read<void*>(record, 0x48);
                if (hostage_chams && record_carries_renderable(record, 0x60, hostages)) {
                    set_record_color(record, hostage_color);
                    static int hostage_logs = 0;
                    if (hostage_logs++ < 10)
                        engine::debug_log_line("model_render: cp hostageprop60");
                    continue;
                }
                if (!prop_tint)
                    continue;
                if (!settings.props.value) {
                    if (renderable && read<void*>(renderable, 0) == ragdoll_renderable_vtable)
                        continue;
                }
                multiply(record, color);
            }
        }
        if (any_hostage_batch) {
            // Draw batch-by-batch: hostage batches get the hostage cham
            // materials (behind-wall pass first, then visible), every other
            // batch draws normally. Only reachable on maps with hostages.
            for (std::int32_t batch = 0; batch < count; ++batch) {
                auto& single = batches[batch];
                if (!hostage_batches[static_cast<std::size_t>(batch)]) {
                    original(renderer, 48, argument, std::int32_t(1), &single, stride, flags);
                    continue;
                }
                bool drew = false;
                if (settings.hostage_behind_wall.enabled.value) {
                    if (auto* material = prepare_material(&materials[15])) {
                        engine::invoke<void>(material, 29, std::int32_t(0x8000), true);
                        engine::invoke<void>(material, 29, std::int32_t(0x4000), true);
                        engine::invoke<void>(renderer, 33, material, std::int32_t(0), std::int32_t(-1));
                        modulate(renderer, settings.hostage_behind_wall.primary_color.value);
                        limit_alpha(renderer, settings.hostage_behind_wall.primary_color.value);
                        original(renderer, 48, argument, std::int32_t(1), &single, stride, flags);
                        engine::invoke<void>(renderer, 33, nullptr, std::int32_t(0), std::int32_t(-1));
                        engine::invoke<void>(material, 29, std::int32_t(0x8000), false);
                        engine::invoke<void>(material, 29, std::int32_t(0x4000), false);
                        drew = true;
                    }
                }
                if (settings.hostage_visible.enabled.value) {
                    if (auto* material = prepare_material(&materials[14]))
                        engine::invoke<void>(renderer, 33, material, std::int32_t(0), std::int32_t(-1));
                    modulate(renderer, settings.hostage_visible.primary_color.value);
                    limit_alpha(renderer, settings.hostage_visible.primary_color.value);
                    original(renderer, 48, argument, std::int32_t(1), &single, stride, flags);
                    engine::invoke<void>(renderer, 33, nullptr, std::int32_t(0), std::int32_t(-1));
                    drew = true;
                }
                if (!drew)
                    original(renderer, 48, argument, std::int32_t(1), &single, stride, flags);
            }
            static int batch_logs = 0;
            if (batch_logs++ < 10)
                engine::debug_log_line("model_render: cp hostagebatch60");
            return;
        }
    }
    original(renderer, 48, argument, count, batches, stride, flags);
}
void ModelRenderRuntime::draw_prop_studio(void* studio_render, std::uintptr_t first,
                                          std::uintptr_t second, std::uintptr_t third,
                                          const esp::EffectsSettings& effects, bool suppressed) {
    const auto saved = save_state(studio_render);
    {
        static int studio_logs = 0;
        if (studio_logs++ < 20)
            engine::debug_log_line("model_render: cp propstudio a=%p b=%p c=%p",
                                   reinterpret_cast<const void*>(first),
                                   reinterpret_cast<const void*>(second),
                                   reinterpret_cast<const void*>(third));
    }
    const bool hostage_chams = !suppressed && world_items && settings.hostage_visible.enabled.value &&
                               hotkey_active(world_items->hostage_key.value.binding, item_keys);
    bool hostage_hit = false;
    if (hostage_chams) {
        const auto hostages = hostage_renderables(world_items);
        for (const auto target : hostages)
            if (target && (target == first || target == second || target == third))
                hostage_hit = true;
    }
    if (hostage_hit) {
        const auto color = prop_color(settings.hostage_visible.primary_color.value);
        engine::invoke<void>(studio_render, 27, color.data());
        static int hostage_logs = 0;
        if (hostage_logs++ < 10)
            engine::debug_log_line("model_render: cp hostagepropstudio");
    } else if (!suppressed && (settings.props.value || effects.brightness.value == 2)) {
        const auto color =
            settings.props.value ? prop_color(settings.props_color.value) : night_color;
        engine::invoke<void>(studio_render, 27, color.data());
    }
    original(studio_render, 30, first, second, third);
    restore_state(studio_render, saved);
}
} // namespace skeet::effects
