#include "skeet/render/frame_runtime.hpp"
#include "skeet/engine/debug_log.hpp"
#include "skeet/engine/interface_call.hpp"
#include <atomic>

namespace skeet::ui {
// DIAGNOSTIC BUILD (noop-render-diag2): render() intentionally does nothing
// but log. The previous builds died on the first overlay_stream call inside
// frame_.render() (AV read [null+0x3C] in GameOverlayRenderer at
// return-site RVA+0x21), both with Steam bridge calls (slots 1/10/11/2) and
// -- as far as logs could prove -- with draw-only. This build separates the
// variables: if the game survives with a no-op render, the poison is inside
// render()'s contents (bridge and/or draw in the overlay callback context);
// if it still dies at the same RVA, the poison is the hook's original-slot
// call itself. The worker writes "build: noop-render-diag2" as the first
// debug-log line so the running binary is never in doubt.
void FrameRuntime::render() {
    static std::atomic<unsigned> frame_count{0};
    const unsigned frame_index = frame_count.fetch_add(1, std::memory_order_relaxed);
    if (frame_index < 20)
        engine::debug_log_line("frame #%u: noop render shutdown=%u bridge=%p", frame_index,
                               shutdown_, bridge_ ? *bridge_ : nullptr);
}
} // namespace skeet::ui
