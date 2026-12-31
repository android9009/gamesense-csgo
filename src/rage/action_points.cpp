#include "action_detail.hpp"
#include "skeet/rage_safe_points.hpp"
#include "../rage_point_math.hpp"
#include <algorithm>
#include <bit>

namespace skeet::rage::action_detail {
namespace {
// fix95: see scanning.cpp - slider multipoint is the maximum, clamped
// toward centers while the resolver pose is unresolved.
bool record_pose_resolved(const lagcomp::LagRecord& record) noexcept {
    const auto spread = [](const Matrix3x4& x, const Matrix3x4& y) noexcept {
        const float dx = x.rows[0][3] - y.rows[0][3];
        const float dy = x.rows[1][3] - y.rows[1][3];
        const float dz = x.rows[2][3] - y.rows[2][3];
        return (dx * dx + dy * dy) + dz * dz;
    };
    for (const auto hitbox : {0, 2}) {
        const auto& a = record.alternatives[0].matrices[hitbox];
        const auto& b = record.alternatives[1].matrices[hitbox];
        const auto& c = record.alternatives[2].matrices[hitbox];
        if (spread(a, b) > 1.0f || spread(a, c) > 1.0f || spread(b, c) > 1.0f)
            return false;
    }
    return true;
}
} // namespace
std::vector<Point> points(const client::CommandFrame& frame,
                          const AcquisitionTargetSettings& policy, const lagcomp::LagRecord& record,
                          const scan_detail::Model& model, const scan_detail::Geometry& geometry,
                          std::uint32_t index, bool safe, bool regular,
                          const ActionStateBindings& bindings) {
    const float slider_scale = std::bit_cast<float>(policy.words[3]);
    const float point_scale =
        record_pose_resolved(record) ? slider_scale : std::min(slider_scale, 0.55f);
    const RagePointGeneration generation{frame.origin_dc,
                                         0xFFFFFFFFU,
                                         policy.words[4],
                                         point_scale,
                                         std::bit_cast<float>(frame.field_160),
                                         bindings.preamble.weapon_settings.minimum_hit_chance.value,
                                         (bindings.state.flags & 4U) != 0};
    std::vector<Point> result;
    if (safe) {
        const auto center = rage_point_detail::midpoint(geometry.primary[index].capsule);
        std::array<Matrix3x4, 3> matrices;
        for (std::size_t i = 0; i != 3; ++i)
            matrices[i] = record.alternatives[i].matrices[index];
        std::vector<RageAimPoint> descriptors;
        if (index == 0) {
            const RageHeadOcclusion occlusion{model.hitboxes[6],
                                              {record.alternatives[0].matrices[6],
                                               record.alternatives[1].matrices[6],
                                               record.alternatives[2].matrices[6]}};
            descriptors = generate_rage_head_safe_points(generation, center, record.header.origin,
                                                         model.hitboxes[0], matrices, &occlusion,
                                                         bindings.scan.trigonometry);
        } else {
            descriptors = generate_rage_body_safe_points(generation, center, record.header.origin,
                                                         index, model.hitboxes[index], matrices);
        }
        for (const auto& point : descriptors)
            result.push_back({point.position, point.flags, 2});
    }
    if (regular) {
        const auto descriptors = generate_rage_regular_hitbox_points(
            generation, index, model.hitboxes, geometry.primary);
        for (const auto& point : descriptors)
            result.push_back({point.position, point.flags, 1});
    }
    return result;
}
} // namespace skeet::rage::action_detail
