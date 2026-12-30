#pragma once
#include "skeet/config.hpp"
namespace skeet::hud {
// Owned by OtherEspMenu and cleared before its config descriptors are unlinked.
struct WindowSettings {
    const std::uint8_t* logs = nullptr;
    const std::uint8_t* hitlog = nullptr;
    const std::int32_t* watermark_options = nullptr;
    ConfigLink* descriptors = nullptr;
};
inline WindowSettings window_settings;
}
