#include "skeet/esp/indicators.hpp"
#include "skeet/render/font_runtime.hpp"
#include "skeet/render/backend.hpp"
#include "skeet/text_metrics.hpp"
#include "detail.hpp"
#include <array>
#include <bit>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_map>
#define NOMINMAX
#include <windows.h>

namespace skeet::esp {
using namespace detail;
namespace {
i32 rounded(float value) noexcept {
    return _mm_cvtss_si32(_mm_set_ss(value));
}
// fix105: transparent memo key (view lookup, owning copy only on store) -
// same exact backend/scale/content equality as the old serialized key.
struct IndicatorKey {
    std::uintptr_t backend;
    std::uint32_t scale;
    std::u16string text;
};
struct IndicatorLookup {
    std::uintptr_t backend;
    std::uint32_t scale;
    std::u16string_view text;
};
struct IndicatorHash {
    using is_transparent = void;
    static std::size_t mix(std::uintptr_t backend, std::uint32_t scale,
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
        for (const auto character : text)
            feed(character, int(sizeof(character)));
        return std::size_t(h);
    }
    std::size_t operator()(const IndicatorKey& key) const noexcept {
        return mix(key.backend, key.scale, key.text);
    }
    std::size_t operator()(const IndicatorLookup& key) const noexcept {
        return mix(key.backend, key.scale, key.text);
    }
};
struct IndicatorEqual {
    using is_transparent = void;
    bool operator()(const IndicatorKey& left, const IndicatorKey& right) const noexcept {
        return left.backend == right.backend && left.scale == right.scale &&
               left.text == right.text;
    }
    bool operator()(const IndicatorKey& left, const IndicatorLookup& right) const noexcept {
        return left.backend == right.backend && left.scale == right.scale &&
               std::u16string_view(left.text) == right.text;
    }
    bool operator()(const IndicatorLookup& left, const IndicatorKey& right) const noexcept {
        return (*this)(right, left);
    }
};
}

void draw_indicator(ui::RenderQueue& queue, i32& cursor, std::string_view utf8, std::uint32_t color,
                    const IndicatorLayout& layout, i32 texture, float fraction) {
    if (utf8.empty())
        return;
    if (utf8.size() > std::size_t(std::numeric_limits<int>::max()))
        throw std::length_error("Indicator UTF-8 input exceeds the native length field");
    std::array<wchar_t, 8193> wide{};
    // Indicator labels are ASCII; widen those inline instead of paying for a
    // MultiByteToWideChar call per row per frame.
    bool ascii = true;
    for (const auto byte : utf8)
        if (static_cast<unsigned char>(byte) >= 0x80) {
            ascii = false;
            break;
        }
    const auto converted =
        ascii ? static_cast<int>(utf8.size())
              : MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
                                    wide.data(), 8192);
    if (ascii)
        for (std::size_t i = 0; i < utf8.size() && i < 8192; ++i)
            wide[i] = static_cast<wchar_t>(static_cast<unsigned char>(utf8[i]));
    if (converted <= 0)
        return;
    const auto length = std::min(converted, 8191);
    wide[length] = 0;
    static_assert(sizeof(wchar_t) == sizeof(char16_t));
    const std::u16string_view text{reinterpret_cast<const char16_t*>(wide.data()),
                                   std::size_t(length)};
    const auto padding_y = rounded(layout.scale * 2.0f);
    const auto spacing = rounded(layout.scale * 4.0f);
    const auto edge = rounded(layout.scale * 25.0f);
    // Indicator labels are the same handful of strings every frame; memoize
    // their measured size (keyed by font backend and scale) instead of
    // re-preparing glyphs and walking the fallback chain per row per frame.
    Point size{};
    {
        static thread_local std::unordered_map<IndicatorKey, Point, IndicatorHash, IndicatorEqual>
            measure_cache;
        const auto backend_key = reinterpret_cast<std::uintptr_t>(queue.fonts);
        const auto scale_key = queue.fonts ? std::bit_cast<std::uint32_t>(queue.fonts->scale) : 0u;
        const IndicatorLookup lookup{backend_key, scale_key, text};
        const auto found = measure_cache.find(lookup);
        if (found != measure_cache.end()) {
            size = found->second;
        } else {
            size = ui::measure_text(queue, text, 10);
            if (measure_cache.size() >= 512)
                measure_cache.clear();
            measure_cache.emplace(
                IndicatorKey{backend_key, scale_key, std::u16string(text)}, size);
        }
    }
    Point texture_size{};
    if (texture != -1) {
        if (layout.texture_source)
            layout.texture_source->texture_size(std::uint32_t(texture), &texture_size.x,
                                                &texture_size.y);
        else if (std::uint32_t(texture) < layout.textures.size())
            texture_size = layout.textures[std::uint32_t(texture)];
        if (texture_size.y > size.y) {
            texture_size.x =
                truncate(float(texture_size.x) / float(texture_size.y) * float(size.y) + 0.5f);
            texture_size.y = size.y;
        }
    }
    const bool circle = fraction >= 0.0f;
    i32 diameter = size.x;
    if (circle) {
        if (!queue.fonts)
            throw std::logic_error("Indicator circle requires a font backend");
        diameter =
            sub(ui::font_ascent(*queue.fonts, 2), ui::font_internal_leading(*queue.fonts, 2));
    }
    const auto row_height = add(size.y, mul(padding_y, 2));
    //4340063D queries this queue's screen after text/texture/font metrics;
    //43400644 consumes its height before subtracting the live row cursor.
    const auto screen_height = queue.screen().y;
    const auto y = sub(screen_height, cursor);
    auto texture_x = size.x;
    auto texture_y = size.y;
    auto text_x = edge;
    if (texture != -1) {
        texture_x = add(edge, spacing);
        texture_y = add(y, sub(row_height, texture_size.y) / 2);
        text_x = add(add(texture_size.x, texture_x), spacing);
    }
    text_x = add(text_x, spacing);
    const auto text_y = add(y, sub(row_height, size.y) / 2);
    auto width = add(add(text_x, size.x), spacing);
    i32 circle_x = texture_size.x;
    i32 circle_y = texture_size.y;
    if (circle) {
        circle_x = add(add(width, spacing), diameter / 2);
        circle_y = add(add(y, sub(row_height, diameter) / 2), diameter / 2);
        width = add(add(width, diameter), mul(spacing, 2));
    }
    width = add(width, edge);
    if (color >= 0x01000000u && utf8.front() != '\n') {
        const auto half = width / 2;
        queue.horizontal_gradient({0, y, half, row_height, 0, 0x33000000u});
        queue.horizontal_gradient({half, y, sub(width, half), row_height, 0x33000000u, 0});
        if (texture != -1)
            queue.texture({texture_x, texture_y, std::uint32_t(texture), color, 0, 0,
                           texture_size.x, texture_size.y, 0, 1.0f});
        queue.text(text_x, text_y, color, 10, 0, text);
        if (circle) {
            const auto radius = float(diameter / 2);
            const auto inner = rounded(layout.scale * 3.0f);
            const auto outer = add(inner, rounded(layout.scale * 2.0f));
            queue.circle_outline(
                {circle_x, circle_y, 0xC8000000u, radius + 1.0f, 0.0f, 1.0f, float(outer)});
            if (fraction > 0.0f)
                queue.circle_outline(
                    {circle_x, circle_y, 0xC8FFFFFFu, radius, 0.0f, fraction, float(inner)});
        }
    }
    cursor = add(cursor, add(row_height, rounded(layout.scale * 8.0f)));
}

} // namespace skeet::esp
