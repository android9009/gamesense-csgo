#pragma once
#include <atomic>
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
    // Drawing stays gated off until the whole initialization returned (the
    // game thread can enter EndScene the moment the slots are patched, in
    // the middle of initialize; backend/render state is not ready then).
    static void mark_ready() noexcept;
    bool ready() const noexcept { return ready_.load(std::memory_order_acquire); }
    bool installed_for(IDirect3DDevice9* device) const noexcept {
        return device != nullptr && device == device_;
    }

private:
    // The vtable slots are entered through naked stubs (end_scene_entry_stub
    // / reset_entry_stub in the .cpp) because callers reach these COM slots
    // with BOTH conventions in practice: __stdcall with the device as stack
    // argument 1 (ECX then holds a compiler temporary - observed values were
    // the vtable pointer itself and an unrelated heap pointer, never the
    // device object) and __thiscall with the device in ECX. The stubs
    // capture both candidates and tail-call these handlers, which pick the
    // candidate whose vtable matches the installed table, call the original
    // in the caller's own convention, and report the required stack cleanup
    // (4/8 bytes for __stdcall, 0/4 for __thiscall) through the globals
    // below. A plain __fastcall entry misread every __stdcall caller and
    // corrupted the stack on every real (non-tail-jump) original call.
    static HRESULT __fastcall end_scene_handler(IDirect3DDevice9* cand_ecx, void* cand_stack)
        __asm__("end_scene_handler");
    static HRESULT __fastcall reset_handler(IDirect3DDevice9* cand_ecx, void* cand_stack1,
                                            void* cand_stack2) __asm__("reset_handler");
    std::atomic<bool> ready_{false};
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
