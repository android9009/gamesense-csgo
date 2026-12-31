// Host checks for the resolver jitter / body-yaw / pitch changes (fix99).
// Deterministic synthetic record rings; no game, no engine, no network.
//
// Build and run:
//   g++ -std=c++20 -O2 -Iinclude tools/tests/resolver_jitter_pitch.cpp src/resolver_runtime/view_jitter.cpp src/lagcomp/interpolation.cpp -o /tmp/resolver_jitter_pitch
//   /tmp/resolver_jitter_pitch
#include "skeet/resolver_runtime/view_jitter.hpp"
#include "skeet/rage/scan_hypotheses.hpp"
#include "skeet/lagcomp/interpolation.hpp"
#include "skeet/animation/record_pose_scope.hpp"
#include "skeet/animation/bones.hpp"
#include <array>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

// Linker-only stubs: interpolation.cpp pulls in these two helpers for its
// matrix branches; the checks here never exercise them.
namespace skeet::lagcomp {
std::int32_t time_to_tick(float, float) noexcept { return 0; }
} // namespace skeet::lagcomp
namespace skeet::animation {
Matrix3x4 bone_local_matrix(const RageVector&, const BoneQuaternion&) noexcept { return {}; }
} // namespace skeet::animation

namespace {
using skeet::lagcomp::LagRecord;
using skeet::lagcomp::RecordRing;
using namespace skeet::resolver_runtime;

struct RingBuilder {
    std::array<LagRecord, 32> storage{};
    RecordRing ring{};
    RingBuilder() {
        for (std::uint32_t i = 0; i != storage.size(); ++i)
            ring.records[i] = &storage[i];
    }
    // age 0 = newest. eye = yaw взгляда, body = yaw тела (animation_yaw).
    void push(std::int32_t tick, float eye, float body, std::uint32_t flags = 0) {
        auto& record = storage[ring.count];
        std::memset(&record, 0, sizeof record);
        record.header.simulation_tick = tick;
        record.header.receive_tick = tick;
        record.header.player_history_1ac = std::bit_cast<std::uint32_t>(eye);
        record.header.animation_yaw = body;
        record.header.eye_pitch = 0.0f;
        record.header.origin = {0.0f, 0.0f, 0.0f};
        record.header.flags = flags;
        ring.records[ring.count] = &record;
        ++ring.count;
    }
};

void test_steady() {
    RingBuilder builder;
    for (int i = 0; i != 8; ++i)
        builder.push(100 - i, 30.0f, 30.0f);
    const auto jitter = detect_view_jitter(builder.ring);
    assert(!jitter.jittering);
    assert(!jitter.body_jitters);
    assert(!jitter.exact_only());
    assert(jitter.side == 0 && jitter.body_side == 0);
}

void test_body_yaw_jitter() {
    // jitter body yaw: тело чередуется между -58 и +58, взгляд стоит.
    RingBuilder builder;
    for (int i = 0; i != 8; ++i) {
        const float body = i % 2 == 0 ? 30.0f - 58.0f : 30.0f + 58.0f;
        builder.push(100 - i, 30.0f, body);
    }
    const auto jitter = detect_view_jitter(builder.ring);
    assert(jitter.body_jitters);
    assert(!jitter.jittering);
    assert(jitter.exact_only());
    // Новейшая запись (age 0): i = 0 -> тело -58 -> вправо.
    assert(jitter.body_side == -1);
    assert(body_attempt_from_animation(30.0f - 58.0f, 30.0f) == 1);
    assert(body_attempt_from_animation(30.0f + 58.0f, 30.0f) == 2);
    // Мёртвая зона: обычный доворот анимации стороной не считается.
    assert(body_attempt_from_animation(30.0f + 4.0f, 30.0f) == 0);
    assert(body_attempt_from_animation(std::numeric_limits<float>::quiet_NaN(), 30.0f) == 0);
}

void test_view_yaw_jitter() {
    // yaw jitter: взгляд чередуется ±40, тело стоит.
    RingBuilder builder;
    for (int i = 0; i != 8; ++i)
        builder.push(100 - i, i % 2 == 0 ? 30.0f - 40.0f : 30.0f + 40.0f, 30.0f);
    const auto jitter = detect_view_jitter(builder.ring);
    assert(jitter.jittering);
    assert(!jitter.body_jitters);
    assert(jitter.exact_only());
    assert(jitter.jumps >= 6);
    assert(std::fabs(jitter.amplitude - 80.0f) < 1.0f);
    // Последний скачок (age 1 -> age 0): с +40 на -40 -> вправо.
    assert(jitter.side == -1);
    // Взгляд вправо -> тело влево (попытка 2).
    assert(jitter_body_attempt(jitter.side) == 2);
    assert(jitter_body_attempt(1) == 1);
    assert(jitter_body_attempt(0) == 0);
}

void test_single_turn_is_not_jitter() {
    RingBuilder builder;
    for (int i = 0; i != 8; ++i)
        builder.push(100 - i, i == 3 ? 120.0f : 30.0f, 30.0f);
    const auto jitter = detect_view_jitter(builder.ring);
    // Два скачка (туда-обратно) - это флик прицела, а не дрожание.
    assert(!jitter.jittering);
    assert(!jitter.body_jitters);
    assert(jitter.jumps == 2);
}

void test_jitter_fades() {
    RingBuilder builder;
    // Новые записи (age 0..9) - тишина; под ними (age 10..17) - чередование.
    for (int i = 0; i != 10; ++i)
        builder.push(100 - i, 30.0f, 30.0f);
    for (int i = 0; i != 8; ++i)
        builder.push(90 - i, i % 2 == 0 ? -10.0f : 70.0f, 30.0f);
    const auto jitter = detect_view_jitter(builder.ring, 18);
    // 9 тиков тишины подряд гасят дрожание.
    assert(!jitter.jittering);
    assert(!jitter.exact_only());
}

void test_discontinuity_stops() {
    RingBuilder builder;
    for (int i = 0; i != 8; ++i)
        builder.push(100 - i, i % 2 == 0 ? -10.0f : 70.0f, 30.0f);
    builder.storage[4].header.flags |= 0x200u;
    const auto jitter = detect_view_jitter(builder.ring);
    // Разрыв в середине: чередование до него не должно считаться.
    assert(!jitter.jittering);
    assert(!jitter.body_jitters);
}

void test_interpolation_refused_for_jitter() {
    using namespace skeet::lagcomp;
    const HistoryTickWindow window{90, 99, 90};
    RingBuilder builder;
    // Взгляд стоит, тело стоит: интерполяция разрешена.
    builder.push(100, 30.0f, 30.0f);
    builder.push(98, 30.0f, 30.0f);
    const auto* source = history_interpolation_source(builder.ring, 0, builder.ring.at(0), 100, 0,
                                                      window);
    assert(source != nullptr);

    // jitter body yaw: тело чередуется -58/+58 -> только точная запись.
    RingBuilder jittered;
    for (int i = 0; i != 6; ++i)
        jittered.push(100 - i, 30.0f, i % 2 == 0 ? -28.0f : 88.0f);
    assert(detect_view_jitter(jittered.ring).body_jitters);
    assert(history_interpolation_source(jittered.ring, 0, jittered.ring.at(0), 100, 0, window) ==
           nullptr);
}

void test_lower_body_side() {
    // Стоит, смотрит в пол, LBY отвернут влево от взгляда -> тело вправо.
    assert(lower_body_side(-89.0f, 90.0f, 30.0f, 0.0f) == -1);
    assert(lower_body_side(-89.0f, -30.0f, 30.0f, 0.0f) == 1);
    assert(lower_body_attempt(lower_body_side(-89.0f, 90.0f, 30.0f, 0.0f)) == 1);
    assert(lower_body_attempt(lower_body_side(-89.0f, -30.0f, 30.0f, 0.0f)) == 2);
    // Смотрит прямо -> сигнала нет.
    assert(lower_body_side(0.0f, 90.0f, 30.0f, 0.0f) == 0);
    // Идёт -> LBY ничего не говорит.
    assert(lower_body_side(-89.0f, 90.0f, 30.0f, 250.0f) == 0);
    // Малый сдвиг LBY -> сигнала нет.
    assert(lower_body_side(-89.0f, 50.0f, 30.0f, 0.0f) == 0);
    assert(lower_body_attempt(0) == 0);
    assert(lower_body_attempt(1) == 2);
    assert(lower_body_attempt(-1) == 1);
}

void test_scan_offsets() {
    using namespace skeet::rage;
    // fix99: максимальный угол резолвера - 58, а не 60.
    assert(scan_hypothesis_offsets[0] == -58.0f);
    assert(scan_hypothesis_offsets[1] == 0.0f);
    assert(scan_hypothesis_offsets[2] == 58.0f);
}

void test_record_pitch() {
    using namespace skeet::animation;
    LagRecord record{};
    record.header.eye_pitch = -89.0f;
    assert(captured_record_pitch(record) == -89.0f);
    record.header.eye_pitch = std::numeric_limits<float>::quiet_NaN();
    assert(captured_record_pitch(record) == 0.0f);
}
} // namespace

int main() {
    test_steady();
    test_body_yaw_jitter();
    test_view_yaw_jitter();
    test_single_turn_is_not_jitter();
    test_jitter_fades();
    test_discontinuity_stops();
    test_interpolation_refused_for_jitter();
    test_lower_body_side();
    test_scan_offsets();
    test_record_pitch();
    std::printf("resolver jitter / pitch: all checks passed\n");
    return 0;
}