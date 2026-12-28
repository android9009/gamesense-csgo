#include "skeet/render/device_frame_hook.hpp"
#include "skeet/render/backend_container.hpp"
#include "skeet/engine/debug_log.hpp"
#include <atomic>
#include <cstring>

#if defined(__i386__) || defined(_M_IX86)
using EndSceneFunction = HRESULT(__thiscall*)(IDirect3DDevice9*);
using ResetFunction = HRESULT(__thiscall*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
#else
using EndSceneFunction = HRESULT (*)(IDirect3DDevice9*);
using ResetFunction = HRESULT (*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
#endif

namespace skeet::ui {
namespace {
constexpr std::size_t end_scene_slot = 42;
constexpr std::size_t reset_slot = 16;

bool write_vtable_slot(void** table, std::size_t slot, void* value) noexcept {
    DWORD previous = 0;
    if (!VirtualProtect(&table[slot], sizeof(void*), PAGE_READWRITE, &previous))
        return false;
    table[slot] = value;
    DWORD ignored = 0;
    VirtualProtect(&table[slot], sizeof(void*), previous, &ignored);
    return true;
}
} // namespace

DeviceFrameHook* DeviceFrameHook::active_ = nullptr;
void* DeviceFrameHook::original_end_scene_ = nullptr;
void* DeviceFrameHook::original_reset_ = nullptr;

DeviceFrameHook::~DeviceFrameHook() {
    uninstall();
}

bool DeviceFrameHook::install(IDirect3DDevice9* device) noexcept {
    if (!device) {
        engine::debug_log_line("device hook: install refused, device is null");
        return false;
    }
    if (active_ && active_ != this) {
        engine::debug_log_line("device hook: another DeviceFrameHook is already active");
        return false;
    }
    void** table = *reinterpret_cast<void***>(device);
    if (!table) {
        engine::debug_log_line("device hook: install refused, device vtable is null device=%p",
                               static_cast<void*>(device));
        return false;
    }
    if (installed() && table_ == table) {
        device_ = device; // same shared vtable array, fresh device object
        return true;
    }
    if (installed())
        uninstall();
    void* const previous_end_scene = table[end_scene_slot];
    void* const previous_reset = table[reset_slot];
    if (previous_end_scene == reinterpret_cast<void*>(&end_scene_entry) ||
        previous_reset == reinterpret_cast<void*>(&reset_entry)) {
        engine::debug_log_line("device hook: slots already patched (table=%p)", static_cast<void*>(table));
        return false;
    }
    // Publish the trampolines before the slots become visible, so a game
    // thread entering EndScene mid-install always reaches a valid original.
    original_end_scene_ = previous_end_scene;
    original_reset_ = previous_reset;
    active_ = this;
    device_ = device;
    table_ = table;
    if (!write_vtable_slot(table, end_scene_slot,
                           reinterpret_cast<void*>(&end_scene_entry)) ||
        !write_vtable_slot(table, reset_slot, reinterpret_cast<void*>(&reset_entry))) {
        // Roll the first slot back if the second write failed.
        if (table[end_scene_slot] == reinterpret_cast<void*>(&end_scene_entry))
            write_vtable_slot(table, end_scene_slot, previous_end_scene);
        if (table[reset_slot] == reinterpret_cast<void*>(&reset_entry))
            write_vtable_slot(table, reset_slot, previous_reset);
        active_ = nullptr;
        device_ = nullptr;
        table_ = nullptr;
        original_end_scene_ = nullptr;
        original_reset_ = nullptr;
        engine::debug_log_line("device hook: VirtualProtect failed while patching table=%p device=%p",
                               static_cast<void*>(table), static_cast<void*>(device));
        return false;
    }
    engine::debug_log_line(
        "device hook: installed on device=%p table=%p original_end_scene=%p original_reset=%p",
        static_cast<void*>(device), static_cast<void*>(table), previous_end_scene,
        previous_reset);
    return true;
}

void DeviceFrameHook::uninstall() noexcept {
    if (!table_) {
        if (active_ == this)
            active_ = nullptr;
        return;
    }
    void** table = table_;
    if (table[end_scene_slot] == reinterpret_cast<void*>(&end_scene_entry) && original_end_scene_)
        write_vtable_slot(table, end_scene_slot, original_end_scene_);
    if (table[reset_slot] == reinterpret_cast<void*>(&reset_entry) && original_reset_)
        write_vtable_slot(table, reset_slot, original_reset_);
    engine::debug_log_line("device hook: uninstalled table=%p", static_cast<void*>(table));
    table_ = nullptr;
    device_ = nullptr;
    original_end_scene_ = nullptr;
    original_reset_ = nullptr;
    if (active_ == this)
        active_ = nullptr;
}

bool DeviceFrameHook::ensure_current() noexcept {
    if (shutdown_ && *shutdown_)
        return installed();
    IDirect3DDevice9* device = device_slot_ ? *device_slot_ : nullptr;
    if (!device)
        return installed();
    if (installed_for(device))
        return true;
    return install(device);
}

void DeviceFrameHook::mark_ready() noexcept {
    if (active_)
        active_->ready_.store(true, std::memory_order_release);
}

HRESULT __fastcall DeviceFrameHook::end_scene_entry(IDirect3DDevice9* device, void*) {
    static std::atomic<unsigned> frame_count{0};
    static std::atomic<unsigned> ready_frame_count{0};
    const unsigned frame_index = frame_count.fetch_add(1, std::memory_order_relaxed);
    const bool trace = frame_index < 20;
    auto* const self = active_;
    const auto original = reinterpret_cast<EndSceneFunction>(original_end_scene_);
    if (trace)
        engine::debug_log_line("EndScene #%u entry device=%p self=%p orig=%p ready=%d stored_device=%p stored_table=%p",
                               frame_index, static_cast<void*>(device), static_cast<void*>(self),
                               reinterpret_cast<void*>(original), self && self->ready() ? 1 : 0,
                               self ? static_cast<void*>(self->device_) : nullptr,
                               self ? static_cast<void*>(self->table_) : nullptr);
    if (!original)
        return E_FAIL;
    if (!self)
        return original(device);
    thread_local bool inside = false;
    if (inside || *self->shutdown_ || !self->renderer_ ||
        !self->renderer_->backend_if_alive()) {
        if (trace)
            engine::debug_log_line("EndScene #%u passthrough (guard inside=%d shutdown=%u)", frame_index,
                                   inside ? 1 : 0, *self->shutdown_);
        return original(device);
    }
    if (!self->ready()) {
        if (trace)
            engine::debug_log_line("EndScene #%u passthrough (initialize not ready)", frame_index);
        return original(device);
    }
    // First ready frames get their own staged trace (the pre-ready trace
    // window is already burned by passthrough frames).
    const unsigned ready_index = ready_frame_count.fetch_add(1, std::memory_order_relaxed);
    const bool rtrace = ready_index < 20;
    inside = true;
    IDirect3DStateBlock9* block = nullptr;
    // The ECX seen here alternated between the vtable pointer and an unrelated
    // heap pointer and never equalled the installed device object, so the
    // state block is created on the stored (bindings) device instead. The
    // original is still called with the caller's ECX untouched, exactly as
    // in the surviving passthrough frames.
    IDirect3DDevice9* const state_device = self->device_ ? self->device_ : device;
    if (rtrace)
        engine::debug_log_line("EndScene ready #%u: ecx=%p ecx_vtable=%p state_device=%p shutdown=%u",
                               ready_index, static_cast<void*>(device),
                               device ? *reinterpret_cast<void***>(device) : nullptr,
                               static_cast<void*>(state_device), *self->shutdown_);
    if (rtrace)
        engine::debug_log_line("EndScene ready #%u before CreateStateBlock", ready_index);
    const HRESULT created = state_device->CreateStateBlock(D3DSBT_ALL, &block);
    bool drawn = false;
    if (SUCCEEDED(created) && block) {
        if (rtrace)
            engine::debug_log_line("EndScene ready #%u before Capture block=%p", ready_index,
                                   static_cast<void*>(block));
        block->Capture();
        if (rtrace)
            engine::debug_log_line("EndScene ready #%u before draw", ready_index);
        drawn = self->renderer_->draw();
        if (rtrace)
            engine::debug_log_line("EndScene ready #%u after draw=%d, before Apply", ready_index,
                                   drawn ? 1 : 0);
        block->Apply();
        block->Release();
        if (rtrace)
            engine::debug_log_line("EndScene ready #%u after Apply/Release", ready_index);
    } else if (rtrace) {
        engine::debug_log_line("EndScene ready #%u: CreateStateBlock failed hr=0x%08lX, skipping draw",
                               ready_index, static_cast<unsigned long>(created));
    }
    inside = false;
    if (rtrace)
        engine::debug_log_line("EndScene ready #%u before original call", ready_index);
    const HRESULT result = original(device);
    if (rtrace)
        engine::debug_log_line("EndScene ready #%u original returned hr=0x%08lX", ready_index,
                               static_cast<unsigned long>(result));
    return result;
}

HRESULT __fastcall DeviceFrameHook::reset_entry(IDirect3DDevice9* device, void*, D3DPRESENT_PARAMETERS* parameters) {
    static std::atomic<unsigned> reset_count{0};
    const unsigned reset_index = reset_count.fetch_add(1, std::memory_order_relaxed);
    const bool trace = reset_index < 20;
    if (trace)
        engine::debug_log_line("device Reset #%u entry device=%p params=%p ready=%d", reset_index,
                               static_cast<void*>(device), static_cast<void*>(parameters),
                               active_ && active_->ready() ? 1 : 0);
    if (auto* self = active_) {
        if (self->renderer_ && self->ready()) {
            if (auto* backend = self->renderer_->backend_if_alive()) {
                if (trace)
                    engine::debug_log_line("device Reset #%u: releasing backend objects", reset_index);
                backend->release_device_objects();
                if (trace)
                    engine::debug_log_line("device Reset #%u: backend objects released", reset_index);
            }
        } else if (trace) {
            engine::debug_log_line("device Reset #%u: skipping release (not ready)", reset_index);
        }
    }
    const auto original = reinterpret_cast<ResetFunction>(original_reset_);
    if (!original)
        return E_FAIL;
    if (trace)
        engine::debug_log_line("device Reset #%u before original", reset_index);
    const HRESULT result = original(device, parameters);
    if (trace)
        engine::debug_log_line("device Reset #%u: original returned hr=0x%08lX", reset_index,
                               static_cast<unsigned long>(result));
    return result;
}
} // namespace skeet::ui
