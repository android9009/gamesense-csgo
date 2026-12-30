#pragma once
#include "skeet/engine/build_skin_bindings.hpp"
#include "skeet/skins/browser_decals.hpp"
#include "skeet/skins/config.hpp"
#include "skeet/skins/team_loadout.hpp"
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace skeet::skins {
class Catalog;
// One fake CEconItem derived from a skin-changer selection. Pure data: the
// planner below never touches engine objects, so it can be exercised against
// authored Settings fixtures without a live client.
struct FakeInventoryItem {
    std::uint64_t item_id = 0; // deterministic, marked with 0xE000... bits
    std::uint16_t definition = 0;
    std::int32_t paintkit = 0;
    std::int32_t seed = 0;
    float wear = 0.0f;
    bool stattrak = false;
    std::int32_t team = 0; // 2 = T, 3 = CT, 0 = shared legacy record
    bool agent = false; // agent items occupy loadout slot 56 (definition slot 55)
    std::uint16_t rarity = 0; // econ rarity for the packed fields word (bits 11-14)
    bool shared = false; // identical record on both teams: equip on T and CT
    std::array<std::uint32_t, 5> stickers{}; // sticker kit ids, slots 0-4 (0 = empty)
};
bool operator==(const FakeInventoryItem&, const FakeInventoryItem&) noexcept;
std::uint64_t fake_inventory_item_id(std::uint16_t definition, std::int32_t paintkit,
                                     std::int32_t seed, float wear, bool stattrak,
                                     std::int32_t team) noexcept;
// Every enabled weapon record becomes one fake inventory item, including the
// selected knife models (records 42/59) and gloves. Two sides that resolve to
// the same legacy record collapse into a single shared item; differing T/CT
// paints stay separate. Weapons require paintkit > 0 (a vanilla record adds
// nothing to the inventory); knives and gloves are emitted on their model
// selection alone, exactly like the cosmetic changers treat them.
std::vector<FakeInventoryItem> plan_fake_inventory_items(const Settings&,
                                                         const TeamWeaponLoadout* overrides,
                                                         const Catalog* catalog = nullptr,
                                                         const BrowserDecals* decals = nullptr);

// Injects the planned items into the game's own local inventory as real
// CEconItem shared objects (type cache 1), so they show up in the CS:GO
// inventory/loadout UI and carry the selected paint, seed, wear and StatTrak
// attribute with them. Bindings are optional at engine level: when the client
// signatures do not resolve, sync() is a no-op and the skin changer keeps
// working without the inventory layer. Created items are deduplicated by
// their deterministic IDs and reconciled against the plan on every sync:
// items the current selections no longer produce (re-picked or disabled
// skins) are removed from the inventory again. Sync runs whenever the
// bindings resolve (no menu toggle); full removal is best-effort when the
// GC cache is rebuilt.
// Agents are emitted when a catalog is supplied (their schema definition
// IDs come from it); masks stay cosmetic-only.
class NativeInventoryChanger {
public:
    explicit NativeInventoryChanger(const engine::InventoryChangerBindings* bindings) noexcept
        : bindings_(bindings) {}
    void sync(const Settings&, const TeamWeaponLoadout* overrides,
              const Catalog* catalog = nullptr, const BrowserDecals* decals = nullptr);

private:
    void* base_type_cache(void* inventory);
    // Removes one fake item through the game's own inventory removal
    // (CPlayerInventory vfunc 15, by item ID: drops the view from the
    // ID map and the view vector), drops its shared object from the type
    // cache, and refreshes the Panorama inventory (vfunc 16).
    bool remove_one(void* inventory, void* cache, std::uint64_t item_id, void* created);
    // Removes tracked (and, via a view-vector sweep, leftover from a previous
    // injection) fake items whose IDs are absent from the plan.
    std::size_t prune_stale(void* inventory, void* cache,
                            const std::vector<FakeInventoryItem>& plan);
    // Loadout equip: resolves the item's per-team loadout slot through the
    // game's own definition chain and writes the fake item's ID into the
    // inventory loadout array, so the game itself treats the item as
    // equipped for that team/slot ("replace for T/CT" state).
    std::int32_t loadout_slot_for(void* view, std::int32_t team);
    bool equip_in_loadout(void* inventory, void* view, std::uint64_t item_id, std::int32_t team,
                          bool agent = false);
    void unequip_in_loadout(void* inventory, void* view, std::uint64_t item_id);
    // Game GetSOCData, callable only on a vtable-validated view.
    void* validated_soc_data(void* view);
    std::size_t remove_tracked(void* inventory);
    // One-shot reconnaissance used while the creator signature is
    // unresolved: locates the CEconItem vtable through a real inventory
    // item and logs every .text site that materializes it, plus callers.
    // Calls nothing.
    void diagnose_create_candidate();
    const engine::InventoryChangerBindings* bindings_;
    std::map<std::uint64_t, void*> created_; // item_id -> CEconItem*
    std::string last_log_; // last diagnostic line emitted by sync()
    std::uint64_t tracked_steam_id_ = 0;
    void* tracked_inventory_ = nullptr;
    // Last resolved base type cache, keyed by inventory object + steam ID:
    // FindSOCache/CreateBaseTypeCache are not free and must not be re-run on
    // every menu tick.
    void* cached_cache_ = nullptr;
    void* cached_inventory_ = nullptr;
    std::uint64_t cached_steam_id_ = 0;
    bool enabled_ = false;
    bool create_diag_done_ = false;
    bool swept_ = false; // view-vector zombie sweep done for this inventory
};
} // namespace skeet::skins
