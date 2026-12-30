#pragma once
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace skeet::skins {
// Palette metadata describes the schema, not an applied material override.
// Some paint styles use a pre-painted texture and may not honor these colors.
struct PaintPalette {
    std::int32_t style = -1;
    std::array<std::optional<std::array<std::uint8_t, 4>>, 4> colors{};
};
// Display/localization tokens are deliberately not used as image paths.
struct DecalKit {
    std::string name, item_name, material;
    bool patch = false;
    std::string image; // inventory_image_path(image_inventory), empty when absent
};
struct StickerAttributeIds {
    // Zero means missing; IDs are resolved from this installation's schema.
    std::array<std::array<std::uint32_t, 4>, 6> slots{};
    // Diagnostics: sequential indices of well-known attributes. The game
    // assigns paintkit=6, seed=7, wear=8, stattrak=80, so a correct parse
    // must reproduce those numbers (checked once in the debug log).
    std::uint32_t paintkit = 0, seed = 0, wear = 0, kill_eater = 0, total = 0;
};
struct ImageCatalog {
    std::map<std::uint32_t, std::string> items, paints;
    // Paint-kit rarity is stored separately from paint_kits in items_game.txt.
    // The key is the paint-kit id; the value is its rarity token (common,
    // uncommon, rare, mythical, legendary, ancient, immortal, ...).
    std::map<std::uint32_t, std::string> paint_rarity;
    // Item rarity is resolved through prefab inheritance as well as direct
    // item_rarity fields. The by-name form is used for legacy agent entries.
    std::map<std::uint32_t, std::string> item_rarity;
    std::map<std::string, std::string> item_rarity_by_name;
    std::map<std::string, std::uint32_t> item_ids_by_name;
    std::map<std::string, std::string> model_images;
    std::map<std::uint32_t, PaintPalette> palettes;
    // Includes graffiti and other sticker-kit types: classification must be
    // resolved before presenting it as an applicable weapon sticker.
    std::map<std::uint32_t, DecalKit> decals;
    StickerAttributeIds sticker_attributes;
};

// Paintable gloves inherit the common rarity of their base hands prefab.
// Their visible finish is the rare-special-item instead: use the selected
// paint kit when there is one, or the first available finish for a model
// card. An empty finish list deliberately leaves the base item fallback intact.
inline std::optional<std::string> glove_finish_rarity(
    const ImageCatalog& catalog, int paint, std::span<const std::uint16_t> finishes) {
    if (paint >= 0) {
        if (const auto found = catalog.paint_rarity.find(std::uint32_t(paint));
            found != catalog.paint_rarity.end())
            return found->second;
        if (paint > 0) return std::nullopt;
    }
    for (const auto finish : finishes) {
        if (finish == 0) continue;
        if (const auto found = catalog.paint_rarity.find(finish);
            found != catalog.paint_rarity.end())
            return found->second;
    }
    return std::nullopt;
}

inline bool valid_image_name(std::string_view name) noexcept {
    if (name.empty() || name.size() > 128) return false;
    for (char c : name)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false;
    return true;
}
inline bool valid_schema_path(std::string_view name) noexcept {
    if (name.empty() || name.size() > 240 || name.front() == '/' || name.find("..") != name.npos) return false;
    for (char c : name) if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                              c == '_' || c == '/' || c == '.' || c == '-')) return false;
    return true;
}
inline std::string inventory_image_path(std::string_view path) {
    if (!valid_schema_path(path) || !path.starts_with("econ/")) return {};
    std::string result = "resource/flash/" + std::string(path);
    if (!path.ends_with(".png")) result += ".png";
    return result;
}
// The schema accepts three RGB components or four RGBA components.
// Reject malformed entries rather than guessing or silently clamping them.
inline std::optional<std::array<std::uint8_t, 4>> parse_paint_color(std::string_view text) noexcept {
    std::array<std::uint8_t, 4> result{0, 0, 0, 255};
    unsigned count = 0;
    while (!text.empty()) {
        while (!text.empty() && static_cast<unsigned char>(text.front()) <= ' ') text.remove_prefix(1);
        if (text.empty()) break;
        if (count == result.size()) return {};
        unsigned value = 0;
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
        if (parsed.ec != std::errc{} || parsed.ptr == text.data() || value > 255) return {};
        const auto consumed = std::size_t(parsed.ptr - text.data());
        if (consumed < text.size() && static_cast<unsigned char>(text[consumed]) > ' ') return {};
        result[count++] = static_cast<std::uint8_t>(value);
        text.remove_prefix(consumed);
    }
    return count >= 3 ? std::optional{result} : std::nullopt;
}
namespace detail {
struct ItemMetadata {
    std::map<std::uint32_t, std::string> item_names;
    std::map<std::uint32_t, std::string> item_rarity;
    std::map<std::uint32_t, std::string> item_prefab;
    std::map<std::string, std::string> prefab_rarity;
    std::map<std::string, std::string> prefab_parents;
};
struct SchemaScanner {
    std::string_view source;
    std::size_t cursor = 0;
    std::string_view next() noexcept {
        for (;;) {
            while (cursor < source.size() && static_cast<unsigned char>(source[cursor]) <= ' ') ++cursor;
            if (cursor + 1 < source.size() && source[cursor] == '/' && source[cursor + 1] == '/') {
                while (cursor < source.size() && source[cursor] != '\n') ++cursor;
            } else break;
        }
        if (cursor == source.size()) return {};
        if (source[cursor] == '{' || source[cursor] == '}') return source.substr(cursor++, 1);
        if (source[cursor] == '"') {
            const auto start = ++cursor;
            while (cursor < source.size() && source[cursor] != '"') {
                if (source[cursor] == '\\' && cursor + 1 < source.size()) ++cursor;
                ++cursor;
            }
            if (cursor == source.size()) return {};
            auto result = source.substr(start, cursor - start);
            ++cursor;
            return result;
        }
        const auto start = cursor;
        while (cursor < source.size() && static_cast<unsigned char>(source[cursor]) > ' ' &&
               source[cursor] != '{' && source[cursor] != '}') ++cursor;
        return source.substr(start, cursor - start);
    }
};
inline void read_section(SchemaScanner& scanner, std::map<std::uint32_t, std::string>& out,
                         std::map<std::string, std::string>* model_images = nullptr,
                         std::map<std::uint32_t, PaintPalette>* palettes = nullptr,
                         std::map<std::uint32_t, DecalKit>* decals = nullptr,
                         StickerAttributeIds* attributes = nullptr,
                         std::map<std::uint32_t, std::string>* rarities = nullptr,
                         ItemMetadata* metadata = nullptr, bool named_keys = false) {
    std::uint32_t entry_index = 0;
    for (;;) {
        const auto key = scanner.next();
        if (key.empty() || key == "}") return;
        const auto value = scanner.next();
        if (value.empty()) return;
        if (value != "{") continue;
        const std::uint32_t index = entry_index++;
        std::uint32_t id = 0;
        const auto parsed = std::from_chars(key.data(), key.data() + key.size(), id);
        const bool valid_id = parsed.ec == std::errc{} && parsed.ptr == key.data() + key.size();
        int depth = 1;
        std::string_view name, player_model, world_model, image;
        PaintPalette palette;
        std::string_view item_name, sticker_material, patch_material, attribute_class, stored_integer;
        std::string_view rarity, item_rarity, prefab;
        bool palette_present = false;
        while (depth > 0) {
            const auto token = scanner.next();
            if (token.empty()) return; // malformed block must not publish partial entry
            if (token == "{") { ++depth; continue; }
            if (token == "}") { --depth; continue; }
            const auto field = scanner.next();
            if (field.empty()) return;
            if (field == "{") { ++depth; continue; }
            if (field == "}") return;
            if (depth == 1) {
                if (token == "name") name = field;
                else if (token == "model_player") player_model = field;
                else if (token == "model_world") world_model = field;
                else if (token == "image_inventory") image = field;
                else if (attributes && token == "attribute_class") attribute_class = field;
                else if (attributes && token == "stored_as_integer") stored_integer = field;
                else if (decals && token == "item_name") item_name = field;
                else if (decals && token == "sticker_material") sticker_material = field;
                else if (decals && token == "patch_material") patch_material = field;
                else if (rarities && token == "rarity") rarity = field;
                else if (metadata && token == "item_rarity") item_rarity = field;
                else if (metadata && token == "prefab") prefab = field;
                else if (palettes && token == "style") {
                    std::int32_t style = -1;
                    const auto p = std::from_chars(field.data(), field.data() + field.size(), style);
                    if (p.ec == std::errc{} && p.ptr == field.data() + field.size() && style >= 0) {
                        palette.style = style;
                        palette_present = true;
                    }
                } else if (palettes && token.size() == 6 && token.substr(0, 5) == "color" && token[5] >= '0' && token[5] <= '3') {
                    const auto index = std::size_t(token[5] - '0');
                    palette.colors[index] = parse_paint_color(field);
                    palette_present = true;
                }
            }
        }
        if (metadata) {
            if (named_keys) {
                if (!item_rarity.empty())
                    metadata->prefab_rarity.insert_or_assign(std::string(key), std::string(item_rarity));
                if (!prefab.empty())
                    metadata->prefab_parents.insert_or_assign(std::string(key), std::string(prefab));
            } else if (valid_id) {
                if (!name.empty()) metadata->item_names.insert_or_assign(id, std::string(name));
                if (!item_rarity.empty())
                    metadata->item_rarity.insert_or_assign(id, std::string(item_rarity));
                if (!prefab.empty())
                    metadata->item_prefab.insert_or_assign(id, std::string(prefab));
            }
        }
        if (valid_id && valid_image_name(name)) out.insert_or_assign(id, std::string(name));
        if (attributes) {
            // items_game.txt keys the attributes section by definition
            // index and carries the attribute name in the inner "name"
            // field (debug-25: 241 entries, every name-keyed match missed,
            // while the real file resolves paintkit=6 by numeric key).
            // Accept both layouts: prefer the explicit numeric key, fall
            // back to the sequential entry position for name-keyed dumps.
            attributes->total = index + 1;
            const std::uint32_t attr_id = valid_id ? id : index;
            const std::string_view attr_name =
                name == "paintkit" || name == "set item texture seed" || name == "wear rating" ||
                        name == "kill eater" || name.starts_with("sticker slot ")
                    ? name
                    : key;
            if (attr_name == "paintkit") attributes->paintkit = attr_id;
            else if (attr_name == "set item texture seed") attributes->seed = attr_id;
            else if (attr_name == "wear rating") attributes->wear = attr_id;
            else if (attr_name == "kill eater") attributes->kill_eater = attr_id;
            else if (attr_name.starts_with("sticker slot ")) {
                // Require exact names, classes and storage type; reject similarly
                // named unrelated attributes instead of relying on fixed IDs.
                static constexpr std::array<std::string_view, 4> kinds{"id", "wear", "scale", "rotation"};
                static constexpr std::array<std::string_view, 4> classes{
                    "sticker_slot_id", "sticker_slot_wear", "sticker_slot_scale", "sticker_slot_rotation"};
                const auto suffix = attr_name.substr(13);
                if (suffix.size() >= 3 && suffix[0] >= '0' && suffix[0] <= '5' && suffix[1] == ' ') {
                    const auto slot = std::size_t(suffix[0] - '0');
                    for (std::size_t i = 0; i < kinds.size(); ++i)
                        if (suffix.substr(2) == kinds[i] && attribute_class == classes[i] &&
                            stored_integer == (i == 0 ? "1" : "0"))
                            attributes->slots[slot][i] = attr_id;
                }
            }
        }
        if (valid_id && palettes && palette_present) palettes->insert_or_assign(id, palette);
        if (valid_id && rarities && !rarity.empty())
            rarities->insert_or_assign(id, std::string(rarity));
        if (valid_id && id != 0 && decals && valid_image_name(name)) {
            const auto material = patch_material.empty() ? sticker_material : patch_material;
            // Names and material paths can later be used for lookup; reject
            // unsafe paths, but never interpret localization tokens as paths.
            if (valid_schema_path(material) && item_name.size() <= 256)
                decals->insert_or_assign(id, DecalKit{std::string(name), std::string(item_name),
                                                       std::string(material), !patch_material.empty(),
                                                       inventory_image_path(image)});
        }
        if (valid_id && model_images) {
            const auto path = inventory_image_path(image);
            if (!path.empty()) for (auto model : {player_model, world_model})
                if (model.starts_with("models/") && valid_schema_path(model))
                    model_images->insert_or_assign(std::string(model), path);
        }
    }
}
}
inline std::vector<std::string_view> schema_words(std::string_view text) {
    std::vector<std::string_view> result;
    while (!text.empty()) {
        while (!text.empty() && static_cast<unsigned char>(text.front()) <= ' ') text.remove_prefix(1);
        if (text.empty()) break;
        std::size_t length = 0;
        while (length < text.size() && static_cast<unsigned char>(text[length]) > ' ') ++length;
        result.push_back(text.substr(0, length));
        text.remove_prefix(length);
    }
    return result;
}

