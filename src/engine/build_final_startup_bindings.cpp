#include "skeet/engine/build_final_startup_bindings.hpp"
#include "skeet/engine/overlay_build.hpp"
#include "skeet/engine/debug_log.hpp"
#include <cstring>
#include <initializer_list>
#include <cstdio>
#include <stdexcept>
#include <vector>

namespace skeet::engine {
namespace {
template <class T> T read(const std::byte* bytes, std::size_t offset = 0) {
    T value;
    std::memcpy(&value, bytes + offset, sizeof value);
    return value;
}
void require(bool value, const char* message) {
    if (!value)
        throw std::runtime_error(message);
}
struct Image {
    std::byte* base;
    std::uint32_t size, text_begin, text_size;
    std::uint32_t data_begin = 0, data_size = 0;
    void code(std::uint32_t offset, std::initializer_list<int> pattern) const {
        require(offset >= text_begin && pattern.size() <= text_size &&
                    offset - text_begin <= text_size - pattern.size(),
                "Final startup instruction exceeds its module text");
        std::size_t index = 0;
        for (int value : pattern) {
            if (value >= 0 && base[offset + index] != std::byte(value)) {
                char message[192];
                std::snprintf(
                    message, sizeof message,
                    "Final startup offset mismatch: module %p + 0x%08X, expected %02X, got %02X",
                    static_cast<void*>(base), offset + static_cast<std::uint32_t>(index),
                    static_cast<unsigned>(value), std::to_integer<unsigned>(base[offset + index]));
                throw std::runtime_error(message);
            }
            ++index;
        }
    }
    bool contains(const void* pointer, std::size_t length) const {
        const auto first = reinterpret_cast<std::uintptr_t>(base),
                   address = reinterpret_cast<std::uintptr_t>(pointer);
        return address >= first && length <= size && address - first <= size - length;
    }
    const std::byte* find(std::initializer_list<int> pattern) const {
        const std::byte* found = nullptr;
        if (pattern.size() > text_size)
            return nullptr;
        for (std::uint32_t offset = text_begin;
             offset - text_begin <= text_size - pattern.size(); ++offset) {
            std::size_t index = 0;
            bool matches = true;
            for (int value : pattern) {
                if (value >= 0 && base[offset + index] != std::byte(value)) {
                    matches = false;
                    break;
                }
                ++index;
            }
            if (matches) {
                require(!found, "Final startup instruction pattern is ambiguous");
                found = base + offset;
            }
        }
        return found;
    }
    // Collect every match instead of throwing on the second one. Overlay
    // patterns are tried as a family of Steam codegen variants; ambiguity
    // is resolved by validating the decoded operands, and an ambiguous
    // loose variant must not abort the search before a specific variant
    // or an operand-validated candidate can win.
    std::vector<const std::byte*> find_all(std::initializer_list<int> pattern) const {
        std::vector<const std::byte*> matches;
        if (pattern.size() > text_size)
            return matches;
        for (std::uint32_t offset = text_begin;
             offset - text_begin <= text_size - pattern.size(); ++offset) {
            std::size_t index = 0;
            bool matches_pattern = true;
            for (int value : pattern) {
                if (value >= 0 && base[offset + index] != std::byte(value)) {
                    matches_pattern = false;
                    break;
                }
                ++index;
            }
            if (matches_pattern)
                matches.push_back(base + offset);
        }
        return matches;
    }
    const std::byte* unique(std::initializer_list<int> pattern) const {
        const auto found = find(pattern);
        require(found != nullptr, "A required final startup instruction pattern is absent");
        return found;
    }
};
Image checked(void* pointer, std::uint32_t nt_offset, std::uint32_t timestamp, std::uint32_t size,
              std::uint32_t checksum) {
    auto* const base = static_cast<std::byte*>(pointer);
    require(base && read<std::uint16_t>(base) == 0x5A4D &&
                read<std::uint32_t>(base, 0x3C) == nt_offset,
            "Unsupported final startup DOS/NT layout");
    const auto* const nt = base + nt_offset;
    require(read<std::uint32_t>(nt) == 0x4550 && read<std::uint16_t>(nt, 4) == 0x14C &&
                read<std::uint16_t>(nt, 0x14) == 0xE0 && read<std::uint16_t>(nt, 0x18) == 0x10B &&
                read<std::uint32_t>(nt, 8) == timestamp && read<std::uint32_t>(nt, 0x50) == size &&
                read<std::uint32_t>(nt, 0x58) == checksum,
            "Unsupported final startup module build");
    Image result{base, size, 0, 0};
    unsigned found = 0;
    const auto sections = read<std::uint16_t>(nt, 6);
    require(sections && sections <= 16, "Final startup PE section count is invalid");
    for (unsigned index = 0; index < sections; ++index) {
        const auto* section = nt + 0xF8 + index * 40;
        if (!std::memcmp(section, ".text\0\0\0", 8)) {
            result.text_begin = read<std::uint32_t>(section, 12);
            result.text_size = read<std::uint32_t>(section, 8);
            require(result.text_size && result.text_begin < size &&
                        result.text_size <= size - result.text_begin &&
                        (read<std::uint32_t>(section, 36) & 0x60000000u) == 0x60000000u,
                    "Final startup text extent or protection differs");
            ++found;
        }
    }
    require(found == 1, "Final startup module has no unique executable text section");
    return result;
}
Image checked_overlay(void* pointer) {
    auto* const base = static_cast<std::byte*>(pointer);
    const auto identity = require_overlay_build_identity(base);
    Image result{base, identity.image_size, 0, 0};
    unsigned found = 0;
    for (unsigned index = 0; index < identity.section_count; ++index) {
        const auto* section = base + identity.section_table_offset + index * 40;
        if (!std::memcmp(section, ".text\0\0\0", 8)) {
            result.text_begin = read<std::uint32_t>(section, 12);
            result.text_size = read<std::uint32_t>(section, 8);
            require(result.text_size && result.text_begin < identity.image_size &&
                        result.text_size <= identity.image_size - result.text_begin &&
                        (read<std::uint32_t>(section, 36) & 0x60000000u) == 0x60000000u,
                    "Final startup overlay text extent or protection differs");
            ++found;
        } else if (!std::memcmp(section, ".data\0\0\0", 8)) {
            result.data_begin = read<std::uint32_t>(section, 12);
            result.data_size = read<std::uint32_t>(section, 8);
            require(result.data_size && result.data_begin < identity.image_size &&
                        result.data_size <= identity.image_size - result.data_begin,
                    "Final startup overlay data extent differs");
        }
    }
    require(found == 1, "Final startup overlay has no unique executable text section");
    return result;
}
}
BuildFinalStartupBindings initialize_build_final_startup_bindings(NativeDataImage& data) {
    const auto client =
        checked(data.native_cell<void*>(0x4346A55Cu), 0x150, 0x65272025, 0x5509000, 0xFA635F);
    const auto engine =
        checked(data.native_cell<void*>(0x43468D20u), 0x150, 0x64EE7E86, 0x39C0000, 0x64174E);
    const auto overlay = checked_overlay(data.native_cell<void*>(0x43468D08u));
    debug_log_line(
        "final bindings: client=%p engine=%p overlay=%p overlay_text=[0x%X,+0x%X) "
        "overlay_data=[0x%X,+0x%X)",
        static_cast<void*>(client.base), static_cast<void*>(engine.base),
        static_cast<void*>(overlay.base), overlay.text_begin, overlay.text_size,
        overlay.data_begin, overlay.data_size);
    client.code(0x3DC9B0, {0x55, 0x8B, 0xEC, 0x8B, 0x55, 8,    0x83, 0xEC, 0x1C, 0xF6,
                           0x42, 0x1C, 1,    0x0F, 0x84, 0x85, 0,    0,    0,    0x8B,
                           0x4A, 0x1C, 0x8B, 0xC1, 0xD1, 0xE8, 0xA8, 1,    0x74, 0x7A});
    client.code(0x3DCA1D, {0x8D, 0x88, -1, -1, -1, -1, 0xF3, 0x0F, 0x11, 0x45, 0xE4});
    const auto feedback = read<std::uint32_t>(client.base + 0x3DCA1F);
    require(feedback >= 0x14 && feedback < 0x20000,
            "Final player feedback field is outside the supported entity layout");
    // The real decoder uses a36-byte record selected from its type word. The
    // final float callback is its field+8 in the first record at52B268.
    engine.code(0x1FFDC4, {0x8B, 0x42, 8, 0x56, 0x52, 0x8D, 4, 0xC0, 0x8B, 4, 0x85, -1, -1, -1, -1,
                           0xFF, 0xD0});
    const auto table = read<std::byte*>(engine.base + 0x1FFDCF);
    require(table == engine.base + 0x52B268, "Final float decoder table operand differs");
    engine.code(0x1FD950,
                {0x55, 0x8B, 0xEC, 0x56, 0x8B, 0x75, 8, 0x8B, 0x56, 0x34, 0x8B, 0x4E, 0x30, 0xE8});
    auto** const float_slot = reinterpret_cast<void**>(table + 8);
    // The stream operand is a module-global slot, so a genuine candidate
    // must decode to an address inside this image's .data (falling back to
    // the whole image if no .data section was recorded). Candidates from
    // every Steam codegen variant are collected and operand-validated
    // instead of taking the first loose signature that matches: a loose
    // variant matching several sites must not abort the search, and a
    // variant whose trailing bytes changed must not either. The operand
    // follows 8B 0D, so its offset depends on the matched prefix.
    const auto in_overlay_storage = [&](const void* pointer) {
        const auto address = reinterpret_cast<std::uintptr_t>(pointer);
        const auto first = reinterpret_cast<std::uintptr_t>(overlay.base);
        if (overlay.data_size) {
            const auto begin = first + overlay.data_begin;
            return overlay.data_size >= sizeof(void*) && address >= begin &&
                   address - begin <= overlay.data_size - sizeof(void*);
        }
        return overlay.contains(pointer, sizeof(void*));
    };
    struct ReturnVariant {
        std::initializer_list<int> pattern;
        std::size_t stream_operand;
    };
    static constexpr ReturnVariant return_variants[]{
        // Original verified layout (trailing compare register generalized).
        {{0x3D, -1, -1, -1, -1, 0x73, 0x1A, 0x68, -1, -1, -1, -1, 0xE8, -1, -1, -1, -1, 0x8B,
          0x0D, -1, -1, -1, -1, 0x83, 0xC4, 4, 0x8B, 1, 0x6A, 0, 0xFF, 0x50, 0x14, 0x3B, -1,
          0x3C},
         19},
        // Supplied generic layout: the ADD ESP / MOV EAX,[ECX] block is
        // wildcarded and the trailing compare uses the other register pair.
        {{0x3D, -1, -1, -1, -1, 0x73, -1, 0x68, -1, -1, -1, -1, 0xE8, -1, -1, -1, -1, 0x8B, 0x0D,
          -1, -1, -1, -1, 0x83, 0xC4, -1, -1, -1, 0x6A, -1, 0xFF, 0x50, -1, 0x3B, 0x5F},
         19},
        // Supplied specific layout with an extra byte before JA rel8.
        {{0x3D, -1, -1, -1, -1, -1, 0x73, 0x1A, 0x68, -1, -1, -1, -1, 0xE8, -1, -1, -1, -1, 0x8B,
          0x0D, -1, -1, -1, -1, 0x83, 0xC4, 4, 0x8B, 1, 0x6A, 0, 0xFF, 0x50, 0x14, 0x3B, -1,
          0x3C},
         20},
        // Core fallback: only the stable CMP/JA/PUSH/CALL/MOV prefix, with
        // the trailing instructions left to operand validation.
        {{0x3D, -1, -1, -1, -1, 0x73, -1, 0x68, -1, -1, -1, -1, 0xE8, -1, -1, -1, -1, 0x8B, 0x0D,
          -1, -1, -1, -1},
         19},
    };
    const std::byte* returned = nullptr;
    void** stream = nullptr;
    bool return_ambiguous = false;
    std::size_t return_raw = 0, return_rejected = 0;
    for (std::size_t variant_index = 0; variant_index < sizeof(return_variants) / sizeof(return_variants[0]);
         ++variant_index) {
        const auto& variant = return_variants[variant_index];
        std::size_t variant_raw = 0, variant_accepted = 0;
        for (const auto* candidate : overlay.find_all(variant.pattern)) {
            ++return_raw;
            ++variant_raw;
            auto** const candidate_stream = read<void**>(candidate + variant.stream_operand);
            if (!in_overlay_storage(candidate_stream)) {
                ++return_rejected;
                continue;
            }
            ++variant_accepted;
            debug_log_line(
                "return candidate variant=%zu site_rva=0x%IX stream_slot=%p stream_rva=0x%IX "
                "*stream_slot=%p",
                variant_index,
                static_cast<std::size_t>(candidate - overlay.base),
                static_cast<void*>(candidate_stream),
                static_cast<std::size_t>(reinterpret_cast<std::uintptr_t>(candidate_stream) -
                                         reinterpret_cast<std::uintptr_t>(overlay.base)),
                *candidate_stream);
            if (!returned) {
                returned = candidate;
                stream = candidate_stream;
            } else if (candidate_stream != stream) {
                return_ambiguous = true;
            }
        }
        debug_log_line("return variant %zu summary raw=%zu accepted=%zu", variant_index,
                       variant_raw, variant_accepted);
    }
    debug_log_line("return search done raw=%zu rejected=%zu ambiguous=%d chosen=%s", return_raw,
                   return_rejected, return_ambiguous ? 1 : 0, returned ? "yes" : "no");
    if (!returned || return_ambiguous) {
        char message[256];
        std::snprintf(message, sizeof message,
                      "A required final startup overlay return pattern is absent or ambiguous "
                      "(raw matches: %zu, rejected operands: %zu, ambiguous: %d)",
                      return_raw, return_rejected, return_ambiguous ? 1 : 0);
        throw std::runtime_error(message);
    }
    // The first xref form is the original one. Some Steam builds use the
    // other destination register and a different trailing opcode; its operand
    // still starts immediately after the two-byte MOV opcode. Prefer a
    // uniquely operand-validated first form, fall back to the second form.
    const std::byte* overlay_reference = nullptr;
    const auto* matrix = static_cast<const std::byte*>(nullptr);
    bool xref_ambiguous = false;
    std::size_t xref_raw = 0;
    const auto collect_xref = [&](std::initializer_list<int> pattern, const char* label) {
        bool any = false;
        for (const auto* candidate : overlay.find_all(pattern)) {
            ++xref_raw;
            const auto* const candidate_matrix = read<const std::byte*>(candidate + 2);
            if (!in_overlay_storage(candidate_matrix))
                continue;
            any = true;
            debug_log_line(
                "xref candidate form=%s site_rva=0x%IX matrix_slot=%p matrix_rva=0x%IX "
                "*matrix_slot=%p",
                label, static_cast<std::size_t>(candidate - overlay.base),
                static_cast<const void*>(candidate_matrix),
                static_cast<std::size_t>(reinterpret_cast<std::uintptr_t>(candidate_matrix) -
                                         reinterpret_cast<std::uintptr_t>(overlay.base)),
                candidate_matrix && in_overlay_storage(candidate_matrix)
                    ? *reinterpret_cast<void* const*>(candidate_matrix)
                    : nullptr);
            if (!matrix) {
                overlay_reference = candidate;
                matrix = candidate_matrix;
            } else if (candidate_matrix != matrix) {
                xref_ambiguous = true;
            }
        }
        return any;
    };
    if (!collect_xref({0x89, 0x1D, -1, -1, -1, -1, 0xF3, 0x0F, 0x10, 0x83}, "EBX/83"))
        collect_xref({0x89, 0x3D, -1, -1, -1, -1, 0xF3, 0x0F, 0x10, 0x87}, "EDI/87");
    debug_log_line("xref search done raw=%zu ambiguous=%d chosen=%s", xref_raw,
                   xref_ambiguous ? 1 : 0, overlay_reference ? "yes" : "no");
    if (!overlay_reference || xref_ambiguous) {
        char message[256];
        std::snprintf(message, sizeof message,
                      "A required final startup overlay xref is absent or ambiguous "
                      "(raw matches: %zu, ambiguous: %d)",
                      xref_raw, xref_ambiguous ? 1 : 0);
        throw std::runtime_error(message);
    }
    require(in_overlay_storage(stream) && in_overlay_storage(matrix),
            "Final overlay operands do not refer to their actual module storage");
    {
        const auto* previous_43468350 = data.native_cell<const std::byte*>(0x43468350u);
        debug_log_line(
            "publishing cells: 43468350 previous=%p (prev_rva=0x%IX) new_matrix=%p "
            "(new_rva=0x%IX) same=%d feedback=0x%X float_slot=%p returned_rva=0x%IX "
            "stream_rva=0x%IX",
            static_cast<const void*>(previous_43468350),
            previous_43468350
                ? static_cast<std::size_t>(reinterpret_cast<std::uintptr_t>(previous_43468350) -
                                           reinterpret_cast<std::uintptr_t>(overlay.base))
                : 0,
            static_cast<const void*>(matrix),
            static_cast<std::size_t>(reinterpret_cast<std::uintptr_t>(matrix) -
                                     reinterpret_cast<std::uintptr_t>(overlay.base)),
            previous_43468350 == matrix ? 1 : 0, feedback, static_cast<void*>(float_slot),
            static_cast<std::size_t>(returned - overlay.base),
            static_cast<std::size_t>(reinterpret_cast<std::uintptr_t>(stream) -
                                     reinterpret_cast<std::uintptr_t>(overlay.base)));
    }
    data.native_cell<const std::byte*>(0x4346D540u) = client.base + 0x3DC9B0;
    data.native_cell<void**>(0x43476A40u) = float_slot;
    data.native_cell<const std::byte*>(0x43468D94u) = returned;
    data.native_cell<const std::byte*>(0x43468350u) = matrix;
    // These two static masks precede the actual final XOR publication. They
    // are native data, not retained instructions or captured entity pointers.
    data.native_cell<std::uint32_t>(0x434689D0u) = 0x74108329u ^ (feedback - 0x14u);
    data.native_cell<std::uint32_t>(0x434691E0u) = 0x0C5D8DD5u ^ feedback;
    return {client.base + 0x3DCA1D, feedback, float_slot, returned, stream};
}
} //namespace skeet::engine
