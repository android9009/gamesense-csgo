#include "skeet/render/post_processing_tint.hpp"
#include "skeet/engine/debug_log.hpp"

namespace skeet::ui {
namespace {

// ColorConfig stores R in the low byte (rgb_to_hsv and WorldRuntime use the
// same convention), whereas D3DCOLOR stores R in bits 16..23. Convert the
// channels instead of accidentally tinting red and blue in opposite directions.
std::uint32_t native_tint(std::uint32_t color) noexcept {
    return 0xff000000U | (color & 0x0000ff00U) | ((color & 0x000000ffU) << 16) |
           ((color & 0x00ff0000U) >> 16);
}

struct TintVertex {
    float x, y, z, rhw;
    D3DCOLOR color;
    float u, v;
};

} // namespace

PostProcessingTint::~PostProcessingTint() {
    reset();
}

void PostProcessingTint::reset() noexcept {
    if (surface_) {
        surface_->Release();
        surface_ = nullptr;
    }
    if (scene_) {
        scene_->Release();
        scene_ = nullptr;
    }
    owner_ = nullptr;
    width_ = height_ = 0;
    format_ = D3DFMT_UNKNOWN;
    failure_reported_ = false;
}

bool PostProcessingTint::apply(IDirect3DDevice9* device, std::uint32_t color) noexcept {
    if (!device)
        return false;
    const auto tint = native_tint(color);
    if ((tint & 0x00ffffffU) == 0x00ffffffU)
        return true; // White multiplication preserves the original frame.

    auto fail = [&](const char* operation, HRESULT result) {
        if (!failure_reported_) {
            engine::debug_log_line("post-processing tint: %s failed hr=0x%08lX", operation,
                                   static_cast<unsigned long>(result));
            failure_reported_ = true;
        }
        return false;
    };

    IDirect3DSurface9* target = nullptr;
    HRESULT result = device->GetRenderTarget(0, &target);
    if (FAILED(result) || !target)
        return fail("GetRenderTarget", result);
    D3DSURFACE_DESC description{};
    result = target->GetDesc(&description);
    if (FAILED(result) || !description.Width || !description.Height) {
        target->Release();
        return fail("GetDesc", result);
    }

    if (owner_ != device || width_ != description.Width || height_ != description.Height ||
        format_ != description.Format)
        reset();
    if (!scene_ || !surface_) {
        owner_ = device;
        width_ = description.Width;
        height_ = description.Height;
        format_ = description.Format;
        // A render-target usage makes the surface a valid StretchRect
        // destination on implementations that reject plain offscreen surfaces.
        result = device->CreateTexture(width_, height_, 1, D3DUSAGE_RENDERTARGET, format_,
                                       D3DPOOL_DEFAULT, &scene_, nullptr);
        if (FAILED(result)) {
            if (scene_) {
                scene_->Release();
                scene_ = nullptr;
            }
            result = device->CreateTexture(width_, height_, 1, 0, format_, D3DPOOL_DEFAULT,
                                           &scene_, nullptr);
        }
        if (SUCCEEDED(result) && scene_)
            result = scene_->GetSurfaceLevel(0, &surface_);
        if (FAILED(result) || !scene_ || !surface_) {
            target->Release();
            reset();
            return fail("CreateTexture", result);
        }
    }

    IDirect3DStateBlock9* state = nullptr;
    result = device->CreateStateBlock(D3DSBT_ALL, &state);
    if (FAILED(result) || !state) {
        target->Release();
        return fail("CreateStateBlock", result);
    }
    result = state->Capture();
    if (FAILED(result)) {
        state->Release();
        target->Release();
        return fail("Capture", result);
    }

    // Do not sample the render target while it is also the draw target. The
    // copy is the post-processing input; the state block restores all device
    // state changed by the subsequent full-screen quad.
    result = device->StretchRect(target, nullptr, surface_, nullptr, D3DTEXF_NONE);
    if (FAILED(result)) {
        state->Apply();
        state->Release();
        target->Release();
        return fail("StretchRect", result);
    }
    target->Release();

    const D3DVIEWPORT9 viewport{0, 0, width_, height_, 0.0f, 1.0f};
    device->SetViewport(&viewport);
    device->SetVertexShader(nullptr);
    device->SetPixelShader(nullptr);
    device->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
    device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    device->SetRenderState(D3DRS_LIGHTING, FALSE);
    device->SetRenderState(D3DRS_FOGENABLE, FALSE);
    device->SetRenderState(D3DRS_SPECULARENABLE, FALSE);
    device->SetRenderState(D3DRS_DITHERENABLE, FALSE);
    device->SetRenderState(D3DRS_COLORVERTEX, TRUE);
    device->SetRenderState(D3DRS_COLORWRITEENABLE, 0x0f);
    device->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);

    device->SetTexture(0, scene_);
    device->SetTexture(1, nullptr);
    device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    device->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    device->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);

    const float right = static_cast<float>(width_) - 0.5f;
    const float bottom = static_cast<float>(height_) - 0.5f;
    const TintVertex vertices[] = {
        {-0.5f, -0.5f, 0.0f, 1.0f, tint, 0.0f, 0.0f},
        {right, -0.5f, 0.0f, 1.0f, tint, 1.0f, 0.0f},
        {-0.5f, bottom, 0.0f, 1.0f, tint, 0.0f, 1.0f},
        {right, bottom, 0.0f, 1.0f, tint, 1.0f, 1.0f},
    };
    result = device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, vertices, sizeof(TintVertex));
    const HRESULT applied = state->Apply();
    state->Release();
    if (FAILED(result))
        return fail("DrawPrimitiveUP", result);
    if (FAILED(applied))
        return fail("Apply", applied);
    failure_reported_ = false;
    return true;
}

} // namespace skeet::ui
