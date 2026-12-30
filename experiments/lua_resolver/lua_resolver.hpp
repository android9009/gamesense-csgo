#pragma once
// Experimental C++ port of the GameSense Lua resolver (Resolver.txt).
//
// NOT wired into skeet: this directory is intentionally outside the
// translation-unit list in cmake/client-sources.cmake, so nothing here is
// compiled into skeet.dll. It exists so the Lua logic can be built, fed
// synthetic samples and evaluated before any integration is attempted.
//
// Fidelity notes:
//  * classify()/repeats()/decide()/evidence()/movement()/sample() mirror the
//    Lua arithmetic and thresholds as closely as the language allows.
//  * Lua "plist" ownership protocol (Force body yaw write/read-back/restore,
//    external-change detection) is NOT ported. apply()/release() collapse to
//    owned-angle bookkeeping; the host receives Decision::apply + angle and
//    decides how to force it.
//  * HUD rendering, round journal diagnostics, update-time percentiles and
//    the linked second-sandbox database tape join are omitted. Core counters
//    (hits/misses/learned/expired) are kept.
//  * One Lua quirk preserved by construction: classify(track, ...) is called
//    with the track as its first parameter (named `p` in the Lua), which is
//    why it reads track.count/head/history while decide() reads player data.
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>

namespace lua_resolver {

enum class Motion { Stand, Moving, Crouch, Air };
enum class Pattern { Unknown, Collecting, Static, Jitter, MicroJitter, Switch, Sway, Unstable };

// Per-tick host sample. Mirrors the entity.get_prop reads in Lua sample():
//   sim_time    m_flSimulationTime
//   eye_yaw     m_angEyeAngles[1]
//   vel_x/vel_y m_vecVelocity x/y
//   flags       m_fFlags (bit 0 = on ground; Lua tests flags % 2)
//   duck_amount m_flDuckAmount (nullopt = prop missing, Lua uses 0)
//   lby         m_flLowerBodyYawTarget (validated by the port)
struct Sample {
    double sim_time = 0.0;
    float eye_yaw = 0.0f;
    float vel_x = 0.0f;
    float vel_y = 0.0f;
    std::uint32_t flags = 1;
    std::optional<float> duck_amount;
    std::optional<float> lby;
};

// aim_fire/aim_miss event fields consulted by skipReason(). Defaults describe
// a clean, fully registered shot (the learnable case).
struct ShotEvent {
    bool teleported = false;
    bool interpolated = false;
    bool extrapolated = false;
    std::optional<double> backtrack; // nullopt = field absent in the event
};

struct Decision {
    bool apply = false; // Lua apply() success: score >= minimum, angle != 0, not observe
    int angle = 0;        // signed degrees (side flip and cap already applied)
    int score = 0;        // final 0..99 after bin correction
    int raw = 0;          // pre-correction score
    Pattern pattern = Pattern::Unknown;
    Motion motion = Motion::Stand;
    int side = 1;
    std::string status; // Lua status string ('active', 'native', 'transition', ...)
    std::string reason; // 'measured' | 'reversed' | 'low score' | 'sampling' | ...
};

struct Stats {
    long hits = 0;
    long misses = 0;
    long unknown = 0; // misses with reason '?'
    long learned = 0;
    long expired = 0; // pending shots that never produced a result
};

class Resolver {
public:
    // Lua configure(): disabled resets everything; any (re)configure while
    // enabled clears per-player histories (pattern memory survives clears,
    // exactly like the Lua clearHistory).
    void configure(bool enabled, bool observe, int minimum_score, int angle_cap);
    void reset_all();
    void forget(int index, std::uint64_t identity);

    // Lua update() generation bookkeeping: call begin_tick() once per net
    // update, sample() per enemy, then end_tick(now) to clear players that
    // were not seen this tick and expire stale pending shots.
    void begin_tick();
    void end_tick(double t);

    Decision sample(int index, std::uint64_t identity, const Sample& sample, double t);

