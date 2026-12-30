#include "skeet/engine/build_skin_bindings.hpp"
#include "skeet/engine/debug_log.hpp"
#include "skeet/engine/interface_call.hpp"
#include "skeet/engine/rtti.hpp"
#include "skeet/skins/native_entity_cosmetics.hpp"
#include "skeet/skins/native_schema.hpp"
#include "skeet/skins/native_agents.hpp"
#include "skeet/skins/refresh.hpp"
#include <array>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace skeet::engine {
namespace {
struct CodeRecipe {
    std::uint32_t cell, rva;
    std::array<std::int16_t, 64> pattern;
};
constexpr std::array<CodeRecipe, 7> functions{{
    {0x43467040u, 0x70ADB0u, {{0x55, 0x8B, 0xEC, 0x53, 0x56, 0x57, 0x8B, 0xF9, 0x8B, 0x87, 0x98,
                               0x02, 0x00, 0x00, 0x83, 0xF8, 0xFF, 0x74, 0x28, 0x8B, 0x9F, 0x8C,
                               0x02, 0x00, 0x00, 0x8B, 0x75, 0x08, 0x0F, 0x1F, 0x40, 0x00, 0x8D,
                               0x0C, 0x40, 0x8B, 0x54, 0xCB, 0x10, 0x3B, 0xD6, 0x7E, 0x05, 0x8B,
                               0x04, 0xCB, 0xEB, 0x06, 0x7D, 0x09, 0x8B, 0x44, 0xCB, 0x04, 0x83,
                               0xF8, 0xFF, 0x75, 0xE5, 0x85, 0xC0, 0x78, 0x43, 0x3B}}},
    {0x4346A884u, 0x2A78A0u, {{0x55, 0x8B, 0xEC, 0x53, 0x8B, 0x5D, 0x08, 0x8B, 0xC3, 0x56, 0x57,
                               0x8B, 0xF9, 0xC1, 0xE0, 0x04, 0x8D, 0x77, 0x04, 0x03, 0xF0, 0x8B,
                               0x0E, 0x85, 0xC9, 0x0F, 0x84, 0x81, 0x00, 0x00, 0x00, 0xC7, 0x45,
                               0x08, 0xFF, 0xFF, 0xFF, 0xFF, 0x8D, 0x55, 0x08, 0x8B, 0x01, 0x52,
                               0xFF, 0x50, 0x04, 0x8B, 0x46, 0x04, 0x51, 0x8B, 0xCC, 0xC1, 0xE0,
                               0x10, 0x0B, 0xC3, 0x89, 0x01, 0x8B, 0xCF, 0x8B, 0x07}}},
    {0x43468E88u, 0x2A77E0u, {{0x55, 0x8B, 0xEC, 0x51, 0x53, 0x8B, 0x99, 0x0C, 0x00, 0x02, 0x00,
                               0x89, 0x4D, 0xFC, 0x56, 0x57, 0x85, 0xDB, 0x75, 0x20, 0x68, -1,
                               -1,   -1,   -1,   0xFF, 0x15, -1,   -1,   -1,   -1,   0x8B, 0x45,
                               0x08, 0x83, 0xC4, 0x04, 0xC7, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0x5F,
                               0x5E, 0x5B, 0x8B, 0xE5, 0x5D, 0xC2, 0x08, 0x00, 0x8B, 0x53, 0x08,
                               0x3B, 0xD3, 0x74, 0x2D, 0x8B, 0x43, 0x0C, 0x85, 0xD2}}},
    {0x4346D644u, 0x1E8100u, {{0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8, 0x83, 0xEC, 0x28, 0x56, 0x57,
                               0x8B, 0x7D, 0x08, 0x8B, 0xF1, 0x85, 0xFF, 0x74, 0x0B, 0x8B, 0x07,
                               0x8B, 0xCF, 0xFF, 0x50, 0x08, 0x8B, 0x00, 0xEB, 0x03, 0x83, 0xC8,
                               0xFF, 0x3B, 0x86, 0x08, 0x03, 0x00, 0x00, 0x0F, 0x84, 0x40, 0x01,
                               0x00, 0x00, 0x8B, 0x06, 0x8B, 0xCE, 0xFF, 0x50, 0x28, 0x8B, 0xCE,
                               0xF3, 0x0F, 0x7E, 0x00, 0x8B, 0x40, 0x08, 0x89, 0x44}}},
    {0x434688A4u, 0x215080u, {{0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8, 0x83, 0xEC, 0x2C, 0x53, 0x8B,
                               0xD9, 0x56, 0x57, 0x8B, 0x03, 0xFF, 0x90, 0xF0, 0x03, 0x00, 0x00,
                               0x8B, 0xF8, 0x89, 0x7C, 0x24, 0x0C, 0x85, 0xFF, 0x0F, 0x84, 0xA7,
                               0x03, 0x00, 0x00, 0x8B, 0x17, 0x8B, 0xCF, 0x8B, 0x92, 0x78, 0x02,
                               0x00, 0x00, 0xFF, 0xD2, 0x84, 0xC0, 0x0F, 0x84, 0x93, 0x03, 0x00,
                               0x00, 0x8B, 0x07, 0x8B, 0xCF, 0xFF, 0x90, 0x30, 0x04}}},
    {0x4346D64Cu, 0x4364D0u, {{0x53, 0x8B, 0xD9, 0x56, 0x57, 0x85, 0xDB, 0x74, 0x26, 0x33, 0xFF,
                               0x33, 0xF6, 0x0F, 0x1F, 0x00, 0xFF, 0xB6, -1,   -1,   -1,   -1,
                               0x53, 0xE8, 0xC4, 0x04, 0x56, 0x00, 0x83, 0xC4, 0x08, 0x85, 0xC0,
                               0x75, 0x15, 0x83, 0xC6, 0x14, 0x47, 0x81, 0xFE, 0x04, 0x06, 0x00,
                               0x00, 0x72, 0xE1, 0x5F, 0x5E, 0xB8, -1,   -1,   -1,   -1,   0x5B,
                               0xC3, 0x8D, 0x04, 0xBF, 0x5F, 0x5E, 0x8D, 0x04, 0x85}}},
    {0x4346A374u, 0x2D3A40u, {{0x55, 0x8B, 0xEC, 0x53, 0x8B, 0x5D, 0x08, 0x56, 0x57, 0x8B, 0xF9,
                               0x33, 0xF6, 0x39, 0x77, 0x28, 0x7E, 0x1E, 0x8B, 0x47, 0x1C, 0x8B,
                               0x0C, 0xB0, 0x8B, 0x01, 0xFF, 0x50, 0x30, 0x8B, 0xD3, 0x8B, 0xC8,
                               0xE8, 0x5A, 0x28, 0x6C, 0x00, 0x85, 0xC0, 0x74, 0x23, 0x46, 0x3B,
                               0x77, 0x28, 0x7C, 0xE2, 0x53, 0xFF, 0x77, 0x78, 0x68, -1,   -1,
                               -1,   -1,   0x6A, 0x01, 0xFF, 0x15, -1,   -1,   -1}}},
}};
constexpr std::array<CodeRecipe, 4> operands{{
    {0x43468C94u, 0x195F65u, {{0x8B, 0x3D, -1,   -1,   -1,   -1,   0x85, 0xFF, 0x74, 0x1D, 0x8B,
                               0x07, 0x8B, 0xCF, 0x8B, 0x80, 0x78, 0x02, 0x00, 0x00, 0xFF, 0xD0,
                               0x84, 0xC0, 0x74, 0x0D, 0x80, 0xBF, 0x4D, 0x1A, 0x01, 0x00, 0x00,
                               0x0F, 0x85, 0x9F, 0x02, 0x00, 0x00, 0x53, 0x8B, 0x5D, 0x0C, 0x83,
                               0xFB, 0x01, 0x0F, 0x8D, 0x91, 0x02, 0x00, 0x00, 0x8B, 0x45, 0x08,
                               0x8D, 0x3C, 0xDD, 0x00, 0x00, 0x00, 0x00, 0x2B, 0xFB}}},
    {0x43468994u, 0x20AF16u, {{0xB9, -1,   -1,   -1,   -1,   0xE8, 0x20, 0x8B, 0x0C, 0x00, 0x85,
                               0xC0, 0x0F, 0x84, 0x8C, 0x00, 0x00, 0x00, 0x83, 0xC0, 0xEC, 0x0F,
                               0x84, 0x83, 0x00, 0x00, 0x00, 0x80, 0xB8, 0x48, 0x01, 0x00, 0x00,
                               0x00, 0x74, 0x7A, 0x83, 0x3D, -1,   -1,   -1,   -1,   0x00, 0x74,
                               0x44, 0xA1, -1,   -1,   -1,   -1,   0xA8, 0x01, 0x75, 0x19, 0x6A,
                               0x00, 0x83, 0xC8, 0x01, 0xB9, -1,   -1,   -1,   -1}}},
    {0x43467EF4u, 0x4062E4u, {{0x8B, 0x3C, 0xB5, -1,   -1,   -1,   -1,   0x85, 0xFF, 0x75, 0x04,
                               0x32, 0xC0, 0xEB, 0x16, 0x8B, 0x07, 0x8B, 0xCF, 0xFF, 0x10, 0xB9,
                               0x00, 0x01, 0x00, 0x00, 0x66, 0x3B, 0xC1, 0x73, 0xEC, 0x8B, 0x07,
                               0x8B, 0xCF, 0xFF, 0x10, 0x0F, 0xB6, 0xC0, 0x89, 0x83, 0xFC, 0x04,
                               0x00, 0x00, 0x8B, 0x04, 0xB5, -1,   -1,   -1,   -1,   0x5F, 0x8B,
                               0x84, 0x83, 0x0C, 0x05, 0x00, 0x00, 0x89, 0x83, 0x00}}},
    {0x434670C4u, 0x3CBB2Bu, {{0xBA, -1,   -1,   -1,   -1,   0xB8, -1,   -1,   -1,   -1,   0x8B,
                               0x08, 0x83, 0x3C, 0x8A, 0x00, 0x74, 0x12, 0x83, 0xC0, 0x04, 0x3D,
                               -1,   -1,   -1,   -1,   0x7C, 0xEE, 0x51, 0x8B, 0xCE, 0xE8, 0x41,
                               0x8A, 0xDD, 0xFF, 0x5E, 0x5D, 0xC2, 0x04, 0x00, 0xCC, 0xCC, 0xCC,
                               0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xA1, -1,
                               -1,   -1,   -1,   0x56, 0x68, 0x90, 0x00, 0x00, 0x00}}},
}};
template <class T> T read(const std::byte* address) {
    T value;
    std::memcpy(&value, address, sizeof value);
    return value;
}
void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}
struct ClientImage {
    std::byte* base;
    bool contains(const void* pointer, std::size_t size, std::uint32_t rva,
                  std::uint32_t length) const noexcept {
        const auto address = reinterpret_cast<std::uintptr_t>(pointer);
        const auto begin = reinterpret_cast<std::uintptr_t>(base) + rva;
        return address >= begin && size <= length && address - begin <= length - size;
    }
    bool text(const void* pointer, std::size_t size) const noexcept {
        return contains(pointer, size, 0x1000u, 0xB38409u);
    }
    bool data(const void* pointer, std::size_t size) const noexcept {
        return contains(pointer, size, 0xDA1000u, 0x460C3E0u);
    }
    bool rdata(const void* pointer, std::size_t size) const noexcept {
        return contains(pointer, size, 0xB3A000u, 0x26629Cu);
    }
};
ClientImage checked(std::byte* module, NativeImageEnvironment images) {
    require(module && images.image_nt_header,
            "Skin binding discovery requires its client module and PE import");
    const auto* nt = images.image_nt_header(module);
    require(nt == module + 0x150 && read<std::uint16_t>(module) == 0x5A4Du &&
                read<std::uint32_t>(nt) == 0x4550u && read<std::uint16_t>(nt + 4) == 0x14Cu &&
                read<std::uint16_t>(nt + 6) == 7u && read<std::uint16_t>(nt + 0x14) == 0xE0u &&
                read<std::uint16_t>(nt + 0x18) == 0x10Bu &&
                read<std::uint32_t>(nt + 8) == 0x65272025u &&
                read<std::uint32_t>(nt + 0x50) == 0x5509000u &&
                read<std::uint32_t>(nt + 0x58) == 0xFA635Fu,
            "Unsupported skin client PE32 build");
    constexpr std::array<const char*, 3> names{".text", ".rdata", ".data"};
    constexpr std::array<std::array<std::uint32_t, 3>, 3> expected{
        {{0x1000u, 0xB38409u, 0x60000020u},
         {0xB3A000u, 0x26629Cu, 0x40000040u},
         {0xDA1000u, 0x460C3E0u, 0xC0000040u}}};
    for (std::size_t wanted = 0; wanted < names.size(); ++wanted) {
        std::array<char, 8> name{};
        std::memcpy(name.data(), names[wanted], std::strlen(names[wanted]));
        const std::byte* match = nullptr;
        for (std::size_t index = 0; index < 7; ++index) {
            const auto* section = nt + 0xF8 + index * 40;
            if (std::memcmp(section, name.data(), 8))
                continue;
            require(!match, "Duplicate skin client section");
            match = section;
        }
        const auto& value = expected[wanted];
        require(match && read<std::uint32_t>(match + 12) == value[0] &&
                    read<std::uint32_t>(match + 8) == value[1] &&
                    read<std::uint32_t>(match + 36) == value[2],
                "Unsupported skin client section fingerprint");
    }
    return {module};
}
const std::byte* unique(const ClientImage& image, const CodeRecipe& recipe) {
    const std::byte* found = nullptr;
    for (std::uint32_t offset = 0x1000u; offset <= 0xB39409u - recipe.pattern.size(); ++offset) {
        const auto* candidate = image.base + offset;
        bool matches = true;
        for (std::size_t i = 0; i < recipe.pattern.size(); ++i)
            if (recipe.pattern[i] >= 0 &&
                static_cast<unsigned char>(candidate[i]) != recipe.pattern[i]) {
                matches = false;
                break;
            }
        if (!matches)
            continue;
        require(!found, "Skin client instruction signature is ambiguous");
        found = candidate;
    }
    require(found == image.base + recipe.rva,
            "Skin client instruction signature is missing or unsupported");
    return found;
}
const void* operand(const ClientImage& image, const std::byte* instruction, std::size_t offset,
                    std::uint32_t expected, std::size_t size) {
    const auto* pointer = reinterpret_cast<const std::byte*>(
        std::uintptr_t(read<std::uint32_t>(instruction + offset)));
    require(pointer == image.base + expected && image.data(pointer, size),
            "Skin static operand has wrong client provenance");
    return pointer;
}
ClientClass* klass(void* client, const ClientImage& image, const char* name) {
    auto* value = find_client_class(client, netvar_name_hash(name));
    require(value && image.data(value, sizeof(ClientClass)) &&
                image.rdata(value->network_name, std::strlen(name) + 1) &&
                std::strcmp(value->network_name, name) == 0,
            "Required skin client class is unavailable");
    return value;
}
std::byte* random_export(std::byte* module, const char* name, NativeImageEnvironment images) {
    require(module != nullptr, "Skin random imports require the loaded vstdlib module");
    auto* value = resolve_pe_export(module, netvar_name_hash(name), 0, true, images);
    const auto* nt = images.image_nt_header(module);
    require(nt && read<std::uint16_t>(nt + 4) == 0x14Cu && read<std::uint16_t>(nt + 0x18) == 0x10Bu,
            "Skin random imports require vstdlib PE32");
    const auto* section = find_pe_section(nt, netvar_name_hash(".text"));
    require(section != nullptr, "Skin random imports require executable vstdlib text");
    const auto first = reinterpret_cast<std::uintptr_t>(module) + read<std::uint32_t>(section + 12);
    const auto address = reinterpret_cast<std::uintptr_t>(value);
    require(value && address >= first && address - first < read<std::uint32_t>(section + 8),
            "Genuine skin vstdlib export is unavailable");
    return value;
}
// Optional econ signatures for the inventory changer. Unlike the recipes
// above these never throw: an unmatched or ambiguous signature just leaves
// that entry null and the feature disabled. Byte patterns are the published
// legacy CS:GO inventory-changer recipes (client.dll, 2018 lineage); every
// hit must still be unique and land in the checked client image.
std::vector<int> parse_pattern(std::string_view text) {
    std::vector<int> pattern;
    for (std::size_t i = 0; i < text.size();) {
        while (i < text.size() && text[i] == ' ')
            ++i;
        if (i >= text.size())
            break;
        if (text[i] == '?') {
            pattern.push_back(-1);
            ++i;
            continue;
        }
        unsigned value = 0;
        bool ok = i + 1 < text.size();
        for (int digit = 0; ok && digit < 2; ++digit) {
            const char c = text[i + digit];
            value <<= 4;
            if (c >= '0' && c <= '9')
                value |= unsigned(c - '0');
            else if (c >= 'A' && c <= 'F')
                value |= unsigned(c - 'A' + 10);
            else if (c >= 'a' && c <= 'f')
                value |= unsigned(c - 'a' + 10);
            else
                ok = false;
        }
        if (!ok)
            return {};
        pattern.push_back(int(value));
        i += 2;
    }
    return pattern;
}
const std::byte* optional_unique(const ClientImage& image, std::string_view text) {
    const auto pattern = parse_pattern(text);
    if (pattern.empty() || pattern.size() > 0xB39409u - 0x1000u)
        return nullptr;
    const std::byte* found = nullptr;
    for (std::uint32_t offset = 0x1000u; offset <= 0xB39409u - pattern.size(); ++offset) {
        const auto* candidate = image.base + offset;
        bool matches = true;
        for (std::size_t i = 0; i < pattern.size(); ++i) {
            if (pattern[i] >= 0 &&
                static_cast<unsigned char>(candidate[i]) != pattern[i]) {
                matches = false;
                break;
            }
        }
        if (!matches)
            continue;
        if (found)
            return nullptr; // ambiguous: treat as unresolved
        found = candidate;
    }
    return found;
}
template <class T> T optional_function(const ClientImage& image, const char* text) {
    const auto* found = optional_unique(image, text);
    return found ? reinterpret_cast<T>(const_cast<std::byte*>(found)) : nullptr;
}
void** optional_global(const ClientImage& image, const char* text, std::size_t operand_offset) {
    const auto* found = optional_unique(image, text);
    if (!found)
        return nullptr;
    const auto* global =
        reinterpret_cast<const std::byte*>(read<std::uint32_t>(found + operand_offset));
    if (!image.data(global, sizeof(void*)))
        return nullptr;
    return const_cast<void**>(reinterpret_cast<void* const*>(global));
}
// Every match of a pattern, for the multi-variant fallbacks below: a
// variant only wins when exactly one match (AddEconItem) or exactly one
// distinct in-.text creator candidate (CreateEconItem) survives.
std::vector<const std::byte*> optional_all(const ClientImage& image, std::string_view text) {
    std::vector<const std::byte*> matches;
    const auto pattern = parse_pattern(text);
    if (pattern.empty() || pattern.size() > 0xB39409u - 0x1000u)
        return matches;
    for (std::uint32_t offset = 0x1000u; offset <= 0xB39409u - pattern.size(); ++offset) {
        const auto* candidate = image.base + offset;
        bool matches_here = true;
        for (std::size_t i = 0; i < pattern.size(); ++i) {
            if (pattern[i] >= 0 &&
                static_cast<unsigned char>(candidate[i]) != pattern[i]) {
                matches_here = false;
                break;
            }
        }
        if (matches_here)
            matches.push_back(candidate);
    }
    return matches;
}
// Legacy factory recipe: a long store/call sequence whose first field slot
// (match+3 in the published code) holds the creator entry point. The value
// is accepted only when it points back into this client's .text.
constexpr const char* kCreateEconItemPattern =
    "C7 45 ? ? ? ? ? C7 45 ? ? ? ? ? C7 45 ? ? ? ? ? C7 45 ? ? ? ? ? C7 45 ? ? ? ? ? "
    "C7 45 ? ? ? ? ? E8 ? ? ? ? 83 F8 FF 75 09 8D 45 E4 50 E8 ? ? ? ? 8D 45 E4 "
    "C7 45 ? ? ? ? ? 50 C7 45 ? ? ? ? ? C7 45 ? ? ? ? ? C7 45 ? ? ? ? ? C7 45 ? ? ? ? ? "
    "C7 45 ? ? ? ? ? E8 ? ? ? ? 83 F8 FF 75 09 8D 45 E4 50 E8 ? ? ? ? 8D 45 E4 "
    "C7 45 ? ? ? ? ? 50 C7 45 ? ? ? ? ? C7 45 ? ? ? ? ? C7 45 ? ? ? ? ? C7 45 ? ? ? ? ? "
    "C7 45 ? ? ? ? ? E8 ? ? ? ? 83 F8 FF 75 09 8D 45 E4 50 E8 ? ? ? ? 8D 45 E4";
