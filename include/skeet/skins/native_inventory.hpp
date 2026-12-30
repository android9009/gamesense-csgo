#pragma once
#include "skeet/skins/catalog.hpp"
#include "skeet/skins/config.hpp"
#include "skeet/skins/inventory_changer.hpp"
#include "skeet/skins/browser_counters.hpp"
#include "skeet/skins/browser_team_attributes.hpp"
#include <map>
#include "skeet/skins/team_loadout.hpp"
#include "skeet/skins/apply.hpp"
#include "skeet/skins/refresh.hpp"
#include "skeet/engine/offset_storage.hpp"
#include <cstddef>
#include <cstdint>

namespace skeet::skins {
struct NativeInventoryBindings {
    void* const& engine_client; // live 4346A514
    void* const& resolver; // owner's capture of4346A890 at43490315, receiver+4
    const std::byte* const& counter_rows; // live 43467EF4, first row +4
    const std::int32_t* const& counters; // live 434670C4
    const engine::NativeOffsetGlobals& offsets;
    ConfigLink* config_registry = nullptr;
    // Optional inventory-changer inputs; null keeps the layer disabled.
    const Settings* settings = nullptr;
    const engine::InventoryChangerBindings* inventory_changer = nullptr;
    const Catalog* catalog = nullptr; // agent definition IDs for the planner
};

// Concrete entity-update receiver for 4347030C slot1. The incoming engine
// snapshot has eight-byte entries at +44 and its signed count at +4044.
// No semantic entity resolver or feature-level write callback is substituted.
class NativeInventoryRuntime {
public:
    NativeInventoryRuntime(const WeaponSkinsConfig& settings, NativeInventoryBindings bindings,
                           CounterRandom& random, WeaponRefresh& refresh);
    void process(void* local_player, std::uintptr_t incoming); // complete 4339D6B2
    // Inventory-layer sync only; also driven from the render frame tick so
    // the menu inventory updates without a local player entity.
    void sync_inventory();
private:
    std::int32_t stattrak_counter(void* item);
    const WeaponSkinsConfig& settings_;
    NativeInventoryBindings bindings_;
    CounterRandom& random_;
    WeaponRefresh& refresh_;
    struct AppliedCounter { int definition, paint, team, configured; };
    std::map<void*, AppliedCounter> applied_counters_;
    NativeInventoryChanger inventory_changer_;
};
// Frame-tick bridge: the inventory owner registers its runtime here and
// the EndScene handler ticks it (throttled) so inventory sync runs in the
// main menu, where no entity update ever reaches process() above.
void register_inventory_frame_runtime(NativeInventoryRuntime* runtime);
void tick_inventory_frame();
} // namespace skeet::skins
