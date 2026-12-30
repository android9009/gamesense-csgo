#include "skeet/skins/inventory_changer.hpp"
#include "skeet/engine/debug_log.hpp"
#include "skeet/engine/interface_call.hpp"
#include "skeet/skins/apply.hpp"
#include "skeet/skins/catalog.hpp"
#include "skeet/skins/models.hpp"
#include <algorithm>
#include <bit>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace skeet::skins {
namespace {
// Same near-zero wear the glove cosmetic path writes (gloves.cpp).
constexpr float kGloveWear = std::bit_cast<float>(std::uint32_t(0x3727C5ACu));
// CEconItem field offsets, 32-bit layout from the leaked client econ_item.h
// (cross-checked against the ctor/getters in client65272025): two vptrs,
// then ID/original ID at +8/+0x10 and the dynamic-attribute buffer pointer
// at +0x18 (owned by SetDynamicAttributeValue; never written here), account
// and inventory token at +0x1C/+0x20, and the packed
// definition/origin/quality/level/rarity/in-use word at +0x24.. The
// constructor run by CreateEconItem zeroes the rest, so only the recipe
// fields below are written.
constexpr std::ptrdiff_t kItemId = 0x08;
constexpr std::ptrdiff_t kOriginalId = 0x10;
constexpr std::ptrdiff_t kAccountId = 0x1C;
constexpr std::ptrdiff_t kInventoryToken = 0x20;
constexpr std::ptrdiff_t kDefinition = 0x24;
constexpr std::ptrdiff_t kPackedFields = 0x26;
// CPlayerInventory's inventory-items CUtlVector (legacy inventory-changer
// recipe); its element count sits at vector+4 like every 32-bit CUtlVector.
constexpr std::ptrdiff_t kInventoryViewVector = 0x2C;
// CUtlVector size (element count) inside the header at +0x2C: array +0x2C,
// allocation count +0x30, grow size +0x34, size +0x38. Using the allocation
// field as the count walks the uninitialized capacity tail and corrupts the
// header on unlink -- the first real removal then poisons the next
// AddEconItem, which iterates the size elements and dereferences garbage.
constexpr std::ptrdiff_t kInventoryViewVectorSize = kInventoryViewVector + 0xC;
// C_EconItemView's SO-data pointer: what the game's GetSOCData returns
// (fast path reads exactly this field).
constexpr std::ptrdiff_t kViewSocData = 0x210;
// CPlayerInventory loadout item-ID array: one uint64 per (team, slot) at
// kLoadoutItemIds + (team*57 + slot)*8. Teams are raw CS team numbers
// (2 = T, 3 = CT), slots run 0..56. The game's loadout getter reads this
// array (and validates the item's own per-team slot against it), so writing
// a fake item's ID here is what makes the inventory UI show the item as
// equipped for that team.
constexpr std::ptrdiff_t kLoadoutItemIds = 0xD8;
constexpr std::int32_t kLoadoutSlotsPerTeam = 57;
// Per-team loadout slot array inside CEconItemDefinition (what the game's
// slot getter reads); used as a fallback when its signature misses.
constexpr std::ptrdiff_t kDefinitionLoadoutSlots = 0x28C;
// Econ attribute definition indices (items_game.txt): 6 set item texture
// prefab (paint kit), 7 paint seed, 8 wear, 80 kill eater (StatTrak count).
constexpr std::int32_t kPaintAttribute = 6;
constexpr std::int32_t kSeedAttribute = 7;
constexpr std::int32_t kWearAttribute = 8;
constexpr std::int32_t kStatTrakAttribute = 80;
constexpr std::uint16_t kStatTrakQuality = 9; // ITEM_QUALITY_STRANGE

template <class T> T field(const void* object, std::ptrdiff_t offset) {
    T value;
    std::memcpy(&value, static_cast<const std::byte*>(object) + offset, sizeof(value));
    return value;
}
template <class T> void assign(void* object, std::ptrdiff_t offset, T value) {
    std::memcpy(static_cast<std::byte*>(object) + offset, &value, sizeof(value));
}
// Cheap sanity gate for pointers read out of the game-owned view vector:
// real views/SO objects are allocator-aligned heap pointers far above the
// null page. Anything else found there (uninitialized capacity tail, a torn
// read while the game reallocates the vector on its own thread) must never
// be dereferenced.
bool plausible_pointer(const void* pointer) noexcept {
    const auto value = reinterpret_cast<std::uintptr_t>(pointer);
    return value >= 0x10000 && (value & 3u) == 0;
}
// State-change diagnostic: identical consecutive lines are emitted once, so
// a per-tick sync stays quiet until something actually changes.
void inventory_log(std::string& last, const char* format, ...) {
    char buffer[512]{};
    va_list args;
    va_start(args, format);
    std::vsnprintf(buffer, sizeof buffer, format, args);
    va_end(args);
    if (last != buffer) {
        last = buffer;
        engine::debug_log_line("inventory changer: %s", buffer);
    }
}
// Buffered per-sync diagnostics: lines are collected into one string and
// emitted only when the whole buffer changed since the previous sync, so a
// steady-state tick logs nothing instead of re-printing the plan every
// 15 frames (a single session produced a multi-megabyte log that way).
void dump_append(std::string& dump, const char* format, ...) {
    char buffer[512]{};
    va_list args;
    va_start(args, format);
    std::vsnprintf(buffer, sizeof buffer, format, args);
    va_end(args);
    dump += buffer;
    dump += '\n';
}
void dump_emit_if_changed(std::string& last, const std::string& dump) {
    if (dump == last)
        return;
    last = dump;
    std::size_t pos = 0;
    while (pos < dump.size()) {
        const auto nl = dump.find('\n', pos);
        const auto line = dump.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        if (!line.empty())
            engine::debug_log_line("inventory changer: %s", line.c_str());
        if (nl == std::string::npos)
            break;
        pos = nl + 1;
    }
}
void digest_byte(std::uint32_t& digest, std::uint8_t byte) noexcept {
    digest ^= byte;
    digest *= 16777619u; // FNV-1a
}
void digest_word(std::uint32_t& digest, std::uint32_t word) noexcept {
    for (int shift = 0; shift < 32; shift += 8)
        digest_byte(digest, std::uint8_t(word >> shift));
}
} // namespace

