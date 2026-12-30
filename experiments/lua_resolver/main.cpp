// Synthetic harness for the experimental Lua resolver port.
// Feeds hand-built yaw/velocity streams and prints the decisions, so the
// behavior can be eyeballed before any skeet integration is considered.
#include "lua_resolver.hpp"

#include <cmath>
#include <cstdio>

namespace {
using namespace lua_resolver;

void print_decision(const char* tag, int tick, const Decision& d) {
    std::printf("%-28s t=%3d  %-12s %-8s angle=%+4d score=%2d raw=%2d side=%+d apply=%d  [%s / %s]\n",
                tag, tick, to_string(d.motion), to_string(d.pattern), d.angle, d.score, d.raw,
                d.side, d.apply ? 1 : 0, d.status.c_str(), d.reason.c_str());
}

Sample make_sample(double sim, float yaw, float speed, std::optional<float> lby,
                   float duck = 0.0f, std::uint32_t flags = 1) {
    Sample s;
    s.sim_time = sim;
    s.eye_yaw = yaw;
    s.vel_x = speed;
    s.vel_y = 0.0f;
    s.flags = flags;
    s.duck_amount = duck;
    s.lby = lby;
    return s;
}
} // namespace

int main() {
    Resolver resolver;
    resolver.configure(true, false, 65, 58);
    const double dt = 1.0 / 64.0;
    double t = 0.0;
    double sim = 1.0;

    // Scenario 1: standing player, constant yaw, LBY offset +30 (static desync).
    std::printf("== static offset +30 ==\n");
    for (int tick = 0; tick < 16; ++tick) {
        resolver.begin_tick();
        const Decision d = resolver.sample(2, 1002, make_sample(sim, 100.0f, 0.0f, 130.0f), t);
        if (tick >= 4)
            print_decision("static", tick, d);
        resolver.end_tick(t);
        t += dt;
        sim += dt;
    }

    // Scenario 2: jitter - yaw alternates 100 <-> 145, LBY at the midpoint.
    std::printf("== jitter 100<->145, LBY 122.5 ==\n");
    for (int tick = 0; tick < 16; ++tick) {
        resolver.begin_tick();
        const float yaw = (tick % 2 == 0) ? 100.0f : 145.0f;
        const Decision d = resolver.sample(3, 1003, make_sample(sim, yaw, 0.0f, 122.5f), t);
        if (tick >= 5)
            print_decision("jitter", tick, d);
        resolver.end_tick(t);
        t += dt;
        sim += dt;
    }

    // Scenario 3: moving enemy - must stay native (angle dropped).
    std::printf("== moving ==\n");
    for (int tick = 0; tick < 10; ++tick) {
        resolver.begin_tick();
        const Decision d = resolver.sample(4, 1004, make_sample(sim, 40.0f, 190.0f, 55.0f), t);
        if (tick >= 6)
            print_decision("moving", tick, d);
        resolver.end_tick(t);
        t += dt;
        sim += dt;
    }

    // Scenario 4: learning flip. Static +30 player (index 2); unknown-reason
    // misses are weak negative evidence (-0.55 each). Two of them push the
    // pattern weight below -0.9 and the forced angle reverses sign.
    std::printf("== learning: unknown misses flip the side ==\n");
    int shot_id = 5000;
    for (int round = 0; round < 4; ++round) {
        resolver.begin_tick();
        const Decision before =
            resolver.sample(2, 1002, make_sample(sim, 100.0f, 0.0f, 130.0f), t);
        print_decision("learn/pre", round, before);
        ShotEvent event;
        event.backtrack = 0.0; // clean registered shot (Lua aim_* always carries it)
        resolver.on_fire(2, 1002, shot_id, t, event);
        resolver.on_result(2, shot_id, false, "?", t);
        ++shot_id;
        resolver.end_tick(t);
        t += dt;
        sim += dt;
        resolver.begin_tick();
        const Decision after =
            resolver.sample(2, 1002, make_sample(sim, 100.0f, 0.0f, 130.0f), t);
        print_decision("learn/post", round, after);
        resolver.end_tick(t);
        t += dt;
        sim += dt;
    }

    const Stats& stats = resolver.stats();
    std::printf("stats: hits=%ld misses=%ld unknown=%ld learned=%ld expired=%ld\n", stats.hits,
                stats.misses, stats.unknown, stats.learned, stats.expired);
    return 0;
}
