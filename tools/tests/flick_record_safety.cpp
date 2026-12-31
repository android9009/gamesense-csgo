// Host checks for the flick / fake-flick lag-record guards (fix98).
// Deterministic synthetic record rings; no game, no engine, no network.
//
// Build and run:
//   g++ -std=c++20 -O2 -Iinclude tools/tests/flick_record_safety.cpp src/rage/record_safety.cpp src/lagcomp/interpolation.cpp src/resolver_runtime/view_jitter.cpp -o /tmp/flick_record_safety
//   /tmp/flick_record_safety
#include "skeet/rage/record_safety.hpp"
#include "skeet/lagcomp/interpolation.hpp"
#include "skeet/animation/bones.hpp"
#include <array>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

// Linker-only stubs: interpolation.cpp pulls in these two helpers for its
// matrix branches; history_interpolation_source does not call them and these
// checks never exercise them.
namespace skeet::lagcomp {
std::int32_t time_to_tick(float, float) noexcept { return 0; }
} // namespace skeet::lagcomp
namespace skeet::animation {
Matrix3x4 bone_local_matrix(const RageVector&, const BoneQuaternion&) noexcept { return {}; }
} // namespace skeet::animation

namespace {
using skeet::lagcomp::LagRecord;
using skeet::lagcomp::RecordRing;
using skeet::rage::record_is_yaw_spike;
using skeet::rage::record_safety_penalty;
using skeet::rage::record_yaw_distance;

struct RingBuilder {
    std::array<LagRecord, 8> storage{};
    RecordRing ring{};
    RingBuilder() {
        for (std::uint32_t i = 0; i != storage.size(); ++i)
            ring.records[i] = &storage[i];
        ring.first = 0;
        ring.count = 0;
    }
    // Adds a record at the next age (0 = newest). `yaw` is the animation yaw.
    void push(std::int32_t tick, float yaw, float x = 0.0f, float pitch = 0.0f,
              std::uint32_t flags = 0) {
        auto& record = storage[ring.count];
        std::memset(&record, 0, sizeof record);
        record.header.simulation_tick = tick;
        record.header.receive_tick = tick;
        record.header.animation_yaw = yaw;
        record.header.eye_pitch = pitch;
        record.header.origin = {x, 0.0f, 0.0f};
        record.header.flags = flags;
        ring.records[ring.count] = &record;
        ++ring.count;
    }
};

void test_yaw_distance() {
    assert(record_yaw_distance(10.0f, 50.0f) == 40.0f);
    assert(record_yaw_distance(350.0f, 10.0f) == 20.0f);
    assert(record_yaw_distance(-170.0f, 170.0f) == 20.0f);
    assert(record_yaw_distance(std::numeric_limits<float>::quiet_NaN(), 0.0f) == 180.0f);
    assert(record_yaw_distance(0.0f, std::numeric_limits<float>::infinity()) == 180.0f);
}

void test_fake_flick_spike() {
    // Newest -> oldest: 0, 0, 90, 0, 0. Only the 90 degree tick is a spike.
    RingBuilder builder;
    for (int i = 0; i != 5; ++i) {
        const float yaw = i == 2 ? 90.0f : 0.0f;
        builder.push(100 - i, yaw);
    }
    const auto& ring = builder.ring;
    assert(!record_is_yaw_spike(ring, 0));
    assert(!record_is_yaw_spike(ring, 1));
    assert(record_is_yaw_spike(ring, 2));
    assert(!record_is_yaw_spike(ring, 3));
    assert(!record_is_yaw_spike(ring, 4));

    // The spike is the worst target; its stable neighbours stay cheap.
    const float spike = record_safety_penalty(ring, 2);
    const float stable = record_safety_penalty(ring, 1);
    const float stable_old = record_safety_penalty(ring, 3);
    assert(spike > stable + 50.0f);
    assert(spike > stable_old + 50.0f);
    // Neighbours of the spike keep the plain age term (1.2 ticks * 0.6) and
    // are not charged for the spike's yaw.
    assert(std::fabs((stable_old - stable) - 1.2f) < 0.01f);
}

void test_sustained_defensive_flip() {
    // Newest -> oldest: 60, 60, 60, 0, 0. A side switch, not a fake flick.
    RingBuilder builder;
    for (int i = 0; i != 5; ++i) {
        const float yaw = i < 3 ? 60.0f : 0.0f;
        builder.push(100 - i, yaw);
    }
    const auto& ring = builder.ring;
    for (std::uint32_t age = 0; age != ring.count; ++age)
        assert(!record_is_yaw_spike(ring, age));
    // The two boundary records are still the least stable ones.
    const float boundary = record_safety_penalty(ring, 2);
    const float settled = record_safety_penalty(ring, 0);
    assert(boundary > settled);
}

void test_two_tick_flick_is_not_a_spike() {
    // Newest -> oldest: 0, 90, 45, 0, 0.
    RingBuilder builder;
    const float yaws[] = {0.0f, 90.0f, 45.0f, 0.0f, 0.0f};
    for (int i = 0; i != 5; ++i)
        builder.push(100 - i, yaws[i]);
    for (std::uint32_t age = 0; age != builder.ring.count; ++age)
        assert(!record_is_yaw_spike(builder.ring, age));
}

void test_origin_break_is_not_a_spike() {
    // Same fake-flick shape, but the spike sits past a 64 unit origin break
    // (choke flush / teleport): the segments must not be compared.
    RingBuilder builder;
    for (int i = 0; i != 5; ++i) {
        const float yaw = i == 2 ? 90.0f : 0.0f;
        const float x = i == 2 ? 100.0f : 0.0f;
        builder.push(100 - i, yaw, x);
    }
    const auto& ring = builder.ring;
    assert(!record_is_yaw_spike(ring, 2));
    // The record across the break does not charge its neighbours with the
    // other segment's yaw.
    const float penalty = record_safety_penalty(ring, 1);
    const float baseline = record_safety_penalty(ring, 0);
    assert(std::fabs(penalty - baseline) < 5.0f);
}

void test_pitch_flip_charged() {
    RingBuilder stable;
    for (int i = 0; i != 5; ++i)
        stable.push(100 - i, 0.0f, 0.0f, 0.0f);
    RingBuilder flipped;
    for (int i = 0; i != 5; ++i)
        flipped.push(100 - i, 0.0f, 0.0f, i == 2 ? -89.0f : 89.0f);
    const float flip_penalty = record_safety_penalty(flipped.ring, 2);
    const float normal_penalty = record_safety_penalty(stable.ring, 2);
    assert(flip_penalty > normal_penalty + 20.0f);
}

void test_discontinuity_penalty() {
    RingBuilder shifted;
    for (int i = 0; i != 5; ++i)
        shifted.push(100 - i, 0.0f);
    shifted.storage[1].header.flags |= 0x200U;
    const float flagged = record_safety_penalty(shifted.ring, 1);
    const float plain = record_safety_penalty(shifted.ring, 0) + 0.6f;
    assert(std::fabs((flagged - plain) - 30.0f) < 0.01f);
}

void test_invalid_record() {
    RingBuilder builder;
    for (int i = 0; i != 5; ++i)
        builder.push(100 - i, 0.0f);
    builder.storage[1].header.velocity[0] = std::numeric_limits<float>::quiet_NaN();
    const float penalty = record_safety_penalty(builder.ring, 1);
    assert(penalty >= 1.0e6f);
    assert(record_safety_penalty(builder.ring, 99) == std::numeric_limits<float>::max());
}

void test_interpolation_guard() {
    using namespace skeet::lagcomp;
    // The corrected lag tick (window.last) sits between the two records.
    const HistoryTickWindow window{90, 99, 90};
    RingBuilder builder;
    builder.push(100, 0.0f);
    builder.push(98, 0.0f);
    const auto& ring = builder.ring;
    const auto* source =
        history_interpolation_source(ring, 0, ring.at(0), 100, 0, window);
    assert(source != nullptr);
    assert(source == &ring.at(1));

    // Defensive flip / fake flick between the two records: refuse the blend.
    builder.storage[1].header.animation_yaw = 60.0f;
    source = history_interpolation_source(ring, 0, ring.at(0), 100, 0, window);
    assert(source == nullptr);

    // Ordinary turn below the threshold still interpolates.
    builder.storage[1].header.animation_yaw = 10.0f;
    source = history_interpolation_source(ring, 0, ring.at(0), 100, 0, window);
    assert(source != nullptr);

    // Flipped resolver alternatives refuse interpolation even when the
    // animation yaw is stable (defensive real-yaw side switch).
    builder.storage[0].header.flags |= 0x80U;
    builder.storage[1].header.flags |= 0x80U;
    for (unsigned variant = 0; variant != 3; ++variant) {
        builder.storage[0].alternatives[variant].state[0] =
            std::bit_cast<std::uint32_t>(0.0f);
        builder.storage[1].alternatives[variant].state[0] =
            std::bit_cast<std::uint32_t>(0.0f);
    }
    assert(history_interpolation_source(ring, 0, ring.at(0), 100, 0, window) != nullptr);
    builder.storage[1].alternatives[1].state[0] = std::bit_cast<std::uint32_t>(60.0f);
    assert(history_interpolation_source(ring, 0, ring.at(0), 100, 0, window) == nullptr);
}
} // namespace

int main() {
    test_yaw_distance();
    test_fake_flick_spike();
    test_sustained_defensive_flip();
    test_two_tick_flick_is_not_a_spike();
    test_origin_break_is_not_a_spike();
    test_pitch_flip_charged();
    test_discontinuity_penalty();
    test_invalid_record();
    test_interpolation_guard();
    std::printf("flick record safety: all checks passed\n");
    return 0;
}