bool operator==(const FakeInventoryItem& a, const FakeInventoryItem& b) noexcept {
    return a.item_id == b.item_id && a.definition == b.definition &&
           a.paintkit == b.paintkit && a.seed == b.seed && a.wear == b.wear &&
           a.stattrak == b.stattrak && a.team == b.team && a.agent == b.agent &&
           a.rarity == b.rarity && a.shared == b.shared && a.stickers == b.stickers;
}
std::uint64_t fake_inventory_item_id(std::uint16_t definition, std::int32_t paintkit,
                                     std::int32_t seed, float wear, bool stattrak,
                                     std::int32_t team) noexcept {
    std::uint32_t digest = 2166136261u;
    digest_word(digest, definition);
    digest_word(digest, std::uint32_t(paintkit));
    digest_word(digest, std::uint32_t(seed));
    digest_word(digest, std::bit_cast<std::uint32_t>(wear));
    digest_byte(digest, stattrak ? 1 : 0);
    digest_word(digest, std::uint32_t(team));
    // 0xE000... marker keeps fake IDs out of the GC-assigned range and makes
    // 0 impossible; the definition rides in the next bits, digest below.
    return 0xE000000000000000ULL | (std::uint64_t(definition) << 32) | digest;
}
std::vector<FakeInventoryItem> plan_fake_inventory_items(const Settings& settings,
                                                         const TeamWeaponLoadout* overrides,
                                                         const Catalog* catalog,
                                                         const BrowserDecals* decals) {
    std::vector<FakeInventoryItem> items;
    const auto push = [&](std::uint16_t definition, std::int32_t paintkit, std::int32_t seed,
                          float wear, bool stattrak, std::int32_t team, bool agent = false) {
        for (auto& existing : items) {
            if (existing.definition == definition && existing.paintkit == paintkit &&
                existing.seed == seed && existing.wear == wear &&
                existing.stattrak == stattrak) {
                // Same item from the other side's identical record: one
                // shared item, but it must be equipped on BOTH teams or
                // the loadout wheel shows the default item on the side
                // that was not planned first.
                existing.shared = true;
                return;
            }
        }
        FakeInventoryItem item;
        item.definition = definition;
        item.paintkit = paintkit;
        item.seed = seed;
        item.wear = wear;
        item.stattrak = stattrak;
        item.team = team;
        item.agent = agent;
        item.rarity = catalog ? const_cast<Catalog&>(*catalog).paint_rarity_value(definition, paintkit)
                              : std::uint16_t(0);
        // Stickers chosen in the browser (per definition+paint) ride on
        // the fake item as dynamic attributes. They are folded into the
        // deterministic item id so changing a sticker replaces the item
        // (old id pruned, new id created) instead of needing a recreate
        // of an in-place item whose view already copied its attributes.
        if (!agent && decals && paintkit >= 0) {
            if (const auto found = find_browser_decals(*decals, definition, paintkit))
                item.stickers = (*decals)[*found].kits;
        }
        item.item_id = fake_inventory_item_id(definition, paintkit, seed, wear, stattrak, team);
        if (std::any_of(item.stickers.begin(), item.stickers.end(), [](std::uint32_t kit) { return kit != 0; })) {
            std::uint32_t folded = std::uint32_t(item.item_id);
            for (std::size_t slot = 0; slot < item.stickers.size(); ++slot) {
                folded ^= item.stickers[slot] + 0x9e3779b9u + (folded << 6) + (folded >> 2) +
                          std::uint32_t(slot + 1) * 0x85ebca6bu;
            }
            item.item_id = (item.item_id & ~0xffffffffULL) | folded;
        }
        items.push_back(item);
    };
    const auto push_record = [&](std::uint16_t definition, const WeaponSkin& record,
                                 std::int32_t team, bool require_paint) {
        if (!record.enabled || (require_paint && record.paintkit <= 0))
            return;
        const auto quality = std::clamp(record.quality, 0, 100);
        push(definition, record.paintkit, record.seed, quality_to_wear(quality),
             record.stattrak != 0, team);
    };
    // Old configs carry records for slots that are not skinable weapons at
    // all: the knife pseudo-slots (42/59 in the legacy layout, handled by
    // the knife branch below) and grenades/defuse/decoy defs no finish
    // exists for. Fake items for those must never be created: the game adds
    // them happily, leaving grenade "skins" and duplicate knives behind.
    // With a warm catalog the finish list is the filter; 42/59 stay skipped
    // even without one.
    const auto paints_of = [&](std::uint16_t def) {
        return catalog ? const_cast<Catalog&>(*catalog).paintkits(def)
                       : std::span<const std::uint16_t>{};
    };
    const bool catalog_warm = !paints_of(7).empty(); // AK-47 always has finishes
    for (std::int32_t definition = 1; definition <= 64; ++definition) {
        if (definition == 42 || definition == 59)
            continue;
        if (catalog_warm && paints_of(std::uint16_t(definition)).empty())
            continue;
        for (const std::int32_t team : {2, 3}) {
            const auto slot = weapon_config_slot(definition, team);
            if (slot < 0)
                continue;
            push_record(std::uint16_t(definition),
                        effective_weapon_skin(settings.weapons, overrides, definition, team, slot),
                        team, true);
        }
    }
    for (const std::int32_t team : {2, 3}) {
        const bool ct = team == 3;
        if ((ct ? settings.knife_ct.value : settings.knife_t.value) != 0) {
            if (const auto* model =
                    knife_model(ct ? settings.knife_model_ct.value : settings.knife_model_t.value)) {
                const auto slot = weapon_config_slot(model->definition, team);
                if (slot >= 0)
                    push_record(model->definition, settings.weapons.value[std::size_t(slot)], team,
                                false);
            }
        }
        if ((ct ? settings.glove_ct.value : settings.glove_t.value) != 0) {
            const auto definition =
                ct ? settings.glove_model_ct.value : settings.glove_model_t.value;
            const auto paint = ct ? settings.glove_paint_ct.value : settings.glove_paint_t.value;
            if (definition > 0 && definition <= 65535)
                push(std::uint16_t(definition), paint, 0, kGloveWear, false, team);
        }
        // Agents: the settings store the catalog choice index; the schema
        // definition ID comes from the catalog (zero for legacy models).
        if (catalog && (ct ? settings.agent_ct.value : settings.agent_t.value) != 0) {
            const auto index = ct ? settings.agent_model_ct.value : settings.agent_model_t.value;
            if (index >= 0) {
                static std::string agent_log[2];
                inventory_log(agent_log[team - 2], "cp agent-lookup team=%d index=%d catalog=%p vtable=%p",
                              team, index, static_cast<const void*>(catalog),
                              reinterpret_cast<const void*>(field<std::uintptr_t>(catalog, 0)));
                for (const auto& choice : const_cast<Catalog&>(*catalog).agent_models(team)) {
                    if (choice.value == std::uint32_t(index) && choice.item_id > 0 &&
                        choice.item_id <= 65535) {
                        push(std::uint16_t(choice.item_id), 0, 0, 0.0f, false, team, true);
                        break;
                    }
                }
            }
        }
    }
    return items;
}
void* NativeInventoryChanger::base_type_cache(void* inventory) {
    if (!bindings_ || !bindings_->ready() || !inventory)
        return nullptr;
    const auto steam_id = field<std::uint64_t>(inventory, 0x08);
    if (cached_cache_ && cached_inventory_ == inventory && cached_steam_id_ == steam_id)
        return cached_cache_;
    void* const gc_system = *bindings_->gc_client_system_global;
    if (!gc_system)
        return nullptr;
    // Legacy recipe: CGCClient::FindSOCache on the GC client subobject at
    // system+0x70 keyed by the inventory owner's two ID words, then the type
    // cache for econ items (type 1).
    auto* so_cache = bindings_->find_so_cache(static_cast<std::byte*>(gc_system) + 0x70,
                                              field<std::uint64_t>(inventory, 0x08),
                                              field<std::uint64_t>(inventory, 0x10), false);
    if (!so_cache)
        return nullptr;
    void* const cache = bindings_->create_base_type_cache(so_cache, 1);
    if (cache) {
        cached_cache_ = cache;
        cached_inventory_ = inventory;
        cached_steam_id_ = steam_id;
        // One-time vtable census of the type cache: removal still does not
        // take objects out of the Panorama-visible cache even with the
        // correct econ pointer (removediag: created == socdata), so the
        // vfunc index used for RemoveObject is suspect. Logging the raw
        // vfunc RVAs identifies the real Add/Remove implementations
        // offline against the pinned client build.
        static void* vtdump_cache = nullptr;
        const auto vtable = field<std::uintptr_t>(cache, 0);
        if (vtdump_cache != cache && bindings_->text_begin && plausible_pointer(cache) &&
            vtable >= reinterpret_cast<std::uintptr_t>(bindings_->text_begin)) {
            vtdump_cache = cache;
            void* const vt_ptr = reinterpret_cast<void*>(vtable);
            const auto base = reinterpret_cast<std::uintptr_t>(bindings_->text_begin) - 0x1000;
            const auto vf = [&](std::ptrdiff_t off) {
                return static_cast<unsigned long long>(field<std::uintptr_t>(vt_ptr, off) - base);
            };
            engine::debug_log_line(
                "inventory changer: cp cachevt cache=%p vt=%llx vf=%llx %llx %llx %llx %llx %llx "
                "%llx %llx",
                cache, static_cast<unsigned long long>(vtable - base), vf(0), vf(4), vf(8), vf(12),
                vf(16), vf(20), vf(24), vf(28));
        }
    }
    return cache;
}
void* NativeInventoryChanger::validated_soc_data(void* view) {
    if (!bindings_ || !bindings_->get_soc_data || !bindings_->text_begin ||
        !plausible_pointer(view))
        return nullptr;
    // Game code must never be entered with a pointer taken from the view
    // vector without validation (debug-9 crashed exactly there on a
    // garbage tail entry). The view vtable is the validation: only real
    // C_EconItemView objects (vtable at client+0xCBA120) may be passed to
    // the game's GetSOCData. Its fast path trusts the cached soc-data
    // field at view+0x210, which our created views may not carry; the
    // slow path then resolves the econ item through the cache by ID --
    // which is what the direct field read in the token scan missed.
    const auto expect_vt =
        reinterpret_cast<std::uintptr_t>(bindings_->text_begin) - 0x1000 + 0xCBA120;
    if (field<std::uintptr_t>(view, 0) != expect_vt)
        return nullptr;
    return bindings_->get_soc_data(view);
}
bool NativeInventoryChanger::remove_one(void* inventory, void* cache, std::uint64_t item_id,
                                        void* created) {
    void* const view = bindings_->get_inventory_item_by_id(inventory, item_id);
    // The object we created is the authoritative cache entry: we handed
    // exactly that pointer to AddObject. GetSOCData on the view is only a
    // fallback for leftovers from a previous injection (created unknown).
    // Panorama enumerates the type cache, so removing the wrong pointer
    // (or none, when the soc-data lookup came back null and overwrote a
    // valid created pointer) left the shared object visible as a stale
    // duplicate even though the sync log counted the removal.
    void* econ_item = created;
    void* socdata_item = nullptr;
    if (view && bindings_->get_soc_data) {
        socdata_item = bindings_->get_soc_data(view);
        if (!econ_item)
            econ_item = socdata_item;
    }
    {
        static std::string remove_diag_seen;
        char key[32]{};
        std::snprintf(key, sizeof key, "%llx;", static_cast<unsigned long long>(item_id));
        if (remove_diag_seen.find(key) == std::string::npos) {
            remove_diag_seen += key;
            engine::debug_log_line(
                "inventory changer: cp removediag id=%llx created=%p socdata=%p raw210=%p "
                "view=%p cache=%p",
                static_cast<unsigned long long>(item_id), created, socdata_item,
                view ? field<void*>(view, kViewSocData) : nullptr, view, cache);
        }
    }
    if (view)
        unequip_in_loadout(inventory, view, item_id);
    // Game-native removal. Manual view-vector unlinking (previous builds)
    // left the view registered in the inventory's by-ID map at +0x40, so
    // FindByID kept reporting the item present and Panorama kept listing
    // it even though the type-cache object was dropped. The game's own
    // path for an SO deletion is: CPlayerInventory vfunc 15 (remove by
    // item ID: erases the map entry and the view-vector slot), then the
    // type-cache RemoveObject, then vfunc 16 to refresh the Panorama
    // inventory. Slot RVAs on the pinned build: 15 -> client+0x6E7650,
    // 16 -> client+0x6E7400 (verified in the CPlayerInventory vtable at
    // client+0xCB0DB0); both are validated against the .text span here
    // before any call. The view pointer is not touched after vfunc 15:
    // the game may release it.
    const auto inv_slot = [&](std::size_t slot) -> void* {
        if (!bindings_->text_begin || !bindings_->text_end || !plausible_pointer(inventory))
            return nullptr;
        void* const* const vtable = field<void* const*>(inventory, 0);
        if (!plausible_pointer(vtable))
            return nullptr;
        void* const fn = vtable[slot];
        const auto addr = reinterpret_cast<std::uintptr_t>(fn);
        if (addr < reinterpret_cast<std::uintptr_t>(bindings_->text_begin) ||
            addr >= reinterpret_cast<std::uintptr_t>(bindings_->text_end))
            return nullptr;
        return fn;
    };
    bool removed = false;
    if (inv_slot(15)) {
        engine::invoke<void>(inventory, 15, std::uint32_t(item_id & 0xffffffffULL),
                             std::uint32_t(item_id >> 32));
        removed = true;
    } else if (view) {
        // Fallback only if the inventory vtable shape is unexpected:
        // unlink the view from the view vector by hand.
        auto** elements = field<void**>(inventory, kInventoryViewVector);
        const auto count = field<std::int32_t>(inventory, kInventoryViewVectorSize);
        if (plausible_pointer(elements) && count > 0 && count < 8192) {
            for (std::int32_t i = 0; i < count; ++i) {
                if (elements[i] != view)
                    continue;
                elements[i] = elements[count - 1];
                assign<std::int32_t>(inventory, kInventoryViewVectorSize, count - 1);
                break;
            }
        }
    }
    if (cache && econ_item) {
        engine::invoke<void*>(cache, 3, econ_item); // RemoveObject
        if (socdata_item && socdata_item != econ_item && plausible_pointer(socdata_item))
            engine::invoke<void*>(cache, 3, socdata_item);
        removed = true;
    }
    if (removed && inv_slot(16))
        engine::invoke<void>(inventory, 16); // RefreshInventory (Panorama)
    return removed;
}
std::size_t NativeInventoryChanger::prune_stale(void* inventory, void* cache,
                                                const std::vector<FakeInventoryItem>& plan) {
    if (!bindings_ || !bindings_->ready() || !inventory || !cache)
        return 0;
    const auto in_plan = [&](std::uint64_t id) {
        return std::any_of(plan.begin(), plan.end(),
                           [&](const FakeInventoryItem& spec) { return spec.item_id == id; });
    };
    std::vector<std::uint64_t> stale;
    for (const auto& entry : created_)
        if (!in_plan(entry.first))
            stale.push_back(entry.first);
    // Fakes left behind by a previous injection survive in the game inventory
    // while created_ starts empty on (re)inject; sweep the view vector once
    // per inventory for our 0xE000-marked IDs the plan does not contain.
    // The sweep resolves each view's econ item through the vtable-
    // validated GetSOCData wrapper: game code must never be entered with
    // a pointer taken from the vector without validation (debug-9 crashed
    // exactly there on a garbage tail entry), and the raw soc-data field
    // at +0x210 is not populated on every view. Within a session
    // created_ tracking covers everything, so one pass per inventory is
    // enough.
    if (!swept_) {
        swept_ = true;
        auto** const elements = field<void**>(inventory, kInventoryViewVector);
        const auto count = field<std::int32_t>(inventory, kInventoryViewVectorSize);
        if (plausible_pointer(elements) && count > 0 && count < 8192) {
            for (std::int32_t i = 0; i < count; ++i) {
                void* const view = elements[i];
                if (!plausible_pointer(view))
                    continue;
                void* const econ_item = validated_soc_data(view);
                if (!plausible_pointer(econ_item))
                    continue;
                const auto id = field<std::uint64_t>(econ_item, kItemId);
                // Exact nibble: GC default items carry 0xF000... IDs and
                // must never be swept (a 0xE000 mask swallowed them).
                if ((id & 0xF000000000000000ULL) != 0xE000000000000000ULL || in_plan(id))
                    continue;
                if (std::find(stale.begin(), stale.end(), id) == stale.end())
                    stale.push_back(id);
            }
        }
    }
    std::size_t removed = 0;
    for (const auto id : stale) {
        void* created = nullptr;
        if (const auto it = created_.find(id); it != created_.end())
            created = it->second;
        if (remove_one(inventory, cache, id, created))
            ++removed;
        created_.erase(id);
    }
    return removed;
}
std::int32_t NativeInventoryChanger::loadout_slot_for(void* view, std::int32_t team) {
    if (!bindings_ || !view || !bindings_->get_item_definition)
        return -1;
    void* const definition = bindings_->get_item_definition(view);
    if (!definition)
        return -1;
    // The game's slot getter reads [definition + 0x28C + team*4] for
    // team 1..3; call it when resolved and read the same field otherwise.
    const auto slot = bindings_->get_definition_loadout_slot
                          ? bindings_->get_definition_loadout_slot(definition, team)
                          : field<std::int32_t>(definition,
                                                kDefinitionLoadoutSlots + std::ptrdiff_t(team) * 4);
    if (slot >= 0 && slot < kLoadoutSlotsPerTeam)
        return slot;
    // Some definitions carry -1 for a team in the slot array even for
    // weapons usable on that side (and genuinely for side-restricted ones
    // like FAMAS on T). Dump the raw array once per (definition, team) so
    // the log shows whether the other team's entry exists to fall back to.
    // The view's own definition-index field (what GetItemDefinition
    // reads at +0x1EA); the econ-side field is not reliably reachable.
    const auto defindex = field<std::uint16_t>(view, 0x1EA);
    static std::string slot_diag_seen;
    char key[64]{};
    std::snprintf(key, sizeof key, "%p:%d;", definition, team);
    if (slot_diag_seen.find(key) == std::string::npos) {
        slot_diag_seen += key;
        engine::debug_log_line(
            "inventory changer: cp slotdiag def=%u team=%d raw=%d s1=%d s2=%d s3=%d s268=%d "
            "defptr=%p view=%p",
            unsigned(defindex), team, slot,
            field<std::int32_t>(definition, kDefinitionLoadoutSlots + 4),
            field<std::int32_t>(definition, kDefinitionLoadoutSlots + 8),
            field<std::int32_t>(definition, kDefinitionLoadoutSlots + 12),
            field<std::int32_t>(definition, 0x268), definition, view);
    }
    return -1;
}
bool NativeInventoryChanger::equip_in_loadout(void* inventory, void* view, std::uint64_t item_id,
                                              std::int32_t team, bool agent) {
    if (!inventory || !view || (team != 2 && team != 3))
        return false;
    auto slot = loadout_slot_for(view, team);
    if (slot < 0)
        return false;
    // Agents carry definition slot 55 but occupy loadout slot 56 (the game
    // getter special-cases exactly that pair when validating).
    if (agent && slot == 55)
        slot = 56;
    assign<std::uint64_t>(inventory,
                          kLoadoutItemIds +
                              (std::ptrdiff_t(team) * kLoadoutSlotsPerTeam + slot) * 8,
                          item_id);
    return true;
}
void NativeInventoryChanger::unequip_in_loadout(void* inventory, void* view, std::uint64_t item_id) {
    if (!inventory || !view)
        return;
    for (const std::int32_t team : {2, 3}) {
        const auto slot = loadout_slot_for(view, team);
        if (slot < 0)
            continue;
        // Clear the resolved slot and, for the 55/56 agent pair, the mapped
        // slot too (only ever when it still holds this exact item ID).
        for (const std::int32_t candidate : {slot, std::int32_t(56)}) {
            if (candidate != slot && slot != 55)
                continue;
            const auto offset = kLoadoutItemIds +
                                (std::ptrdiff_t(team) * kLoadoutSlotsPerTeam + candidate) * 8;
            if (field<std::uint64_t>(inventory, offset) == item_id)
                assign<std::uint64_t>(inventory, offset, 0);
        }
    }
}
std::size_t NativeInventoryChanger::remove_tracked(void* inventory) {
    std::size_t removed = 0;
    if (bindings_ && bindings_->ready() && inventory) {
        void* const cache = base_type_cache(inventory);
        for (const auto& [item_id, created] : created_)
            if (remove_one(inventory, cache, item_id, created))
                ++removed;
    }
    created_.clear();
    swept_ = false;
    cached_cache_ = nullptr;
    cached_inventory_ = nullptr;
    cached_steam_id_ = 0;
    return removed;
}
void NativeInventoryChanger::diagnose_create_candidate() {
    if (!bindings_ || !bindings_->ready_without_create() || !bindings_->get_soc_data ||
        !bindings_->text_begin || !bindings_->text_end || !bindings_->rdata_begin ||
        !bindings_->rdata_end)
        return;
    void* const inventory = *bindings_->local_inventory_global;
    if (!inventory)
        return;
    auto** const elements = field<void**>(inventory, kInventoryViewVector);
    const auto count = field<std::int32_t>(inventory, kInventoryViewVectorSize);
    if (!elements || count <= 0 || count >= 8192)
        return;
    void* view = nullptr;
    for (std::int32_t i = 0; i < count; ++i) {
        if (plausible_pointer(elements[i])) {
            view = elements[i];
            break;
        }
    }
    if (!view)
        return;
    void* const real = bindings_->get_soc_data(view);
    if (!real)
        return;
    const auto vtable = field<std::uintptr_t>(real, 0);
    const auto rdata_begin = reinterpret_cast<std::uintptr_t>(bindings_->rdata_begin);
    const auto rdata_end = reinterpret_cast<std::uintptr_t>(bindings_->rdata_end);
    create_diag_done_ = true; // vtable obtained; one scan from here on
    engine::debug_log_line("inventory create diag: inventory=%p view=%p real=%p vtable=%p count=%d",
                           inventory, view, real, reinterpret_cast<const void*>(vtable), count);
    if (vtable < rdata_begin || vtable >= rdata_end) {
        engine::debug_log_line("inventory create diag: vtable outside client .rdata, scan skipped");
        return;
    }
    const auto* const text_begin = static_cast<const std::byte*>(bindings_->text_begin);
    const auto* const text_end = static_cast<const std::byte*>(bindings_->text_end);
    const auto byte_at = [](const std::byte* p) { return static_cast<unsigned char>(*p); };
    const auto u32_at = [](const std::byte* p) {
        std::uint32_t value;
        std::memcpy(&value, p, sizeof value);
        return value;
    };
    const auto func_start_before = [&](const std::byte* site) -> const std::byte* {
        const std::byte* floor = site - 0x500 < text_begin ? text_begin : site - 0x500;
        for (const std::byte* p = site - 2; p >= floor; --p) {
            if (byte_at(p) != 0x55 || byte_at(p + 1) != 0x8B || byte_at(p + 2) != 0xEC)
                continue;
            if (p == text_begin || byte_at(p - 1) == 0xCC || byte_at(p - 1) == 0xC3 ||
                (p >= text_begin + 3 && byte_at(p - 3) == 0xC2))
                return p;
        }
        return nullptr;
    };
    const auto calls_before = [&](const std::byte* from, const std::byte* to) {
        int calls = 0;
        for (const std::byte* p = from; p < to; ++p)
            if (byte_at(p) == 0xE8)
                ++calls;
        return calls;
    };
    struct Site {
        const std::byte* at;
        int kind; // 1=mov [reg],imm 2=mov [ebp+d8],imm 3=mov [ebp+d32],imm 4=mov eax,imm
    };
    std::vector<Site> sites;
    for (const std::byte* p = text_begin; p + 6 <= text_end; ++p) {
        int kind = 0;
        if (byte_at(p) == 0xC7 && byte_at(p + 1) <= 0x07 && byte_at(p + 1) != 0x04 &&
            byte_at(p + 1) != 0x05 && u32_at(p + 2) == vtable)
            kind = 1;
        else if (byte_at(p) == 0xC7 && byte_at(p + 1) == 0x45 && u32_at(p + 3) == vtable)
            kind = 2;
        else if (byte_at(p) == 0xC7 && byte_at(p + 1) == 0x85 && u32_at(p + 6) == vtable)
            kind = 3;
        else if (byte_at(p) == 0xB8 && u32_at(p + 1) == vtable)
            kind = 4;
        if (kind)
            sites.push_back({p, kind});
    }
    engine::debug_log_line("inventory create diag: vtable sites=%zu", sites.size());
    std::vector<const std::byte*> funcs;
    std::size_t logged = 0;
    for (const auto& site : sites) {
        const std::byte* func = func_start_before(site.at);
        if (func && std::find(funcs.begin(), funcs.end(), func) == funcs.end())
            funcs.push_back(func);
        if (logged++ >= 24)
            continue;
        int ret0 = -1, ret4 = -1, plain = -1;
        if (func) {
            const std::byte* const limit =
                func + 0x400 < text_end ? func + 0x400 : text_end - 2;
            for (const std::byte* p = func; p < limit; ++p) {
                if (ret0 < 0 && byte_at(p) == 0xC2 && byte_at(p + 1) == 0x00 && byte_at(p + 2) == 0x00)
                    ret0 = int(p - func);
                if (ret4 < 0 && byte_at(p) == 0xC2 && byte_at(p + 1) == 0x04 && byte_at(p + 2) == 0x00)
                    ret4 = int(p - func);
                if (plain < 0 && byte_at(p) == 0xC3 && byte_at(p + 1) == 0xCC)
                    plain = int(p - func);
            }
        }
        engine::debug_log_line("inventory create diag: site=%p kind=%d func=%p call_before=%d ret0=%d ret4=%d ret=%d",
                               static_cast<const void*>(site.at), site.kind,
                               static_cast<const void*>(func),
                               func ? calls_before(func, site.at) : -1, ret0, ret4, plain);
    }
    std::size_t caller_logs = 0;
    for (const auto* func : funcs) {
        if (caller_logs >= 48)
            break;
        for (const std::byte* p = text_begin; p + 5 <= text_end; ++p) {
            if (byte_at(p) != 0xE8)
                continue;
            if (p + 5 + field<std::int32_t>(p, 1) != func)
                continue;
            const std::byte* const caller = func_start_before(p);
            engine::debug_log_line("inventory create diag: caller site=%p target=%p func=%p call_before=%d",
                                   static_cast<const void*>(p), static_cast<const void*>(func),
                                   static_cast<const void*>(caller),
                                   caller ? calls_before(caller, p) : -1);
            if (++caller_logs >= 48)
                break;
        }
    }
    engine::debug_log_line("inventory create diag: funcs=%zu callers_logged=%zu", funcs.size(), caller_logs);
}
void NativeInventoryChanger::sync(const Settings& settings, const TeamWeaponLoadout* overrides,
                                  const Catalog* catalog, const BrowserDecals* decals) {
    // No menu toggle by design: the changer runs whenever the bindings are
    // ready. The legacy inventory_changer config value is kept (existing
    // configs/Lua bindings) but no longer gates anything.
    const bool wanted = bindings_ && bindings_->ready();
    if (!wanted) {
        const bool ready = bindings_ && bindings_->ready();
        if (bindings_ && bindings_->ready_without_create() && !bindings_->create_econ_item &&
            !create_diag_done_)
            diagnose_create_candidate();
        inventory_log(last_log_, "stop=not-ready ready=%d diag=%d", ready ? 1 : 0,
                      create_diag_done_ ? 1 : 0);
        if (enabled_) {
            const auto removed = tracked_inventory_ ? remove_tracked(tracked_inventory_) : 0;
            enabled_ = false;
            inventory_log(last_log_, "cleanup, removed=%zu tracked", removed);
        }
        return;
    }
    void* const inventory = *bindings_->local_inventory_global;
    if (!inventory) {
        inventory_log(last_log_, "stop=no-inventory global=%p value=%p",
                      static_cast<const void*>(bindings_->local_inventory_global),
                      static_cast<const void*>(*bindings_->local_inventory_global));
        return;
    }
    const auto steam_id = field<std::uint64_t>(inventory, 0x08);
    if (inventory != tracked_inventory_ || steam_id != tracked_steam_id_) {
        created_.clear(); // GC cache was rebuilt; tracked pointers are stale
        swept_ = false;
        cached_cache_ = nullptr;
        cached_inventory_ = nullptr;
        cached_steam_id_ = 0;
        tracked_inventory_ = inventory;
        tracked_steam_id_ = steam_id;
    }
    // Plan before touching any game inventory API: the frame tick runs this
    // every 15 frames, and with nothing selected and nothing tracked there is
    // no reason to call FindSOCache/CreateBaseTypeCache/GetItemSchema at all.
    std::string plan_dump;
    dump_append(plan_dump, "cp plan-begin catalog=%p", static_cast<const void*>(catalog));
    const auto plan = plan_fake_inventory_items(settings, overrides, catalog, decals);
    dump_append(plan_dump, "cp plan-done n=%zu", plan.size());
    for (const auto& spec : plan)
        dump_append(plan_dump, "cp plan-item def=%u paint=%d team=%d agent=%d id=%llx",
                    unsigned(spec.definition), spec.paintkit, spec.team, spec.agent ? 1 : 0,
                    static_cast<unsigned long long>(spec.item_id));
    static std::string last_plan_dump;
    dump_emit_if_changed(last_plan_dump, plan_dump);
    // Reconcile on every tick: the fake items are a mirror of the current
    // selections, so anything the plan no longer contains (re-picked or
    // disabled skins) leaves the inventory again instead of accumulating
    // next to its replacement.
    if (plan.empty() && created_.empty()) {
        inventory_log(last_log_, "sync plan=0 present=0 added=0 failed=0 removed=0 tracked=%zu",
                      created_.size());
        return;
    }
    std::string slot_dump;
    static std::string last_slot_dump;
    void* const cache = base_type_cache(inventory);
    const auto removed = prune_stale(inventory, cache, plan);
    dump_append(slot_dump, "cp prune-done removed=%zu tracked=%zu", removed, created_.size());
    enabled_ = !plan.empty() || !created_.empty();
    if (plan.empty()) {
        inventory_log(last_log_, "sync plan=0 present=0 added=0 failed=0 removed=%zu tracked=%zu",
                      removed, created_.size());
        dump_emit_if_changed(last_slot_dump, slot_dump);
        return;
    }
    if (!cache) {
        inventory_log(last_log_, "stop=no-type-cache inv=%p steam=%llx", inventory,
                      static_cast<unsigned long long>(steam_id));
        dump_emit_if_changed(last_slot_dump, slot_dump);
        return; // inventory not subscribed yet; next tick retries
    }
    void* const schema = bindings_->get_item_schema();
    // Fake items must sort among the real ones, not after them: the game UI
    // orders the inventory by type/rarity and by GC inventory token inside
    // a group, and flags tokens past what it has seen as NEW. A hash-random
    // token dumps every fake at the bottom of the list under a NEW ribbon.
    // Borrow the neighbourhood of the real tokens (median of the non-fake
    // items) and hand out sequential values from there.
    std::uint32_t token_base = 0;
    std::uint32_t token_seq = 0;
    {
        std::vector<std::uint32_t> real_tokens;
        auto** const elements = field<void**>(inventory, kInventoryViewVector);
        const auto count = field<std::int32_t>(inventory, kInventoryViewVectorSize);
        // One-time vector census: distinguishes "account has no real econ
        // items" (reals legitimately 0, tokens 1..N are correct) from a
        // scan that misses real views (soc-data field wrong for them).
        const auto expect_vt =
            bindings_->text_begin
                ? reinterpret_cast<std::uintptr_t>(bindings_->text_begin) - 0x1000 + 0xCBA120
                : std::uintptr_t(0);
        std::int32_t diag_views = 0, diag_vt = 0, diag_econs = 0, diag_fakes = 0;
        std::uint64_t diag_first_real_id = 0;
        std::uint16_t diag_first_real_def = 0;
        std::uint32_t diag_first_real_tok = 0;
        bool diag_have_real = false;
        if (plausible_pointer(elements) && count > 0 && count < 8192) {
            for (std::int32_t i = 0; i < count; ++i) {
                void* const view = elements[i];
                if (!plausible_pointer(view))
                    continue;
                ++diag_views;
                if (expect_vt && field<std::uintptr_t>(view, 0) == expect_vt)
                    ++diag_vt;
                void* const econ = validated_soc_data(view);
                if (!plausible_pointer(econ))
                    continue;
                ++diag_econs;
                const auto id = field<std::uint64_t>(econ, kItemId);
                if ((id & 0xF000000000000000ULL) == 0xE000000000000000ULL) {
                    ++diag_fakes;
                    continue; // one of ours; its token is not a real one
                }
                const auto tok = field<std::uint32_t>(econ, kInventoryToken);
                if (!diag_have_real) {
                    diag_have_real = true;
                    diag_first_real_id = id;
                    diag_first_real_def = field<std::uint16_t>(econ, kDefinition);
                    diag_first_real_tok = tok;
                }
                if (tok)
                    real_tokens.push_back(tok);
            }
        }
        if (!real_tokens.empty()) {
            std::sort(real_tokens.begin(), real_tokens.end());
            token_base = real_tokens[real_tokens.size() / 2];
        }
        dump_append(slot_dump, "cp token-base=%u reals=%zu", token_base, real_tokens.size());
        static void* tokdiag_inventory = nullptr;
        if (tokdiag_inventory != inventory) {
            tokdiag_inventory = inventory;
            engine::debug_log_line(
                "inventory changer: cp tokdiag inv=%p count=%d views=%d vtviews=%d econs=%d "
                "fakes=%d reals=%zu expectvt=%llx firstreal id=%llx def=%u tok=%u",
                inventory, count, diag_views, diag_vt, diag_econs, diag_fakes, real_tokens.size(),
                static_cast<unsigned long long>(expect_vt),
                static_cast<unsigned long long>(diag_first_real_id), unsigned(diag_first_real_def),
                diag_first_real_tok);
        }
    }
    const auto set_attribute = [&](void* item, std::int32_t index, void* value) {
        if (!schema)
            return;
        // CEconItemSchema attribute-definition table at +0x120 (dword 72 in
        // the legacy recipe), indexed by attribute definition index.
        auto* const definitions = field<void*>(schema, 0x120);
        if (!definitions)
            return;
        auto* const definition =
            field<void*>(static_cast<const std::byte*>(definitions) + 4 * index, 0);
        if (definition)
            bindings_->set_dynamic_attribute_value(item, definition, value);
    };
    // Shared items (identical record for T and CT, collapsed into one by
    // the planner) are equipped on both teams; everything else equips on
    // its planned team, falling back to the other side only when the
    // planned side has no loadout slot for the definition (side-restricted
    // weapons carried by a legacy shared record).
    const auto equip_spec = [&](void* view, const FakeInventoryItem& spec) {
        const auto other = spec.team == 2 ? 3 : 2;
        bool ok = equip_in_loadout(inventory, view, spec.item_id, spec.team, spec.agent);
        if (spec.shared && !spec.agent)
            ok = equip_in_loadout(inventory, view, spec.item_id, other, spec.agent) || ok;
        else if (!ok)
            ok = equip_in_loadout(inventory, view, spec.item_id, other, spec.agent);
        return ok;
    };
    std::size_t present = 0, added = 0, failed = 0, equipped = 0;
    for (const auto& spec : plan) {
        if (void* const existing = bindings_->get_inventory_item_by_id(inventory, spec.item_id)) {
            created_.try_emplace(spec.item_id, nullptr);
            // Leftovers from a previous injection keep the packed fields of
            // their creation build (rarity bits zero -> white rarity bar):
            // rewrite the rarity bits in place from the current plan.
            if (void* const econ = validated_soc_data(existing); plausible_pointer(econ)) {
                const auto packed = field<std::uint16_t>(econ, kPackedFields);
                const auto fixed = std::uint16_t(
                    (packed & ~std::uint16_t(0x7800u)) |
                    std::uint16_t((spec.rarity & 0xFu) << 11));
                if (fixed != packed)
                    assign<std::uint16_t>(econ, kPackedFields, fixed);
            }
            dump_append(slot_dump, "cp slot-present def=%u team=%d slot=%d alt=%d view=%p",
                        unsigned(spec.definition), spec.team, loadout_slot_for(existing, spec.team),
                        loadout_slot_for(existing, spec.team == 2 ? 3 : 2), existing);
            // Side-restricted weapons from a legacy shared record carry no
            // loadout slot for the planner's team (FAMAS on T and the
            // like): equip on the other side instead of silently leaving
            // the item unequipped in the game loadout UI.
            if (equip_spec(existing, spec))
                ++equipped;
            ++present;
            continue;
        }
        void* const item = bindings_->create_econ_item();
        if (!item) {
            ++failed;
            continue;
        }
        assign<std::uint64_t>(item, kItemId, spec.item_id);
        assign<std::uint64_t>(item, kOriginalId, 0);
        assign<std::uint32_t>(item, kAccountId, field<std::uint32_t>(inventory, 0x08));
        // Inventory token just below the real items' median (scan above):
        // the fake sorts among the real items of its group instead of
        // sinking to the bottom, and stays at or below the highest token
        // the client has already seen, so Panorama does not flag it NEW
        // (tokens above the seen maximum are the NEW boundary). The
        // per-sync sequence keeps the values unique without a hash.
        assign<std::uint32_t>(item, kInventoryToken,
                              token_base > token_seq + 1 ? token_base - (++token_seq)
                                                         : token_base + (++token_seq));
        assign<std::uint16_t>(item, kDefinition, spec.definition);
        {
            // Packed fields word at +0x26: origin bits 0-4, quality bits
            // 5-8, level bits 9-10, rarity bits 11-14, in-use bit 15
            // (layout verified against the game's CEconItem
            // serializer/deserializer). The constructor leaves rarity at
            // zero, which Panorama renders as the white default bar.
            auto packed = field<std::uint16_t>(item, kPackedFields);
            packed = std::uint16_t((packed & ~std::uint16_t(0x7800u)) |
                                   std::uint16_t((spec.rarity & 0xFu) << 11));
            if (spec.stattrak)
                packed = std::uint16_t(packed | (kStatTrakQuality << 5));
            assign<std::uint16_t>(item, kPackedFields, packed);
        }
        if (spec.paintkit > 0) {
            float paint = static_cast<float>(spec.paintkit);
            set_attribute(item, kPaintAttribute, &paint);
        }
        float seed = static_cast<float>(spec.seed);
        set_attribute(item, kSeedAttribute, &seed);
        float wear = spec.wear;
        set_attribute(item, kWearAttribute, &wear);
        if (spec.stattrak) {
            std::int32_t kills = 0; // zero is identical as int and float bits
            set_attribute(item, kStatTrakAttribute, &kills);
        }
        if (!spec.agent) {
            // Stickers: schema-resolved attribute indices per slot
            // (id stored as integer, wear/scale/rotation as floats). Only
            // meaningful before AddObject/AddEconItem copy the attributes
            // into the view; unresolved ids (no items_game attributes
            // parsed) skip the slot instead of writing table garbage.
            const auto attr_ids = catalog
                                      ? const_cast<Catalog&>(*catalog).sticker_attribute_ids()
                                      : std::array<std::array<std::uint32_t, 4>, 6>{};
            static bool sticker_ids_logged = false;
            if (!sticker_ids_logged) {
                sticker_ids_logged = true;
                engine::debug_log_line(
                    "inventory changer: cp sticker-ids id=[%u %u %u %u %u %u] slot0 wear=%u "
                    "scale=%u rotation=%u",
                    attr_ids[0][0], attr_ids[1][0], attr_ids[2][0], attr_ids[3][0], attr_ids[4][0],
                    attr_ids[5][0], attr_ids[0][1], attr_ids[0][2], attr_ids[0][3]);
            }
            for (std::size_t slot = 0; slot < spec.stickers.size(); ++slot) {
                const std::uint32_t kit = spec.stickers[slot];
                if (!kit)
                    continue;
                const auto& ids = attr_ids[slot];
                if (!ids[0] || ids[0] >= 1024) {
                    static bool sticker_missing_logged = false;
                    if (!sticker_missing_logged) {
                        sticker_missing_logged = true;
                        engine::debug_log_line(
                            "inventory changer: cp sticker-attr-missing slot=%zu kit=%u "
                            "(schema sticker attribute ids unresolved)",
                            slot, kit);
                    }
                    continue;
                }
                const std::uint64_t kit_id = kit;
                set_attribute(item, std::int32_t(ids[0]), const_cast<std::uint64_t*>(&kit_id));
                if (ids[1] && ids[1] < 1024) {
                    float sticker_wear = 0.0f;
                    set_attribute(item, std::int32_t(ids[1]), const_cast<float*>(&sticker_wear));
                }
                if (ids[2] && ids[2] < 1024) {
                    float sticker_scale = 1.0f;
                    set_attribute(item, std::int32_t(ids[2]), const_cast<float*>(&sticker_scale));
                }
                if (ids[3] && ids[3] < 1024) {
                    float sticker_rotation = 0.0f;
                    set_attribute(item, std::int32_t(ids[3]), const_cast<float*>(&sticker_rotation));
                }
            }
        }
        if (!engine::invoke<bool>(cache, 1, item)) { // AddObject to the type cache
            ++failed;
            continue;
        }
        // AddEconItem reports success with a bool on current builds. The
        // view's initialized flag lives at view+0x214 on this build and is
        // set by the game's own link step, so no view field is touched here
        // (the legacy +0xA1 write corrupts a u16 field on this build).
        if (!bindings_->add_econ_item(inventory, item, 1, 0, 1)) {
            engine::invoke<void*>(cache, 3, item);
            ++failed;
            continue;
        }
        created_[spec.item_id] = item;
        void* const view = bindings_->get_inventory_item_by_id(inventory, spec.item_id);
        dump_append(slot_dump, "cp slot-added def=%u team=%d slot=%d alt=%d view=%p",
                    unsigned(spec.definition), spec.team,
                    view ? loadout_slot_for(view, spec.team) : -2,
                    view ? loadout_slot_for(view, spec.team == 2 ? 3 : 2) : -2, view);
        if (equip_spec(view, spec))
            ++equipped;
        ++added;
    }
    inventory_log(last_log_, "sync plan=%zu present=%zu added=%zu failed=%zu equipped=%zu removed=%zu tracked=%zu",
                  plan.size(), present, added, failed, equipped, removed, created_.size());
    dump_emit_if_changed(last_slot_dump, slot_dump);
}
} // namespace skeet::skins
