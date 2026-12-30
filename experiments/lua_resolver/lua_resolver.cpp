// See lua_resolver.hpp for scope and fidelity notes.
#include "lua_resolver.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace lua_resolver {
namespace {
bool finite(double x) noexcept {
    return std::isfinite(x);
}

// Lua: (a + 180) % 360 - 180  (Lua % is floor-mod, result in [-180, 180) )
float wrap(float a) noexcept {
    float r = std::fmod(a + 180.0f, 360.0f);
    if (r < 0.0f)
        r += 360.0f;
    return r - 180.0f;
}

int motion_index(Motion motion) noexcept {
    return static_cast<int>(motion);
}

std::size_t pattern_index(Pattern pattern) noexcept {
    return static_cast<std::size_t>(pattern);
}
} // namespace

const char* to_string(Motion motion) noexcept {
    switch (motion) {
    case Motion::Stand:
        return "Stand";
    case Motion::Moving:
        return "Moving";
    case Motion::Crouch:
        return "Crouch";
    case Motion::Air:
        return "Air";
    }
    return "Unknown";
}

const char* to_string(Pattern pattern) noexcept {
    switch (pattern) {
    case Pattern::Unknown:
        return "Unknown";
    case Pattern::Collecting:
        return "Collecting";
    case Pattern::Static:
        return "Static";
    case Pattern::Jitter:
        return "Jitter";
    case Pattern::MicroJitter:
        return "Micro jitter";
    case Pattern::Switch:
        return "Switch";
    case Pattern::Sway:
        return "Sway";
    case Pattern::Unstable:
        return "Unstable";
    }
    return "?";
}

double Resolver::evidence(const PatternMemory& memory, double t) noexcept {
    return memory.weight * std::pow(0.5, std::max(0.0, t - memory.time) / 30.0);
}

// Lua movement(): hysteresis around the previous motion state.
Motion Resolver::classify_movement(const std::optional<Motion>& current, float speed, float duck,
                                   std::uint32_t flags) noexcept {
    if ((flags & 1u) == 0)
        return Motion::Air;
    const float duck_threshold = (current == Motion::Crouch) ? 0.45f : 0.65f;
    if (duck >= duck_threshold)
        return Motion::Crouch;
    const float speed_threshold = (current == Motion::Moving) ? 24.0f : 35.0f;
    if (speed > speed_threshold)
        return Motion::Moving;
    return Motion::Stand;
}

// Lua clearHistory(): drops samples/state but keeps per-pattern learning
// memory (weights/bins/repeats) inside the tracks.
void Resolver::clear_history(Player& player, const char* why) {
    const bool was_owned = player.owned_angle.has_value();
    player.owned_angle.reset(); // release()
    player.count = 0;
    player.sim.reset();
    player.received.reset();
    player.stale.reset();
    player.motion.reset();
    player.candidate.reset();
    player.track_motion = -1;
    player.yaw.reset();
    player.body.reset();
    player.speed.reset();
    player.bin = -1;
    for (auto& track : player.tracks) {
        track.head = 0;
        track.count = 0;
        track.last.reset();
    }
    player.pattern = Pattern::Unknown;
    player.angle = 0;
    player.score = 0;
    player.reason = why;
    player.has_context = false;
    if (!was_owned)
        player.status = why;
}

