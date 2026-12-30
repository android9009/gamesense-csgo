#pragma once
#include "skeet/skins/config.hpp"
#include "skeet/events/registry.hpp"
#include <cstdint>
#include <map>
#include <string>
#include <unordered_set>
#include <vector>

namespace skeet::skins {

// Shared skins: clients running this feature exchange their changer state
// (weapon paint/seed/wear/StatTrak/souvenir, knife, gloves, agent model and
// name tags) over Steam networking messages on a private channel, using the
// same packet codec as the gamesense Lua "Shared Skinchanger" script, and
// apply what they receive onto the other players' entities locally.
struct SharedSkinBindings {
    void* base_client = nullptr;    // VClient018
    void* engine_client = nullptr;  // IVEngineClient014
    void* entity_list = nullptr;    // VClientEntityList003
    void* model_info = nullptr;     // VModelInfoClient004
    void** player_resource_slot = nullptr; // CCSPlayerResource** cell
    void* client_state = nullptr;   // CClientState*
};

class SharedSkinsRuntime {
public:
    SharedSkinsRuntime(const Settings& settings, SharedSkinBindings bindings,
                       events::EventRegistry& registry);
    ~SharedSkinsRuntime();
    SharedSkinsRuntime(const SharedSkinsRuntime&) = delete;
    SharedSkinsRuntime& operator=(const SharedSkinsRuntime&) = delete;

    // Called from the inventory entity-observer update with the local player.
    void tick(void* local_player);
    bool enabled() const noexcept {
        return settings_.shared_skins.value != 0;
    }

private:
    struct Skin {
        std::uint16_t defindex = 0, paintkit = 0, seed = 0;
        float wear = 0;
        std::int32_t stattrak = -1;
        bool souvenir = false;
        std::uint32_t aid = 0;
        double seen = 0;
    };
    struct NameTag {
        std::string text;
        double seen = 0;
    };
    struct Peer {
        bool open = false, up = false;
        double started = 0;
        int fails = 0;
        double retry_at = 0;
    };
    struct GloveState {
        int idx = 0;
        void* ptr = nullptr;
        std::uint16_t def = 0;
        std::string sig;
        bool has_sig = false;
        int model = 0;
        bool bad = false;
        bool was_dormant = false;
        double tried = 0, bad_at = 0;
    };
    struct Offsets {
        std::ptrdiff_t definition = -1, item_id_high = -1, item_id_low = -1;
        std::ptrdiff_t account_id = -1, quality = -1, paintkit = -1, seed = -1;
        std::ptrdiff_t wear = -1, stattrak = -1;
        std::ptrdiff_t orig_low = -1, orig_high = -1, initialized = -1;
        std::ptrdiff_t custom_name = -1;
        std::ptrdiff_t world_model_index = -1, weapon_world_model = -1;
        std::ptrdiff_t model_index = -1, effects = -1, body = -1;
        std::ptrdiff_t my_weapons = -1, wearables = -1, active_weapon = -1;
        std::ptrdiff_t owner_handle = -1, moveparent = -1;
        std::ptrdiff_t resource_connected = -1, resource_account = -1;
        std::ptrdiff_t ragdoll_player = -1;
        std::ptrdiff_t health = -1, life_state = -1, team = -1;
        bool ready = false;
    };

    const Settings& settings_;
    SharedSkinBindings bindings_;
    events::EventRegistry& registry_;
    events::EventListener death_listener_;
    Offsets off_{};
    double offset_try_at_ = 0;

    void* msgs_ = nullptr; // ISteamNetworkingMessages
    void* steamclient_base_ = nullptr;
    bool steam_failed_ = false;
    bool was_enabled_ = false;
    int msg_layout_ = 0; // 0 unknown, 1 new SDK layout, 2 legacy layout
    bool warned_offsets_ = false;
    bool warned_release_ = false, warned_delta_ = false, warned_glove_create_ = false,
         warned_glove_attach_ = false, warned_faux_ = false, warned_layout_ = false;

    // aid -> entindex, rebuilt a few times a second from the player resource
    std::vector<std::pair<std::uint32_t, int>> roster_list_;
    std::map<std::uint32_t, int> roster_;
    std::uint32_t local_aid_ = 0;
    int local_index_ = 0;

    std::map<int, std::map<std::uint16_t, Skin>> remote_;    // ent -> def -> skin
    std::map<std::uint32_t, std::map<std::uint16_t, NameTag>> names_; // aid -> key -> tag
    std::map<int, int> agents_;
    std::map<int, double> agent_seen_;
    std::map<int, Skin> gloves_remote_;
    std::map<int, GloveState> glove_of_;
    std::map<int, int> glove_fails_;
    std::map<int, double> glove_made_;
    std::vector<std::pair<int, void*>> doomed_;
    std::map<std::uint32_t, Peer> peers_;
    std::unordered_set<std::uint32_t> logged_peers_;
    int test_bot_ent_ = 0;
    int fake_agent_idx_ = -1;
    bool warned_test_nobot_ = false;
    std::unordered_set<int> agent_ok_cache_;

    std::vector<std::string> queue_;
    std::vector<std::string> last_payloads_;
    std::map<std::uint16_t, Skin> own_skins_cache_; // scratch for killfeed
    Skin last_knife_{};
    std::string last_key_, last_sig_;
    double last_send_ = 0, last_pop_ = 0, last_accept_ = 0, built_at_ = 0, last_refresh_ = 0;
    bool need_refresh_ = false;
    bool faux_ok_ = true;

    void* death_thunk_owner() noexcept { return this; }
    static void death_dispatch(void* owner, events::GameEventReader& event,
                               events::EventPlayerIndices& players);
    void on_player_death(events::MutableGameEvent& event, events::EventPlayerIndices& players);

    bool resolve_offsets();
    double now() const;
    void* ent_ptr(int index) const;
    void* handle_ptr(std::uint32_t handle) const;
    int highest_index() const;
    int model_index_of(const std::string& path) const;
    void* local_player_ptr() const;
    bool is_agent_model(int idx);

    void rebuild_roster();
    std::vector<std::string> build_payloads(void* local);
    std::vector<std::string> build_fake_payloads(int bot_ent);
    void manage_sessions(double now);
    bool steam_init();
    void read_messages(bool process);
    void on_packet(std::uint32_t aid, const std::string& data);
    void apply_all(void* local);
    bool expire(double now);
    void forget_player(int ent);
    void clear_remote();
    bool refresh_server_state();

    void apply_weapon(void* weapon, const std::map<std::uint16_t, Skin>& skins,
                      std::uint32_t aid);
    void apply_knife_model(void* weapon, std::uint16_t def);
    void set_custom_name(void* weapon, const std::string& text);
    std::string get_custom_name(void* weapon) const;

    std::pair<int, void*> create_wearable();
    void set_glove_props(GloveState& state, const Skin& skin);
    void apply_glove(int ent, const Skin& skin, std::uint32_t aid);
    void retire_glove(int ent);
    void flush_doomed();
    void net_call(void* entity, int slot); // networkable sub-object slot, arg 0
    void warn_once(bool& flag, const char* kind, const char* text);
};

void register_shared_skins_runtime(SharedSkinsRuntime* runtime);
SharedSkinsRuntime* shared_skins_runtime() noexcept;

} // namespace skeet::skins
