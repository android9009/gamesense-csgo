#include "skeet/esp/packet_tracers.hpp"

namespace skeet::esp {
// fix53: bullet tracers moved to the Lua redux model (local eye->impact lines
// recorded by effects/bullet_impact_command_owner.cpp and painted by
// hud/bullet_tracers.cpp from the effects HUD entry). This packet endpoint
// now only feeds the dormant radar, which shared the same decoded packet.
void process_esp_packet(const void* packet, PacketTracerState&, SoundOverlay&,
                        const SoundOverlayContext& sound, const EffectsSettings&,
                        const PacketTracerBindings& bindings) {
    update_dormant_radar(packet, bindings.offsets.radar, sound);
}

PacketTracerHandler::PacketTracerHandler(engine::OwnerRegistryBinding registry,
                                         PacketTracerState& state, SoundOverlay& sounds,
                                         const SoundOverlayContext& sound,
                                         const EffectsSettings& settings,
                                         const PacketTracerBindings& bindings)
    : state_(state), sounds_(sounds), sound_context_(sound), settings_(settings),
      bindings_(bindings) {
    registry.append(static_cast<EspPacketEndpoint*>(this));
    vtable = entries_;
}
#if defined(_M_IX86) || defined(__i386__)
void __fastcall PacketTracerHandler::update(void* object, const void* packet) {
#else
void PacketTracerHandler::update(void* object, const void* packet) {
#endif
    auto& self = *static_cast<PacketTracerHandler*>(static_cast<EspPacketEndpoint*>(object));
    process_esp_packet(packet, self.state_, self.sounds_, self.sound_context_, self.settings_,
                       self.bindings_);
}

} // namespace skeet::esp
