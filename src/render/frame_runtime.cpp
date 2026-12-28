#include "skeet/render/frame_runtime.hpp"
#include "skeet/render/device_frame_hook.hpp"
#include "skeet/engine/debug_log.hpp"
#include "skeet/engine/interface_call.hpp"
#include <atomic>

namespace skeet::ui {
bool FrameRuntime::device_present_installed() const noexcept {
    return device_hook_ && device_hook_->installed();
}
bool FrameRuntime::ensure_device_hook() noexcept {
    return device_hook_ && device_hook_->ensure_current();
}
void FrameRuntime::render() { // 43384182..433841C8
    static std::atomic<unsigned> frame_count{0};
    const unsigned frame_index = frame_count.fetch_add(1, std::memory_order_relaxed);
    const bool trace = frame_index < 20;
    if (shutdown_ || !bridge_ || !*bridge_) {
        if (trace)
            engine::debug_log_line("frame #%u: early return shutdown=%u bridge=%p", frame_index,
                                   shutdown_, static_cast<const void*>(bridge_));
        return;
    }
    auto* object = *bridge_;
    if (trace)
        engine::debug_log_line("frame #%u: bridge_slot=%p object=%p", frame_index,
                               static_cast<const void*>(bridge_), object);
    if (trace)
        engine::debug_log_line("frame #%u: object_vtable=%p", frame_index,
                               *static_cast<void***>(object));
    if (trace)
        engine::debug_log_line("frame #%u: invoke slot1", frame_index);
    engine::invoke<void>(object, 1);
    if (trace)
        engine::debug_log_line("frame #%u: invoke slot10", frame_index);
    engine::invoke<void>(object, 10);
    if (!shutdown_) {
        if (trace)
            engine::debug_log_line("frame #%u: renderer draw", frame_index);
        renderer_.draw();
    }
    if (trace)
        engine::debug_log_line("frame #%u: invoke slot11", frame_index);
    engine::invoke<void>(object, 11);
    if (trace)
        engine::debug_log_line("frame #%u: invoke slot2", frame_index);
    engine::invoke<void>(object, 2);
    if (trace)
        engine::debug_log_line("frame #%u: done", frame_index);
}
} // namespace skeet::ui
