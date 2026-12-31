// Host checks for fix130: record selection must not discard a target
// when consecutive origins sit more than 64u apart (sparse choked
// records of a sprinting enemy, stale cached origin). Before the fix
// choose_target_record returned {} on the first gap, so no lag record
// was ever selected and the aimbot never fired at a fully open enemy.
//
// Build and run:
//   g++ -std=c++20 -O2 -Iinclude tools/tests/record_choice_gap_fix130.cpp \
//       src/rage/targeting_records.cpp -o /tmp/record_choice_gap_fix130
//   /tmp/record_choice_gap_fix130
#include "skeet/rage/targeting.hpp"
#include <array>
#include <cassert>
#include <cstring>
#include <iostream>

// Linker-only stub: targeting_records.cpp also hosts the copy stage,
// which references advance_pending_attempt; the checks here exercise
// choose_target_record only and never call it.
namespace skeet::resolver_runtime {
void advance_pending_attempt(lagcomp::LagRecord&, std::uint32_t) noexcept {}
} // namespace skeet::resolver_runtime

namespace {
using namespace skeet::rage;
using skeet::lagcomp::LagRecordHeader;

struct Fixture {
    std::array<LagRecordHeader, 8> storage{};
    TargetRecordHistory history{};

    Fixture(float cached_x, std::uint32_t count) : history{{cached_x, 0.f, 0.f}, 0, count, {}} {
        for (std::uint32_t i = 0; i < count; ++i)
            history.records[i] = &storage[i];
    }
    void set(std::uint32_t age, float x, std::int32_t tick) {
        std::memset(&storage[age], 0, sizeof storage[age]);
        storage[age].origin = {x, 0.f, 0.f};
        storage[age].simulation_tick = tick;
    }
};

constexpr float kInterval = 1.0f / 64.0f;
} // namespace

int main() {
    // Dense normal history: requested tick reached exactly.
    {
        Fixture f(0.f, 4);
        f.set(0, 12.f, 100);
        f.set(1, 8.f, 99);
        f.set(2, 4.f, 98);
        f.set(3, 0.f, 97);
        const auto choice = choose_target_record(f.history, 98, kInterval);
        assert(choice.record != nullptr);
        assert(choice.ordinal == 2);
    }
    // Gap against the cached origin (stale cache, enemy reappeared far
    // away): newest record is kept instead of discarding the target.
    {
        Fixture f(0.f, 3);
        f.set(0, 500.f, 100);
        f.set(1, 496.f, 99);
        f.set(2, 492.f, 98);
        const auto choice = choose_target_record(f.history, 100, kInterval);
        assert(choice.record != nullptr);
        assert(choice.ordinal == 0);
    }
    // Sparse choked records of a sprinting enemy: 100u gaps between
    // consecutive records. Requested tick is beyond the gap; the last
    // valid record before the gap (newest segment) is kept.
    {
        Fixture f(0.f, 4);
        f.set(0, 300.f, 100);
        f.set(1, 200.f, 96);
        f.set(2, 100.f, 92);
        f.set(3, 0.f, 88);
        const auto choice = choose_target_record(f.history, 88, kInterval);
        assert(choice.record != nullptr);
        assert(choice.ordinal == 0);
    }
    // Gap in the middle: dense newest segment, teleport, dense older
    // segment. Requested tick in the older segment falls back to the
    // oldest record of the newest segment (age 1), never empty.
    {
        Fixture f(0.f, 5);
        f.set(0, 504.f, 100);
        f.set(1, 500.f, 99);
        f.set(2, 100.f, 90);
        f.set(3, 96.f, 89);
        f.set(4, 92.f, 88);
        // cached origin far from newest too, so first step uses the
        // newest-record fallback above; then dense to age 1.
        const auto choice = choose_target_record(f.history, 88, kInterval);
        assert(choice.record != nullptr);
        assert(choice.ordinal == 1);
    }
    // Empty history stays empty.
    {
        Fixture f(0.f, 0);
        const auto choice = choose_target_record(f.history, 100, kInterval);
        assert(choice.record == nullptr);
    }
    std::cout << "record_choice_gap_fix130: all checks passed\n";
    return 0;
}