// Lua classify(track, yaw, body). In the Lua the first parameter is named
// `p` but decide() passes the track, so count/head/history are the track's.
Resolver::ClassifyResult Resolver::classify(const Track& track, float yaw,
                                            const std::optional<float>& body) noexcept {
    const int count = track.count;
    if (count < 5)
        return {Pattern::Collecting, 0.0f, 0.0f};
    const auto& history = track.history;
    const int head = track.head; // 0-based index of the newest sample
    const auto at = [&](int back) {
        int i = (head - back) % kHistory;
        if (i < 0)
            i += kHistory;
        return history[static_cast<std::size_t>(i)];
    };
    float prev = yaw;
    int last_sign = 0;
    int turns = 0;
    int changes = 0;
    int large = 0;
    float peak = 0.0f;
    float total = 0.0f;
    float center = 0.0f;
    int pairs_used = 0;
    float drift = 0.0f;
    for (int k = 1; k <= count - 1; ++k) {
        const float older = at(k);
        const float delta = wrap(prev - older);
        const float d = std::fabs(delta);
        peak = std::max(peak, d);
        total += d;
        if (d >= 6.0f) {
            const int sign = delta < 0.0f ? -1 : 1;
            if (sign == -last_sign)
                ++turns;
            last_sign = sign;
            ++changes;
            if (d >= 32.0f)
                ++large;
        }
        if (k % 2 == 1) {
            const float midpoint = wrap(prev - delta * 0.5f - yaw);
            if (pairs_used > 0)
                drift = std::max(drift, std::fabs(wrap(midpoint - center / float(pairs_used))));
            center += midpoint;
            ++pairs_used;
        }
        prev = older;
    }
    if (peak >= 155.0f)
        return {Pattern::Unstable, 0.0f, 0.0f};
    const std::optional<float> offset =
        body.has_value() ? std::optional<float>(wrap(*body - yaw)) : std::nullopt;
    const bool plausible =
        offset.has_value() && std::fabs(*offset) <= 75.0f && std::fabs(*offset) >= 4.0f;
    if (changes >= (count - 1) * 0.7 && turns >= (changes - 1) * 0.75 && drift <= 14.0f) {
        const float angle = center / float(pairs_used);
        const Pattern kind = large >= changes * 0.6 ? Pattern::Jitter : Pattern::MicroJitter;
        float score = 78.0f + float(count) * 2.0f - drift -
                      (peak - total / float(count - 1)) * 0.35f;
        if (plausible && std::fabs(*offset - angle) <= 12.0f)
            score += 5.0f;
        return {kind, angle, score};
    }
    if (changes == 0 && total <= 14.0f) {
        if (!plausible)
            return {Pattern::Static, 0.0f, 0.0f};
        return {Pattern::Static, *offset, 65.0f + float(count) * 2.0f - total};
    }
    if (large == 1 && changes <= 2)
        return {Pattern::Switch, plausible ? *offset : 0.0f, plausible ? 68.0f : 0.0f};
    if (large == 0 && changes >= 3 && turns > 0 && turns <= 2)
        return {Pattern::Sway, plausible ? *offset : 0.0f, plausible ? 61.0f : 0.0f};
    return {Pattern::Unstable, 0.0f, 0.0f};
}

// Lua repeats(track): most recent pair of two-step yaw deltas seen again at
// an older lag. Strengthens a live signal; cannot synthesize a missing one.
bool Resolver::repeats(const Track& track) noexcept {
    if (track.count < 6)
        return false;
    const auto& a = track.history;
    const int head = track.head;
    const auto at = [&](int back) {
        int i = (head - back) % kHistory;
        if (i < 0)
            i += kHistory;
        return a[static_cast<std::size_t>(i)];
    };
    const float d1 = wrap(at(0) - at(2));
    const float d2 = wrap(at(2) - at(3));
    if (std::fabs(d1) + std::fabs(d2) < 12.0f)
        return false;
    for (int lag = 2; lag <= track.count - 3; ++lag) {
        const float current = at(lag);
        const float before = at(lag + 1);
        if (std::fabs(wrap(current - before - d1)) <= 5.0f &&
            std::fabs(wrap(before - at(lag + 2) - d2)) <= 5.0f)
            return true;
    }
    return false;
}

void Resolver::configure(bool enabled, bool observe, int minimum_score, int angle_cap) {
    enabled_ = enabled;
    observe_ = observe;
    minimum_ = minimum_score;
    cap_ = angle_cap;
    if (!enabled_) {
        reset_all();
        return;
    }
    for (auto& [index, player] : players_) {
        (void)index;
        clear_history(player, "settings");
    }
}

void Resolver::reset_all() {
    for (auto& [index, player] : players_) {
        (void)index;
        expire_player_shots(player);
    }
    players_.clear();
    pending_.clear();
    generation_ = 0;
    stats_ = Stats{};
}

void Resolver::forget(int index, std::uint64_t identity) {
    auto it = players_.find(index);
    if (it == players_.end() || it->second.identity != identity)
        return;
    expire_player_shots(it->second);
    players_.erase(it);
}

