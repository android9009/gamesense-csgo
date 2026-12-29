#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <string_view>

namespace skeet::skins {

struct RarityStripPoint {
    std::int32_t x, y;
};

// A narrow, filled strip with pronounced pointed/bevelled ends. The six points
// are in clockwise order and can be triangulated as a fan by the menu renderer.
// The bevel is deliberately a substantial part of the strip: a short bevel at
// this narrow width looks like a straight rectangle after rasterisation.
// Keeping the geometry here makes the full-height and slope requirements
// testable without a D3D device.
struct RarityStripGeometry {
    std::array<RarityStripPoint, 6> points;
};
inline RarityStripGeometry rarity_strip_geometry(std::int32_t x, std::int32_t y,
                                                  std::int32_t width,
                                                  std::int32_t height) noexcept {
    width = std::max(1, width);
    height = std::max(3, height);
    const auto bevel = std::min(std::max(2, height / 5), height / 3);
    const auto center = x + width / 2;
    RarityStripGeometry result{};
    result.points = {RarityStripPoint{center, y},
                     RarityStripPoint{x + width, y + bevel},
                     RarityStripPoint{x + width, y + height - bevel},
                     RarityStripPoint{center, y + height},
                     RarityStripPoint{x, y + height - bevel},
                     RarityStripPoint{x, y + bevel}};
    return result;
}

// RenderQueue colors are 0xAABBGGRR on little-endian x86. These are the
// hex_color values shipped in items_game.txt's rarities/colors sections.
// Accept both the flat paint_kits_rarity names and the rarities/desc_ names.
inline std::uint32_t paint_rarity_color(std::string_view rarity) noexcept {
    if (rarity.starts_with("rarity_")) rarity.remove_prefix(7);
    else if (rarity.starts_with("desc_")) rarity.remove_prefix(5);
    if (rarity == "default") return 0xff56616au;       // #6a6156
    if (rarity == "common" || rarity == "consumer") return 0xffd9c3b0u; // #b0c3d9
    if (rarity == "uncommon" || rarity == "industrial") return 0xffd9985eu; // #5e98d9
    if (rarity == "rare" || rarity == "mil_spec" || rarity == "mil-spec") return 0xffff694bu; // #4b69ff
    if (rarity == "mythical" || rarity == "restricted") return 0xffff4788u; // #8847ff
    if (rarity == "legendary" || rarity == "classified") return 0xffe62cd3u; // #d32ce6
    if (rarity == "ancient" || rarity == "covert") return 0xff4b4bebu; // #eb4b4b
    if (rarity == "immortal" || rarity == "contraband") return 0xff39aee4u; // #e4ae39
    return 0;
}

} // namespace skeet::skins