    // Lua fire(e)/result(e, hit). miss_reason is the aim_miss 'reason' string
    // ("spread", "prediction error", "death", "unregistered shot", "?", ...).
    void on_fire(int index, std::uint64_t identity, int shot_id, double t, const ShotEvent& event);
    void on_result(int index, int shot_id, bool hit, const std::string& miss_reason, double t);

    const Stats& stats() const noexcept { return stats_; }

private:
    struct ClassifyResult {
        Pattern pattern;
        float delta;
        float score;
    };
    static constexpr int kHistory = 8;
    static constexpr double kMaxGap = 0.25;
    static constexpr double kShotTtl = 2.0;

    struct Bin {
        double n = 0.0;
        double hits = 0.0;
        double time = 0.0;
        bool set = false;
    };
    struct PatternMemory {
        double weight = 0.0;
        double time = 0.0;
        int repeats = 0;
        std::optional<double> last_repeat;
        std::array<std::optional<Bin>, 10> bins{};
    };
    struct Track {
        std::array<float, kHistory> history{};
        int head = 0; // 0-based index of the most recent sample
        int count = 0;
        std::optional<double> last;
        std::array<std::optional<PatternMemory>, 8> patterns{}; // by Pattern ordinal
    };
    struct SampleStat {
        double n = 0.0;
        double hits = 0.0;
    };
    struct Player {
        int index = 0;
        std::uint64_t identity = 0;
        std::array<Track, 4> tracks{}; // by Motion ordinal
        int track_motion = -1;         // active track (Lua p.track)
        std::optional<Motion> motion;
        std::optional<Motion> candidate; // pending motion transition
        int count = 0;                   // active track count mirror (Lua p.count)
        std::optional<double> sim;
        std::optional<double> received;
        std::optional<double> stale;
        std::optional<float> yaw;
        std::optional<float> body;
        std::optional<float> speed;
        Pattern pattern = Pattern::Unknown;
        // Learning context: which PatternMemory decide() last touched.
        bool has_context = false;
        int context_track = -1;
        Pattern context_pattern = Pattern::Unknown;
        int side = 1;
        int angle = 0;
        int score = 0;
        int raw = 0;
        int bin = -1;
        std::optional<int> owned_angle; // Lua p.owned (plist write collapsed)
        std::string status = "new";
        std::string reason = "new";
        long hits = 0;
        long misses = 0;
        SampleStat native_stat;
        SampleStat forced_stat;
        std::uint64_t seen_generation = 0;
    };
    struct Shot {
        int id = 0;
        int target = 0;
        std::uint64_t identity = 0;
        double time = 0.0;
        std::optional<Motion> motion; // candidate or current motion at fire time
        Pattern pattern = Pattern::Unknown;
        int side = 1;
        int bin = -1;
        int score = 0;
        bool applied = false; // source == 'forced'
        bool has_context = false;
        int context_track = -1;
        Pattern context_pattern = Pattern::Unknown;
        std::optional<std::string> skip; // nullopt = learnable
    };

    static ClassifyResult classify(const Track& track, float yaw,
                                   const std::optional<float>& body) noexcept;
    static bool repeats(const Track& track) noexcept;
    static double evidence(const PatternMemory& memory, double t) noexcept;
    static Motion classify_movement(const std::optional<Motion>& current, float speed,
                                    float duck, std::uint32_t flags) noexcept;
    static void clear_history(Player& player, const char* why);

    Player* find_player(int index, std::uint64_t identity);
    Decision snapshot(const Player& player) const;
    void expire_shot(Shot& shot);
    void expire_player_shots(const Player& player);

    bool enabled_ = false;
    bool observe_ = false;
    int minimum_ = 65;
    int cap_ = 58;
    std::uint64_t generation_ = 0;
    Stats stats_{};
    std::unordered_map<int, Player> players_;
    std::unordered_map<int, Shot> pending_;
};

const char* to_string(Motion motion) noexcept;
const char* to_string(Pattern pattern) noexcept;

} // namespace lua_resolver