void Resolver::begin_tick() {
    ++generation_;
}

void Resolver::end_tick(double t) {
    for (auto& [index, player] : players_) {
        (void)index;
        if (player.seen_generation != generation_ &&
            (player.sim.has_value() || player.owned_angle.has_value()))
            clear_history(player, "inactive");
    }
    for (auto it = pending_.begin(); it != pending_.end();) {
        if (t - it->second.time > kShotTtl) {
            expire_shot(it->second);
            it = pending_.erase(it);
        } else {
            ++it;
        }
    }
}

Resolver::Player* Resolver::find_player(int index, std::uint64_t identity) {
    auto it = players_.find(index);
    if (it != players_.end() && it->second.identity != identity) {
        expire_player_shots(it->second);
        players_.erase(it);
        it = players_.end();
    }
    if (it == players_.end()) {
        Player fresh;
        fresh.index = index;
        fresh.identity = identity;
        it = players_.emplace(index, std::move(fresh)).first;
    }
    return &it->second;
}

void Resolver::expire_shot(Shot& shot) {
    (void)shot;
    ++stats_.expired;
}

void Resolver::expire_player_shots(const Player& player) {
    for (auto it = pending_.begin(); it != pending_.end();) {
        if (it->second.target == player.index && it->second.identity == player.identity) {
            expire_shot(it->second);
            it = pending_.erase(it);
        } else {
            ++it;
        }
    }
}

Decision Resolver::snapshot(const Player& player) const {
    Decision decision;
    decision.apply = player.owned_angle.has_value();
    decision.angle = player.angle;
    decision.score = player.score;
    decision.raw = player.raw;
    decision.pattern = player.pattern;
    decision.motion = player.motion.value_or(Motion::Stand);
    decision.side = player.side;
    decision.status = player.status;
    decision.reason = player.reason;
    return decision;
}

