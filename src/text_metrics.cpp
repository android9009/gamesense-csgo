#include "skeet/text_metrics.hpp"
#include <bit>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>

namespace skeet::ui {
namespace {
std::int32_t add(std::int32_t a, std::int32_t b) noexcept {
    return std::bit_cast<std::int32_t>(std::uint32_t(a) + std::uint32_t(b));
}
// fix105: transparent cache keys. A lookup carries only a view of the
// content (no allocation, no key string build); the owning u16string is
// copied only when a measurement is first stored. Equality is exact on
// backend/scale/flags/content, so hits are identical to the old
// serialized-string key.
struct MeasureKey {
    std::uintptr_t backend;
    std::uint32_t scale;
    std::uint32_t flags;
    std::u16string text;
};
struct MeasureLookup {
    std::uintptr_t backend;
    std::uint32_t scale;
    std::uint32_t flags;
    std::u16string_view text;
};
struct MeasureHash {
    using is_transparent = void;
    static std::size_t mix(std::uintptr_t backend, std::uint32_t scale, std::uint32_t flags,
                           std::u16string_view text) noexcept {
        std::uint64_t h = 1469598103934665603ull;
        const auto feed = [&h](std::uint64_t value, int bytes) noexcept {
            for (int i = 0; i < bytes; ++i) {
                h ^= (value >> (8 * i)) & 0xffu;
                h *= 1099511628211ull;
            }
        };
        feed(backend, int(sizeof(backend)));
        feed(scale, int(sizeof(scale)));
        feed(flags, int(sizeof(flags)));
        for (const auto character : text)
            feed(character, int(sizeof(character)));
        return std::size_t(h);
    }
    std::size_t operator()(const MeasureKey& key) const noexcept {
        return mix(key.backend, key.scale, key.flags, key.text);
    }
    std::size_t operator()(const MeasureLookup& key) const noexcept {
        return mix(key.backend, key.scale, key.flags, key.text);
    }
};
struct MeasureEqual {
    using is_transparent = void;
    bool operator()(const MeasureKey& left, const MeasureKey& right) const noexcept {
        return left.backend == right.backend && left.scale == right.scale &&
               left.flags == right.flags && left.text == right.text;
    }
    bool operator()(const MeasureKey& left, const MeasureLookup& right) const noexcept {
        return left.backend == right.backend && left.scale == right.scale &&
               left.flags == right.flags && std::u16string_view(left.text) == right.text;
    }
    bool operator()(const MeasureLookup& left, const MeasureKey& right) const noexcept {
        return (*this)(right, left);
    }
};
}
Point measure_text(RenderQueue& queue, std::u16string_view content,
                   std::uint32_t flags) { // 0x4341825C / 0x4332B578 / 0x4338AA26
    // Memoize measurements: menu layout, weapon labels and scripts re-measure
    // the same strings every frame. Keyed by font backend, scale, flags and
    // content; glyph advances are immutable once prepared, and an entry is
    // only stored after a miss ran prepare_glyphs() below.
    static thread_local std::unordered_map<MeasureKey, Point, MeasureHash, MeasureEqual>
        measure_cache;
    const bool use_cache = queue.fonts != nullptr;
    MeasureLookup lookup{};
    if (use_cache) {
        lookup = {reinterpret_cast<std::uintptr_t>(queue.fonts),
                  std::bit_cast<std::uint32_t>(queue.fonts->scale), flags, content};
        const auto found = measure_cache.find(lookup);
        if (found != measure_cache.end())
            return found->second;
    }
    prepare_glyphs(queue.fonts, content, flags);
    if (!queue.fonts)
        throw std::logic_error("Text measurement requires a font backend");
    auto& fonts = select_fonts(*queue.fonts, flags);
    const auto index = (flags & 2) ? 2 : (flags & 1) ? 1 : (flags & 4) ? 4 : 0; // 0x4332AF73
    auto& root = fonts[index];
    std::int32_t height = 0;
    if (root.cache) {
        if (!root.cache->height)
            throw std::logic_error("Font provider has no height callback");
        height = root.cache->height(root.cache->context);
    }
    Point size{0, height};
    std::int32_t width = 0;
    for (std::size_t i = 0; i < content.size(); ++i) {
        const auto character = content[i];
        if (character == u'\n') {
            width = 0;
            size.y = add(size.y, height);
        } else if (character == u'\a' && content.size() - i > 8) {
            i += 8;
        } else {
            for (auto* link = &root; link; link = link->next) {
                if (!link->cache)
                    continue;
                if (!link->cache->metrics)
                    throw std::logic_error("Font provider has no glyph metrics callback");
                GlyphMetrics metrics;
                if (link->cache->metrics(link->cache->context, character, metrics)) {
                    width = add(width, add(metrics.advance_first, metrics.advance_second));
                    if (width > size.x)
                        size.x = width;
                    break;
                }
            }
        }
    }
    if (use_cache) {
        if (measure_cache.size() >= 2048)
            measure_cache.clear();
        measure_cache.emplace(
            MeasureKey{lookup.backend, lookup.scale, lookup.flags, std::u16string(content)}, size);
    }
    return size;
}
}
