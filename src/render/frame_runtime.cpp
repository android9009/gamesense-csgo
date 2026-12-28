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
// Fallback presentation used only when the EndScene device hook could not
// be installed. The Steam bridge calls (slots 1/10/11/2) are NOT made: on
// the current gameoverlayrenderer build the first frame through them died
// inside this function (AV read [null+0x3C] at return-site RVA+0x21), while
// a no-op render survived thousands of overlay_stream calls. The backend
// draws directly into the game D3D9 device.
void FrameRuntime::render() {
    static std::atomic<unsigned> frame_count{0};
    const unsigned frame_index = frame_count.fetch_add(1, std::memory_order_relaxed);
    const bool trace = frame_index < 20;
    if (shutdown_) {
        if (trace)
            engine::debug_log_line("frame #%u: early return shutdown=%u bridge=%p", frame_index,
                                   shutdown_, bridge_ ? *bridge_ : nullptr);
        return;
    }
    if (trace)
        engine::debug_log_line("frame #%u: draw-only begin bridge=%p", frame_index,
                               bridge_ ? *bridge_ : nullptr);
    const bool drawn = renderer_.draw();
    if (trace)
        engine::debug_log_line("frame #%u: draw-only done drawn=%d", frame_index, drawn ? 1 : 0);
}
} // namespace skeet::ui
