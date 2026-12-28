#pragma once
#include "backend_container.hpp"

namespace skeet::ui {
class DeviceFrameHook;
// Native source global 43468350 is a pointer to the external render bridge,
// whose parameterless frame methods in the working capture are slots 1,10,11,2.
// The supplied earlier image used slots 9/10 for the middle pair. This is not the D3D9
// device vtable. The shutdown word is the native 4347C9FC lifecycle gate.
class FrameRuntime {
public:
    FrameRuntime(RendererContainer& renderer, void* const* render_bridge,
                 const volatile std::uint32_t& shutdown) noexcept
        : renderer_(renderer), bridge_(render_bridge), shutdown_(shutdown) {}
    void render(); // 43384182: legacy Steam-overlay bridge presentation (fallback)
    // DeviceFrameHook (EndScene presentation, airflow-style) replaces the
    // bridge path when installed; the overlay callback asks through here.
    void set_device_hook(DeviceFrameHook* hook) noexcept { device_hook_ = hook; }
    bool device_present_installed() const noexcept;
    bool ensure_device_hook() noexcept;
private:
    RendererContainer& renderer_;
    void* const* bridge_;
    const volatile std::uint32_t& shutdown_;
    DeviceFrameHook* device_hook_ = nullptr;
};
} // namespace skeet::ui
