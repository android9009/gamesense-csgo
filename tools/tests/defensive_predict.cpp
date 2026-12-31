// Host checks for the fix122 fatality-style defensive predict helpers
// (valid_defensive_simtime / defensive_predict_ticks / breaking detect).
// Deterministic synthetic timing; no game, no engine.
//   g++ -std=c++20 -O2 -Iinclude tools/tests/defensive_predict.cpp -o /tmp/defensive_predict
//   /tmp/defensive_predict
#include "skeet/lagcomp/record_validity.hpp"
#include <cassert>
#include <cstdio>

namespace {
using namespace skeet::lagcomp;

constexpr float interval64 = 1.0f / 64.0f;

DefensivePredictTiming base_timing() {
    DefensivePredictTiming t;
    t.current_time = 1000.0f * interval64; // tick 1000
    t.latency = 0.020f;                    // one-way; rtt = 0.040
    t.interpolation = interval64;
    t.interval = interval64;
    t.maximum_unlag_ms = 200;
    t.last_server_tick = 1000;
    t.double_tap_active = false;
    return t;
}

float sim_at(std::int32_t tick) {
    return float(tick) * interval64;
}

void test_valid_window() {
    const auto t = base_timing();
    // tick 998: curtime-simtime = 2 ticks = 0.03125; correct = 0.035625;
    // delta = 0.004375 < 0.2, inside [deadtime, possible_future].
    assert(valid_defensive_simtime(sim_at(998), t));
    // tick 900: below deadtime (1000t + rtt - 0.2s) -> invalid.
    assert(!valid_defensive_simtime(sim_at(900), t));
    // tick 1020: beyond possible_future (1000 + rtt ticks + 8 = 1011) -> invalid.
    assert(!valid_defensive_simtime(sim_at(1020), t));
    // tick 990: delta = correct - 10 ticks = 0.035625 - 0.15625 -> |delta| 0.12 < 0.2
    // but tick 990 simtime 15.46875 vs deadtime 15.625+0.04-0.2=15.465 -> valid.
    assert(valid_defensive_simtime(sim_at(990), t));
    // tick 980: simtime 15.3125 < deadtime 15.465 -> invalid.
    assert(!valid_defensive_simtime(sim_at(980), t));
}

void test_double_tap_tolerance() {
    auto t = base_timing();
    // Craft delta = 0.195: simtime = curtime - (correct - 0.195).
    const float correct = t.latency + t.interpolation;
    const float sim = t.current_time - (correct - 0.195f);
    assert(valid_defensive_simtime(sim, t)); // |0.195| < 0.2
    t.double_tap_active = true;
    // DT branch needs BOTH ±1-tick deltas < 0.2: delta+interval = 0.2106 fails.
    assert(!valid_defensive_simtime(sim, t));
}

void test_predict_ticks_chunks() {
    const auto t = base_timing();
    // newest 995, prev 993 (lag 2), ticks_behind = 1000-995 = 5.
    // i=1: amount = ((1+5)/2)*2 = 6; simtime 1001 validates -> 6.
    assert(defensive_predict_ticks(995, 993, t) == 6);
    // lag 1, newest 1008: behind = clamp(1000-1008) = 0 (wrapped negative -> 0);
    // i=1 amount=1; simtime tick 1009 validates -> 1.
    assert(defensive_predict_ticks(1008, 1007, t) == 1);
    // lag >= 18 -> invalid record cadence, no predict.
    assert(defensive_predict_ticks(995, 977, t) == 0);
    // newest already beyond possible future -> 0.
    assert(defensive_predict_ticks(1015, 1014, t) == 0);
    // newest == prev (frozen simtime, lag 0) -> 0 (breaking branch handles
    // the server-position choice at the call site via valid check failure).
    assert(defensive_predict_ticks(998, 998, t) == 0);
}

void test_predict_ticks_future_cap() {
    auto t = base_timing();
    // Shrink the future allowance: last_server 1000, newest 1009, lag 1.
    // max_future = 1011 - ticks(1009t + lerp) = 1011 - 1010 = 1.
    // i=1 amount=1, simtime tick 1010: delta = correct - (1000-1010)t
    //   = 0.035625 + 0.15625 = 0.191875 < 0.2 valid -> 1, never above cap.
    const auto got = defensive_predict_ticks(1009, 1008, t);
    assert(got == 1);
    // With newest 1010: max_future = 1011 - 1011 = 0 -> 0.
    assert(defensive_predict_ticks(1010, 1009, t) == 0);
}

void test_breaking_detect() {
    LagRecord newest{};
    LagRecord previous{};
    RecordRing ring;
    ring.count = 2;
    ring.records[0] = &newest;
    ring.records[1] = &previous;

    newest.header.simulation_tick = 1000;
    previous.header.simulation_tick = 999;
    newest.header.origin = {0, 0, 0};
    previous.header.origin = {10, 0, 0};
    newest.header.velocity = {100, 0, 0};
    previous.header.velocity = {100, 0, 0};
    assert(!defensive_predict_breaking(ring)); // calm cadence

    previous.header.origin = {100, 0, 0}; // 100u jump > 64u
    assert(defensive_predict_breaking(ring));

    previous.header.origin = {10, 0, 0};
    newest.header.simulation_tick = 999; // simtime frozen (shift)
    newest.header.velocity = {300, 0, 0}; // > 250 u/s
    assert(defensive_predict_breaking(ring));

    newest.header.velocity = {0, 0, 0};
    previous.header.velocity = {0, 0, 0};
    assert(!defensive_predict_breaking(ring)); // frozen but slow: not breaking
}

} // namespace

int main() {
    test_valid_window();
    test_double_tap_tolerance();
    test_predict_ticks_chunks();
    test_predict_ticks_future_cap();
    test_breaking_detect();
    std::printf("defensive_predict: all checks passed\n");
    return 0;
}
