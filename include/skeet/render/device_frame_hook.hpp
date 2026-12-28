#pragma once
#include <cstdint>
#include <d3d9.h>

namespace skeet::ui {
class RendererContainer;
// Presentation trigger ported from airflow (android9009/csgo,
// arena/ff50fa63-csgo, sdk/hooks/vmt_hooks.cpp): swap the game D3D9 device's
// EndScene (vtable 42) and Reset (16) entries, draw inside EndScene wrapped
// in a capture/apply state block, then call the original. This replaces the
// Steam overlay callback (BuildHookCallbacks::overlay_stream via the
// CD3D9Renderer bridge) as the frame presentation path; the overlay hook
// stays installed as an init-graph requirement and as fallback when this
// hook could not be installed.
class DeviceFrameHook {
public:
    DeviceFrameHook(RendererContainer& renderer, const volatile std::uint32_t& shutdown,
                    IDirect3DDevice9** device_slot) noexcept
        : renderer_(&renderer), shutdown_(&shutdown), device_slot_(device_slot) {}
    ~DeviceFrameHook();
    DeviceFrameHook(const DeviceFrameHook&) = delete;
    DeviceFrameHook& operator=(const DeviceFrameHook&) = delete;
    // Patch the device's vtable entries. Returns false (already diagnosed in
    // the debug log) when the device/table is unavailable.
    bool install(IDirect3DDevice9* device) noexcept;
    void uninstall() noexcept;
    // Reinstall when the engine hands us a fresh device object (mode change).
    bool ensure_current() noexcept;
    bool installed() const noexcept { return original_end_scene_ != nullptr; }
    bool installed_for(IDirect3DDevice9* device) const noexcept {
        return device != nullptr && device == device_;
    }

private:
    static HRESULT __fastcall end_scene_entry(IDirect3DDevice9* device, void* unused);
    static HRESULT __fastcall reset_entry(IDirect3DDevice9* device, void* unused,
                                          D3DPRESENT_PARAMETERS* parameters);
    RendererContainer* renderer_;
    const volatile std::uint32_t* shutdown_;
    IDirect3DDevice9** device_slot_;
    IDirect3DDevice9* device_ = nullptr;
    void** table_ = nullptr;
    // Single-instance hook (StartupRenderer is unique), so the trampolines
    // live in static storage reachable from the raw vtable callbacks.
    static DeviceFrameHook* active_;
    static void* original_end_scene_;
    static void* original_reset_;
};
} // namespace skeet::ui
