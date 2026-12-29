#include "skeet/skins/image_catalog.hpp"
#include "skeet/skins/rarity.hpp"
#include <cassert>

using namespace skeet::skins;

int main() {
    // Deliberately put the flat rarity and prefab sections before their users:
    // resolution must not depend on section order in items_game.txt.
    const auto data = parse_image_catalog(R"schema(
        "items_game" {
          "paint_kits_rarity" {
            "cu_fire_serpent" "ancient"
            "sporty_light_blue" "ancient"
            "sporty_military" "rare"
            "182" "common"
          }
          "prefabs" {
            "weapon_base" { "item_rarity" "common" }
            "melee" { "prefab" "weapon_base" }
            "melee_unusual" { "prefab" "melee" "item_rarity" "ancient" }
            "wearable" { "item_rarity" "common" }
            "hands" { "prefab" "wearable" }
            "hands_paintable" { "prefab" "hands" }
            "customplayer" { "prefab" "wearable" }
          }
          "items" {
            "42" { "name" "weapon_knife" "prefab" "melee" }
            "500" { "name" "weapon_bayonet" "prefab" "melee_unusual" }
            "5028" { "name" "t_gloves" "prefab" "hands" }
            "5030" { "name" "sporty_gloves" "prefab" "hands_paintable" }
            "5038" { "name" "customplayer_tm_anarchist" "prefab" "customplayer" "item_rarity" "common" }
            "5039" { "name" "customplayer_tm_legend" "prefab" "customplayer" "item_rarity" "legendary" }
          }
          "paint_kits" {
            "0" { "name" "default" }
            "180" { "name" "cu_fire_serpent" }
            "181" { "name" "cu_next" "rarity" "legendary" }
            "10018" { "name" "sporty_light_blue" }
            "10019" { "name" "sporty_military" }
          }
        }
    )schema");
    // Paint zero has no independent rarity entry; the renderer uses item rarity.
    assert(data.paint_rarity.find(0) == data.paint_rarity.end());
    assert(data.paint_rarity.at(180) == "ancient");
    assert(data.paint_rarity.at(181) == "legendary");
    assert(data.paint_rarity.at(182) == "common");
    assert(data.item_rarity.at(42) == "common");
    assert(data.item_rarity.at(500) == "ancient");
    assert(data.item_rarity.at(5028) == "common");
    // The paintable glove prefab still inherits common, but its visible
    // finishes carry the actual rarity used by the card.
    assert(data.item_rarity.at(5030) == "common");
    const std::array<std::uint16_t, 2> glove_finishes{10018, 10019};
    assert(glove_finish_rarity(data, -1, glove_finishes).value() == "ancient");
    assert(glove_finish_rarity(data, 0, glove_finishes).value() == "ancient");
    assert(glove_finish_rarity(data, 10019, glove_finishes).value() == "rare");
    assert(!glove_finish_rarity(data, -1, std::span<const std::uint16_t>{}));
    assert(data.item_rarity.at(5038) == "common");
    assert(data.item_rarity.at(5039) == "legendary");
    assert(data.item_rarity_by_name.at("weapon_knife") == "common");
    assert(data.item_rarity_by_name.at("t_gloves") == "common");
    assert(data.item_ids_by_name.at("customplayer_tm_legend") == 5039);
    assert(paint_rarity_color("ancient") == 0xff4b4bebu);
    assert(paint_rarity_color("rarity_ancient") == 0xff4b4bebu);
    assert(paint_rarity_color("covert") == 0xff4b4bebu);
    assert(paint_rarity_color("common") == 0xffd9c3b0u);
    assert(paint_rarity_color("uncommon") == 0xffd9985eu);
    assert(paint_rarity_color("rare") == 0xffff694bu);
    assert(paint_rarity_color("mythical") == 0xffff4788u);
    assert(paint_rarity_color("legendary") == 0xffe62cd3u);
    assert(paint_rarity_color("immortal") == 0xff39aee4u);
    assert(paint_rarity_color("not-a-rarity") == 0);

    // The indicator is exactly a narrow rectangle. Its top and bottom are
    // straight and its height is the complete supplied card height.
    const auto strip = rarity_strip_geometry(10, 20, 2, 65);
    const auto& p = strip.points;
    assert(p[0].x == 10 && p[0].y == 20);
    assert(p[1].x == 12 && p[1].y == 20);
    assert(p[2].x == 12 && p[2].y == 85);
    assert(p[3].x == 10 && p[3].y == 85);
    assert(p[1].x - p[0].x == 2 && p[3].y - p[0].y == 65);
    assert(p[0].y == p[1].y && p[2].y == p[3].y);
    assert(p[0].x == p[3].x && p[1].x == p[2].x);

    // Tiny thumbnails still produce bounded, non-inverted geometry without
    // introducing a minimum-height bevel or cropping the supplied height.
    const auto tiny = rarity_strip_geometry(-3, 7, 1, 2).points;
    assert(tiny[0].y == 7 && tiny[3].y == 9);
    assert(tiny[1].y == 7 && tiny[2].y == 9);
    const auto one = rarity_strip_geometry(4, 8, 0, 0).points;
    assert(one[0].x == 4 && one[0].y == 8);
    assert(one[1].x == 5 && one[2].y == 9);
}
