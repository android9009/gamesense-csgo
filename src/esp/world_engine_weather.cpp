#include "skeet/esp/world_engine.hpp"
#include "skeet/engine/interface_call.hpp"
#include "skeet/engine/debug_log.hpp"
#include "skeet/script/cvar_api.hpp"
#include "world_engine_detail.hpp"
#include <windows.h>
#include <cstring>

#pragma STDC FENV_ACCESS ON

namespace skeet::esp {
using namespace world_detail;
namespace {
// Engine weather, the same mechanism the World Editor remaper Lua uses:
// a locally created C_ParticleSystem (client class 138) whose type field
// selects Rain / Rain 2 / Particle Ash / Particle Rain / Particle Snow
// engine rain, bounded to the local player's world box, with the
// r_rainradius / r_rainwidth / r_RainParticleDensity cvars controlling
// spread. This replaced the old screen-space streak overlay, which drew
// in HUD space instead of in the world.
constexpr std::int32_t kWeatherTypes[] = {0, 1, 5, 6, 7}; // combo index -> engine type
constexpr std::int32_t kWeatherClassId = 138;
constexpr std::int32_t kWeatherEntIndex = 2047;

struct ClientClassNode {
    void* create_fn;          // +0x00
    void* create_event;       // +0x04
    const char* network_name; // +0x08
    void* recv_table;         // +0x0C
    ClientClassNode* next;    // +0x10
    std::int32_t class_id;    // +0x14
};
using CreateClassFn = void* (__cdecl*)(std::int32_t, std::int32_t);
} // namespace

WorldEntityEngine::~WorldEntityEngine() {
    stop_weather();
}

void WorldEntityEngine::stop_weather() {
    if (weather_object_) {
        engine::invoke<void>(weather_object_, 1);
        weather_object_ = nullptr;
    }
    weather_local_ = nullptr;
    weather_type_ = -1;
}

void* WorldEntityEngine::weather_client_object() {
    if (weather_client_) return weather_client_;
    auto* module = GetModuleHandleA("client.dll");
    if (!module) return nullptr;
    using Factory = void* (__cdecl*)(const char*, int*);
    auto factory = reinterpret_cast<Factory>(GetProcAddress(module, "CreateInterface"));
    if (factory)
        weather_client_ = factory("VClient018", nullptr);
    return weather_client_;
}

void WorldEntityEngine::create_weather_entity() {
    // The remaper walks VClient018 slot 8 (GetAllClasses) for the real
    // ClientClass list and matches the particle system by class id 138.
    // Class ids drift between game builds, so match the network name
    // instead (id kept as a fallback), and never dereference a node
    // outside client.dll.
    static bool logged = false;
    auto log_once = [&](const char* what) {
        if (!logged) {
            logged = true;
            engine::debug_log_line("esp: cp weather %s", what);
        }
    };
    auto* client = weather_client_object();
    if (!client) {
        log_once("no VClient018 interface");
        return;
    }
    auto* module = GetModuleHandleA("client.dll");
    if (!module) return;
    auto* base = reinterpret_cast<std::byte*>(module);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    auto* end = base + nt->OptionalHeader.SizeOfImage;
    auto inside = [&](const void* p) {
        const auto* b = static_cast<const std::byte*>(p);
        return b >= base && b < end;
    };
    auto name_equals = [&](const char* name, const char* wanted) {
        if (!inside(name)) return false;
        for (std::size_t i = 0;; ++i) {
            if (name + i >= reinterpret_cast<const char*>(end) || i > 128) return false;
            if (name[i] != wanted[i]) return false;
            if (name[i] == '\0') return true;
        }
    };
    ClientClassNode* fallback = nullptr;
    std::int32_t walked = 0;
    for (auto* node = engine::invoke<ClientClassNode*>(client, 8);
         node && inside(node) && walked < 4096; node = node->next, ++walked) {
        if (name_equals(node->network_name, "CParticleSystem")) {
            if (node->create_fn) {
                weather_object_ =
                    reinterpret_cast<CreateClassFn>(node->create_fn)(kWeatherEntIndex, 0);
                static bool found_logged = false;
                if (!found_logged) {
                    found_logged = true;
                    engine::debug_log_line("esp: cp weather class ok id=%d walked=%d",
                                           node->class_id, walked);
                }
            }
            return;
        }
        if (node->class_id == kWeatherClassId && !fallback)
            fallback = node;
    }
    if (fallback && fallback->create_fn) {
        weather_object_ = reinterpret_cast<CreateClassFn>(fallback->create_fn)(kWeatherEntIndex, 0);
        return;
    }
    if (!logged) {
        logged = true;
        engine::debug_log_line("esp: cp weather CParticleSystem not found walked=%d", walked);
    }
}

void WorldEntityEngine::ensure_weather_cvars() {
    if (!weather_cvar_system_) {
        auto* module = GetModuleHandleA("vstdlib.dll");
        if (!module) return;
        using Factory = void* (__cdecl*)(const char*, int*);
        auto factory = reinterpret_cast<Factory>(GetProcAddress(module, "CreateInterface"));
        if (factory)
            weather_cvar_system_ = factory("VEngineCvar007", nullptr);
    }
    if (!weather_cvar_system_) return;
    if (!weather_radius_cvar_)
        weather_radius_cvar_ = script::find_cvar(weather_cvar_system_, "r_rainradius");
    if (!weather_width_cvar_)
        weather_width_cvar_ = script::find_cvar(weather_cvar_system_, "r_rainwidth");
    if (!weather_density_cvar_)
        weather_density_cvar_ = script::find_cvar(weather_cvar_system_, "r_RainParticleDensity");
}

void WorldEntityEngine::weather(const EspFrameContext& frame, RuntimePlayer& view) {
    const auto& config = frame.world_config;
    if (!config.weather.value) {
        stop_weather();
        return;
    }
    auto* local = view.engine_entity;
    if (!local) {
        stop_weather();
        return;
    }
    // A new map recreates client entities; never touch the stale object.
    if (weather_object_ && weather_local_ != local)
        stop_weather();
    ensure_weather_cvars();
    if (weather_radius_cvar_)
        engine::invoke<void>(weather_radius_cvar_, 16, config.weather_radius.value);
    if (weather_width_cvar_)
        engine::invoke<void>(weather_width_cvar_, 15, float(config.weather_width.value) * 0.01f);
    if (weather_density_cvar_)
        engine::invoke<void>(weather_density_cvar_, 15,
                             float(config.weather_density.value) * 0.01f);
    if (!weather_object_) {
        create_weather_entity();
        if (!weather_object_) return;
        weather_local_ = local;
    }
    const auto* origin = engine::invoke<const Vector3*>(local, 10);
    if (!origin) return;
    const auto type_index = config.weather_type.value;
    const auto type = (type_index >= 0 && type_index < int(std::size(kWeatherTypes)))
                          ? kWeatherTypes[type_index]
                          : 0;
    // The remaper addresses fields through (object - 8).
    auto* base = static_cast<std::byte*>(weather_object_) - 8;
    // Rain volume: the remaper copies the worldspawn bounds
    // (entity.get(0) m_WorldMins/m_WorldMaxs), i.e. the whole map. The
    // plain rain types render around the camera regardless, but the
    // particle types (Ash/Rain/Snow) only emit inside this volume, so a
    // player-hull box made them invisible. Fall back to a radius box
    // around the local player when the world bounds look degenerate.
    Vector3 mins{}, maxs{};
    bool world_bounds = false;
    if (auto* world = by_index(0)) {
        const auto* mn = engine::invoke<const Vector3*>(world, 76);
        const auto* mx = engine::invoke<const Vector3*>(world, 77);
        if (mn && mx && mx->x > mn->x + 64.0f && mx->y > mn->y + 64.0f &&
            mx->z > mn->z + 64.0f && mx->x - mn->x < 40000.0f && mx->y - mn->y < 40000.0f &&
            mx->z - mn->z < 40000.0f) {
            mins = *mn;
            maxs = *mx;
            world_bounds = true;
        }
    }
    if (!world_bounds) {
        const auto radius = float(config.weather_radius.value < 100 ? 100
                                      : config.weather_radius.value > 2000 ? 2000
                                                                           : config.weather_radius.value);
        mins = {origin->x - radius, origin->y - radius, origin->z - 64.0f};
        maxs = {origin->x + radius, origin->y + radius, origin->z + 512.0f};
    }
    if (type != weather_type_) {
        engine::invoke<void>(weather_object_, 6, 0);
        engine::invoke<void>(weather_object_, 4, 0);
        const std::int32_t flag = 1;
        std::memcpy(base + 600, &flag, sizeof flag);
        std::memcpy(base + 2560, &type, sizeof type);
        std::memcpy(base + 808, &mins, sizeof mins);
        std::memcpy(base + 820, &maxs, sizeof maxs);
        engine::invoke<void>(weather_object_, 7, 0);
        engine::invoke<void>(weather_object_, 5, 0);
        weather_type_ = type;
        static int weather_logs = 0;
        if (weather_logs++ < 10)
            engine::debug_log_line("esp: cp weather applied type=%d obj=%p world=%d", type,
                                   weather_object_, world_bounds ? 1 : 0);
    } else {
        // Volume follows the local player; the engine reads the bounds
        // every frame when rendering the rain.
        std::memcpy(base + 808, &mins, sizeof mins);
        std::memcpy(base + 820, &maxs, sizeof maxs);
    }
}
} // namespace skeet::esp