inline std::string resolve_prefab_rarity(
    std::string_view name, const detail::ItemMetadata& metadata,
    std::map<std::string, std::string>& resolved, std::vector<std::string>& active) {
    const std::string key(name);
    if (const auto found = resolved.find(key); found != resolved.end()) return found->second;
    if (std::find(active.begin(), active.end(), key) != active.end()) return {};
    if (const auto direct = metadata.prefab_rarity.find(key); direct != metadata.prefab_rarity.end())
        return direct->second;
    active.push_back(key);
    std::string result;
    if (const auto parents = metadata.prefab_parents.find(key); parents != metadata.prefab_parents.end()) {
        for (const auto parent : schema_words(parents->second)) {
            result = resolve_prefab_rarity(parent, metadata, resolved, active);
            if (!result.empty()) break;
        }
    }
    active.pop_back();
    resolved.insert_or_assign(key, result);
    return result;
}

inline ImageCatalog parse_image_catalog(std::string_view schema) {
    ImageCatalog result;
    detail::SchemaScanner scanner{schema};
    detail::ItemMetadata metadata;
    std::map<std::string, std::string> rarity_by_name;
    const auto valid_rarity = [](std::string_view value) {
        if (value.empty() || value.size() > 64) return false;
        for (const char c : value)
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '-'))
                return false;
        return true;
    };
    for (;;) {
        const auto token = scanner.next();
        if (token.empty()) break;
        if (token == "paint_kits_rarity") {
            // Unlike paint_kits, this section is a flat name -> rarity map.
            // Resolve names after the whole file has been scanned so section
            // order in items_game.txt does not matter.
            if (scanner.next() != "{") continue;
            for (;;) {
                const auto key = scanner.next();
                if (key.empty() || key == "}") break;
                const auto value = scanner.next();
                if (value.empty() || value == "}" || value == "{" || !valid_rarity(value)) break;
                std::uint32_t id = 0;
                const auto parsed = std::from_chars(key.data(), key.data() + key.size(), id);
                if (parsed.ec == std::errc{} && parsed.ptr == key.data() + key.size())
                    result.paint_rarity.insert_or_assign(id, std::string(value));
                else
                    rarity_by_name.insert_or_assign(std::string(key), std::string(value));
            }
            continue;
        }
        if (token != "items" && token != "prefabs" && token != "paint_kits" &&
            token != "sticker_kits" && token != "attributes") continue;
        if (scanner.next() != "{") continue;
        // Decals use their own ID namespace, never insert them into paints.
        std::map<std::uint32_t, std::string> unused;
        const bool is_items = token == "items";
        const bool is_prefabs = token == "prefabs";
        detail::read_section(scanner, is_items ? result.items : is_prefabs ? unused :
                             token == "paint_kits" ? result.paints : unused,
                             is_items ? &result.model_images : nullptr,
                             token == "paint_kits" ? &result.palettes : nullptr,
                             token == "sticker_kits" ? &result.decals : nullptr,
                             token == "attributes" ? &result.sticker_attributes : nullptr,
                             token == "paint_kits" ? &result.paint_rarity : nullptr,
                             is_items || is_prefabs ? &metadata : nullptr, is_prefabs);
    }
    for (const auto& [id, name] : result.paints) {
        const auto found = rarity_by_name.find(name);
        if (found != rarity_by_name.end()) result.paint_rarity.insert_or_assign(id, found->second);
    }

    // Items can inherit item_rarity from one or more prefabs. Resolve after
    // the complete file is read because prefab and item sections may be repeated.
    std::map<std::string, std::string> prefab_cache;
    std::map<std::uint32_t, std::string> item_cache;
    auto item_rarity = [&](std::uint32_t id) -> std::string {
        if (const auto cached = item_cache.find(id); cached != item_cache.end()) return cached->second;
        std::string value;
        if (const auto direct = metadata.item_rarity.find(id); direct != metadata.item_rarity.end()) {
            value = direct->second;
        } else if (const auto prefab = metadata.item_prefab.find(id); prefab != metadata.item_prefab.end()) {
            std::vector<std::string> active;
            for (const auto parent : schema_words(prefab->second)) {
                value = resolve_prefab_rarity(parent, metadata, prefab_cache, active);
                if (!value.empty()) break;
            }
        }
        item_cache.insert_or_assign(id, value);
        return value;
    };
    for (const auto& [id, name] : metadata.item_names) {
        result.item_ids_by_name.insert_or_assign(name, id);
        const auto rarity = item_rarity(id);
        if (rarity.empty()) continue;
        result.item_rarity.insert_or_assign(id, rarity);
        result.item_rarity_by_name.insert_or_assign(name, rarity);
    }
    // Keep direct-rarity items even in a malformed/partial schema without a name.
    for (const auto& [id, direct] : metadata.item_rarity) {
        if (result.item_rarity.find(id) == result.item_rarity.end()) {
            const auto rarity = item_rarity(id);
            if (!rarity.empty()) result.item_rarity.insert_or_assign(id, rarity);
        }
    }
    return result;
}
inline std::string base_image_path(std::string_view item) {
    if (!valid_image_name(item)) return {};
    return "resource/flash/econ/weapons/base_weapons/" + std::string(item) + ".png";
}
inline std::string finish_image_path(std::string_view item, std::string_view paint,
                                     std::string_view suffix = "_light_large.png") {
    if (!valid_image_name(item) || !valid_image_name(paint) ||
        (suffix != "_light_large.png" && suffix != "_light.png" &&
         suffix != "_medium.png" && suffix != "_large.png")) return {};
    return "resource/flash/econ/default_generated/" + std::string(item) + "_" + std::string(paint) + std::string(suffix);
}
} // namespace skeet::skins
