#pragma once
#include <cstdint>
#include <string_view>

namespace skeet::skins {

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
