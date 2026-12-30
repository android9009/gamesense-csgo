#pragma once
#include "frame.hpp"
#include "skeet/hud/composite_runtime.hpp"
#include <array>
#include <chrono>
#include <cstddef>
#include <vector>

namespace skeet::esp {
// Constructor43482632 registers its secondary interface at owner+8 through
//433D20B5, then installs vtable43471E04 (slot0 =43408EC9). This concrete
// endpoint joins that same borrowed HUD registry to the full ESP body.
// Construct at the owner's registration point; owner/context outlive callbacks.
class EspFrameHandler final : public hud::HudFrameCallback {
public:
    EspFrameHandler(engine::OwnerRegistryBinding registry, EspFrameOwner& owner,
                    const EspFrameContext& context);

private:
#if defined(_M_IX86) || defined(__i386__)
    static void __fastcall draw(void*, ui::RenderQueue*, void*, std::int32_t*);
#else
    static void draw(void*, ui::RenderQueue*, void*, std::int32_t*);
#endif
    inline static constexpr hud::HudFrameEntry entries_[1]{draw};
    EspFrameOwner& owner_;
    const EspFrameContext& context_;
    // ESP rebuilds are capped at 75 Hz; EndScene redraws the last published
    // frame in between. Skipped frames' deltas accumulate into pending_ and
    // are paid back on the next rebuild (see EspFrameTiming).
    std::chrono::steady_clock::time_point last_build_{};
    EspFrameTiming pending_{};
    // Command bytes emitted by the last ESP rebuild, replayed into the
    // queue on frames where the 75 Hz cap skips the rebuild. The queue
    // header stores absolute end offsets, so replay re-bases them by the
    // captured start delta. Queue scalar state is snapshotted alongside to
    // reproduce the build's side effects on later handlers.
    struct QueueState {
        float alpha = 1.0f, depth = 0.5f;
        bool desaturate = false, bounds_reset = false;
        std::array<std::int32_t, 4> bounds{};
    };
    std::vector<std::byte> segment_{};
    std::size_t segment_start_ = 0;
    bool has_segment_ = false;
    QueueState segment_state_{};
};
} // namespace skeet::esp