// Fallback windows over the same store sequence for builds where the frame
// size, the [ebp-..] slots or the store count moved: shorter heads and
// wildcarded displacements/relative jumps. imm_offset is where that
// variant's first stored creator pointer lives. Unverified against the
// pinned client: each window must still yield exactly one distinct
// candidate pointing into .text before it is accepted.
struct CreateVariant {
    const char* pattern;
    std::size_t imm_offset;
};
constexpr std::array<CreateVariant, 5> kCreateVariants{{
    {"C7 45 ? ? ? ? ? C7 45 ? ? ? ? ? C7 45 ? ? ? ? ? C7 45 ? ? ? ? ? C7 45 ? ? ? ? ? "
     "C7 45 ? ? ? ? ? E8 ? ? ? ? 83 F8 FF 75 09 8D 45 E4 50 E8 ? ? ? ? 8D 45 E4",
     3},
    {"C7 45 ? ? ? ? ? C7 45 ? ? ? ? ? C7 45 ? ? ? ? ? C7 45 ? ? ? ? ? C7 45 ? ? ? ? ? "
     "C7 45 ? ? ? ? ? E8 ? ? ? ? 83 F8 FF 75 ? 8D 45 ? 50 E8 ? ? ? ? 8D 45 ?",
     3},
    {"C7 45 ? ? ? ? ? C7 45 ? ? ? ? ? C7 45 ? ? ? ? ? C7 45 ? ? ? ? ? "
     "E8 ? ? ? ? 83 F8 FF 75 ? 8D 45 ? 50",
     3},
    {"55 8B EC 83 EC ? 8D 45 ? C7 45 ? ? ? ? ?", 12},
    {"55 8B EC 83 EC ? 8D 45 ? C7 45 ? ? ? ? ? C7 45 ? ? ? ? ? C7 45 ? ? ? ? ? "
     "C7 45 ? ? ? ? ? C7 45 ? ? ? ? ? C7 45 ? ? ? ? ?",
     12},
}};
// AddEconItem prologue windows; adjust shifts a match that does not start
// at the function entry back to it. The stack-frame operand is wildcarded
// in the fallbacks because that is the byte that moved between builds.
struct AddVariant {
    const char* pattern;
    std::ptrdiff_t adjust;
};
constexpr std::array<AddVariant, 7> kAddVariants{{
    // client65272025: allocates the view (push 0x3F0) and resolves the
    // legacy allocator global before constructing it. The generic
    // prologue windows below stay as fallbacks for other builds; every
    // candidate still has to pass looks_like_add_econ_item().
    {"55 8B EC 83 E4 F8 51 A1 ? ? ? ? 53 56 8B F1 8B 08 57 68 F0 03 00 00 "
     "8B 01 FF 50 04 85 C0 74 0B 8B C8 E8 ? ? ? ? 8B F8 EB 02 33 FF 8B 5D 08 "
     "8B CE 53 57 E8 ? ? ? ? 84 C0 75 09",
     0},
    {"55 8B EC 83 E4 F8 A1 ? ? ? ? 83 EC 14 53 56 57 8B F9 8B 08", 0},
    {"55 8B EC 83 E4 F8 A1 ? ? ? ? 83 EC ? 53 56 57 8B F9 8B 08", 0},
    {"55 8B EC A1 ? ? ? ? 83 EC ? 53 56 57 8B F9 8B 08", 0},
    {"55 8B EC 83 E4 F8 83 EC ? A1 ? ? ? ? 53 56 57 8B F9 8B 08", 0},
    {"55 8B EC 83 E4 F8 A1 ? ? ? ? 81 EC ? ? ? ? 53 56 57 8B F9 8B 08", 0},
    {"83 E4 F8 A1 ? ? ? ? 83 EC ? 53 56 57 8B F9 8B 08", -3},
}};
// CPlayerInventory::AddEconItem inserts the freshly created view into the
// inventory-items CUtlVector at this+0x2C, which compiles to a
// `lea ecx,[reg+0x2C]` in the function head. A prologue-only lookalike can
// uniquely match a generic AddEconItem signature on some builds (a
// 1-argument `ret 4` setter did on client65272025) and must never be called
// with AddEconItem's four stack arguments.
bool looks_like_add_econ_item(const ClientImage& image, const std::byte* entry) {
    std::size_t window = 0x100;
    if (!image.text(entry, window))
        window = 0x40;
    const auto* bytes = reinterpret_cast<const unsigned char*>(entry);
    for (std::size_t i = 0; i + 2 < window; ++i) {
        if (bytes[i] != 0x8D)
            continue;
        const unsigned modrm = bytes[i + 1];
        if ((modrm & 0xC0) != 0x40 || (modrm & 0x07) == 0x04)
            continue; // require mod=01 disp8 without SIB
        if (bytes[i + 2] == 0x2C)
            return true;
    }
    return false;
}
InventoryChangerBindings inventory_bindings(const ClientImage& image) {
    InventoryChangerBindings bindings;
    bindings.set_dynamic_attribute_value =
        optional_function<InventoryChangerBindings::SetDynamicAttributeValue>(
            image, "55 8B EC 83 E4 F8 83 EC 3C 53 8B 5D 08 56 57 6A 00");
    bindings.get_item_schema =
        optional_function<InventoryChangerBindings::GetItemSchema>(image, "A1 ? ? ? ? 85 C0 75 53");
    int add_variant = -1;
    std::size_t add_matches = 0;
    for (std::size_t i = 0; i < kAddVariants.size() && !bindings.add_econ_item; ++i) {
        const auto& variant = kAddVariants[i];
        const auto matches = optional_all(image, variant.pattern);
        add_matches = matches.size();
        if (matches.size() != 1)
            continue;
        const auto* entry = matches[0] + variant.adjust;
        if (!image.text(entry, 1) || !looks_like_add_econ_item(image, entry))
            continue;
        bindings.add_econ_item =
            reinterpret_cast<InventoryChangerBindings::AddEconItem>(const_cast<std::byte*>(entry));
        add_variant = static_cast<int>(i);
    }
    if (!bindings.add_econ_item) {
        // Relational fallback: a caller checks the result with
        // test al,al / je right after the call (E8 rel32 84 C0 74 rel8).
        const auto matches = optional_all(image, "E8 ? ? ? ? 84 C0 74 ?");
        add_matches = matches.size();
        if (matches.size() == 1) {
            const auto* entry = matches[0] + 5 + read<std::int32_t>(matches[0] + 1);
            if (image.text(entry, 1) && *entry == std::byte{0x55} &&
                looks_like_add_econ_item(image, entry)) {
                bindings.add_econ_item =
                    reinterpret_cast<InventoryChangerBindings::AddEconItem>(
                        const_cast<std::byte*>(entry));
                add_variant = 6;
            }
        }
    }
    bindings.find_so_cache = optional_function<InventoryChangerBindings::FindSOCache>(
        image, "55 8B EC 83 E4 F8 83 EC 1C 0F 10 45 08");
    bindings.create_base_type_cache =
        optional_function<InventoryChangerBindings::CreateBaseTypeCache>(
            image, "55 8B EC 51 53 56 8B D9 8D 45 08");
    bindings.get_inventory_item_by_id =
        optional_function<InventoryChangerBindings::GetInventoryItemByID>(
            image, "55 8B EC 8B 55 08 83 EC 10 8B C2");
    bindings.get_soc_data = optional_function<InventoryChangerBindings::GetSOCData>(
        image, "55 8B EC 83 E4 F0 83 EC 18 56 8B F1 57 8B 86");
    bindings.get_item_definition = optional_function<InventoryChangerBindings::GetItemDefinition>(
        image, "55 8B EC 51 53 8B D9 8B 0D ? ? ? ? 56 57 8B B9 0C 10 00 00 85 FF");
    bindings.get_definition_loadout_slot =
        optional_function<InventoryChangerBindings::GetDefinitionLoadoutSlot>(
            image, "55 8B EC 8B 45 08 8D 50 FF 83 EA 01 83 FA 02 77 0B 8B 84 81 8C 02 00 00 5D C2 04 00");
    bindings.text_begin = image.base + 0x1000u;
    bindings.text_end = image.base + 0xB39409u;
    bindings.rdata_begin = image.base + 0xB3A000u;
    bindings.rdata_end = image.base + 0xB3A000u + 0x26629Cu;
    bindings.local_inventory_global = optional_global(image, "8B 3D ? ? ? ? 85 FF 74 1A", 2);
    bindings.gc_client_system_global = optional_global(image, "8B 0D ? ? ? ? 6A 00 83 EC 10", 2);
    const std::byte* create_match = nullptr;
    const std::byte* create_candidate = nullptr;
    int create_variant = -1;
    std::size_t create_matches = 0;
    // Verified heap creator for the pinned client, reversed offline from
    // the supplied client.dll. The factory allocates through the game
    // allocator global and tail-jumps (E9) into the CEconItem constructor:
    //   mov eax,[greg]; push 0x38; mov ecx,[eax]; mov eax,[ecx]
    //   call [eax+4]; test eax,eax; je fail; mov ecx,eax; jmp Ctor
    //   fail: xor eax,eax; ret
    // Thirteen other 0x38 factories share this shape, so a match only
    // counts when its jump target carries the constructor fingerprint
    //   [ecx]=0; eax=ecx; [ecx+4]=?; [ecx]=?; [ecx+4]=?
    // with all three stored pointers landing in .rdata. Exactly one
    // validated creator may survive; the legacy windows below are only a
    // fallback for other builds.
    {
        const auto creator_matches = optional_all(
            image, "A1 ? ? ? ? 6A 38 8B 08 8B 01 FF 50 04 85 C0 74 07 8B C8 E9 ? ? ? ? 33 C0 C3");
        const std::byte* only_creator = nullptr;
        bool ambiguous = false;
        for (const auto* match : creator_matches) {
            const auto* ctor = match + 25 + read<std::int32_t>(match + 21);
            if (!image.text(ctor, 28))
                continue;
            const auto byte_at = [&](std::size_t off) {
                return static_cast<unsigned char>(ctor[off]);
            };
            if (!(byte_at(0) == 0xC7 && byte_at(1) == 0x01 && byte_at(2) == 0x00 &&
                  byte_at(3) == 0x00 && byte_at(4) == 0x00 && byte_at(5) == 0x00 &&
                  byte_at(6) == 0x8B && byte_at(7) == 0xC1 && byte_at(8) == 0xC7 &&
                  byte_at(9) == 0x41 && byte_at(10) == 0x04 && byte_at(15) == 0xC7 &&
                  byte_at(16) == 0x01 && byte_at(21) == 0xC7 && byte_at(22) == 0x41 &&
                  byte_at(23) == 0x04))
                continue;
            bool imms_ok = true;
            for (const std::size_t imm_off : {11u, 17u, 24u}) {
                const auto* stored = reinterpret_cast<const std::byte*>(
                    std::uintptr_t(read<std::uint32_t>(ctor + imm_off)));
                if (!image.rdata(stored, sizeof(void*))) {
                    imms_ok = false;
                    break;
                }
            }
            if (!imms_ok)
                continue;
            if (!only_creator)
                only_creator = match;
            else if (match != only_creator)
                ambiguous = true;
        }
        if (!ambiguous && only_creator) {
            create_match = only_creator;
            create_candidate = only_creator;
            create_matches = creator_matches.size();
            create_variant = 6;
            bindings.create_econ_item =
                reinterpret_cast<InventoryChangerBindings::CreateEconItem>(
                    const_cast<std::byte*>(only_creator));
        }
    }
    // The published full-length window first; the shorter/generalized
    // windows only run when it yields no usable creator pointer.
    const std::array<CreateVariant, 1 + kCreateVariants.size()> create_windows{{
        {kCreateEconItemPattern, 3},
        kCreateVariants[0],
        kCreateVariants[1],
        kCreateVariants[2],
        kCreateVariants[3],
        kCreateVariants[4],
    }};
    for (std::size_t i = 0; i < create_windows.size() && !bindings.create_econ_item; ++i) {
        const auto matches = optional_all(image, create_windows[i].pattern);
        const std::byte* first_match = nullptr;
        const std::byte* only_candidate = nullptr;
        bool ambiguous = false;
        for (const auto* match : matches) {
            const auto* candidate =
                reinterpret_cast<const std::byte*>(read<std::uintptr_t>(match + create_windows[i].imm_offset));
            if (!image.text(candidate, 1))
                continue;
            if (!only_candidate) {
                only_candidate = candidate;
                first_match = match;
            } else if (candidate != only_candidate) {
                ambiguous = true;
            }
        }
        if (!ambiguous && only_candidate) {
            create_match = first_match;
            create_candidate = only_candidate;
            create_matches = matches.size();
            create_variant = static_cast<int>(i);
            bindings.create_econ_item =
                reinterpret_cast<InventoryChangerBindings::CreateEconItem>(
                    const_cast<std::byte*>(create_candidate));
            break;
        }
        if (i == 0)
            create_matches = matches.size();
    }
    // One startup line so a client build whose econ code moved says exactly
    // which signature missed instead of disabling the feature silently.
    debug_log_line(
        "inventory bindings: create_match=%p candidate=%p setattr=%p schema=%p add=%p "
        "findso=%p basecache=%p byid=%p socdata=%p loadef=%p loadslot=%p localinv=%p gc=%p ready=%d "
        "create_variant=%d create_matches=%zu add_variant=%d add_matches=%zu",
        static_cast<const void*>(create_match), static_cast<const void*>(create_candidate),
        reinterpret_cast<const void*>(bindings.set_dynamic_attribute_value),
        reinterpret_cast<const void*>(bindings.get_item_schema),
        reinterpret_cast<const void*>(bindings.add_econ_item),
        reinterpret_cast<const void*>(bindings.find_so_cache),
        reinterpret_cast<const void*>(bindings.create_base_type_cache),
        reinterpret_cast<const void*>(bindings.get_inventory_item_by_id),
        reinterpret_cast<const void*>(bindings.get_soc_data),
        reinterpret_cast<const void*>(bindings.get_item_definition),
        reinterpret_cast<const void*>(bindings.get_definition_loadout_slot),
        static_cast<const void*>(bindings.local_inventory_global),
        static_cast<const void*>(bindings.gc_client_system_global), bindings.ready() ? 1 : 0,
        create_variant, create_matches, add_variant, add_matches);
    return bindings;
}
}