Decision Resolver::sample(int index, std::uint64_t identity, const Sample& s, double t) {
    Player& player = *find_player(index, identity);
    player.seen_generation = generation_;
    if (!enabled_)
        return snapshot(player);

    const auto release = [&]() { player.owned_angle.reset(); };
    const auto apply = [&]() {
        if (observe_ || player.score < minimum_ || player.angle == 0) {
            player.status = observe_ ? "observe" : player.reason;
            release();
            return;
        }
        player.owned_angle = player.angle;
        player.status = "active";
    };

    if (!finite(s.sim_time) || s.sim_time <= 0.0) {
        clear_history(player, "no simulation");
        return snapshot(player);
    }
    if (player.stale.has_value() && *player.stale == s.sim_time) {
        if (player.owned_angle.has_value())
            release();
        return snapshot(player);
    }
    player.stale.reset();
    if (player.sim.has_value() && *player.sim == s.sim_time) {
        if (player.received.has_value() && t - *player.received > kMaxGap) {
            const double sim = *player.sim;
            clear_history(player, "stale");
            player.stale = sim; // Lua expire()
        } else if (player.owned_angle.has_value() && !player.candidate.has_value()) {
            apply();
        }
        return snapshot(player);
    }
    if (player.sim.has_value() &&
        (s.sim_time < *player.sim || s.sim_time - *player.sim > kMaxGap ||
         (player.received.has_value() && t - *player.received > kMaxGap)))
        clear_history(player, "time gap");

    const float yaw = s.eye_yaw;
    const float vx = s.vel_x;
    const float vy = s.vel_y;
    if (!finite(yaw) || std::fabs(yaw) > 360.0f || !finite(vx) || !finite(vy)) {
        clear_history(player, "missing data");
        return snapshot(player);
    }
    const float duck = s.duck_amount.value_or(0.0f);
    const float speed = std::sqrt(vx * vx + vy * vy);
    if (speed > 2000.0f ||
        (s.duck_amount.has_value() &&
         (!finite(*s.duck_amount) || *s.duck_amount < 0.0f || *s.duck_amount > 1.0f))) {
        clear_history(player, "invalid movement");
        return snapshot(player);
    }
    const Motion name = classify_movement(player.motion, speed, duck, s.flags);
    std::optional<float> body;
    if (s.lby.has_value() && finite(*s.lby) && std::fabs(*s.lby) <= 360.0f)
        body = s.lby;

    player.sim = s.sim_time;
    player.received = t;
    player.speed = speed;
    player.yaw = yaw;
    player.body = body;

    if (player.motion.has_value() && name != *player.motion &&
        !(player.candidate.has_value() && *player.candidate == name) && name != Motion::Air) {
        player.candidate = name;
        player.angle = 0;
        player.score = 0;
        player.status = "transition";
        player.reason = "transition";
        player.has_context = false;
        release();
        return snapshot(player);
    }

    // activateTrack(name, t)
    Track& track = player.tracks[static_cast<std::size_t>(motion_index(name))];
    if (track.last.has_value() && t - *track.last > kMaxGap) {
        track.count = 0;
        track.head = 0;
    }
    player.motion = name;
    player.track_motion = motion_index(name);
    player.candidate.reset();
    track.head = (track.count == 0) ? 0 : (track.head + 1) % kHistory;
    track.count = std::min(kHistory, track.count + 1);
    track.last = t;
    track.history[static_cast<std::size_t>(track.head)] = yaw;
    player.count = track.count;

    // decide(player, yaw, body, t)
    {
        const ClassifyResult classified = classify(track, yaw, body);
        auto& slot = track.patterns[pattern_index(classified.pattern)];
        if (!slot.has_value()) {
            slot = PatternMemory{};
            slot->time = t; // Lua creates {weight=0, time=t, repeats=0, bins={}}
        }
        PatternMemory& memory = *slot;
        player.has_context = true;
        player.context_track = player.track_motion;
        player.context_pattern = classified.pattern;

        float score = classified.score;
        if (repeats(track)) {
            if (!memory.last_repeat.has_value() || t - *memory.last_repeat > 3.0)
                memory.repeats = 0;
            memory.last_repeat = t;
            memory.repeats = std::min(4, memory.repeats + 1);
            score += float(memory.repeats);
        }
        const double weight = evidence(memory, t);
        const int side = weight < -0.9 ? -1 : 1;
        player.pattern = classified.pattern;
        player.side = side;
        if (std::fabs(classified.delta) < 3.0f) {
            player.angle = 0;
            player.score = 0;
            player.reason =
                (classified.pattern == Pattern::Collecting) ? "sampling" : "no signal";
        } else {
            const int amount =
                std::min(cap_, int(std::floor(std::fabs(classified.delta) + 0.5f)));
            const int angle = (classified.delta < 0.0f ? -amount : amount) * side;
            const int raw = std::clamp(
                int(std::floor(score + 6.0f * float(weight) * float(side) + 0.5f)), 0, 99);
            const int bin = raw / 10;
            double correction = 0.0;
            const auto& bin_slot = memory.bins[static_cast<std::size_t>(bin)];
            if (bin_slot.has_value() && bin_slot->n >= 8.0 && t - bin_slot->time < 60.0)
                correction = std::clamp(
                    (100.0 * bin_slot->hits / bin_slot->n - double(raw)) * bin_slot->n /
                        (bin_slot->n + 24.0),
                    -8.0, 8.0);
            const int final_score =
                std::clamp(int(std::floor(double(raw) + correction + 0.5)), 0, 99);
            player.angle = angle;
            player.raw = raw;
            player.bin = bin;
            player.score = final_score;
            player.reason =
                final_score < minimum_ ? "low score" : (side == -1 ? "reversed" : "measured");
        }
    }

    if (name == Motion::Air ||
        ((name == Motion::Moving || speed > 35.0f) && player.pattern != Pattern::Jitter)) {
        player.angle = 0;
        player.score = 0;
        player.status = "native";
        player.reason = "movement";
        release();
        return snapshot(player);
    }
    apply();
    return snapshot(player);
}

