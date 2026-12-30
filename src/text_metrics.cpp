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
}
Point measure_text(RenderQueue& queue, std::u16string_view content,
                   std::uint32_t flags) { // 0x4341825C / 0x4332B578 / 0x4338AA26
    // Memoize measurements: menu layout, weapon labels and scripts re-measure
    // the same strings every frame. Keyed by font backend, scale, flags and
    // content; glyph advances are immutable once prepared, and an entry is
    // only stored after a miss ran prepare_glyphs() below.
    static thread_local std::unordered_map<std::string, Point> measure_cache;
    std::string measure_key;
    const bool use_cache = queue.fonts != nullptr;
    if (use_cache) {
        measure_key.resize(sizeof(std::uintptr_t) + sizeof(std::uint32_t) * 2 +
                           content.size() * sizeof(char16_t));
        auto* out = reinterpret_cast<char*>(measure_key.data());
        const auto backend_key = reinterpret_cast<std::uintptr_t>(queue.fonts);
        const auto scale_key = std::bit_cast<std::uint32_t>(queue.fonts->scale);
        std::memcpy(out, &backend_key, sizeof(backend_key));
        out += sizeof(backend_key);
        std::memcpy(out, &scale_key, sizeof(scale_key));
        out += sizeof(scale_key);
        std::memcpy(out, &flags, sizeof(flags));
        out += sizeof(flags);
        if (!content.empty())
            std::memcpy(out, content.data(), content.size() * sizeof(char16_t));
        const auto found = measure_cache.find(measure_key);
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
        measure_cache.emplace(std::move(measure_key), size);
    }
    return size;
}
}
