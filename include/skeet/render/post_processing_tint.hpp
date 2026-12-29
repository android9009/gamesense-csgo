#pragma once
#include <d3d9.h>
#include <cstdint>

namespace skeet::ui {

// Copies the current presented surface and draws it back with an RGB
// multiplication. This is a full-screen post-process, not a world-material
// ColorModulate and not the boolean Removals/post-processing switch.
class PostProcessingTint {
public:
    PostProcessingTint() noexcept = default;
    ~PostProcessingTint();
    PostProcessingTint(const PostProcessingTint&) = delete;
    PostProcessingTint& operator=(const PostProcessingTint&) = delete;

    // Apply one tint to the current render target. White is a no-op. The
    // configured color uses the same packed byte order as ColorConfig; its
    // alpha channel is deliberately ignored for this RGB-only effect.
    bool apply(IDirect3DDevice9* device, std::uint32_t color) noexcept;
    void reset() noexcept;

private:
    IDirect3DDevice9* owner_ = nullptr;
    IDirect3DTexture9* scene_ = nullptr;
    IDirect3DSurface9* surface_ = nullptr;
    unsigned width_ = 0, height_ = 0;
    D3DFORMAT format_ = D3DFMT_UNKNOWN;
    bool failure_reported_ = false;
};

} // namespace skeet::ui
