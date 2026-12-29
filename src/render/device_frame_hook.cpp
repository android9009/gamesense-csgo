#include "skeet/render/device_frame_hook.hpp"
#include "skeet/render/backend_container.hpp"
#include "skeet/engine/debug_log.hpp"
#include "skeet/engine/interface_call.hpp"
#include "skeet/skins/native_inventory.hpp"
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
void* read_vtable_of(void* object) noexcept;
const char* module_name_of(const void* address, char* buffer, std::size_t capacity) noexcept;
} // namespace

extern "C" HRESULT end_scene_entry_stub();
extern "C" HRESULT reset_entry_stub();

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
    if (previous_end_scene == reinterpret_cast<void*>(&end_scene_entry_stub) ||
        previous_reset == reinterpret_cast<void*>(&reset_entry_stub)) {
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
                           reinterpret_cast<void*>(&end_scene_entry_stub)) ||
        !write_vtable_slot(table, reset_slot, reinterpret_cast<void*>(&reset_entry_stub))) {
        // Roll the first slot back if the second write failed.
        if (table[end_scene_slot] == reinterpret_cast<void*>(&end_scene_entry_stub))
            write_vtable_slot(table, end_scene_slot, previous_end_scene);
        if (table[reset_slot] == reinterpret_cast<void*>(&reset_entry_stub))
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
    {
        char end_scene_module[MAX_PATH]{};
        char reset_module[MAX_PATH]{};
        engine::debug_log_line(
            "device hook: installed on device=%p table=%p original_end_scene=%p (%s) "
            "original_reset=%p (%s)",
            static_cast<void*>(device), static_cast<void*>(table), previous_end_scene,
            module_name_of(previous_end_scene, end_scene_module, sizeof(end_scene_module)),
            previous_reset, module_name_of(previous_reset, reset_module, sizeof(reset_module)));
    }
    return true;
}

void DeviceFrameHook::uninstall() noexcept {
    reset_post_processing();
    if (!table_) {
        if (active_ == this)
            active_ = nullptr;
        return;
    }
    void** table = table_;
    if (table[end_scene_slot] == reinterpret_cast<void*>(&end_scene_entry_stub) && original_end_scene_)
        write_vtable_slot(table, end_scene_slot, original_end_scene_);
    if (table[reset_slot] == reinterpret_cast<void*>(&reset_entry_stub) && original_reset_)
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

void DeviceFrameHook::reset_post_processing() noexcept {
    post_processing_tint_.reset();
    post_processing_frame_valid_ = false;
}

void DeviceFrameHook::draw_post_processing(IDirect3DDevice9* device) noexcept {
    if (!post_processing_enabled_ || !post_processing_color_ || !*post_processing_enabled_) {
        reset_post_processing();
        return;
    }
    // Match the scene effect's game-only lifetime. In particular, do not tint
    // the menu's own framebuffer while the client is disconnected.
    if (!engine_ || !engine::invoke<bool>(engine_, 26) || !post_processing_frame_count_) {
        reset_post_processing();
        return;
    }
    const auto frame = *post_processing_frame_count_;
    if (post_processing_frame_valid_ && frame == post_processing_last_frame_)
        return;
    if (post_processing_tint_.apply(device, *post_processing_color_)) {
        post_processing_last_frame_ = frame;
        post_processing_frame_valid_ = true;
    }
}

extern "C" {
// Written by the handlers before returning; read by the naked stubs to
// clean the caller's stack arguments (__stdcall) or not (__thiscall).
// EndScene/Reset run on the render thread, so a plain global is enough.
volatile std::uint32_t g_cleanup_endscene = 0;
volatile std::uint32_t g_cleanup_reset = 0;
} // extern "C"

// Naked vtable entry stubs. At entry: [esp] = return address,
// [esp+4]/[esp+8] = stack arguments (stdcall candidates), ECX = thiscall
// candidate. They capture the candidates, call the __fastcall handlers
// (ecx = cand_ecx, edx = cand_stack1, stack = cand_stack2 for Reset), then
// return cleaning exactly what the caller pushed.
extern "C" __attribute__((naked)) HRESULT end_scene_entry_stub() {
    __asm__ volatile(
        ".intel_syntax noprefix\n"
        "mov eax, dword ptr [esp+4]\n"
        "push ebx\n"
        "mov edx, eax\n"
        "call end_scene_handler\n"
        "cmp dword ptr g_cleanup_endscene, 4\n"
        "pop ebx\n"
        "je .Lend_scene_ret4\n"
        "ret\n"
        ".Lend_scene_ret4:\n"
        "ret 4\n"
        ".att_syntax\n");
}
extern "C" __attribute__((naked)) HRESULT reset_entry_stub() {
    __asm__ volatile(
        ".intel_syntax noprefix\n"
        "mov eax, dword ptr [esp+4]\n"
        "mov edx, dword ptr [esp+8]\n"
        "push ebx\n"
        "push edx\n"
        "mov edx, eax\n"
        "call reset_handler\n"
        "add esp, 4\n"
        "cmp dword ptr g_cleanup_reset, 8\n"
        "pop ebx\n"
        "je .Lreset_ret8\n"
        "cmp dword ptr g_cleanup_reset, 4\n"
        "je .Lreset_ret4\n"
        "ret\n"
        ".Lreset_ret4:\n"
        "ret 4\n"
        ".Lreset_ret8:\n"
        "ret 8\n"
        ".att_syntax\n");
}

namespace {
void* read_vtable_of(void* object) noexcept {
    return object ? *reinterpret_cast<void***>(object) : nullptr;
}
const char* module_name_of(const void* address, char* buffer, std::size_t capacity) noexcept {
    buffer[0] = '\0';
    HMODULE module = nullptr;
    if (address && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                          GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                      reinterpret_cast<LPCWSTR>(address), &module) &&
        module) {
        GetModuleFileNameA(module, buffer, static_cast<DWORD>(capacity));
        const char* base = std::strrchr(buffer, '\\');
        return base ? base + 1 : buffer;
    }
    return buffer;
}
} // namespace

