#include "skeet/skins/image_catalog.hpp"
#include "skeet/skins/rarity.hpp"
#include <cassert>

using namespace skeet::skins;

int main() {
    // Deliberately put the flat rarity section before paint_kits: resolution
    // must not depend on the order of sections in items_game.txt.
    const auto data = parse_image_catalog(R"schema(
        "items_game" {
          "paint_kits_rarity" {
            "cu_fire_serpent" "ancient"
            "182" "common"
          }
          "paint_kits" {
            "180" { "name" "cu_fire_serpent" }
            "181" { "name" "cu_next" "rarity" "legendary" }
          }
        }
    )schema");
    assert(data.paint_rarity.at(180) == "ancient");
    assert(data.paint_rarity.at(181) == "legendary");
    assert(data.paint_rarity.at(182) == "common");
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
}
