#include "skeet/esp/frame_handler.hpp"

namespace skeet::esp {
EspFrameHandler::EspFrameHandler(engine::OwnerRegistryBinding registry, EspFrameOwner& owner,
                                 const EspFrameContext& context)
    : owner_(owner), context_(context) {
    // Native registration precedes installation of this interface's vtable.
    hud::register_hud_frame(registry, this);
    vtable = entries_;
}

#if defined(_M_IX86) || defined(__i386__)
void __fastcall EspFrameHandler::draw(void* object, ui::RenderQueue* queue, void*,
                                      std::int32_t* cursor) {
#else
void EspFrameHandler::draw(void* object, ui::RenderQueue* queue, void*, std::int32_t* cursor) {
#endif
    auto& handler = *static_cast<EspFrameHandler*>(static_cast<hud::HudFrameCallback*>(object));
    // ESP rebuilds at most 75 times per second; between rebuilds the backend
    // redraws the last published frame, so high-refresh engines stop paying
    // a full ESP rebuild per rendered frame. Skipped deltas accumulate and
    // are paid back on the next rebuild to keep fades/timers real-time.
    constexpr auto rebuild_interval = std::chrono::duration<double>(1.0 / 75.0);
    const auto now = std::chrono::steady_clock::now();
    if (handler.last_build_.time_since_epoch() != std::chrono::steady_clock::duration{} &&
        now - handler.last_build_ < rebuild_interval) {
        handler.pending_.absolute_frame_time += handler.context_.players.absolute_frame_time();
        handler.pending_.frame_time += handler.context_.players.frame_time();
        return;
    }
    const EspFrameTiming accumulated = handler.pending_;
    handler.pending_ = {};
    handler.last_build_ = now;
    //43408EC9 resolves43359AFA itself; the dispatcher's local-player argument
    // is passed by the interface ABI but is not read by the native body.
    draw_esp_frame(*queue, handler.owner_, *cursor, handler.context_, accumulated);
}
} // namespace skeet::esp
