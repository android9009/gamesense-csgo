#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

namespace skeet::skins {
struct CatalogChoice {
    std::uint32_t value;
    std::u16string name;
    // Agents use an index in value; item_id is the installed schema definition.
    // It is zero when the schema has no matching item (for example, a legacy model).
    std::uint32_t item_id = 0;
};
// Explicit engine schema/localization boundary: no baked-in replacement catalog.
class Catalog {
public:
    virtual ~Catalog() = default;
    virtual bool available() = 0;
    virtual std::uint32_t maximum_paintkit() const = 0;
    virtual std::span<const std::uint16_t> paintkits(std::uint16_t item) = 0;
    virtual std::optional<std::u16string> paintkit_name(std::uint32_t id) = 0;
    // Numeric econ rarity (0 default, 1 common .. 6 ancient, 7 immortal)
    // for a definition/paintkit pair, from the schema rarity tables.
    // Zero when unknown: the created item then keeps the default rarity.
    virtual std::uint16_t paint_rarity_value(std::uint16_t item, std::int32_t paintkit) {
        (void)item;
        (void)paintkit;
        return 0;
    }
    // Schema attribute-definition indices for the six sticker slots
    // ([slot][id, wear, scale, rotation]); zero when unresolved.
    virtual std::array<std::array<std::uint32_t, 4>, 6> sticker_attribute_ids() {
        return {};
    }
    virtual std::span<const CatalogChoice> glove_models() = 0;
    virtual std::span<const CatalogChoice> agent_models(std::int32_t team) = 0;
};
class Refresh {
public:
    virtual ~Refresh() = default;
    // 0x4334D9E5 and 0x4346A8A0 scheduling, implemented by the engine adapter.
    virtual void invalidate_weapon_models() = 0;
    virtual float current_time() const = 0;
    virtual void schedule_full_update(float time) = 0;
    // 0x433821B6 queries live team; disconnected/demo/HLTV use team 2.
    virtual std::int32_t agent_team() const = 0;
};
} // namespace skeet::skins