void Resolver::on_fire(int index, std::uint64_t identity, int shot_id, double t,
                       const ShotEvent& event) {
    if (!enabled_)
        return;
    auto it = players_.find(index);
    if (it == players_.end() || it->second.identity != identity)
        return;
    Player& player = it->second;
    if (auto pending_it = pending_.find(shot_id); pending_it != pending_.end()) {
        expire_shot(pending_it->second);
        pending_.erase(pending_it);
    }
    Shot shot;
    shot.id = shot_id;
    shot.target = index;
    shot.identity = identity;
    shot.time = t;
    shot.motion = player.candidate.has_value() ? player.candidate : player.motion;
    shot.pattern = player.pattern;
    shot.side = player.side;
    shot.bin = player.bin;
    shot.score = player.score;
    shot.applied = player.owned_angle.has_value() && player.status == "active";
    shot.has_context = player.has_context;
    shot.context_track = player.context_track;
    shot.context_pattern = player.context_pattern;

    // skipReason(): first failed learning condition wins. Plist-related
    // branches ('plist unavailable', external force) have no counterpart in
    // the port; `applied` mirrors ownership handled by the host.
    std::optional<std::string> skip;
    if (observe_) {
        skip = "observe";
    } else if (player.candidate.has_value()) {
        skip = "transition";
    } else if (!shot.applied) {
        if (player.status == "active")
            skip = "override changed";
        else if (player.status == "native")
            skip = "movement";
        else
            skip = player.status;
    } else if (!player.received.has_value() || t < *player.received ||
               t - *player.received > kMaxGap) {
        skip = "stale";
    } else if (!player.has_context) {
        skip = "missing context";
    } else if (event.teleported) {
        skip = "teleported";
    } else if (event.interpolated) {
        skip = "interpolated";
    } else if (event.extrapolated) {
        skip = "extrapolated";
    } else if (!event.backtrack.has_value()) {
        skip = "backtrack unknown";
    } else if (*event.backtrack != 0.0) {
        skip = "backtrack";
    }
    shot.skip = skip;
    pending_.emplace(shot_id, std::move(shot));
}

void Resolver::on_result(int index, int shot_id, bool hit, const std::string& miss_reason, double t) {
    if (!enabled_)
        return;
    auto shot_it = pending_.find(shot_id);
    if (shot_it == pending_.end() || shot_it->second.target != index)
        return;
    Shot shot = std::move(shot_it->second);
    pending_.erase(shot_it);

    auto player_it = players_.find(index);
    if (player_it == players_.end() || player_it->second.identity != shot.identity ||
        t - shot.time > kShotTtl || t < shot.time) {
        expire_shot(shot);
        return;
    }
    Player& player = player_it->second;
    if (hit) {
        ++stats_.hits;
        ++player.hits;
    } else {
        ++stats_.misses;
        ++player.misses;
        if (miss_reason == "?")
            ++stats_.unknown;
    }
    // Unknown/spread/prediction/death/unregistered misses do not become labels.
    SampleStat& sample = shot.applied ? player.forced_stat : player.native_stat;
    sample.n += 1.0;
    sample.hits += hit ? 1.0 : 0.0;
    if (!hit && miss_reason != "?" && !shot.skip.has_value())
        shot.skip = miss_reason;
    if (shot.skip.has_value())
        return; // stats only

    if (!shot.has_context || shot.context_track < 0)
        return;
    Track& track = player.tracks[static_cast<std::size_t>(shot.context_track)];
    auto& slot = track.patterns[pattern_index(shot.context_pattern)];
    if (!slot.has_value())
        return;
    PatternMemory& memory = *slot;
    const double weight = evidence(memory, t) + double(shot.side) * (hit ? 1.0 : -0.55);
    memory.weight = std::clamp(weight, -3.0, 3.0);
    memory.time = t;
    if (shot.bin < 0 || shot.bin > 9)
        return;
    auto& bin_slot = memory.bins[static_cast<std::size_t>(shot.bin)];
    if (!bin_slot.has_value() || t - bin_slot->time > 60.0)
        bin_slot = Bin{};
    Bin& bin = *bin_slot;
    if (bin.n >= 64.0) {
        bin.hits *= 0.5;
        bin.n *= 0.5;
    }
    bin.n += 1.0;
    bin.hits += hit ? 1.0 : 0.0;
    bin.time = t;
    ++stats_.learned;
}

} // namespace lua_resolver