BuildSkinBindings initialize_build_skin_bindings(NativeDataImage& data,
                                                 NativeImageEnvironment images) {
    const auto image = checked(data.native_cell<std::byte*>(0x4346A55Cu), images);
    std::array<const std::byte*, functions.size()> entries;
    for (std::size_t i = 0; i < entries.size(); ++i)
        entries[i] = unique(image, functions[i]);
    std::array<const std::byte*, operands.size()> sources;
    for (std::size_t i = 0; i < sources.size(); ++i)
        sources[i] = unique(image, operands[i]);
    auto* override_slot =
        const_cast<void*>(operand(image, sources[0], 2, 0x52BF6D8u, sizeof(void*)));
    auto* hud = const_cast<void*>(operand(image, sources[1], 1, 0x523BC98u, 0x80u));
    const auto* rows =
        static_cast<const std::byte*>(operand(image, sources[2], 3, 0xE047DCu, 0x1Cu));
    const auto* counters =
        static_cast<const std::int32_t*>(operand(image, sources[3], 1, 0x525EBC4u, 0x134u * 4u));
    // The HUD data anchor actually calls this same discovered FindHudElement.
    const auto hud_call = sources[1] + 5;
    require(hud_call[0] == std::byte{0xE8} &&
                hud_call + 5 + read<std::int32_t>(hud_call + 1) == entries[6],
            "Skin HUD data and lookup function do not share their actual call site");
    auto* base_client = data.native_cell<void*>(0x434683E0u);
    require(base_client != nullptr, "Skin classes require the canonical VClient018 interface");
    auto* glove = klass(base_client, image, "CEconWearable");
    auto* weapon_world_model = klass(base_client, image, "CBaseWeaponWorldModel");
    auto* knife = klass(base_client, image, "CKnife");
    auto* vstdlib = data.native_cell<std::byte*>(0x43468A7Cu);
    const auto seed = reinterpret_cast<BuildSkinBindings::RandomSeed>(
        random_export(vstdlib, "RandomSeed", images));
    const auto random = reinterpret_cast<BuildSkinBindings::RandomInteger>(
        random_export(vstdlib, "RandomInt", images));
    using Cosmetic = skins::NativeCosmeticBindings;
    data.native_cell<skins::NativeSchemaBindings::PaintkitDefinition>(0x43467040u) =
        reinterpret_cast<skins::NativeSchemaBindings::PaintkitDefinition>(
            const_cast<std::byte*>(entries[0]));
    data.native_cell<Cosmetic::RegisterEntity>(0x4346A884u) =
        reinterpret_cast<Cosmetic::RegisterEntity>(const_cast<std::byte*>(entries[1]));
    data.native_cell<Cosmetic::UnregisterEntity>(0x43468E88u) =
        reinterpret_cast<Cosmetic::UnregisterEntity>(const_cast<std::byte*>(entries[2]));
    data.native_cell<Cosmetic::SetParent>(0x4346D644u) =
        reinterpret_cast<Cosmetic::SetParent>(const_cast<std::byte*>(entries[3]));
    data.native_cell<Cosmetic::InvalidateBones>(0x434688A4u) =
        reinterpret_cast<Cosmetic::InvalidateBones>(const_cast<std::byte*>(entries[4]));
    data.native_cell<skins::NativeAgentBindings::SupportModels>(0x4346D64Cu) =
        reinterpret_cast<skins::NativeAgentBindings::SupportModels>(
            const_cast<std::byte*>(entries[5]));
    data.native_cell<skins::RefreshBindings::FindHudElement>(0x4346A374u) =
        reinterpret_cast<skins::RefreshBindings::FindHudElement>(
            const_cast<std::byte*>(entries[6]));
    data.native_cell<void**>(0x43468C94u) = static_cast<void**>(override_slot);
    data.native_cell<void*>(0x43468994u) = hud;
    data.native_cell<const std::byte*>(0x43467EF4u) = rows;
    data.native_cell<const std::int32_t*>(0x434670C4u) = counters;
    data.native_cell<ClientClass*>(0x4346841Cu) = glove;
    BuildSkinBindings result{data, seed, random, weapon_world_model, knife, {}};
    result.inventory = inventory_bindings(image); // optional; never throws
    return result;
}
BuildSkinBindings initialize_build_skin_bindings(NativeDataImage& data) {
    return initialize_build_skin_bindings(data, native_image_environment());
}
} //namespace skeet::engine
