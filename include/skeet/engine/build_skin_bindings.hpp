#pragma once
#include "native_data_image.hpp"
#include "pe_exports.hpp"
#include "netvars.hpp"
#include <cstdint>

namespace skeet::engine {
// Optional client econ boundaries used only by the inventory changer. Every
// entry is resolved by an optional unique signature scan at startup: a client
// build whose econ code moved simply leaves the feature disabled instead of
// failing the whole skin runtime the way the required bindings above do.
// Addresses and recipes follow the published legacy CS:GO inventory-changer
// sources (UnKnoWnCheaTs 271136 lineage); they are validated for uniqueness
// and client .text/.data provenance here, but cannot be re-verified against
// an unverified client binary from this tree alone.
struct InventoryChangerBindings {
#if defined(_M_IX86) || defined(__i386__)
    using CreateEconItem = void*(__stdcall*)();
    using SetDynamicAttributeValue = int(__thiscall*)(void*, void*, void*);
    using GetItemSchema = void*(__stdcall*)();
    using AddEconItem = bool(__thiscall*)(void*, void*, std::int32_t, std::int32_t, char);
    using FindSOCache = void*(__thiscall*)(void*, std::uint64_t, std::uint64_t, bool);
    using CreateBaseTypeCache = void*(__thiscall*)(void*, std::int32_t);
    using GetInventoryItemByID = void*(__thiscall*)(void*, std::uint64_t);
    using GetSOCData = void*(__thiscall*)(void*);
    // The schema lookup takes the view in ECX only and ends in a plain ret:
    // it ignores stack args entirely (the game's own caller pushes the team
    // once, for the slot getter below, which is the one that cleans it).
    using GetItemDefinition = void*(__thiscall*)(void*);
    using GetDefinitionLoadoutSlot = std::int32_t(__thiscall*)(void*, std::int32_t);
#else
    using CreateEconItem = void* (*)();
    using SetDynamicAttributeValue = int (*)(void*, void*, void*);
    using GetItemSchema = void* (*)();
    using AddEconItem = bool (*)(void*, void*, std::int32_t, std::int32_t, char);
    using FindSOCache = void* (*)(void*, std::uint64_t, std::uint64_t, bool);
    using CreateBaseTypeCache = void* (*)(void*, std::int32_t);
    using GetInventoryItemByID = void* (*)(void*, std::uint64_t);
    using GetSOCData = void* (*)(void*);
    using GetItemDefinition = void* (*)(void*);
    using GetDefinitionLoadoutSlot = std::int32_t (*)(void*, std::int32_t);
#endif
    CreateEconItem create_econ_item = nullptr;
    SetDynamicAttributeValue set_dynamic_attribute_value = nullptr;
    GetItemSchema get_item_schema = nullptr;
    AddEconItem add_econ_item = nullptr;
    FindSOCache find_so_cache = nullptr;
    CreateBaseTypeCache create_base_type_cache = nullptr;
    GetInventoryItemByID get_inventory_item_by_id = nullptr;
    GetSOCData get_soc_data = nullptr; // removal only; not required to inject
    // Loadout-equip chain (view -> definition -> per-team loadout slot);
    // optional: without them items are created but not auto-equipped.
    GetItemDefinition get_item_definition = nullptr;
    GetDefinitionLoadoutSlot get_definition_loadout_slot = nullptr;
    // Addresses of the game's pointer globals (contents are read live):
    // g_pLocalInventory-style cell and the GC client system singleton cell.
    void** local_inventory_global = nullptr;
    void** gc_client_system_global = nullptr;
    // Client image bounds for the runtime creator derivation scan.
    const void* text_begin = nullptr;
    const void* text_end = nullptr;
    const void* rdata_begin = nullptr;
    const void* rdata_end = nullptr;
    bool ready_without_create() const noexcept {
        return set_dynamic_attribute_value && get_item_schema && add_econ_item &&
               find_so_cache && create_base_type_cache && get_inventory_item_by_id &&
               local_inventory_global && gc_client_system_global;
    }
    bool ready() const noexcept {
        return create_econ_item && set_dynamic_attribute_value && get_item_schema &&
               add_econ_item && find_so_cache && create_base_type_cache &&
               get_inventory_item_by_id && local_inventory_global && gc_client_system_global;
    }
};
// Genuine external engine boundaries and class objects used by the skin
// owners. All source views below share this canonical data image. Fixtures may
// supply authored engine boundaries; production uses the acquisition function.
struct BuildSkinBindings {
    using RandomSeed = void(__cdecl*)(std::int32_t);
    using RandomInteger = std::int32_t(__cdecl*)(std::int32_t, std::int32_t);
    NativeDataImage& data;
    RandomSeed seed_random;
    RandomInteger random_integer;
    ClientClass* weapon_world_model_class;
    ClientClass* knife_class;
    InventoryChangerBindings inventory;
};

// Supported client65272025. Locate unique code signatures and read their real
// static data operands before publication. The returned function addresses are
// in the actual loaded client/vstdlib images; no captured singleton is copied.
// Acquires CEconWearable, CBaseWeaponWorldModel and CKnife through VClient018's
// actual GetAllClasses boundary. ItemSystem43468B9C must already be produced
// by initialize_build_client_factories; it is not called here.
BuildSkinBindings initialize_build_skin_bindings(NativeDataImage&, NativeImageEnvironment);
BuildSkinBindings initialize_build_skin_bindings(NativeDataImage&);
} //namespace skeet::engine