HRESULT __fastcall DeviceFrameHook::end_scene_handler(IDirect3DDevice9* cand_ecx, void* cand_stack) {
    static std::atomic<unsigned> call_count{0};
    static std::atomic<unsigned> ready_frame_count{0};
    const unsigned call_index = call_count.fetch_add(1, std::memory_order_relaxed);
    const bool trace = call_index < 20;
    auto* const self = active_;
    void* const table = self ? static_cast<void*>(self->table_) : nullptr;
    void* const ecx_vtable = (cand_ecx && table) ? read_vtable_of(cand_ecx) : nullptr;
    void* const stack_vtable = (cand_stack && table) ? read_vtable_of(cand_stack) : nullptr;
    const bool stack_valid = table && stack_vtable == table;
    const bool ecx_valid = table && ecx_vtable == table;
    bool stdcall_caller = false;
    IDirect3DDevice9* device = nullptr;
    if (stack_valid) {
        device = static_cast<IDirect3DDevice9*>(cand_stack);
        stdcall_caller = true;
    } else if (ecx_valid) {
        device = cand_ecx;
    } else {
        // Neither candidate carries the installed vtable (e.g. no hook
        // installed yet): fall back to the stored device if we have one,
        // else the stack candidate, and assume __stdcall when a stack
        // candidate exists at all.
        device = self && self->device_ ? self->device_
                 : cand_stack ? static_cast<IDirect3DDevice9*>(cand_stack)
                              : cand_ecx;
        stdcall_caller = cand_stack != nullptr;
    }
    g_cleanup_endscene = stdcall_caller ? 4 : 0;
    const auto original = reinterpret_cast<EndSceneFunction>(original_end_scene_);
    const auto original_stdcall =
        reinterpret_cast<HRESULT(__stdcall*)(IDirect3DDevice9*)>(original_end_scene_);
    auto call_original = [&]() -> HRESULT {
        return stdcall_caller ? original_stdcall(device) : original(device);
    };
    // The callee's true stack cleanup is measured, not assumed: diag6 died
    // returning into the device pointer value, i.e. the original cleaned a
    // different number of bytes than the __stdcall call site pushed. ECX is
    // also loaded with the device so both conventions see a valid this.
    auto call_measured = [&](const char* what) -> HRESULT {
        std::uint32_t esp_before = 0, esp_after = 0;
        __asm__ volatile("movl %%esp, %0" : "=r"(esp_before));
        __asm__ volatile("movl %0, %%ecx" ::"r"(device) : "ecx");
        const HRESULT result = call_original();
        __asm__ volatile("movl %%esp, %0" : "=r"(esp_after));
        const int delta = static_cast<int>(esp_after) - static_cast<int>(esp_before);
        if (delta == -4)
            __asm__ volatile(".intel_syntax noprefix\nadd esp, 4\n.att_syntax\n");
        else if (delta == 4)
            __asm__ volatile(".intel_syntax noprefix\nsub esp, 4\n.att_syntax\n");
        else if (delta == -8)
            __asm__ volatile(".intel_syntax noprefix\nadd esp, 8\n.att_syntax\n");
        else if (delta == 8)
            __asm__ volatile(".intel_syntax noprefix\nsub esp, 8\n.att_syntax\n");
        if (trace)
            engine::debug_log_line("EndScene call #%u %s orig esp_delta=%d hr=0x%08lX", call_index, what,
                                   delta, static_cast<unsigned long>(result));
        return result;
    };
    if (trace)
        engine::debug_log_line("EndScene call #%u tid=%lu cand_ecx=%p ecx_vt=%p cand_stack=%p stack_vt=%p "
                               "chosen=%p mode=%s stored_device=%p stored_table=%p orig=%p ready=%d",
                               call_index, GetCurrentThreadId(), static_cast<void*>(cand_ecx), ecx_vtable,
                               cand_stack, stack_vtable, static_cast<void*>(device),
                               stdcall_caller ? "stdcall" : "thiscall",
                               self ? static_cast<void*>(self->device_) : nullptr, table,
                               reinterpret_cast<void*>(original), self && self->ready() ? 1 : 0);
    if (!original_end_scene_)
        return E_FAIL;
    if (!self)
        return call_measured("passthrough");
    thread_local bool inside = false;
    if (inside || *self->shutdown_ || !self->renderer_ ||
        !self->renderer_->backend_if_alive()) {
        if (trace)
            engine::debug_log_line("EndScene call #%u passthrough (guard inside=%d shutdown=%u)", call_index,
                                   inside ? 1 : 0, *self->shutdown_);
        return call_measured("passthrough");
    }
    if (!self->ready()) {
        if (trace)
            engine::debug_log_line("EndScene call #%u passthrough (initialize not ready)", call_index);
        return call_measured("passthrough");
    }
    const unsigned ready_index = ready_frame_count.fetch_add(1, std::memory_order_relaxed);
    const bool rtrace = ready_index < 20;
    inside = true;
    // Inventory sync must also run in the main menu, where entity updates
    // never reach the skin runtime; the frame tick is throttled inside.
    skins::tick_inventory_frame();
    IDirect3DStateBlock9* block = nullptr;
    IDirect3DDevice9* const state_device = self->device_ ? self->device_ : device;
    // Tint the completed game frame before drawing the menu/ESP overlay. The
    // tint pass has its own state block and therefore cannot disturb the
    // overlay's existing capture/apply path.
    self->draw_post_processing(state_device);
    if (rtrace)
        engine::debug_log_line("EndScene ready #%u: chosen=%p mode=%s state_device=%p", ready_index,
                               static_cast<void*>(device), stdcall_caller ? "stdcall" : "thiscall",
                               static_cast<void*>(state_device));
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
    const HRESULT result = call_measured("ready");
    if (rtrace)
        engine::debug_log_line("EndScene ready #%u original returned hr=0x%08lX", ready_index,
                               static_cast<unsigned long>(result));
    return result;
}

