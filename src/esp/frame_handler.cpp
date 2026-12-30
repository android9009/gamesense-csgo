#include "skeet/esp/frame_handler.hpp"
#include <cstdint>
#include <cstring>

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
        // Replay the last rebuild's commands so ESP is drawn on every frame
        // and only rebuilt at 75 Hz (skipping the segment entirely strobed).
        if (handler.has_segment_ && queue->commands.size() + handler.segment_.size() <= 0x07ffffffu) {
            const auto target = queue->commands.size();
            const auto delta = static_cast<std::int64_t>(target) -
                               static_cast<std::int64_t>(handler.segment_start_);
            queue->commands.resize(target + handler.segment_.size());
            auto* base = queue->commands.data() + target;
            std::memcpy(base, handler.segment_.data(), handler.segment_.size());
            std::size_t relative = 0;
            while (relative + 4 <= handler.segment_.size()) {
                std::uint32_t header;
                std::memcpy(&header, base + relative, sizeof(header));
                const auto old_end = header & 0x07ffffffu;
                const auto relative_end = static_cast<std::size_t>(old_end) - handler.segment_start_;
                if (relative_end <= relative || relative_end > handler.segment_.size())
                    break;
                header = (header & ~0x07ffffffu) |
                         static_cast<std::uint32_t>(static_cast<std::int64_t>(old_end) + delta);
                std::memcpy(base + relative, &header, sizeof(header));
                relative = relative_end;
            }
            queue->alpha = handler.segment_state_.alpha;
            queue->depth = handler.segment_state_.depth;
            queue->desaturate = handler.segment_state_.desaturate;
            queue->bounds_reset = handler.segment_state_.bounds_reset;
            queue->bounds = handler.segment_state_.bounds;
        }
        return;
    }
    const EspFrameTiming accumulated = handler.pending_;
    handler.pending_ = {};
    handler.last_build_ = now;
    //43408EC9 resolves43359AFA itself; the dispatcher's local-player argument
    // is passed by the interface ABI but is not read by the native body.
    const auto segment_start = queue->commands.size();
    draw_esp_frame(*queue, handler.owner_, *cursor, handler.context_, accumulated);
    const auto segment_finish = queue->commands.size();
    handler.segment_.assign(queue->commands.begin() + static_cast<std::ptrdiff_t>(segment_start),
                            queue->commands.begin() + static_cast<std::ptrdiff_t>(segment_finish));
    handler.segment_start_ = segment_start;
    handler.has_segment_ = segment_finish > segment_start;
    handler.segment_state_ = {queue->alpha, queue->depth, queue->desaturate, queue->bounds_reset,
                              queue->bounds};
}
} // namespace skeet::esp
