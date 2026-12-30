#include "skeet/events/server_impacts.hpp"
#include "skeet/engine/interface_call.hpp"
#include "skeet/hud/bullet_tracers.hpp"
#include <array>
#include <immintrin.h>

namespace skeet::events {
void process_server_impact(ServerImpactRuntime& runtime, GameEventReader& event,
                           EventPlayerIndices& players) {
    const bool impacts_on = runtime.settings.bullet_impacts.value != 0;
    const bool tracers_on = runtime.settings.bullet_tracers.value != 0;
    if ((!impacts_on && !tracers_on) || runtime.bindings.suspended)
        return;
    FieldValue user, coordinate;
    if (event.read(0x8361150E, FieldType::integer, user))
        return;
    std::array<float, 3> position;
    constexpr std::array<std::uint32_t, 3> fields{0x6FC60D76, 0x6EC61305, 0x6DC60E5C};
    for (std::size_t axis = 0; axis != position.size(); ++axis) {
        coordinate = FieldValue{};
        if (event.read(fields[axis], FieldType::floating, coordinate))
            return;
        position[axis] = coordinate.floating;
    }
    const auto index = players.player_for_user_id(user.integer);
    if (index != players.local_player_index())
        return;
    // fix63: bullet tracers are recorded in the effects command phase from
    // the ballistic trace (effects/bullet_impact_command_owner.cpp); this
    // server-event path only draws the native impact box below. Recording
    // here too would double every line whenever the event does arrive.
    static_cast<void>(tracers_on);
    if (!impacts_on)
        return;
    const std::array<float, 3> minimum{-1.0f, -1.0f, -1.0f};
    const std::array<float, 3> maximum{1.0f, 1.0f, 1.0f}, rotation{};
    // NativeCVTDQ2PS follows MXCSR rather than a host scalar conversion.
    const auto duration =
        _mm_cvtss_f32(_mm_cvtepi32_ps(_mm_cvtsi32_si128(runtime.settings.impact_duration.value)));
    engine::invoke<void>(runtime.bindings.debug_overlay, 1, &position, &minimum, &maximum,
                         &rotation, std::int32_t(0), std::int32_t(0), std::int32_t(255),
                         std::int32_t(127), duration);
}
} // namespace skeet::events