HRESULT __fastcall DeviceFrameHook::reset_handler(IDirect3DDevice9* cand_ecx, void* cand_stack1,
                                                  void* cand_stack2) {
    static std::atomic<unsigned> call_count{0};
    const unsigned call_index = call_count.fetch_add(1, std::memory_order_relaxed);
    const bool trace = call_index < 20;
    auto* const self = active_;
    void* const table = self ? static_cast<void*>(self->table_) : nullptr;
    void* const ecx_vtable = (cand_ecx && table) ? read_vtable_of(cand_ecx) : nullptr;
    void* const stack_vtable = (cand_stack1 && table) ? read_vtable_of(cand_stack1) : nullptr;
    const bool stack_valid = table && stack_vtable == table;
    const bool ecx_valid = table && ecx_vtable == table;
    bool stdcall_caller = false;
    IDirect3DDevice9* device = nullptr;
    D3DPRESENT_PARAMETERS* parameters = nullptr;
    if (stack_valid) {
        device = static_cast<IDirect3DDevice9*>(cand_stack1);
        parameters = static_cast<D3DPRESENT_PARAMETERS*>(cand_stack2);
        stdcall_caller = true;
    } else if (ecx_valid) {
        device = cand_ecx;
        parameters = static_cast<D3DPRESENT_PARAMETERS*>(cand_stack1);
    } else {
        device = self && self->device_ ? self->device_
                 : cand_stack1 ? static_cast<IDirect3DDevice9*>(cand_stack1)
                               : cand_ecx;
        parameters = static_cast<D3DPRESENT_PARAMETERS*>(stdcall_caller ? cand_stack2 : cand_stack1);
        stdcall_caller = cand_stack1 != nullptr;
        if (stdcall_caller)
            parameters = static_cast<D3DPRESENT_PARAMETERS*>(cand_stack2);
    }
    g_cleanup_reset = stdcall_caller ? 8 : 4;
    if (trace)
        engine::debug_log_line("device Reset call #%u tid=%lu cand_ecx=%p ecx_vt=%p cand_stack1=%p "
                               "stack_vt=%p chosen=%p mode=%s params=%p ready=%d",
                               call_index, GetCurrentThreadId(), static_cast<void*>(cand_ecx), ecx_vtable,
                               cand_stack1, stack_vtable, static_cast<void*>(device),
                               stdcall_caller ? "stdcall" : "thiscall", static_cast<void*>(parameters),
                               self && self->ready() ? 1 : 0);
    if (self)
        self->reset_post_processing();
    if (self && self->renderer_ && self->ready()) {
        if (auto* backend = self->renderer_->backend_if_alive()) {
            if (trace)
                engine::debug_log_line("device Reset call #%u: releasing backend objects", call_index);
            backend->release_device_objects();
            if (trace)
                engine::debug_log_line("device Reset call #%u: backend objects released", call_index);
        }
    }
    const auto original = reinterpret_cast<ResetFunction>(original_reset_);
    const auto original_stdcall =
        reinterpret_cast<HRESULT(__stdcall*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*)>(original_reset_);
    if (!original_reset_)
        return E_FAIL;
    if (trace)
        engine::debug_log_line("device Reset call #%u before original", call_index);
    std::uint32_t esp_before = 0, esp_after = 0;
    __asm__ volatile("movl %%esp, %0" : "=r"(esp_before));
    __asm__ volatile("movl %0, %%ecx" ::"r"(device) : "ecx");
    const HRESULT result = stdcall_caller ? original_stdcall(device, parameters)
                                          : original(device, parameters);
    __asm__ volatile("movl %%esp, %0" : "=r"(esp_after));
    {
        const int delta = static_cast<int>(esp_after) - static_cast<int>(esp_before);
        if (delta == -4)
            __asm__ volatile(".intel_syntax noprefix\nadd esp, 4\n.att_syntax\n");
        else if (delta == 4)
            __asm__ volatile(".intel_syntax noprefix\nsub esp, 4\n.att_syntax\n");
        else if (delta == -8)
            __asm__ volatile(".intel_syntax noprefix\nadd esp, 8\n.att_syntax\n");
        else if (delta == 8)
            __asm__ volatile(".intel_syntax noprefix\nsub esp, 8\n.att_syntax\n");
        if (trace)
            engine::debug_log_line("device Reset call #%u orig esp_delta=%d", call_index, delta);
    }
    if (trace)
        engine::debug_log_line("device Reset call #%u: original returned hr=0x%08lX", call_index,
                               static_cast<unsigned long>(result));
    return result;
}
} // namespace skeet::ui
