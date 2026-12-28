#include "skeet/render/frame_runtime.hpp"
#include "skeet/engine/debug_log.hpp"
#include "skeet/engine/interface_call.hpp"
#include <atomic>

namespace skeet::ui {
// Presentation no longer calls the Steam overlay bridge object. On the
// current gameoverlayrenderer build the CD3D9Renderer slot indices used
// here (1/10/11/2) no longer match its vtable: the first frame through
// overlay_stream died in overlay code right after the hooked call
// (read from [null+0x3C] at return-site RVA+0x21), i.e. a bridge call
// poisoned the shared-stream state the overlay code reads next. The
// renderer backend draws directly into the game D3D9 device, so the
// bridge bracketing is not needed to present a frame; draw only.
void FrameRuntime::render() { // 43384182 (bridge calls removed, see above)
    static std::atomic<unsigned> frame_count{0};
    const unsigned frame_index = frame_count.fetch_add(1, std::memory_order_relaxed);
    const bool trace = frame_index < 20;
    if (shutdown_) {
        if (trace)
            engine::debug_log_line("frame #%u: early return shutdown=%u bridge_slot=%p bridge=%p",
                                   frame_index, shutdown_, static_cast<const void*>(bridge_),
                                   bridge_ ? *bridge_ : nullptr);
        return;
    }
    if (trace)
        engine::debug_log_line("frame #%u: draw-only begin bridge_slot=%p bridge=%p", frame_index,
                               static_cast<const void*>(bridge_), bridge_ ? *bridge_ : nullptr);
    const bool drawn = renderer_.draw();
    if (trace)
        engine::debug_log_line("frame #%u: draw-only done drawn=%d", frame_index, drawn ? 1 : 0);
}
} // namespace skeet::ui
