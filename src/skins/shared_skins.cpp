#include "skeet/skins/shared_skins.hpp"
#include "skeet/engine/debug_log.hpp"
#include "skeet/engine/interface_call.hpp"
#include "skeet/engine/netvars.hpp"
#include "skeet/skins/models.hpp"
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <random>

namespace skeet::skins {
namespace {

template <class T> T readf(const void* object, std::ptrdiff_t offset) {
    T value;
    std::memcpy(&value, static_cast<const std::byte*>(object) + offset, sizeof value);
    return value;
}
template <class T> void writef(void* object, std::ptrdiff_t offset, T value) {
    std::memcpy(static_cast<std::byte*>(object) + offset, &value, sizeof value);
}

struct KnifeRow {
    std::uint16_t def;
    const char* suffix;
    const char* event_name;
};
// defindex -> model suffix (models/weapons/v_knife_<suffix>.mdl) and killfeed
// icon name; mirrors the Lua shared-skinchanger tables.
constexpr std::array<KnifeRow, 19> kKnives{{
    {500, "bayonet", "bayonet"},
    {503, "css", "knife_css"},
    {505, "flip", "knife_flip"},
    {506, "gut", "knife_gut"},
    {507, "karambit", "knife_karambit"},
    {508, "m9_bay", "knife_m9_bayonet"},
    {509, "tactical", "knife_tactical"},
    {512, "falchion_advanced", "knife_falchion"},
    {514, "survival_bowie", "knife_survival_bowie"},
    {515, "butterfly", "knife_butterfly"},
    {516, "push", "knife_push"},
    {517, "cord", "knife_cord"},
    {518, "canis", "knife_canis"},
    {519, "ursus", "knife_ursus"},
    {520, "gypsy_jackknife", "knife_gypsy_jackknife"},
    {521, "outdoor", "knife_outdoor"},
    {522, "stiletto", "knife_stiletto"},
    {523, "widowmaker", "knife_widowmaker"},
    {525, "skeleton", "knife_skeleton"},
}};
const KnifeRow* knife_row(std::uint16_t def) noexcept {
    for (const auto& row : kKnives)
        if (row.def == def)
            return &row;
    return nullptr;
}
bool is_knife_def(std::uint16_t def) noexcept {
    return def == 42 || def == 59 || knife_row(def) != nullptr;
}

struct GloveRow {
    std::uint16_t def;
    const char* suffix;
};
constexpr std::array<GloveRow, 8> kGloves{{
    {4725, "bloodhound_brokenfang"}, {5027, "bloodhound"}, {5030, "sporty"},
    {5031, "slick"}, {5032, "handwrap_leathery"}, {5033, "motorcycle"},
    {5034, "specialist"}, {5035, "bloodhound_hydra"},
}};
const GloveRow* glove_row(std::uint16_t def) noexcept {
    for (const auto& row : kGloves)
        if (row.def == def)
            return &row;
    return nullptr;
}

// ---- packet codec (identical to the Lua shared skinchanger) -----------------
// weapon, 12 bytes: magic(1) defindex(2) paintkit(2) seed(2) wear(1) stattrak(4)
// agent, 3 bytes: magic(1) model index(2)
// name tag, 4..23 bytes: magic(1) key(2) text(1..20)
constexpr std::uint8_t kMagicWeapon = 0xA9, kMagicAgent = 0xA8, kMagicName = 0xA7,
                       kMagicSouvenir = 0xAA;
constexpr std::size_t kNameMax = 20;

std::string clean_name(std::string text) {
    std::string out;
    out.reserve(text.size());
    for (const unsigned char c : text) {
        if (c < 0x20 || c == 0x7F)
            continue;
        out.push_back(static_cast<char>(c));
        if (out.size() >= kNameMax)
            break;
    }
    return out;
}

std::string encode_skin(std::uint16_t def, std::uint16_t kit, std::uint16_t seed, float wear,
                        std::int32_t stattrak, bool souvenir) {
    const std::uint32_t st =
        (!souvenir && stattrak >= 0) ? std::min<std::uint32_t>(std::uint32_t(stattrak), 0xFFFFFFFEu)
                                     : 0xFFFFFFFFu;
    const auto wear_byte = static_cast<std::uint8_t>(
        std::floor(std::min(std::max(wear, 0.0f), 1.0f) * 255.0f + 0.5f));
    std::string out;
    out.push_back(static_cast<char>(souvenir ? kMagicSouvenir : kMagicWeapon));
    const auto put16 = [&out](std::uint16_t v) {
        out.push_back(static_cast<char>(v & 0xFF));
        out.push_back(static_cast<char>((v >> 8) & 0xFF));
    };
    put16(def);
    put16(kit);
    put16(seed);
    out.push_back(static_cast<char>(wear_byte));
    for (int i = 0; i != 4; ++i)
        out.push_back(static_cast<char>((st >> (8 * i)) & 0xFF));
    return out;
}

struct Decoded {
    int kind = 0; // 1 weapon/glove, 2 agent, 3 name tag
    std::uint16_t defindex = 0, paintkit = 0, seed = 0;
    float wear = 0;
    std::int32_t stattrak = -1;
    bool souvenir = false;
    int agent = 0;
    std::uint16_t key = 0;
    std::string name;
};

Decoded decode_packet(const std::string& s) {
    Decoded out;
    const auto byte_at = [&s](std::size_t i) { return static_cast<std::uint8_t>(s[i]); };
    if (s.size() == 3 && byte_at(0) == kMagicAgent) {
        out.kind = 2;
        out.agent = byte_at(1) + byte_at(2) * 256;
        return out;
    }
    if (s.size() >= 4 && s.size() <= kNameMax + 3 && byte_at(0) == kMagicName) {
        std::string name = clean_name(s.substr(3));
        if (name.empty())
            return out;
        out.kind = 3;
        out.key = static_cast<std::uint16_t>(byte_at(1) + byte_at(2) * 256);
        out.name = std::move(name);
        return out;
    }
    if (s.size() != 12)
        return out;
    const auto magic = byte_at(0);
    if (magic != kMagicWeapon && magic != kMagicSouvenir)
        return out;
    const auto u16 = [&byte_at](std::size_t i) {
        return static_cast<std::uint16_t>(byte_at(i) + byte_at(i + 1) * 256);
    };
    out.kind = 1;
    out.defindex = u16(1);
    out.paintkit = u16(3);
    out.seed = u16(5);
    out.wear = byte_at(7) / 255.0f;
    const std::uint32_t st = std::uint32_t(byte_at(8)) | (std::uint32_t(byte_at(9)) << 8) |
                             (std::uint32_t(byte_at(10)) << 16) |
                             (std::uint32_t(byte_at(11)) << 24);
    out.stattrak = st != 0xFFFFFFFFu ? std::int32_t(st) : -1;
    out.souvenir = magic == kMagicSouvenir;
    return out;
}

std::string faux_id(std::uint32_t def, std::uint32_t kit) {
    std::uint64_t value = 0xF000000000000000ULL + std::uint64_t(kit) * 65536ULL + def;
    std::string out;
    do {
        out.push_back(static_cast<char>('0' + value % 10));
        value /= 10;
    } while (value != 0);
    std::reverse(out.begin(), out.end());
    return out;
}

bool held_kill(const char* weapon) {
    static constexpr const char* excluded[] = {"hegrenade", "inferno", "molotov", "incgrenade",
                                               "flashbang", "smokegrenade", "decoy"};
    for (const char* name : excluded)
        if (std::strncmp(weapon, name, std::strlen(name)) == 0)
            return false;
    return true;
}

bool starts_with(const char* text, const char* prefix) {
    return std::strncmp(text, prefix, std::strlen(prefix)) == 0;
}

double realtime_seconds() {
    static const auto start = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

std::uint16_t clamp_u16(std::int32_t value) {
    return static_cast<std::uint16_t>(std::min(std::max(value, 0), 65535));
}

// ---- steam networking ----------------------------------------------------------
struct SteamIdentity {
    std::uint32_t type = 0;
    std::uint32_t size = 0;
    std::uint8_t raw[128]{};
};
static_assert(sizeof(SteamIdentity) == 136);
constexpr std::uint64_t kSteamBase = 76561197960265728ULL; // public individual desktop
constexpr int kChannel = 42;
constexpr std::uint32_t kFakeAid = 0xFE57B001u; // simulated test peer
constexpr int kSendFlags = 8 + 32; // reliable | auto-restart broken session

SteamIdentity identity_for(std::uint32_t aid) {
    SteamIdentity id;
    id.type = 16; // k_ESteamNetworkingIdentityType_SteamID
    id.size = 8;
    const std::uint64_t steamid = kSteamBase + aid;
    std::memcpy(id.raw, &steamid, sizeof steamid);
    return id;
}

} // namespace

SharedSkinsRuntime* g_shared_runtime = nullptr;

void register_shared_skins_runtime(SharedSkinsRuntime* runtime) {
    g_shared_runtime = runtime;
}
SharedSkinsRuntime* shared_skins_runtime() noexcept {
    return g_shared_runtime;
}

SharedSkinsRuntime::SharedSkinsRuntime(const Settings& settings, SharedSkinBindings bindings,
                                       events::EventRegistry& registry)
    : settings_(settings), bindings_(bindings), registry_(registry),
      death_listener_{events::player_death_hash, this, &SharedSkinsRuntime::death_dispatch} {
    registry_.add(death_listener_);
    faux_ok_ = faux_id(32, 0) == "17293822569102704672";
    if (!faux_ok_)
        warn_once(warned_faux_, "faux", "killfeed item-id formatting mismatch; kill screen skins disabled");
}

SharedSkinsRuntime::~SharedSkinsRuntime() {
    registry_.remove(death_listener_);
    if (msgs_) {
        for (auto& [aid, peer] : peers_) {
            if (peer.open) {
                const auto id = identity_for(aid);
                engine::invoke<bool>(msgs_, 3, &id);
            }
        }
        peers_.clear();
    }
    // Hide our remote gloves and give default hands back (best effort: entity
    // pointers may already be stale during shutdown).
    if (bindings_.entity_list && off_.ready) {
        for (auto& [ent, state] : glove_of_) {
            if (state.idx) {
                if (void* glove = ent_ptr(state.idx))
                    writef<std::int32_t>(glove, off_.effects, 161);
                doomed_.push_back({state.idx, state.ptr});
            }
            if (void* player = ent_ptr(ent)) {
                writef<std::uint32_t>(player, off_.wearables, 0xFFFFFFFFu);
                writef<std::int32_t>(player, off_.body, 0);
            }
        }
        flush_doomed();
    }
}

void SharedSkinsRuntime::warn_once(bool& flag, const char* kind, const char* text) {
    if (flag)
        return;
    flag = true;
    engine::debug_log_line("[shared-skins] %s: %s", kind, text);
}

void SharedSkinsRuntime::death_dispatch(void* owner, events::GameEventReader& event,
                                        events::EventPlayerIndices& players) {
    static_cast<SharedSkinsRuntime*>(owner)->on_player_death(
        static_cast<events::MutableGameEvent&>(event), players);
}

double SharedSkinsRuntime::now() const {
    return realtime_seconds();
}

bool SharedSkinsRuntime::resolve_offsets() {
    if (!bindings_.base_client)
        return false;
    const auto prop = [this](const char* cls, const char* name) -> std::ptrdiff_t {
        auto* klass = engine::find_client_class(bindings_.base_client,
                                                engine::netvar_name_hash(cls));
        if (!klass || !klass->table)
            return -1;
        const auto offset =
            engine::find_receive_offset(*klass->table, engine::netvar_name_hash(name));
        return offset == std::numeric_limits<std::uint32_t>::max()
                   ? -1
                   : std::ptrdiff_t(offset);
    };
    auto& o = off_;
    o.definition = prop("CEconEntity", "m_iItemDefinitionIndex");
    o.item_id_high = prop("CEconEntity", "m_iItemIDHigh");
    o.item_id_low = prop("CEconEntity", "m_iItemIDLow");
    o.account_id = prop("CEconEntity", "m_iAccountID");
    o.quality = prop("CEconEntity", "m_iEntityQuality");
    o.paintkit = prop("CEconEntity", "m_nFallbackPaintKit");
    o.seed = prop("CEconEntity", "m_nFallbackSeed");
    o.wear = prop("CEconEntity", "m_flFallbackWear");
    o.stattrak = prop("CEconEntity", "m_nFallbackStatTrak");
    o.orig_low = prop("CEconEntity", "m_OriginalOwnerXuidLow");
    o.orig_high = prop("CEconEntity", "m_OriginalOwnerXuidHigh");
    o.initialized = prop("CEconEntity", "m_bInitialized");
    o.custom_name = prop("CEconEntity", "m_szCustomName");
    o.world_model_index = prop("CBaseCombatWeapon", "m_iWorldModelIndex");
    o.weapon_world_model = prop("CBaseCombatWeapon", "m_hWeaponWorldModel");
    o.model_index = prop("CBaseEntity", "m_nModelIndex");
    o.effects = prop("CBaseEntity", "m_fEffects");
    o.body = prop("CBaseAnimating", "m_nBody");
    o.my_weapons = prop("CBaseCombatCharacter", "m_hMyWeapons");
    o.wearables = prop("CBaseCombatCharacter", "m_hMyWearables");
    o.active_weapon = prop("CBaseCombatCharacter", "m_hActiveWeapon");
    o.owner_handle = prop("CBaseEntity", "m_hOwnerEntity");
    if (o.owner_handle < 0)
        o.owner_handle = prop("CBaseCombatWeapon", "m_hOwnerEntity");
    o.moveparent = prop("CBaseEntity", "m_hMoveParent");
    if (o.moveparent < 0)
        o.moveparent = prop("CBaseAnimating", "m_hMoveParent");
    if (o.moveparent < 0) {
        // Datamap fallback: "moveparent" is a CBaseEntity datamap field.
        if (auto* module = GetModuleHandleW(L"client.dll")) {
            if (auto* map = engine::find_data_map(reinterpret_cast<std::byte*>(module),
                                                  engine::netvar_name_hash("C_EconWearable"))) {
                const auto found = engine::find_data_map_offset(
                    *map, engine::netvar_name_hash("CBaseEntity"),
                    engine::netvar_name_hash("moveparent"));
                if (found != std::numeric_limits<std::uint32_t>::max())
                    o.moveparent = std::ptrdiff_t(found);
            }
        }
    }
    o.resource_connected = prop("CPlayerResource", "m_bConnected");
    o.resource_account = prop("CCSPlayerResource", "m_iAccountID");
    o.ragdoll_player = prop("CCSRagdoll", "m_hPlayer");
    o.health = prop("CBasePlayer", "m_iHealth");
    o.life_state = prop("CBasePlayer", "m_lifeState");
    o.team = prop("CBaseEntity", "m_iTeamNum");
    o.ready = o.definition >= 0 && o.item_id_high >= 0 && o.account_id >= 0 &&
              o.quality >= 0 && o.paintkit >= 0 && o.seed >= 0 && o.wear >= 0 &&
              o.stattrak >= 0 && o.orig_low >= 0 && o.orig_high >= 0 &&
              o.model_index >= 0 && o.effects >= 0 && o.body >= 0 && o.my_weapons >= 0 &&
              o.wearables >= 0 && o.active_weapon >= 0 && o.health >= 0 && o.life_state >= 0 &&
              o.team >= 0 && o.resource_connected >= 0 && o.resource_account >= 0;
    return o.ready;
}

void* SharedSkinsRuntime::ent_ptr(int index) const {
    if (!bindings_.entity_list || index <= 0)
        return nullptr;
    return engine::invoke<void*>(bindings_.entity_list, 3, index);
}

void* SharedSkinsRuntime::handle_ptr(std::uint32_t handle) const {
    if (handle == 0xFFFFFFFFu)
        return nullptr;
    return ent_ptr(int(handle & 0xFFF));
}

int SharedSkinsRuntime::highest_index() const {
    if (!bindings_.entity_list)
        return 0;
    return engine::invoke<std::int32_t>(bindings_.entity_list, 6);
}

int SharedSkinsRuntime::model_index_of(const std::string& path) const {
    if (!bindings_.model_info)
        return -1;
    return engine::invoke<std::int32_t>(bindings_.model_info, 2, path.c_str());
}

void* SharedSkinsRuntime::local_player_ptr() const {
    if (!bindings_.engine_client || !bindings_.entity_list)
        return nullptr;
    const int index = engine::invoke<std::int32_t>(bindings_.engine_client, 12);
    return index > 0 ? ent_ptr(index) : nullptr;
}

bool SharedSkinsRuntime::is_agent_model(int idx) {
    if (agent_ok_cache_.count(idx))
        return true;
    if (idx <= 0 || idx >= 4096 || !bindings_.model_info)
        return false;
    void* model = engine::invoke<void*>(bindings_.model_info, 1, idx);
    if (!model)
        return false;
    const char* name = engine::invoke<const char*>(bindings_.model_info, 3, model);
    const bool ok = name && starts_with(name, "models/player/custom_player/legacy/");
    if (ok)
        agent_ok_cache_.insert(idx);
    return ok;
}

void SharedSkinsRuntime::rebuild_roster() {
    roster_.clear();
    roster_list_.clear();
    local_aid_ = 0;
    if (!bindings_.player_resource_slot || off_.resource_connected < 0)
        return;
    void* resource = *bindings_.player_resource_slot;
    if (!resource)
        return;
    const auto* base = static_cast<const std::byte*>(resource);
    for (int i = 1; i <= 64; ++i) {
        if (std::to_integer<unsigned char>(base[off_.resource_connected + i]) != 1)
            continue;
        const std::uint32_t aid = readf<std::uint32_t>(base, off_.resource_account + i * 4);
        if (!aid)
            continue;
        roster_[aid] = i;
        roster_list_.push_back({aid, i});
        if (i == local_index_)
            local_aid_ = aid;
    }
    // Test mode: the first bot on the server becomes a simulated peer.
    if (settings_.shared_skins_test.value) {
        int bot = 0;
        for (int i = 1; i <= 64; ++i) {
            if (i == local_index_)
                continue;
            if (std::to_integer<unsigned char>(base[off_.resource_connected + i]) == 1 &&
                readf<std::uint32_t>(base, off_.resource_account + i * 4) == 0) {
                bot = i;
                break;
            }
        }
        if (!bot) {
            warn_once(warned_test_nobot_, "test", "no bot found; add bots in offline practice");
            if (test_bot_ent_) {
                forget_player(test_bot_ent_);
                test_bot_ent_ = 0;
            }
        } else {
            if (test_bot_ent_ && test_bot_ent_ != bot)
                forget_player(test_bot_ent_);
            test_bot_ent_ = bot;
            roster_[kFakeAid] = bot;
        }
    }
}

std::vector<std::string> SharedSkinsRuntime::build_payloads(void* local) {
    std::vector<std::string> list;
    if (!local || !off_.ready)
        return list;
    const bool ct = readf<std::int32_t>(local, off_.team) == 3;

    // Agent: our current model index while the agent changer is on.
    if (ct ? settings_.agent_ct.value : settings_.agent_t.value) {
        const auto idx = std::uint16_t(readf<std::int16_t>(local, off_.model_index));
        if (idx > 0)
            list.push_back({char(kMagicAgent), char(idx & 0xFF), char((idx >> 8) & 0xFF)});
    }

    // Held knife skin follows us even while holding a gun.
    if (void* active = handle_ptr(readf<std::uint32_t>(local, off_.active_weapon))) {
        const auto def = readf<std::uint16_t>(active, off_.definition);
        if (is_knife_def(def)) {
            last_knife_.paintkit = clamp_u16(readf<std::int32_t>(active, off_.paintkit));
            last_knife_.seed = clamp_u16(readf<std::int32_t>(active, off_.seed));
            last_knife_.wear = readf<float>(active, off_.wear);
            last_knife_.stattrak = readf<std::int32_t>(active, off_.stattrak);
        }
    }
    if ((ct ? settings_.knife_ct.value : settings_.knife_t.value) != 0) {
        if (const auto* model = knife_model(ct ? settings_.knife_model_ct.value
                                               : settings_.knife_model_t.value))
            list.push_back(encode_skin(std::uint16_t(model->definition), last_knife_.paintkit,
                                       last_knife_.seed, last_knife_.wear, last_knife_.stattrak,
                                       false));
    }

    // Gloves from our own wearable slot.
    if (void* glove = handle_ptr(readf<std::uint32_t>(local, off_.wearables))) {
        const auto def = readf<std::uint16_t>(glove, off_.definition);
        if (glove_row(def))
            list.push_back(encode_skin(def, clamp_u16(readf<std::int32_t>(glove, off_.paintkit)),
                                       clamp_u16(readf<std::int32_t>(glove, off_.seed)),
                                       readf<float>(glove, off_.wear), -1, false));
    }

    // Every carried weapon with a skin, plus real name tags from our entities.
    std::map<std::uint16_t, bool> sent;
    std::map<std::uint16_t, bool> tagged;
    for (int i = 0; i < 64; ++i) {
        void* weapon = handle_ptr(readf<std::uint32_t>(local, off_.my_weapons + i * 4));
        if (!weapon)
            continue;
        const auto def = readf<std::uint16_t>(weapon, off_.definition);
        if (!def)
            continue;
        const std::string name = get_custom_name(weapon);
        if (!name.empty()) {
            const std::uint16_t key = is_knife_def(def) ? 0 : def;
            if (!tagged[key]) {
                tagged[key] = true;
                std::string packet;
                packet.push_back(char(kMagicName));
                packet.push_back(char(key & 0xFF));
                packet.push_back(char((key >> 8) & 0xFF));
                packet += name;
                list.push_back(std::move(packet));
            }
        }
        if (is_knife_def(def) || sent[def])
            continue;
        const auto kit = readf<std::int32_t>(weapon, off_.paintkit);
        if (kit <= 0 || kit > 65535)
            continue;
        sent[def] = true;
        const bool souvenir = readf<std::int32_t>(weapon, off_.quality) == 12;
        list.push_back(encode_skin(def, std::uint16_t(kit),
                                   clamp_u16(readf<std::int32_t>(weapon, off_.seed)),
                                   readf<float>(weapon, off_.wear),
                                   readf<std::int32_t>(weapon, off_.stattrak), souvenir));
    }
    return list;
}

std::vector<std::string> SharedSkinsRuntime::build_fake_payloads(int bot_ent) {
    std::vector<std::string> out;
    void* bot = ent_ptr(bot_ent);
    if (!bot)
        return out;
    std::uint16_t def = 7;
    if (void* weapon = handle_ptr(readf<std::uint32_t>(bot, off_.active_weapon))) {
        const auto held = readf<std::uint16_t>(weapon, off_.definition);
        if (held)
            def = held;
    }
    out.push_back(encode_skin(507, 415, 0, 0.01f, 1337, false)); // karambit
    out.push_back(encode_skin(def, 449, 661, 0.15f, 777, false));
    out.push_back(encode_skin(5034, 1006, 0, 0.05f, -1, false)); // specialist gloves
    if (fake_agent_idx_ < 0) {
        fake_agent_idx_ = 0;
        if (void* local = local_player_ptr()) {
            const auto own = std::uint16_t(readf<std::int16_t>(local, off_.model_index));
            if (is_agent_model(own))
                fake_agent_idx_ = own;
        }
        if (!fake_agent_idx_) {
            static constexpr const char* candidates[] = {
                "models/player/custom_player/legacy/ctm_st6_varianta.mdl",
                "models/player/custom_player/legacy/ctm_swat_varianta.mdl",
                "models/player/custom_player/legacy/tm_phoenix_varianta.mdl",
                "models/player/custom_player/legacy/tm_jumpsuit_varianta.mdl",
            };
            for (const char* path : candidates) {
                const int idx = model_index_of(path);
                if (idx > 0 && is_agent_model(idx)) {
                    fake_agent_idx_ = idx;
                    break;
                }
            }
        }
    }
    if (fake_agent_idx_ > 0)
        out.push_back({char(kMagicAgent), char(fake_agent_idx_ & 0xFF),
                       char((fake_agent_idx_ >> 8) & 0xFF)});
    const auto tag_packet = [](std::uint16_t key) {
        std::string packet;
        packet.push_back(char(kMagicName));
        packet.push_back(char(key & 0xFF));
        packet.push_back(char((key >> 8) & 0xFF));
        packet += "TESTBOT";
        return packet;
    };
    out.push_back(tag_packet(0));
    if (!is_knife_def(def))
        out.push_back(tag_packet(def));
    return out;
}

bool SharedSkinsRuntime::steam_init() {
    if (msgs_)
        return true;
    if (steam_failed_)
        return false;
    auto* module = GetModuleHandleW(L"steamclient.dll");
    if (!module) {
        steam_failed_ = true;
        warn_once(steam_failed_, "steam", "steamclient.dll not loaded; transport unavailable");
        return false;
    }
    steamclient_base_ = module;
    const auto create = reinterpret_cast<void* (__cdecl*)(const char*, int*)>(
        GetProcAddress(module, "CreateInterface"));
    if (!create) {
        steam_failed_ = true;
        warn_once(steam_failed_, "steam", "steamclient CreateInterface not found");
        return false;
    }
    msgs_ = create("SteamNetworkingMessages002", nullptr);
    if (!msgs_) {
        steam_failed_ = true;
        warn_once(steam_failed_, "steam", "ISteamNetworkingMessages unavailable");
        return false;
    }
    engine::debug_log_line("[shared-skins] steam networking ready");
    return true;
}

void SharedSkinsRuntime::manage_sessions(double now) {
    int trying = 0;
    for (const auto& [aid, ent] : roster_list_) {
        if (ent == local_index_)
            continue;
        Peer& peer = peers_[aid];
        const auto identity = identity_for(aid);
        engine::invoke<bool>(msgs_, 2, &identity); // AcceptSessionWithUser
        std::array<std::byte, 512> info{};
        std::array<std::byte, 512> status{};
        const int state = engine::invoke<std::int32_t>(msgs_, 5, &identity, info.data(),
                                                       status.data());
        const bool was_up = peer.up;
        peer.up = state == 3; // k_ESteamNetworkingConnectionState_Connected
        if (peer.up && !was_up)
            engine::debug_log_line("[shared-skins] peer %u connected", aid);
        if (peer.up) {
            peer.open = true;
            peer.fails = 0;
        } else if (peer.open && (state >= 4 || now - peer.started > 20)) {
            engine::invoke<bool>(msgs_, 3, &identity); // CloseSessionWithUser
            peer.open = false;
            peer.fails += 1;
            peer.retry_at = now + std::min(600.0, 60.0 * std::pow(2.0, peer.fails - 1));
        }
        if (peer.open && !peer.up)
            ++trying;
    }
    for (auto it = peers_.begin(); it != peers_.end();) {
        if (!roster_.count(it->first)) {
            const auto identity = identity_for(it->first);
            engine::invoke<bool>(msgs_, 3, &identity);
            it = peers_.erase(it);
        } else {
            if (!it->second.open && now >= it->second.retry_at && trying < 3) {
                it->second.open = true;
                it->second.started = now;
                ++trying;
            }
            ++it;
        }
    }
}

namespace {
// Offsets inside SteamNetworkingMessage_t for the two known layouts.
struct MessageLayout {
    std::ptrdiff_t identity = 0, data = 0, size = 0, release = 0;
};
constexpr MessageLayout kLayoutNew{12, 0, 4, 176};   // connections-era SDK
constexpr MessageLayout kLayoutOld{0, 140, 144, 152}; // pre-connections SDK

bool identity_matches(const std::byte* message, const MessageLayout& layout,
                      std::uint32_t& aid) {
    const std::uint32_t type = readf<std::uint32_t>(message, layout.identity);
    const std::uint32_t size = readf<std::uint32_t>(message, layout.identity + 4);
    if (type != 16 || size != 8)
        return false;
    const std::uint64_t steamid = readf<std::uint64_t>(message, layout.identity + 8);
    if (steamid < kSteamBase || (steamid & 0xFFFFFFFF00000000ULL) != 0x0110000100000000ULL)
        return false;
    aid = std::uint32_t(steamid - kSteamBase);
    return aid != 0;
}
} // namespace

void SharedSkinsRuntime::read_messages(bool process) {
    if (!msgs_)
        return;
    std::array<void*, 32> inbox{};
    const int count = engine::invoke<std::int32_t>(msgs_, 1, kChannel, inbox.data(), 32);
    if (count <= 0)
        return;
    for (int i = 0; i < count; ++i) {
        void* message_ptr = inbox[std::size_t(i)];
        if (!message_ptr)
            continue;
        const auto* message = static_cast<const std::byte*>(message_ptr);
        const MessageLayout* layout = nullptr;
        std::uint32_t aid = 0;
        auto try_layout = [&](const MessageLayout& candidate) {
            std::uint32_t who = 0;
            if (!identity_matches(message, candidate, who))
                return false;
            const std::int32_t size = readf<std::int32_t>(message, candidate.size);
            if (size <= 0 || size > 1024)
                return false;
            const void* data = readf<const void*>(message, candidate.data);
            if (!data)
                return false;
            const auto first = static_cast<const std::uint8_t*>(data)[0];
            if (first != kMagicWeapon && first != kMagicAgent && first != kMagicName &&
                first != kMagicSouvenir)
                return false;
            aid = who;
            layout = &candidate;
            return true;
        };
        bool ok = false;
        if (msg_layout_ == 1)
            ok = try_layout(kLayoutNew);
        else if (msg_layout_ == 2)
            ok = try_layout(kLayoutOld);
        else if (try_layout(kLayoutNew)) {
            msg_layout_ = 1;
            ok = true;
        } else if (try_layout(kLayoutOld)) {
            msg_layout_ = 2;
            ok = true;
        }
        if (!ok || !layout) {
            warn_once(warned_layout_, "layout",
                      "unrecognized SteamNetworkingMessage layout; message leaked");
            continue;
        }
        const std::int32_t size = readf<std::int32_t>(message, layout->size);
        const void* data = readf<const void*>(message, layout->data);
        std::string bytes(static_cast<const char*>(data), std::size_t(size));
        // Release through the message's own release function (plain cdecl).
        const auto release = readf<void*>(message, layout->release);
        bool released = false;
        if (release && steamclient_base_) {
            MEMORY_BASIC_INFORMATION info{};
            if (VirtualQuery(release, &info, sizeof info) == sizeof info &&
                info.AllocationBase == steamclient_base_) {
                reinterpret_cast<void(__cdecl*)(void*)>(release)(message_ptr);
                released = true;
            }
        }
        if (!released)
            warn_once(warned_release_, "release", "couldn't free a received Steam message");
        if (process && size <= 32)
            on_packet(aid, bytes);
    }
}

void SharedSkinsRuntime::on_packet(std::uint32_t aid, const std::string& data) {
    const auto parsed = decode_packet(data);
    if (parsed.kind == 0)
        return;
    const auto owner = roster_.find(aid);
    if (owner == roster_.end())
        return;
    const int ent = owner->second;
    if (!logged_peers_.count(aid)) {
        logged_peers_.insert(aid);
        engine::debug_log_line("[shared-skins] first packet from %u (%u bytes)", aid,
                               unsigned(data.size()));
    }
    const double now_seconds = now();
    const auto room = [](auto& table, auto key) {
        return table.count(key) != 0 || table.size() < 16;
    };
    if (parsed.kind == 3) {
        auto& per_player = names_[aid];
        if (room(per_player, parsed.key))
            per_player[parsed.key] = {parsed.name, now_seconds};
        return;
    }
    if (parsed.kind == 2) {
        if (is_agent_model(parsed.agent)) {
            agents_[ent] = parsed.agent;
            agent_seen_[ent] = now_seconds;
        }
        return;
    }
    Skin skin;
    skin.defindex = parsed.defindex;
    skin.paintkit = parsed.paintkit;
    skin.seed = parsed.seed;
    skin.wear = parsed.wear;
    skin.stattrak = parsed.stattrak;
    skin.souvenir = parsed.souvenir;
    skin.aid = aid;
    skin.seen = now_seconds;
    if (glove_row(parsed.defindex)) {
        gloves_remote_[ent] = skin;
        return;
    }
    if (parsed.defindex >= 100 && !knife_row(parsed.defindex))
        return; // real weapon ids only
    auto& mine = remote_[ent];
    if (knife_row(parsed.defindex)) {
        // One knife per player: drop the previous entry.
        for (auto it = mine.begin(); it != mine.end();)
            it = knife_row(it->first) ? mine.erase(it) : std::next(it);
    }
    if (room(mine, parsed.defindex)) {
        for (auto& [def, other] : mine)
            other.seen = now_seconds;
        mine[parsed.defindex] = skin;
    }
}

bool SharedSkinsRuntime::refresh_server_state() {
    const double now_seconds = now();
    if (now_seconds - last_refresh_ <= 4)
        return false;
    last_refresh_ = now_seconds;
    if (bindings_.client_state) {
        auto* tick = reinterpret_cast<std::int32_t*>(
            static_cast<std::byte*>(bindings_.client_state) + 0x174);
        const std::int32_t value = *tick;
        if (value >= -1 && value < 0x10000000)
            *tick = -1; // m_nDeltaTick: ask the server for a full update
        else
            warn_once(warned_delta_, "delta", "client state delta tick looks wrong; not touching it");
    }
    return true;
}

void SharedSkinsRuntime::forget_player(int ent) {
    remote_.erase(ent);
    agents_.erase(ent);
    agent_seen_.erase(ent);
    gloves_remote_.erase(ent);
    glove_fails_.erase(ent);
    if (glove_of_.count(ent)) {
        retire_glove(ent);
        if (void* player = ent_ptr(ent))
            writef<std::int32_t>(player, off_.body, 0);
    }
}

void SharedSkinsRuntime::clear_remote() {
    std::vector<int> ents;
    for (const auto& [ent, skins] : remote_)
        ents.push_back(ent);
    for (const auto& [ent, idx] : agents_)
        ents.push_back(ent);
    for (const auto& [ent, skin] : gloves_remote_)
        ents.push_back(ent);
    std::sort(ents.begin(), ents.end());
    ents.erase(std::unique(ents.begin(), ents.end()), ents.end());
    for (const int ent : ents)
        forget_player(ent);
    names_.clear();
    if (void* local = local_player_ptr()) {
        for (int i = 0; i < 64; ++i) {
            if (void* weapon = handle_ptr(readf<std::uint32_t>(local, off_.my_weapons + i * 4)))
                set_custom_name(weapon, "");
        }
    }
    last_refresh_ = 0;
    refresh_server_state();
}

bool SharedSkinsRuntime::expire(double now_seconds) {
    constexpr double kTtl = 10;
    bool dropped = false;
    std::map<int, std::uint32_t> expected;
    for (const auto& [aid, ent] : roster_)
        expected[ent] = aid;
    // Entries whose sender no longer owns the slot (disconnect / reuse) die now.
    for (auto it = remote_.begin(); it != remote_.end();) {
        const auto want = expected.find(it->first);
        bool alive = want != expected.end();
        if (alive && !it->second.empty() && it->second.begin()->second.aid != want->second)
            alive = false;
        if (!alive) {
            it = remote_.erase(it);
            dropped = true;
        } else
            ++it;
    }
    for (auto it = remote_.begin(); it != remote_.end();) {
        auto& skins = it->second;
        for (auto sit = skins.begin(); sit != skins.end();) {
            if (now_seconds - sit->second.seen > kTtl) {
                sit = skins.erase(sit);
                dropped = true;
            } else
                ++sit;
        }
        if (skins.empty())
            it = remote_.erase(it);
        else
            ++it;
    }
    for (auto it = gloves_remote_.begin(); it != gloves_remote_.end();) {
        const auto want = expected.find(it->first);
        if ((want == expected.end() || want->second != it->second.aid) ||
            now_seconds - it->second.seen > kTtl) {
            const int ent = it->first;
            it = gloves_remote_.erase(it);
            if (glove_of_.count(ent)) {
                retire_glove(ent);
                if (void* player = ent_ptr(ent))
                    writef<std::int32_t>(player, off_.body, 0);
            }
            dropped = true;
        } else
            ++it;
    }
    for (auto it = agent_seen_.begin(); it != agent_seen_.end();) {
        if (!expected.count(it->first) || now_seconds - it->second > kTtl) {
            agents_.erase(it->first);
            it = agent_seen_.erase(it);
            dropped = true;
        } else
            ++it;
    }
    for (auto it = names_.begin(); it != names_.end();) {
        if (!roster_.count(it->first)) {
            it = names_.erase(it);
            dropped = true;
            continue;
        }
        auto& per_player = it->second;
        for (auto nit = per_player.begin(); nit != per_player.end();) {
            if (now_seconds - nit->second.seen > kTtl) {
                nit = per_player.erase(nit);
                dropped = true;
            } else
                ++nit;
        }
        if (per_player.empty())
            it = names_.erase(it);
        else
            ++it;
    }
    return dropped;
}

std::string SharedSkinsRuntime::get_custom_name(void* weapon) const {
    if (!weapon || off_.custom_name < 0)
        return {};
    const auto* base = static_cast<const std::byte*>(weapon) + off_.custom_name;
    std::string out;
    for (int i = 0; i < 160 && std::to_integer<unsigned char>(base[i]) != 0; ++i)
        out.push_back(static_cast<char>(base[i]));
    return out;
}

void SharedSkinsRuntime::set_custom_name(void* weapon, const std::string& text) {
    if (!weapon || off_.custom_name < 0)
        return;
    if (get_custom_name(weapon) == text)
        return;
    auto* base = static_cast<std::byte*>(weapon) + off_.custom_name;
    const std::size_t count = std::min(text.size(), std::size_t(160));
    std::memcpy(base, text.data(), count);
    base[count] = std::byte{0};
}

void SharedSkinsRuntime::apply_knife_model(void* weapon, std::uint16_t def) {
    const KnifeRow* row = knife_row(def);
    if (!row)
        return;
    writef<std::uint16_t>(weapon, off_.definition, def);
    writef<std::int32_t>(weapon, off_.quality, 3);
    const int world = model_index_of(std::string("models/weapons/w_knife_") + row->suffix + ".mdl");
    if (world > 0) {
        if (off_.world_model_index >= 0)
            writef<std::int32_t>(weapon, off_.world_model_index, world);
        if (off_.weapon_world_model >= 0) {
            if (void* model = handle_ptr(readf<std::uint32_t>(weapon, off_.weapon_world_model))) {
                const auto idx = int(readf<std::uint32_t>(weapon, off_.weapon_world_model) & 0xFFF);
                if (idx > 0 && idx < 2048)
                    writef<std::int16_t>(model, off_.model_index, std::int16_t(world));
            }
        }
    }
    const int view = model_index_of(std::string("models/weapons/v_knife_") + row->suffix + ".mdl");
    if (view > 0)
        writef<std::int16_t>(weapon, off_.model_index, std::int16_t(view));
}

void SharedSkinsRuntime::apply_weapon(void* weapon,
                                      const std::map<std::uint16_t, Skin>& skins,
                                      std::uint32_t aid) {
    if (!weapon)
        return;
    const auto def = readf<std::uint16_t>(weapon, off_.definition);
    const bool knife = is_knife_def(def);
    const Skin* skin = nullptr;
    if (const auto it = skins.find(def); it != skins.end())
        skin = &it->second;
    if (!skin && knife) {
        for (const auto& [other_def, other] : skins)
            if (knife_row(other_def)) {
                skin = &other;
                break;
            }
    }
    if (!skin)
        return;
    std::string tag;
    if (const auto nit = names_.find(aid); nit != names_.end())
        if (const auto tit = nit->second.find(knife ? 0 : skin->defindex);
            tit != nit->second.end())
            tag = tit->second.text;
    set_custom_name(weapon, tag);
    if (knife && knife_row(skin->defindex))
        apply_knife_model(weapon, skin->defindex);
    writef<std::int32_t>(weapon, off_.item_id_high, -1);
    writef<std::uint32_t>(weapon, off_.account_id, aid);
    writef<std::uint32_t>(weapon, off_.orig_low, aid);
    writef<std::uint32_t>(weapon, off_.orig_high, 17825793); // 0x01100001
    writef<std::int32_t>(weapon, off_.paintkit, skin->paintkit);
    writef<std::int32_t>(weapon, off_.seed, skin->seed);
    writef<float>(weapon, off_.wear, skin->wear);
    writef<std::int32_t>(weapon, off_.stattrak, skin->stattrak);
    if (skin->stattrak >= 0)
        writef<std::int32_t>(weapon, off_.quality, knife ? 12 : 9);
    if (skin->souvenir && !knife)
        writef<std::int32_t>(weapon, off_.quality, 12);
}

void SharedSkinsRuntime::net_call(void* entity, int slot) {
    if (!entity)
        return;
    engine::invoke<void>(static_cast<std::byte*>(entity) + 8, slot, 0);
}

std::pair<int, void*> SharedSkinsRuntime::create_wearable() {
    static engine::ClientClass* glove_class = nullptr;
    if (!glove_class && bindings_.base_client)
        glove_class = engine::find_client_class(bindings_.base_client,
                                                engine::netvar_name_hash("CEconWearable"));
    if (!glove_class || !glove_class->create)
        return {0, nullptr};
    // Stay inside networkable slots and on the first free one past the server's
    // own highest entity, like the Lua implementation.
    constexpr int kMaxNetSlot = 2040;
    int idx = highest_index() + 1;
    while (idx < kMaxNetSlot && ent_ptr(idx) != nullptr)
        ++idx;
    if (idx >= kMaxNetSlot)
        return {0, nullptr};
    static std::mt19937 rng{std::random_device{}()};
    const int serial = int(rng() % 0xFFF) + 1;
    const auto create = reinterpret_cast<void* (__cdecl*)(int, int)>(glove_class->create);
    create(idx, serial);
    void* ptr = ent_ptr(idx);
    return ptr ? std::pair{idx, ptr} : std::pair{0, nullptr};
}

void SharedSkinsRuntime::set_glove_props(GloveState& state, const Skin& skin) {
    void* glove = state.ptr;
    writef<std::uint16_t>(glove, off_.definition, skin.defindex);
    writef<std::int32_t>(glove, off_.paintkit, skin.paintkit);
    writef<std::int32_t>(glove, off_.seed, skin.seed);
    writef<float>(glove, off_.wear, std::max(skin.wear, 0.00001f));
    const GloveRow* row = glove_row(skin.defindex);
    if (!row)
        return;
    const int model = model_index_of(std::string("models/weapons/w_models/arms/w_glove_") +
                                     row->suffix + ".mdl");
    if (model > 0 && state.model != model) {
        state.model = model;
        engine::invoke<void>(glove, 75, model); // C_BaseEntity::SetModelIndex
    }
}

void SharedSkinsRuntime::retire_glove(int ent) {
    const auto it = glove_of_.find(ent);
    if (it == glove_of_.end())
        return;
    GloveState state = it->second;
    glove_of_.erase(it);
    if (state.idx) {
        if (void* glove = ent_ptr(state.idx))
            writef<std::int32_t>(glove, off_.effects, 161); // EF_NODRAW
        doomed_.push_back({state.idx, state.ptr});
    }
    if (void* player = ent_ptr(ent))
        writef<std::uint32_t>(player, off_.wearables, 0xFFFFFFFFu);
}

void SharedSkinsRuntime::flush_doomed() {
    for (int i = int(doomed_.size()) - 1; i >= 0; --i) {
        const auto [idx, ptr] = doomed_[std::size_t(i)];
        // Only release if the slot still holds our glove (slots are recycled).
        if (ptr && ent_ptr(idx) == ptr) {
            const auto def = readf<std::uint16_t>(ptr, off_.definition);
            if (glove_row(def))
                engine::invoke<void>(static_cast<std::byte*>(ptr) + 8, 1); // Release
        }
    }
    doomed_.clear();
}

void SharedSkinsRuntime::apply_glove(int ent, const Skin& skin, std::uint32_t aid) {
    const double now_seconds = now();
    auto find_state = [this, ent]() -> GloveState* {
        const auto it = glove_of_.find(ent);
        return it == glove_of_.end() ? nullptr : &it->second;
    };
    GloveState* state = find_state();
    std::uint32_t wear_bits = 0;
    std::memcpy(&wear_bits, &skin.wear, sizeof wear_bits);
    const std::string sig = std::to_string(skin.defindex) + ":" +
                            std::to_string(skin.paintkit) + ":" + std::to_string(skin.seed) +
                            ":" + std::to_string(wear_bits);
    // The game builds a glove's paint material once at creation; any change of
    // type/kit/seed/wear needs a fresh entity.
    if (state && state->has_sig && state->sig != sig) {
        retire_glove(ent);
        glove_fails_.erase(ent);
        state = nullptr;
    }
    if (state && state->bad) {
        if (now_seconds - state->bad_at < 10 || glove_fails_[ent] >= 3)
            return;
        retire_glove(ent);
        state = nullptr;
    }
    void* glove_ptr = state ? ent_ptr(state->idx) : nullptr;
    const bool valid = state && glove_ptr && glove_ptr == state->ptr &&
                       readf<std::uint16_t>(glove_ptr, off_.definition) != 0;
    if (!valid) {
        if (state && now_seconds - state->tried < 2)
            return;
        void* player = ent_ptr(ent);
        if (!player)
            return;
        if (now_seconds - glove_made_[ent] < 1)
            return;
        glove_made_[ent] = now_seconds;
        const auto [idx, created] = create_wearable();
        GloveState fresh;
        fresh.tried = now_seconds;
        glove_of_[ent] = fresh;
        state = &glove_of_[ent];
        if (!idx) {
            warn_once(warned_glove_create_, "glovecreate", "CEconWearable creation failed");
            return;
        }
        state->idx = idx;
        state->ptr = created;
        state->def = skin.defindex;
        writef<std::uint8_t>(created, off_.initialized, 1);
        writef<std::int32_t>(created, off_.item_id_high, -1);
        writef<std::int32_t>(created, off_.item_id_low, -1);
        writef<std::uint32_t>(created, off_.account_id, aid);
        writef<std::int32_t>(created, off_.quality, 4);
        set_glove_props(*state, skin);
        net_call(created, 6); // PreDataUpdate(DATA_UPDATE_CREATED)
        engine::invoke<void>(created, 282, player); // CEconWearable::Equip
        const std::uint32_t owner =
            off_.owner_handle >= 0 ? readf<std::uint32_t>(created, off_.owner_handle) : 0;
        if (int(owner & 0xFFF) != ent) {
            state->bad = true;
            state->bad_at = now_seconds;
            glove_fails_[ent] += 1;
            writef<std::int32_t>(created, off_.effects, 161);
            warn_once(warned_glove_attach_, "gloveattach", "remote glove did not attach");
            return;
        }
        glove_fails_.erase(ent);
        writef<std::int32_t>(created, off_.effects, 129); // bonemerge | fastcull
        state->sig = sig;
        state->has_sig = true;
        if (off_.moveparent >= 0) {
            if (auto* handle = engine::invoke<std::uint32_t*>(player, 2))
                writef<std::uint32_t>(created, off_.moveparent, *handle);
        }
        net_call(created, 7); // PostDataUpdate(CREATED)
        net_call(created, 5); // OnDataChanged(CREATED)
    }
    // A client-created entity starts dormant and nothing wakes it.
    writef<std::uint8_t>(state->ptr, 0xED, 0);
    if (void* player = ent_ptr(ent))
        writef<std::int32_t>(player, off_.body, 1); // hide default hands
}

void SharedSkinsRuntime::apply_all(void* local) {
    (void)local;
    const double now_seconds = now();
    const bool gone = expire(now_seconds);
    std::string sig;
    std::map<std::uint32_t, std::pair<int, const std::map<std::uint16_t, Skin>*>> owners;
    for (const auto& [ent, skins] : remote_) {
        for (const auto& [def, skin] : skins) {
            owners[skin.aid] = {ent, &skins};
            sig += "|" + std::to_string(ent) + ":" + std::to_string(def) + ":" +
                   std::to_string(skin.paintkit) + ":" + std::to_string(skin.seed) + ":" +
                   std::to_string(skin.stattrak) + (skin.souvenir ? "s" : "");
        }
    }
    for (const auto& [aid, per_player] : names_)
        for (const auto& [key, tag] : per_player)
            sig += "|n" + std::to_string(aid) + ":" + std::to_string(key) + tag.text;

    const auto alive = [this](int ent) {
        void* player = ent_ptr(ent);
        return player && readf<std::int32_t>(player, off_.health) > 0 &&
               readf<std::uint8_t>(player, off_.life_state) == 0;
    };

    if (!agents_.empty()) {
        for (const auto& [ent, idx] : agents_) {
            void* player = ent_ptr(ent);
            if (player && readf<std::int16_t>(player, off_.model_index) != idx)
                engine::invoke<void>(player, 75, idx); // SetModelIndex
        }
        // Ragdolls are created once with the real model; swap them too.
        static engine::ClientClass* ragdoll_class = nullptr;
        if (!ragdoll_class && bindings_.base_client)
            ragdoll_class = engine::find_client_class(bindings_.base_client,
                                                      engine::netvar_name_hash("CCSRagdoll"));
        if (ragdoll_class && off_.ragdoll_player >= 0) {
            const int top = std::min(highest_index(), 2048);
            for (int i = 65; i <= top; ++i) {
                void* ragdoll = ent_ptr(i);
                if (!ragdoll)
                    continue;
                auto* networkable = static_cast<std::byte*>(ragdoll) + 8;
                if (engine::invoke<void*>(networkable, 2) != ragdoll_class)
                    continue;
                const auto owner = handle_ptr(readf<std::uint32_t>(ragdoll, off_.ragdoll_player));
                (void)owner;
                const int ent = int(readf<std::uint32_t>(ragdoll, off_.ragdoll_player) & 0xFFF);
                const auto idx = agents_.find(ent);
                if (idx == agents_.end())
                    continue;
                if (readf<std::int16_t>(ragdoll, off_.model_index) != idx->second) {
                    engine::invoke<void>(ragdoll, 75, idx->second);
                }
            }
        }
    }

    for (const auto& [ent, skin] : gloves_remote_) {
        void* player = ent_ptr(ent);
        const bool dormant = player && readf<std::uint8_t>(player, 0xED) != 0;
        GloveState* state = glove_of_.count(ent) ? &glove_of_[ent] : nullptr;
        if (dormant) {
            if (state) {
                state->was_dormant = true;
                if (state->idx)
                    if (void* glove = ent_ptr(state->idx))
                        writef<std::int32_t>(glove, off_.effects, 161);
            }
        } else if (state && state->was_dormant) {
            retire_glove(ent);
            state = nullptr;
        }
        const bool is_alive = player && !dormant && alive(ent);
        if (is_alive)
            apply_glove(ent, skin, skin.aid);
        state = glove_of_.count(ent) ? &glove_of_[ent] : nullptr;
        if (state && state->idx && !state->bad) {
            if (void* glove = ent_ptr(state->idx))
                writef<std::int32_t>(glove, off_.effects, is_alive ? 129 : 161);
            if (void* target = ent_ptr(ent))
                writef<std::int32_t>(target, off_.body, 1);
        }
    }

    if (!owners.empty()) {
        for (const auto& [aid, owner] : owners) {
            const int ent = owner.first;
            if (!alive(ent))
                continue;
            void* player = ent_ptr(ent);
            if (!player)
                continue;
            void* weapon = handle_ptr(readf<std::uint32_t>(player, off_.active_weapon));
            if (!weapon)
                continue;
            const auto orig = readf<std::uint32_t>(weapon, off_.orig_low);
            if (orig == 0 || orig == aid)
                apply_weapon(weapon, *owner.second, aid);
        }
        const int top = std::min(highest_index(), 2048);
        for (int i = 65; i <= top; ++i) {
            void* entity = ent_ptr(i);
            if (!entity)
                continue;
            const auto orig = readf<std::uint32_t>(entity, off_.orig_low);
            if (!orig)
                continue;
            const auto owner = owners.find(orig);
            if (owner != owners.end())
                apply_weapon(entity, *owner->second.second, orig);
        }
    }

    if (gone || sig != last_sig_) {
        need_refresh_ = true;
        last_sig_ = sig;
    }
    if (need_refresh_ && refresh_server_state())
        need_refresh_ = false;
}

void SharedSkinsRuntime::tick(void* local_player) {
    flush_doomed();
    if (!enabled()) {
        if (was_enabled_) {
            was_enabled_ = false;
            clear_remote();
            if (msgs_) {
                for (auto& [aid, peer] : peers_) {
                    if (peer.open) {
                        const auto identity = identity_for(aid);
                        engine::invoke<bool>(msgs_, 3, &identity);
                    }
                }
                peers_.clear();
            }
        }
        read_messages(false);
        return;
    }
    was_enabled_ = true;
    if (!local_player)
        return;
    if (!steam_init())
        return;
    const double now_seconds = now();
    if (!off_.ready) {
        if (now_seconds - offset_try_at_ < 1)
            return;
        offset_try_at_ = now_seconds;
        if (!resolve_offsets()) {
            warn_once(steam_failed_, "offsets", "netvar resolution incomplete; retrying");
            // reset the latch so the warning above does not mute steam errors forever
            steam_failed_ = false;
            return;
        }
    }
    if (bindings_.engine_client)
        local_index_ = engine::invoke<std::int32_t>(bindings_.engine_client, 12);
    std::vector<std::string> payloads;
    if (now_seconds - built_at_ > 0.25) {
        built_at_ = now_seconds;
        rebuild_roster();
        payloads = build_payloads(local_player);
        last_payloads_ = payloads;
        std::string key;
        for (const auto& packet : payloads)
            key += packet;
        if (!payloads.empty() && queue_.empty() &&
            (now_seconds - last_send_ > 2 || key != last_key_)) {
            last_send_ = now_seconds;
            last_key_ = key;
            queue_ = payloads;
        }
        if (settings_.shared_skins_test.value && test_bot_ent_) {
            for (const auto& packet : build_fake_payloads(test_bot_ent_))
                on_packet(kFakeAid, packet);
        }
    }
    if (now_seconds - last_accept_ > 1) {
        last_accept_ = now_seconds;
        manage_sessions(now_seconds);
    }
    if (!queue_.empty() && now_seconds - last_pop_ > 0.1) {
        last_pop_ = now_seconds;
        std::string packet = queue_.front();
        queue_.erase(queue_.begin());
        for (const auto& [aid, ent] : roster_list_) {
            (void)ent;
            const auto peer = peers_.find(aid);
            if (ent != local_index_ && peer != peers_.end() && peer->second.open) {
                const auto identity = identity_for(aid);
                engine::invoke<std::int32_t>(msgs_, 0, &identity, packet.data(),
                                             std::uint32_t(packet.size()), kSendFlags, kChannel);
            }
        }
    }
    read_messages(true);
    apply_all(local_player);
}

void SharedSkinsRuntime::on_player_death(events::MutableGameEvent& event,
                                         events::EventPlayerIndices& players) {
    if (!enabled() || !faux_ok_)
        return;
    events::FieldValue attacker;
    if (event.read(0x455B4DBF, events::FieldType::integer, attacker))
        return;
    const int att = players.player_for_user_id(attacker.integer);
    if (att <= 0)
        return;
    const std::map<std::uint16_t, Skin>* skins = nullptr;
    if (att == players.local_player_index()) {
        own_skins_cache_.clear();
        for (const auto& packet : last_payloads_) {
            const auto parsed = decode_packet(packet);
            if (parsed.kind == 1 && parsed.defindex) {
                Skin skin;
                skin.defindex = parsed.defindex;
                skin.paintkit = parsed.paintkit;
                skin.seed = parsed.seed;
                skin.wear = parsed.wear;
                skin.stattrak = parsed.stattrak;
                skin.souvenir = parsed.souvenir;
                own_skins_cache_[parsed.defindex] = skin;
            }
        }
        skins = &own_skins_cache_;
    } else {
        const auto it = remote_.find(att);
        if (it == remote_.end())
            return;
        skins = &it->second;
    }
    if (skins->empty())
        return;
    events::FieldValue weapon_field;
    if (event.read(0xFDF97DB0, events::FieldType::string, weapon_field))
        return;
    const char* weapon = weapon_field.string ? weapon_field.string : "";
    if (starts_with(weapon, "knife")) {
        const Skin* knife_skin = nullptr;
        for (const auto& [def, skin] : *skins)
            if (knife_row(def))
                knife_skin = &skin;
        if (!knife_skin || !knife_row(knife_skin->defindex))
            return;
        event.set_string("weapon", knife_row(knife_skin->defindex)->event_name);
        const std::string faux = faux_id(knife_skin->defindex, knife_skin->paintkit);
        event.set_string("weapon_fauxitemid", faux.c_str());
        return;
    }
    if (!held_kill(weapon) || !off_.ready)
        return;
    void* player = ent_ptr(att);
    if (!player)
        return;
    void* active = handle_ptr(readf<std::uint32_t>(player, off_.active_weapon));
    if (!active)
        return;
    const auto def = readf<std::uint16_t>(active, off_.definition);
    const auto it = skins->find(def);
    if (it != skins->end() && it->second.paintkit > 0) {
        const std::string faux = faux_id(def, it->second.paintkit);
        event.set_string("weapon_fauxitemid", faux.c_str());
    }
}

} // namespace skeet::skins
