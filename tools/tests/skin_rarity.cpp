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

    // The rarity indicator is a narrow full-height strip, not a rectangle:
    // both ends have a pronounced inward slope and the middle keeps the full
    // strip width. The bevel must not collapse to a few invisible pixels.
    const auto strip = rarity_strip_geometry(10, 20, 2, 65);
    const auto& p = strip.points;
    assert(p[0].x == 11 && p[0].y == 20);
    assert(p[1].x == 12 && p[1].y == 33);
    assert(p[2].x == 12 && p[2].y == 72);
    assert(p[3].x == 11 && p[3].y == 85);
    assert(p[4].x == 10 && p[4].y == 72);
    assert(p[5].x == 10 && p[5].y == 33);
    assert(p[1].y - p[0].y >= 13 && p[5].y - p[0].y >= 13);
    assert(p[3].y - p[2].y >= 13 && p[3].y - p[4].y >= 13);
    assert(p[2].y < p[3].y && p[4].y < p[3].y);

    // Tiny thumbnails still produce bounded, non-inverted geometry.
    const auto tiny = rarity_strip_geometry(-3, 7, 1, 2).points;
    assert(tiny[0].y == 7 && tiny[3].y == 10);
    assert(tiny[1].y == 8 && tiny[4].y == 9);
}
