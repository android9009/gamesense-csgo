#include "skeet/skins/preview.hpp"

#include "skeet/client/runtime_storage.hpp"
#include "skeet/engine/debug_log.hpp"
#include "skeet/skins/native_entity_cosmetics.hpp"
#include "skeet/engine/executable_pattern.hpp"
#include "skeet/engine/interface_call.hpp"
#include "skeet/render/backend.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>

namespace skeet::skins {
namespace {

// Engine-side layouts (public CS:GO SDK lineage, cross-checked against
// fatality_source and pile-of-slop headers).
constexpr std::size_t kMergedMdlSize = 0x75C;
constexpr std::size_t kEconViewSize = 1008;
constexpr std::ptrdiff_t kEconInterfaceOffset = 0x0C;  // CEconItemInterface inside CEconItemView
constexpr std::ptrdiff_t kEconMaterialsOffset = 0x10;  // CCustomMaterialOwner inside CEconItemView
constexpr std::ptrdiff_t kEconAttributesOffset = 580;  // CAttributeList inside CEconItemView
constexpr std::array<std::ptrdiff_t, 2> kDefIndexCandidates{{490, 0x1D8}};
constexpr int kRtWidth = preview_rt_width;
constexpr int kRtHeight = preview_rt_height;

template <class T>
T read_at(const void* base, std::ptrdiff_t offset) {
    T value;
    std::memcpy(&value, static_cast<const std::byte*>(base) + offset, sizeof(value));
    return value;
}
template <class T>
void write_at(void* base, std::ptrdiff_t offset, const T& value) {
    std::memcpy(static_cast<std::byte*>(base) + offset, &value, sizeof(value));
}

struct Vec3 {
    float x = 0.f, y = 0.f, z = 0.f;
};
struct ViewSetup {
    std::int32_t x = 0, x_old = 0, y = 0, y_old = 0;
    std::int32_t width = 0, width_old = 0, height = 0, height_old = 0;
    bool ortho = false;
    float ortho_left = 0.f, ortho_top = 0.f, ortho_right = 0.f, ortho_bottom = 0.f;
    bool custom_matrix = false;
    float mat_custom[3][4]{};
    std::byte pad68[0x48]{};
    float fov = 0.f, fov_viewmodel = 0.f;
    Vec3 origin{};
    Vec3 angles{};
    float z_near = 0.f, z_far = 0.f, z_near_vm = 0.f, z_far_vm = 0.f;
    float aspect = 0.f;
    float near_blur_depth = 0.f, near_focus_depth = 0.f, far_focus_depth = 0.f;
    float far_blur_depth = 0.f, near_blur_radius = 0.f, far_blur_radius = 0.f;
    std::int32_t dof_quality = 0, motion_blur_mode = 0;
    float shutter_time = 0.f;
    Vec3 shutter_open_pos{}, shutter_open_ang{}, shutter_close_pos{}, shutter_close_ang{};
    float offcenter_top = 0.f, offcenter_bottom = 0.f, offcenter_left = 0.f, offcenter_right = 0.f;
    bool offcenter : 1 = false;
    bool render_to_subrect : 1 = false;
    bool bloom_tonemap : 1 = false;
    bool depth_of_field : 1 = false;
    bool hdr_target : 1 = false;
    bool draw_world_normal : 1 = false;
    bool cull_front_faces : 1 = false;
    bool cache_full_scene : 1 = false;
    bool csm_view : 1 = false;
};
struct FrustumArg {
    float planes[6][4]{};
};
static_assert(sizeof(FrustumArg) == 96);
// Field offsets verified against the engine's setup->view-entry copier
// (0x10128DF0) and CViewSetup::Init (0x1021C9D0) in this build.
static_assert(offsetof(ViewSetup, width) == 0x10);
static_assert(offsetof(ViewSetup, fov) == 0xB0);
static_assert(offsetof(ViewSetup, origin) == 0xB8);
static_assert(offsetof(ViewSetup, angles) == 0xC4);
static_assert(offsetof(ViewSetup, aspect) == 0xE0);

std::byte* find_unique(std::byte* module, const std::uint8_t* pattern, std::uint32_t length) {
    auto* hit = engine::executable_pattern(module, pattern, length, 0);
    if (!hit)
        return nullptr;
    if (engine::executable_pattern(module, pattern, length, 1))
        return nullptr; // ambiguous
    return hit;
}
// Resolves a call-site pattern: every hit must carry an E8 at call_offset
// and all hits must resolve to the same in-module target.
void* resolve_call_sites(std::byte* module, std::size_t span, const std::uint8_t* pattern,
                         std::uint32_t length, std::ptrdiff_t call_offset, int& hits) {
    hits = 0;
    void* common = nullptr;
    bool conflict = false;
    for (std::uint32_t occ = 0; occ < 16; ++occ) {
        auto* site = engine::executable_pattern(module, pattern, length, occ);
        if (!site)
            break;
        ++hits;
        if (std::to_integer<unsigned>(site[call_offset]) != 0xE8) {
            conflict = true;
            continue;
        }
        const auto rel = read_at<std::int32_t>(site, call_offset + 1);
        void* target = const_cast<std::byte*>(site + call_offset + 5 + rel);
        const auto lo = reinterpret_cast<std::uintptr_t>(module);
        const auto at = reinterpret_cast<std::uintptr_t>(target);
        if (!span || at < lo || at >= lo + span) {
            conflict = true;
            continue;
        }
        if (!common)
            common = target;
        else if (common != target)
            conflict = true;
    }
    return conflict ? nullptr : common;
}
// Soft validator for a CEconItemView constructor: C7 0x, <vtable in module>
// within the first 160 bytes. Returns the vtable immediate or 0.
const void* ctor_vtable_hint(std::byte* module, std::size_t span, const void* fn) {
    const auto* code = static_cast<const std::byte*>(fn);
    const auto lo = reinterpret_cast<std::uintptr_t>(module);
    for (int i = 0; i + 6 < 160; ++i) {
        if (std::to_integer<unsigned>(code[i]) != 0xC7 || code[i + 1] > std::byte(7))
            continue;
        const auto imm = read_at<std::uintptr_t>(code, i + 2);
        if (span && imm >= lo && imm < lo + span)
            return reinterpret_cast<const void*>(imm);
    }
    return nullptr;
}
void* call_target(const std::byte* site) { // site points at the E8 opcode
    const auto rel = read_at<std::int32_t>(site, 1);
    return const_cast<std::byte*>(site + 5 + rel);
}
bool in_module(std::byte* base, std::size_t span, const void* pointer) {
    const auto lo = reinterpret_cast<std::uintptr_t>(base);
    const auto at = reinterpret_cast<std::uintptr_t>(pointer);
    return span != 0 && at >= lo && at < lo + span;
}
std::size_t module_span(const std::byte* base) {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
        return 0;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
        return 0;
    return nt->OptionalHeader.SizeOfImage;
}

struct State {
    bool attached = false;
    bool ready = false;
    bool paint_ready = false;
    ui::RendererBackend* backend = nullptr;
    void* material_system = nullptr;
    void* render_view = nullptr;
    void* studio_render = nullptr;
    void* model_render = nullptr;
    void* model_cache = nullptr;
    void* allocator = nullptr;
    std::byte* client = nullptr;
    std::size_t client_span = 0;
    std::byte* msys = nullptr;
    std::size_t msys_span = 0;
    void* mdl_create = nullptr;
    void* setup_bones = nullptr;
    void* econ_ctor = nullptr;
    void* econ_update = nullptr;
    void* econ_update_b = nullptr;
    void* econ_set_attr = nullptr;
    void* econ_vtable = nullptr;
    void* ctor_candidates[8] = {};
    int ctor_candidate_count = 0;
    bool ctor_validated = false;
    bool econ_manual = false;
    void* engine_client = nullptr;
    void* entity_list = nullptr;
    NativeCosmeticOffsets fields{};
    bool have_fields = false;
    std::array<std::byte, 32> econ_header{};
    bool have_header = false;
    std::ptrdiff_t live_def_offset = -1;
    std::ptrdiff_t live_iface_offset = 0x0C;
    int live_tries = 0;
    std::ptrdiff_t rt_alloc_disable_field = -1;
    void* econ_view = nullptr;
    void* merged = nullptr;
    void* render_target = nullptr;
    void* cubemap = nullptr;
    IDirect3DTexture9* rt_raw = nullptr;
    std::uint32_t backend_index = UINT32_MAX;
    std::int32_t cur_def = -1, cur_paint = -1, cur_seed = -1;
    float cur_wear = -1.f;
    std::int32_t fail_def = -2, fail_paint = -2, fail_seed = -2;
    float fail_wear = -2.f;
    float yaw_deg = 0.f;
    Vec3 center{};
    float radius = 25.f;
    bool flip_pitch = false;
    bool materials_logged = false;
    bool texture_logged = false;
    int render_frames = 0;
    bool tick_started = false;
    std::chrono::steady_clock::time_point last_tick{};
};
State& state() {
    static State value;
    return value;
}

void free_econ_view(State& s, void* view, bool manual = false) {
    if (!view)
        return;
    if (!manual) {
        if (auto** table = *static_cast<void***>(view))
            reinterpret_cast<void(__thiscall*)(void*, int)>(table[0])(view, 0);
    }
    engine::invoke<void>(s.allocator, 5, view); // IMemAlloc::Free
}

// RTTI scan for the CEconItemView vtable: type-descriptor name ->
// complete-object locator -> vtable[-1] back-reference. Read-only.
void* find_econ_vtable(std::byte* base, std::size_t span) {
    if (!base || !span)
        return nullptr;
    const auto lo = reinterpret_cast<std::uintptr_t>(base);
    auto find_bytes = [&](const char* needle, std::size_t length) -> std::byte* {
        if (length > span)
            return nullptr;
        for (std::size_t i = 0; i + length <= span; ++i)
            if (std::memcmp(base + i, needle, length) == 0)
                return base + i;
        return nullptr;
    };
    auto find_value = [&](std::uintptr_t value, std::byte* from) -> std::byte* {
        if (from < base)
            from = base;
        for (std::byte* p = from; p + 4 <= base + span; ++p)
            if (read_at<std::uintptr_t>(p, 0) == value)
                return p;
        return nullptr;
    };
    static const char* const kNames[] = {".?AVC_EconItemView@@", ".?AVCEconItemView@@",
                                     ".?AVCEconItemView@econ@@"};
    void* fallback = nullptr;
    for (const char* name : kNames) {
        auto* str = find_bytes(name, std::strlen(name) + 1);
        if (!str)
            continue;
        const auto type_descriptor = reinterpret_cast<std::uintptr_t>(str) - 8;
        for (auto* p = find_value(type_descriptor, base); p;
             p = find_value(type_descriptor, p + 4)) {
            auto* col = p - 0x0C;
            if (col < base)
                continue;
            const std::uintptr_t this_offset = read_at<std::uintptr_t>(col, 4);
            for (auto* q = find_value(reinterpret_cast<std::uintptr_t>(col), base); q;
                 q = find_value(reinterpret_cast<std::uintptr_t>(col), q + 4)) {
                auto* vtable = q + 4;
                bool plausible = true;
                for (int i = 0; i < 3; ++i) {
                    const auto fn = read_at<std::uintptr_t>(vtable, i * 4);
                    if (fn < lo || fn >= lo + span)
                        plausible = false;
                }
                if (!plausible)
                    continue;
                if (this_offset == 0)
                    return vtable;
                if (!fallback)
                    fallback = vtable;
            }
        }
    }
    return fallback;
}

// Finds functions writing the econ vtable (C7 /0, imm32 == vtable): the
// constructor is among them. Entries are recovered by walking back to the
// preceding int3 padding and sorted by distance to the write (ctors write
// the vtable early).
void find_ctor_candidates(State& s) {
    s.ctor_candidate_count = 0;
    if (!s.econ_vtable || !s.client || !s.client_span)
        return;
    const auto wanted = reinterpret_cast<std::uintptr_t>(s.econ_vtable);
    struct Candidate {
        void* entry;
        std::size_t distance;
    };
    std::array<Candidate, 16> found{};
    int total = 0;
    for (std::size_t i = 0; i + 6 <= s.client_span; ++i) {
        if (std::to_integer<unsigned>(s.client[i]) != 0xC7)
            continue;
        const unsigned modrm = std::to_integer<unsigned>(s.client[i + 1]);
        const unsigned mod = (modrm >> 6) & 3;
        const unsigned reg = (modrm >> 3) & 7;
        const unsigned rm = modrm & 7;
        if (mod == 3 || reg != 0)
            continue;
        std::size_t p = i + 2;
        if (rm == 4)
            ++p; // SIB
        if (mod == 0) {
            if (rm == 5)
                p += 4; // disp32
        } else if (mod == 1) {
            p += 1; // disp8
        } else {
            p += 4; // disp32
        }
        if (p + 4 > s.client_span)
            continue;
        if (read_at<std::uintptr_t>(s.client, static_cast<std::ptrdiff_t>(p)) != wanted)
            continue;
        std::size_t e = i;
        while (e > 0 && std::to_integer<unsigned>(s.client[e - 1]) != 0xCC)
            --e;
        if (i - e > 0x400)
            continue;
        void* entry = s.client + e;
        bool dup = false;
        for (int k = 0; k < total; ++k)
            dup = dup || found[std::size_t(k)].entry == entry;
        if (!dup && total < 16)
            found[std::size_t(total++)] = {entry, i - e};
    }
    for (int a = 0; a < total; ++a)
        for (int b = a + 1; b < total; ++b)
            if (found[std::size_t(b)].distance < found[std::size_t(a)].distance)
                std::swap(found[std::size_t(a)], found[std::size_t(b)]);
    const int keep = std::min(total, 8);
    for (int k = 0; k < keep; ++k)
        s.ctor_candidates[std::size_t(k)] = found[std::size_t(k)].entry;
    s.ctor_candidate_count = keep;
}

bool validate_ctor_candidate(State& s, void* fn) {
    if (!fn || !s.econ_vtable)
        return false;
    void* scratch = engine::invoke<void*>(s.allocator, 1, kEconViewSize);
    if (!scratch)
        return false;
    std::memset(scratch, 0, kEconViewSize);
    reinterpret_cast<void(__thiscall*)(void*)>(fn)(scratch);
    const bool ok = read_at<void*>(scratch, 0) == s.econ_vtable;
    if (ok)
        free_econ_view(s, scratch, false);
    else
        engine::invoke<void>(s.allocator, 5, scratch);
    return ok;
}

// Locates a live embedded CEconItemView (held weapon via the cosmetic
// entity offsets) and learns the view vtable, header words and the true
// definition-index offset from it. Read-only except one validated
// GetStaticData call on the identified view.
bool discover_live_view(State& s) {
    ++s.live_tries;
    const bool loud = s.live_tries <= 5;
    if (!s.have_fields || !s.engine_client || !s.entity_list || !s.client) {
        if (loud)
            engine::debug_log_line("preview: live stop=no-bindings try=%d fields=%d ec=%p el=%p",
                                   s.live_tries, s.have_fields ? 1 : 0, s.engine_client,
                                   s.entity_list);
        return false;
    }
    const int index = engine::invoke<std::int32_t>(s.engine_client, 12);
    if (index <= 0 || index > 1024) {
        if (loud)
            engine::debug_log_line("preview: live stop=bad-index try=%d idx=%d", s.live_tries,
                                   index);
        return false;
    }
    void* player = engine::invoke<void*>(s.entity_list, 3, index);
    if (!player) {
        if (loud)
            engine::debug_log_line("preview: live stop=no-player try=%d idx=%d", s.live_tries,
                                   index);
        return false;
    }
    const std::uint32_t handle = read_at<std::uint32_t>(player, s.fields.active_weapon);
    if (handle == 0xFFFFFFFF) {
        if (loud)
            engine::debug_log_line("preview: live stop=no-handle try=%d player=%p", s.live_tries,
                                   player);
        return false;
    }
    void* weapon = engine::invoke<void*>(s.entity_list, 4, handle);
    if (!weapon) {
        if (loud)
            engine::debug_log_line("preview: live stop=no-weapon try=%d handle=%08x",
                                   s.live_tries, handle);
        return false;
    }
    const std::uint16_t weapon_def = read_at<std::uint16_t>(weapon, s.fields.definition);
    if (!weapon_def || weapon_def > 6000) {
        if (loud)
            engine::debug_log_line("preview: live stop=bad-wdef try=%d weapon=%p wdef=%d",
                                   s.live_tries, weapon, weapon_def);
        return false;
    }
    const auto lo = reinterpret_cast<std::uintptr_t>(s.client);
    auto in_span = [&](const void* pointer) {
        const auto at = reinterpret_cast<std::uintptr_t>(pointer);
        return s.client_span != 0 && at >= lo && at < lo + s.client_span;
    };
    // Candidate view bases: attribute-list anchor first (view+580 in two
    // independent public layouts), then definition-index anchors.
    std::array<std::ptrdiff_t, 5> bases{{s.fields.attributes - 576, s.fields.attributes - 580,
                                         s.fields.attributes - 584, s.fields.definition - 490,
                                         s.fields.definition - 0x1D8}};
    for (const auto base_off : bases) {
        if (base_off < 0)
            continue;
        std::byte* view = static_cast<std::byte*>(weapon) + base_off;
        void* vt = read_at<void*>(view, 0);
        if (!in_span(vt))
            continue;
        std::ptrdiff_t def_off = -1;
        for (const auto cand : kDefIndexCandidates) {
            if (read_at<std::uint16_t>(view, cand) == weapon_def) {
                def_off = cand;
                break;
            }
        }
        if (def_off < 0)
            continue;
        std::ptrdiff_t iface_off = -1;
        for (const auto off :
             {std::ptrdiff_t(0x0C), std::ptrdiff_t(0x08), std::ptrdiff_t(0x10)}) {
            void* cand_vt = read_at<void*>(view, off);
            if (!in_span(cand_vt))
                continue;
            auto** table = static_cast<void***>(cand_vt);
            if (!in_span(table[12]))
                continue;
            void* defn = engine::invoke<void*>(view + off, 12); // GetStaticData
            if (defn && read_at<std::int16_t>(defn, 8) == static_cast<std::int16_t>(weapon_def)) {
                iface_off = off;
                break;
            }
        }
        if (iface_off < 0)
            continue;
        s.econ_vtable = vt;
        s.live_def_offset = def_off;
        s.live_iface_offset = iface_off;
        std::memcpy(s.econ_header.data(), view, s.econ_header.size());
        s.have_header = true;
        engine::debug_log_line(
            "preview: live view def=%d base=%d def_off=%d iface_off=%d vt=%p", weapon_def,
            static_cast<int>(base_off), static_cast<int>(def_off),
            static_cast<int>(iface_off), vt);
        return true;
    }
    engine::debug_log_line("preview: live view not found wdef=%d def_abs=%d attr_abs=%d",
                           weapon_def, static_cast<int>(s.fields.definition),
                           static_cast<int>(s.fields.attributes));
    return false;
}

// Resolves a usable econ-view construction path (render thread): pattern
// ctor -> scanned candidates -> live-view header -> manual construction.
bool ensure_ctor(State& s) {
    if (s.ctor_validated)
        return s.econ_ctor != nullptr || s.econ_vtable != nullptr;
    if (s.econ_ctor &&
        (s.econ_vtable == nullptr || validate_ctor_candidate(s, s.econ_ctor))) {
        s.ctor_validated = true;
        return true;
    }
    if (s.econ_ctor) {
        engine::debug_log_line("preview: pattern econ ctor %p failed validation",
                               s.econ_ctor);
        s.econ_ctor = nullptr;
    }
    for (int i = 0; i < s.ctor_candidate_count; ++i) {
        void* candidate = s.ctor_candidates[std::size_t(i)];
        const bool ok = validate_ctor_candidate(s, candidate);
        engine::debug_log_line("preview: ctor candidate %d %p valid=%d", i, candidate,
                               ok ? 1 : 0);
        if (ok) {
            s.econ_ctor = candidate;
            s.ctor_validated = true;
            return true;
        }
    }
    if (discover_live_view(s)) {
        s.ctor_validated = true;
        return true;
    }
    return s.econ_vtable != nullptr;
}

bool in_span_of(const void* pointer, const std::byte* base, std::size_t span) {
    const auto at = reinterpret_cast<std::uintptr_t>(pointer);
    const auto lo = reinterpret_cast<std::uintptr_t>(base);
    return base != nullptr && span != 0 && at >= lo && at < lo + span;
}

bool materials_valid(const State& s, void* owner) {
    const int count = read_at<int>(owner, 16);
    if (count <= 0 || count > 64)
        return false;
    void** data = read_at<void**>(owner, 4);
    if (!data || !data[0])
        return false;
    auto** table = *static_cast<void***>(data[0]);
    if (!table)
        return false;
    // Generated materials are CCustomMaterial (materialsystem.dll), and
    // their vtable slot 5 is just a ready-flag byte that only the render
    // pass sets — presence of a sane object/vtable is the real gate.
    return in_span_of(table, s.client, s.client_span) ||
           in_span_of(table, s.msys, s.msys_span);
}

void log_vtable_class(const State& s, void** table) {
    auto in_any = [&](const void* pointer) {
        return in_span_of(pointer, s.client, s.client_span) ||
               in_span_of(pointer, s.msys, s.msys_span);
    };
    if (!table || !in_any(table))
        return;
    void* col = table[-1];
    if (!in_any(col)) {
        engine::debug_log_line("preview: matdiag class=(no COL)");
        return;
    }
    void* descriptor = read_at<void*>(col, 12);
    if (!in_any(descriptor)) {
        engine::debug_log_line("preview: matdiag class=(bad desc)");
        return;
    }
    const char* name = static_cast<const char*>(descriptor) + 8;
    char buffer[128];
    std::size_t i = 0;
    for (; i + 1 < sizeof(buffer); ++i) {
        const char c = name[i];
        if (c == '\0' || c < 32 || c > 126)
            break;
        buffer[i] = c;
    }
    buffer[i] = '\0';
    engine::debug_log_line("preview: matdiag class=%s", buffer);
}

void set_attribute(void* view, void* fn, const char* name, float value) {
    if (!view || !fn)
        return;
    void* attributes = static_cast<std::byte*>(view) + kEconAttributesOffset;
    // The client takes the attribute list in ECX, the name on the stack and
    // the float value in XMM2 (CAttributeList::SetOrAddAttributeValueByName).
    // Every operand is referenced in the template and ECX is loaded
    // explicitly: the old "+c" form never materialised ECX (the operand was
    // unused in the template), so the setter crashed on a null this.
    asm volatile("movl %0, %%ecx\n\t"
                 "movss %2, %%xmm2\n\t"
                 "pushl %3\n\t"
                 "call *%1\n\t"
                 :
                 : "r"(attributes), "r"(fn), "m"(value), "r"(name)
                 : "memory", "cc", "ecx", "edx", "eax", "xmm0", "xmm1", "xmm2", "xmm3",
                   "xmm4", "xmm5");
}

IDirect3DTexture9* current_raw_texture(State& s) {
    if (!s.render_target)
        return nullptr;
    auto** handles = read_at<void**>(s.render_target, 0x50);
    if (!handles || !handles[0])
        return nullptr;
    return static_cast<IDirect3DTexture9*>(read_at<void*>(handles[0], 0xC));
}

bool ensure_render_target(State& s) {
    if (s.render_target)
        return s.rt_raw != nullptr;
    bool* flag = nullptr;
    bool saved = false;
    if (s.rt_alloc_disable_field >= 0 && s.material_system) {
        flag = reinterpret_cast<bool*>(static_cast<std::byte*>(s.material_system) +
                                       s.rt_alloc_disable_field);
        saved = *flag;
        *flag = false;
    }
    engine::invoke<void>(s.material_system, 94); // BeginRenderTargetAllocation
    const int format = engine::invoke<int>(s.material_system, 36); // GetBackBufferFormat
    // CreateNamedRenderTargetTextureEx(name, w, h, RT_SIZE_NO_CHANGE=0,
    // format, MATERIAL_RT_DEPTH_SHARED=0, CLAMPS|CLAMPT, HDR)
    s.render_target = engine::invoke<void*>(s.material_system, 97, "skeet_preview", kRtWidth,
                                            kRtHeight, 0, format, 0, 0x4 | 0x8, 0x1);
    engine::invoke<void>(s.material_system, 136); // FinishRenderTargetAllocation
    if (flag)
        *flag = saved;
    if (!s.render_target)
        return false;
    const int actual_w = engine::invoke<int>(s.render_target, 3);
    const int actual_h = engine::invoke<int>(s.render_target, 4);
    s.rt_raw = current_raw_texture(s);
    engine::debug_log_line("preview: rt=%p actual=%dx%d raw=%p", s.render_target, actual_w,
                           actual_h, static_cast<void*>(s.rt_raw));
    if (actual_w != kRtWidth || actual_h != kRtHeight || !s.rt_raw) {
        s.render_target = nullptr;
        s.rt_raw = nullptr;
        return false;
    }
    s.backend_index = s.backend->register_external_texture(s.rt_raw, kRtWidth, kRtHeight);
    engine::debug_log_line("preview: rt created tex=%p raw=%p idx=%d fmt=%d", s.render_target,
                           s.rt_raw, static_cast<int>(s.backend_index), format);
    return true;
}

bool rebuild(State& s, std::int32_t def, std::int32_t paint, float wear, std::int32_t seed) {
    void* owner = nullptr;
    void* definition = nullptr;
    void* view = nullptr;
    bool view_manual = false;
    void* previous_view = s.econ_view;
    if (s.paint_ready) {
        if (!ensure_ctor(s))
            return false;
        view = engine::invoke<void*>(s.allocator, 1, kEconViewSize); // IMemAlloc::Alloc
        if (!view)
            return false;
        if (s.econ_ctor) {
            reinterpret_cast<void(__thiscall*)(void*)>(s.econ_ctor)(view);
        } else {
            // Manual construction: the real constructor only zeroes the
            // CUtlVector members and sets scalars; zeroed memory plus the
            // vtable is equivalent for material generation.
            std::memset(view, 0, kEconViewSize);
            if (s.have_header) {
                write_at<void*>(view, 0, read_at<void*>(s.econ_header.data(), 0));
                write_at<void*>(view, s.live_iface_offset,
                                read_at<void*>(s.econ_header.data(), s.live_iface_offset));
                write_at<void*>(view, kEconMaterialsOffset,
                                read_at<void*>(s.econ_header.data(), kEconMaterialsOffset));
            } else {
                write_at<void*>(view, 0, s.econ_vtable);
            }
            view_manual = true;
        }
        void* iface = static_cast<std::byte*>(view) +
                      (s.have_header ? s.live_iface_offset : kEconInterfaceOffset);
        bool calibrated = false;
        std::array<std::ptrdiff_t, 2> cand_offsets = kDefIndexCandidates;
        if (s.live_def_offset > 0) {
            cand_offsets = {s.live_def_offset, kDefIndexCandidates[0]};
            if (s.live_def_offset == kDefIndexCandidates[0])
                cand_offsets = {s.live_def_offset, kDefIndexCandidates[1]};
        }
        for (const auto offset : cand_offsets) {
            const auto saved = read_at<std::uint16_t>(view, offset);
            write_at<std::uint16_t>(view, offset, static_cast<std::uint16_t>(def));
            void* candidate = engine::invoke<void*>(iface, 12); // GetStaticData
            const std::int16_t idx =
                candidate ? read_at<std::int16_t>(candidate, 8) : std::int16_t(-1);
            if (idx == def) {
                definition = candidate;
                calibrated = true;
                break;
            }
            write_at<std::uint16_t>(view, offset, saved);
        }
        if (!calibrated) {
            engine::debug_log_line("preview: def-index calibrate failed def=%d", def);
            free_econ_view(s, view, view_manual);
            return false;
        }
        if (s.econ_set_attr) {
            set_attribute(view, s.econ_set_attr, "set item texture prefab",
                          static_cast<float>(paint));
            set_attribute(view, s.econ_set_attr, "set item texture seed",
                          static_cast<float>(seed));
            set_attribute(view, s.econ_set_attr, "set item texture wear", wear);
        }
        reinterpret_cast<void(__thiscall*)(void*, bool, std::uint16_t, std::int32_t)>(
            s.econ_update)(view, false, std::uint16_t(0xffff), 9);
        if (s.econ_update_b)
            reinterpret_cast<void(__thiscall*)(void*)>(s.econ_update_b)(view);
        owner = static_cast<std::byte*>(view) + kEconMaterialsOffset;
        const bool mats_ok = materials_valid(s, owner);
        if (!s.materials_logged) {
            const int count = read_at<int>(owner, 16);
            engine::debug_log_line(
                "preview: def=%d paint=%d wear=%.3f materials=%d valid=%d manual=%d", def,
                paint, static_cast<double>(wear), count, mats_ok ? 1 : 0,
                view_manual ? 1 : 0);
            void** elements = read_at<void**>(owner, 4);
            void* mat0 = elements ? elements[0] : nullptr;
            void** mat_table = mat0 ? *static_cast<void***>(mat0) : nullptr;
            engine::debug_log_line(
                "preview: matdiag data=%p mat0=%p vtbl=%p flag20=%d w4=%08x w8=%08x w12=%08x",
                elements, mat0, mat_table,
                mat0 ? read_at<unsigned char>(mat0, 0x20) : -1,
                read_at<unsigned>(owner, 4), read_at<unsigned>(owner, 8),
                read_at<unsigned>(owner, 12));
            log_vtable_class(s, mat_table);
            s.materials_logged = true;
        }
        if (!mats_ok) {
            free_econ_view(s, view, view_manual);
            return false;
        }
    }
    if (!definition) {
        if (view)
            free_econ_view(s, view, view_manual);
        return false;
    }
    // CEconItemDefinition::GetDisplayModel (vtable slot 39)
    const char* path = engine::invoke<const char*>(definition, 39);
    if (!path || std::strlen(path) < 10 || path[0] != 'm' || !std::strstr(path, ".mdl")) {
        engine::debug_log_line("preview: bad display path def=%d path=%s", def,
                               path ? path : "(null)");
        if (view)
            free_econ_view(s, view, view_manual);
        return false;
    }
    const int handle = engine::invoke<int>(s.model_cache, 10, path); // MDLCache::FindMDL
    if (handle < 0) {
        engine::debug_log_line("preview: FindMDL failed def=%d path=%s", def, path);
        if (view)
            free_econ_view(s, view, view_manual);
        return false;
    }
    if (!s.merged) {
        s.merged = engine::invoke<void*>(s.allocator, 1, kMergedMdlSize);
        if (!s.merged) {
            engine::invoke<void>(s.model_cache, 12, handle);
            if (view)
                free_econ_view(s, view, view_manual);
            return false;
        }
        reinterpret_cast<void(__thiscall*)(void*)>(s.mdl_create)(s.merged);
    }
    engine::invoke<void>(s.merged, 5, handle, owner, nullptr); // C_MergedMDL::SetMDL
    // diag24 probe: fields Draw actually gates on (verified in
    // 0x109AEFD0): model index word +0x40 (!=0xFFFF), material count
    // +0x6E0, scale float +0x674 written by SetMDL.
    engine::debug_log_line(
        "preview: merged idx=%04x matcount=%d matelems=%p scale=%.3f econ=%p flag678=%d",
        read_at<std::uint16_t>(s.merged, 0x40), read_at<int>(s.merged, 0x6E0),
        read_at<void*>(s.merged, 0x6E8), static_cast<double>(read_at<float>(s.merged, 0x674)),
        read_at<void*>(s.merged, 0x67C), read_at<std::uint8_t>(s.merged, 0x678));
    engine::invoke<void>(s.model_cache, 12, handle);           // MDLCache::Release
    if (previous_view && previous_view != view)
        free_econ_view(s, previous_view, s.econ_manual);
    s.econ_view = view;
    s.econ_manual = view_manual;
    // Framing from the studio hull (hull_min @0x5C, hull_max @0x68).
    s.center = Vec3{};
    s.radius = 25.f;
    if (auto* hdr = engine::invoke<void*>(s.model_cache, 48, handle)) { // LockStudioHdr
        const Vec3 mins = read_at<Vec3>(hdr, 0x5C);
        const Vec3 maxs = read_at<Vec3>(hdr, 0x68);
        engine::invoke<void>(s.model_cache, 49, handle); // UnlockStudioHdr
        const Vec3 span{maxs.x - mins.x, maxs.y - mins.y, maxs.z - mins.z};
        const float len = std::sqrt(span.x * span.x + span.y * span.y + span.z * span.z);
        if (len > 1.f && len < 1000.f && std::isfinite(len)) {
            s.center = Vec3{(mins.x + maxs.x) * 0.5f, (mins.y + maxs.y) * 0.5f,
                            (mins.z + maxs.z) * 0.5f};
            s.radius = len * 0.5f;
        }
    }
    // diag24: the build-time setup_bones call is REMOVED. The resolved
    // function (0x109AEED0) takes a bone matrix argument; calling it
    // with no args fed it stack garbage and poisoned the bone cache
    // Draw later consumed. Draw sets bones up internally per frame
    // (0x109AD370 with our matrix), so no call is needed here.
    s.flip_pitch =
        (def >= 500 && def <= 600) || def == 41 || def == 42 || def == 59;
    s.cur_def = def;
    s.cur_paint = paint;
    s.cur_wear = wear;
    s.cur_seed = seed;
    engine::debug_log_line("preview: built def=%d paint=%d path=%s radius=%.1f", def, paint,
                           path, static_cast<double>(s.radius));
    return true;
}

bool render_frame(State& s) {
    ++s.render_frames;
    if (!ensure_render_target(s))
        return false;
    if (!s.cubemap)
        s.cubemap = engine::invoke<void*>(s.material_system, 91, "editor/cubemap.hdr",
                                          "Cube Map", false, 0); // FindTexture
    void* ctx = engine::invoke<void*>(s.material_system, 115); // GetRenderContext
    if (!ctx)
        return false;
    if (s.render_frames == 1) {
        log_vtable_class(s, *static_cast<void***>(ctx));
        log_vtable_class(s, *static_cast<void***>(s.studio_render));
        log_vtable_class(s, *static_cast<void***>(s.model_render));
    }
    // CMatRendack garbage as
    // its object (diag19 crash at 0x3C296), EndRender and Release.
    engine::invoke<void>(ctx, 2); // BeginRender
    if (s.render_frames <= 3)
        engine::debug_log_line("preview: frame %d begin ok ctx=%p", s.render_frames, ctx);
    engine::invoke<void>(ctx, 118, s.render_target); // PushRenderTargetAndViewport
    if (s.render_frames <= 3)
        engine::debug_log_line("preview: frame %d pushrt ok", s.render_frames);
    if (s.cubemap)
        engine::invoke<void>(ctx, 5, s.cubemap); // BindLocalCubemap
    // diag23: paint the RT a distinctive blue before drawing. If the
    // panel still shows black afterwards, the texture we sample is not
    // the one being rendered into; if it turns blue, the pipe works
    // and the model itself is missing/unlit. Slot79=ClearColor4ub
    // (thunk to the ms-internal clear setter) and slot12=
    // ClearBuffers(bool,bool,bool) — both verified by disasm.
    engine::invoke<void>(ctx, 79, 40, 60, 180, 255); // ClearColor4ub
    if (s.render_frames <= 3)
        engine::debug_log_line("preview: frame %d bind ok cubemap=%p", s.render_frames,
                               s.cubemap);
    const float dist = std::max(8.f, s.radius * 3.4f);
    ViewSetup view{};
    view.x = view.x_old = 0;
    view.y = view.y_old = 0;
    view.width = view.width_old = kRtWidth;
    view.height = view.height_old = kRtHeight;
    view.fov = 40.f;
    view.fov_viewmodel = 40.f;
    view.origin = Vec3{-dist, 0.f, 0.f};
    view.angles = Vec3{0.f, 0.f, 0.f};
    view.z_near = 2.f;
    view.z_far = 1000.f;
    view.z_near_vm = 2.f;
    view.z_far_vm = 1000.f;
    view.aspect = float(kRtWidth) / float(kRtHeight);
    view.motion_blur_mode = 2; // matches CViewSetup::Init default at +0x100
    view.bloom_tonemap = true; // byte +0x148 = 4, the Init default
    // IVRenderView slot 45 is this build's Push3DView: verified offline
    // via the genuine client call site (CCSViewRender helper 0x103A3F00
    // calls [vtable+0xB4] with (ctx, &setup, 0, target, extra)) and the
    // engine thunk at slot45 jmp [CRender+0x64] -> CRender slot25
    // (0x10129110, ret 0x14). It copies the CViewSetup fields into a
    // 0x210-byte view-stack entry (copier 0x10128DF0: fov@+0xB0,
    // origin@+0xB8, angles@+0xC4 — exactly our struct layout). Passing
    // target=nullptr makes Push3DView take the context's current render
    // target (ctx slot7), which is the RT we pushed above — the same
    // the client does. Slots 49 (1-arg matrix copy, ret 4) and 50
    // (unrelated overload) were both wrong: diag20/21 rendered black.
    engine::invoke<void>(s.render_view, 45, ctx, &view, 0, (void*)nullptr,
                         (void*)nullptr);
    if (s.render_frames <= 3)
        engine::debug_log_line("preview: frame %d push3d ok fov=%.1f origin=%.1f/%.1f/%.1f",
                               s.render_frames, view.fov, view.origin.x, view.origin.y,
                               view.origin.z);
    engine::invoke<void>(ctx, 12, 1, 1, 0); // ClearBuffers(color, depth, stencil)
    if (s.render_frames <= 3) {
        void* cur = engine::invoke<void*>(ctx, 7); // GetRenderTarget
        engine::debug_log_line("preview: frame %d cur_rt=%p want=%p clear ok", s.render_frames,
                               cur, s.render_target);
    }
    // NOTE(diag20): ClearColor4ub/ClearBuffers/SetLightingOrigin context
    // slots are not yet verified for this build and are skipped this
    // round; the staged logs localize any remaining crash to one call.
    static constexpr float kAmbient[24] = {
        0.45f, 0.45f, 0.45f, 1.f, 0.45f, 0.45f, 0.45f, 1.f, 0.45f, 0.45f, 0.45f, 1.f,
        0.45f, 0.45f, 0.45f, 1.f, 0.45f, 0.45f, 0.45f, 1.f, 0.45f, 0.45f, 0.45f, 1.f};
    engine::invoke<void>(s.studio_render, 20, kAmbient);          // SetAmbientLightColors2
    engine::invoke<void>(s.studio_render, 22, 0, (void*)nullptr); // SetLocalLights2
    engine::invoke<void>(s.model_render, 24, true);               // SuppressEngineLighting
    if (s.render_frames <= 3)
        engine::debug_log_line("preview: frame %d lights ok", s.render_frames);
    const float yaw = s.yaw_deg * 0.01745329252f;
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    float rot[3][3];
    if (s.flip_pitch) {
        rot[0][0] = cy;  rot[0][1] = sy;  rot[0][2] = 0.f;
        rot[1][0] = sy;  rot[1][1] = -cy; rot[1][2] = 0.f;
        rot[2][0] = 0.f; rot[2][1] = 0.f; rot[2][2] = -1.f;
    } else {
        rot[0][0] = cy;  rot[0][1] = -sy; rot[0][2] = 0.f;
        rot[1][0] = sy;  rot[1][1] = cy;  rot[1][2] = 0.f;
        rot[2][0] = 0.f; rot[2][1] = 0.f; rot[2][2] = 1.f;
    }
    float matrix[3][4];
    for (int i = 0; i < 3; ++i) {
        matrix[i][0] = rot[i][0];
        matrix[i][1] = rot[i][1];
        matrix[i][2] = rot[i][2];
    }
    const float* c = &s.center.x;
    for (int i = 0; i < 3; ++i)
        matrix[i][3] = -(rot[i][0] * c[0] + rot[i][1] * c[1] + rot[i][2] * c[2]);
    engine::invoke<void>(s.merged, 0, matrix); // C_MergedMDL::Draw
    if (s.render_frames <= 2)
        engine::debug_log_line("preview: frame %d draw ok", s.render_frames);
    engine::invoke<void>(s.model_render, 24, false);
    engine::invoke<void>(s.render_view, 46, ctx); // PopView (CRender slot26, 1 arg)
    if (s.render_frames <= 3)
        engine::debug_log_line("preview: frame %d popview ok", s.render_frames);
    engine::invoke<void>(ctx, 120); // PopRenderTargetAndViewport
    if (s.render_frames <= 3)
        engine::debug_log_line("preview: frame %d poprt ok", s.render_frames);
    engine::invoke<void>(ctx, 3); // EndRender
    if (s.render_frames <= 3)
        engine::debug_log_line("preview: frame %d end ok", s.render_frames);
    // diag23 pixel probe: read the finished RT back. corner = the clear
    // color we just painted; center = where the weapon should be.
    // center==corner -> nothing drawn; center==black -> drawn unlit.
    if (s.render_frames <= 3) {
        if (IDirect3DTexture9* raw = current_raw_texture(s)) {
            D3DLOCKED_RECT lr{};
            const HRESULT hr = raw->LockRect(0, &lr, nullptr, D3DLOCK_READONLY);
            if (SUCCEEDED(hr)) {
                const auto* row_c = static_cast<const std::byte*>(lr.pBits) +
                                    lr.Pitch * (kRtHeight / 2) + (kRtWidth / 2) * 4;
                const auto* row_k = static_cast<const std::byte*>(lr.pBits) + lr.Pitch * 4 + 16;
                std::uint32_t center = 0, corner = 0;
                std::memcpy(&center, row_c, 4);
                std::memcpy(&corner, row_k, 4);
                engine::debug_log_line("preview: frame %d probe hr=0x%lx corner=%08x center=%08x",
                                       s.render_frames, (unsigned long)hr, corner, center);
                raw->UnlockRect(0);
            } else {
                engine::debug_log_line("preview: frame %d probe lock failed hr=0x%lx",
                                       s.render_frames, (unsigned long)hr);
            }
        }
    }
    if (IDirect3DTexture9* raw = current_raw_texture(s)) {
        if (raw != s.rt_raw) {
            s.rt_raw = raw;
            s.backend->set_external_texture(s.backend_index, raw);
        }
    }
    if (s.backend_index != UINT32_MAX && !s.texture_logged) {
        engine::debug_log_line("preview: first frame rendered idx=%d raw=%p",
                               static_cast<int>(s.backend_index), s.rt_raw);
        s.texture_logged = true;
    }
    return s.backend_index != UINT32_MAX;
}

} // namespace

void preview_attach(client::ClientRuntimeStorage& storage,
                    const client::EngineRuntimeBindings& engine, ui::RendererBackend& backend) {
    State& s = state();
    if (s.attached)
        return;
    s.attached = true;
    s.backend = &backend;
    auto& data = storage.data();
    auto cell = [&data](std::uint32_t address) { return data.native_cell<void*>(address); };
    // Discovery-table cells: 0x4346A4E0 holds VMaterialSystem080 and
    // 0x4346790C holds VEngineRenderView014. (0x43468260 is the debug
    // overlay and 0x4346A624 a view provider — using either as the
    // material system made every slot call land on the wrong object.)
    s.material_system = cell(0x4346A4E0);
    void* ms_alt = cell(0x43468260);
    if (!s.material_system)
        s.material_system = ms_alt;
    s.render_view = cell(0x4346790C);
    void* rv_alt = cell(0x4346A624);
    if (!s.render_view)
        s.render_view = rv_alt;
    s.studio_render = cell(0x43468A4C);
    s.model_render = cell(0x43468974);
    s.model_cache = cell(0x43469330);
    {
        const auto core = engine.interfaces.core();
        s.engine_client = core.engine_client;
        s.entity_list = core.entity_list;
    }
    s.fields = native_cosmetic_offsets(storage.offsets().globals);
    s.have_fields = true;
    engine::debug_log_line("preview: fields def=%d attr=%d active=%d ec=%p el=%p",
                           static_cast<int>(s.fields.definition),
                           static_cast<int>(s.fields.attributes),
                           static_cast<int>(s.fields.active_weapon), s.engine_client,
                           s.entity_list);
    if (auto* tier0 = GetModuleHandleW(L"tier0.dll")) {
        if (auto* slot = GetProcAddress(tier0, "g_pMemAlloc"))
            s.allocator = *reinterpret_cast<void**>(reinterpret_cast<void*>(slot));
    }
    s.client = reinterpret_cast<std::byte*>(GetModuleHandleW(L"client.dll"));
    s.client_span = s.client ? module_span(s.client) : 0;
    if (auto* ms = GetModuleHandleW(L"materialsystem.dll")) {
        s.msys = reinterpret_cast<std::byte*>(ms);
        s.msys_span = module_span(s.msys);
    }
    void* mdl_create = nullptr;
    void* setup_bones = nullptr;
    void* econ_ctor = nullptr;
    void* econ_update = nullptr;
    void* econ_update_b = nullptr;
    void* econ_set_attr = nullptr;
    if (s.client) {
        static constexpr std::uint8_t kMdlCreate[] = {0x53, 0x8B, 0xD9, 0x56, 0x57, 0x8D, 0x4B,
                                                      0x04, 0xC7, 0x03, 0xCC, 0xCC, 0xCC, 0xCC,
                                                      0xE8, 0xCC, 0xCC, 0xCC, 0xCC, 0x6A};
        static constexpr std::uint8_t kSetupBones[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x14, 0x83,
                                                       0x3D, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0x53};
        static constexpr std::uint8_t kEconCtorSite[] = {
            0xE8, 0xCC, 0xCC, 0xCC, 0xCC, 0x8B, 0x4D, 0xCC, 0xC7, 0x87, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x85, 0xC9, 0x74, 0xCC, 0xE8, 0xCC, 0xCC, 0xCC, 0xCC, 0x8B,
            0xC8, 0x85, 0xC9, 0x75, 0xCC};
        static constexpr std::uint8_t kEconUpdateSite[] = {
            0xE8, 0xCC, 0xCC, 0xCC, 0xCC, 0xA1, 0xCC, 0xCC, 0xCC, 0xCC, 0xB9, 0xCC, 0xCC, 0xCC,
            0xCC, 0x57, 0xFF, 0x50, 0xCC, 0x8B, 0xCF, 0xE8, 0xCC, 0xCC, 0xCC, 0xCC, 0x5F, 0x5E,
            0x5B, 0x8B, 0xE5, 0x5D, 0xC3};
        static constexpr std::uint8_t kEconAttrSite[] = {
            0x75, 0xCC, 0x85, 0xC0, 0x0F, 0x84, 0xCC, 0xCC, 0xCC, 0xCC, 0x8B, 0x86, 0xCC, 0xCC,
            0xCC, 0xCC, 0x85, 0xC0, 0x7E, 0xCC, 0x66, 0x0F, 0x6E, 0xD0, 0x8D, 0x8F, 0xCC, 0xCC,
            0xCC, 0xCC, 0x0F, 0x5B, 0xD2, 0x68, 0xCC, 0xCC, 0xCC, 0xCC, 0xE8, 0xCC, 0xCC, 0xCC,
            0xCC, 0x8B, 0x8F, 0xCC, 0xCC, 0xCC, 0xCC, 0x85, 0xC9, 0x74, 0xCC, 0x8B, 0x01, 0x6A,
            0xCC, 0xFF, 0x10};
        static constexpr std::uint8_t kRtAllocSite[] = {0x80, 0xB9, 0xCC, 0xCC,
                                                        0xCC, 0xCC, 0xCC, 0x74, 0x0F};
        mdl_create = find_unique(s.client, kMdlCreate, sizeof(kMdlCreate));
        setup_bones = find_unique(s.client, kSetupBones, sizeof(kSetupBones));
        int ctor_hits = 0;
        {
            // C_EconItemView default ctor entry, extracted from the exact
            // client.dll this build runs against (unique hit). The three
            // imm32 gaps are the relocated vtable addresses it writes.
            static constexpr std::uint8_t kEconCtorFn[] = {
                0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8, 0x83, 0xEC, 0x0C, 0xB8, 0xFF, 0xFF,
                0x00, 0x00, 0x53, 0x56, 0x57, 0x8B, 0xF9, 0xC7, 0x47, 0x04, 0xCC, 0xCC,
                0xCC, 0xCC, 0xC7, 0x07, 0xCC, 0xCC, 0xCC, 0xCC, 0xC7, 0x47, 0x04, 0xCC,
                0xCC, 0xCC, 0xCC, 0x66, 0x89, 0x47, 0x08};
            econ_ctor = find_unique(s.client, kEconCtorFn, sizeof(kEconCtorFn));
            if (econ_ctor)
                ctor_hits = 1;
            static constexpr std::uint8_t kEconCtorHead[] = {
                0xE8, 0xCC, 0xCC, 0xCC, 0xCC, 0x8B, 0x4D, 0xCC, 0xC7, 0x87, 0x00, 0x00,
                0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
            static constexpr std::uint8_t kEconCtorMid[] = {
                0xE8, 0xCC, 0xCC, 0xCC, 0xCC, 0x8B, 0x4D, 0xCC, 0xC7, 0x87, 0x00, 0x00,
                0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x85, 0xC9, 0x74, 0xCC};
            if (!econ_ctor)
                econ_ctor = resolve_call_sites(s.client, s.client_span, kEconCtorSite,
                                               sizeof(kEconCtorSite), 0, ctor_hits);
            if (!econ_ctor)
                econ_ctor = resolve_call_sites(s.client, s.client_span, kEconCtorMid,
                                               sizeof(kEconCtorMid), 0, ctor_hits);
            if (!econ_ctor)
                econ_ctor = resolve_call_sites(s.client, s.client_span, kEconCtorHead,
                                               sizeof(kEconCtorHead), 0, ctor_hits);
            engine::debug_log_line("preview: econ ctor=%p hits=%d vtable_hint=%p",
                                   econ_ctor, ctor_hits,
                                   econ_ctor ? ctor_vtable_hint(s.client, s.client_span,
                                                               econ_ctor)
                                             : nullptr);
        }
        {
            int hits = 0;
            econ_update = resolve_call_sites(s.client, s.client_span, kEconUpdateSite,
                                             sizeof(kEconUpdateSite), 0, hits);
            engine::debug_log_line("preview: econ update=%p hits=%d", econ_update, hits);
            int hits_b = 0;
            econ_update_b = resolve_call_sites(s.client, s.client_span, kEconUpdateSite,
                                               sizeof(kEconUpdateSite), 21, hits_b);
            engine::debug_log_line("preview: econ update_b=%p hits=%d", econ_update_b, hits_b);
        }
        {
            int hits = 0;
            econ_set_attr = resolve_call_sites(s.client, s.client_span, kEconAttrSite,
                                               sizeof(kEconAttrSite), 38, hits);
            engine::debug_log_line("preview: econ attr=%p hits=%d", econ_set_attr, hits);
        }
        if (auto* site = find_unique(s.client, kRtAllocSite, sizeof(kRtAllocSite)))
            s.rt_alloc_disable_field = read_at<std::int32_t>(site, 2);
    }
    s.mdl_create = mdl_create;
    s.setup_bones = setup_bones;
    s.econ_ctor = econ_ctor;
    s.econ_update = econ_update;
    s.econ_update_b = econ_update_b;
    s.econ_set_attr = econ_set_attr;
    s.econ_vtable = find_econ_vtable(s.client, s.client_span);
    find_ctor_candidates(s);
    engine::debug_log_line("preview: econ vtable=%p ctor_candidates=%d first=%p",
                           s.econ_vtable, s.ctor_candidate_count,
                           s.ctor_candidate_count ? s.ctor_candidates[0] : nullptr);
    s.paint_ready = econ_update != nullptr && s.allocator != nullptr &&
                    (econ_ctor != nullptr || s.econ_vtable != nullptr ||
                     (s.engine_client != nullptr && s.entity_list != nullptr && s.have_fields));
    s.ready = mdl_create != nullptr && s.material_system != nullptr &&
              s.render_view != nullptr && s.studio_render != nullptr &&
              s.model_render != nullptr && s.model_cache != nullptr &&
              s.allocator != nullptr && s.client != nullptr && s.paint_ready;
    engine::debug_log_line(
        "preview: ready=%d paint=%d ms=%p (%p) rv=%p (%p) sr=%p mr=%p mc=%p alloc=%p "
        "create=%p bones=%p ctor=%p upd=%p attr=%p rtfield=%d",
        s.ready ? 1 : 0, s.paint_ready ? 1 : 0, s.material_system, ms_alt, s.render_view,
        rv_alt, s.studio_render, s.model_render, s.model_cache, s.allocator, mdl_create,
        setup_bones, econ_ctor, econ_update, econ_set_attr,
        static_cast<int>(s.rt_alloc_disable_field));
    auto vtbl = [](void* object) {
        return object ? *static_cast<void***>(object) : nullptr;
    };
    engine::debug_log_line("preview: vtables ms=%p rv=%p sr=%p mr=%p mc=%p",
                           vtbl(s.material_system), vtbl(s.render_view), vtbl(s.studio_render),
                           vtbl(s.model_render), vtbl(s.model_cache));
}

std::int32_t preview_texture(std::int32_t definition, std::int32_t paint, float wear,
                             std::int32_t seed) {
    State& s = state();
    if (!s.attached || !s.ready || !s.backend)
        return -1;
    paint = std::max(paint, 0);
    const bool same = definition == s.cur_def && paint == s.cur_paint && wear == s.cur_wear &&
                      seed == s.cur_seed;
    if (!same) {
        if (definition == s.fail_def && paint == s.fail_paint && wear == s.fail_wear &&
            seed == s.fail_seed)
            return -1;
        if (!rebuild(s, definition, paint, wear, seed)) {
            s.fail_def = definition;
            s.fail_paint = paint;
            s.fail_wear = wear;
            s.fail_seed = seed;
            return -1;
        }
    }
    const auto now = std::chrono::steady_clock::now();
    if (s.tick_started) {
        const float dt = std::chrono::duration<float>(now - s.last_tick).count();
        s.yaw_deg += dt * 28.f;
        if (s.yaw_deg >= 360.f)
            s.yaw_deg -= 360.f;
    }
    s.last_tick = now;
    s.tick_started = true;
    if (!render_frame(s))
        return -1;
    return static_cast<std::int32_t>(s.backend_index);
}

} // namespace skeet::skins
