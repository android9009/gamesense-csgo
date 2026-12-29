#include "skeet/input/runtime.hpp"
#include <cassert>

using skeet::input::menu_hotkey_is_repeat;
using skeet::ui::InputMessage;

int main() {
    std::array<std::uint32_t, 8> keys{};
    InputMessage message{0x100, 0x2e, 0};

    // A fresh key-down is a real toggle request.
    assert(!menu_hotkey_is_repeat(keys, message));

    // The bitmap fallback rejects auto-repeat when lParam is not available.
    keys[0x2e >> 5] |= std::uint32_t(1) << (0x2e & 31);
    assert(menu_hotkey_is_repeat(keys, message));

    // Windows marks an already-down key in bit 30 of WM_KEYDOWN lParam.
    keys.fill(0);
    message.key_data = 0x40000000u;
    assert(menu_hotkey_is_repeat(keys, message));

    // Releasing and pressing again is a new request, and invalid virtual keys
    // must not index beyond the input bitmap.
    message.key_data = 0;
    assert(!menu_hotkey_is_repeat(keys, message));
    message.parameter = 256;
    assert(!menu_hotkey_is_repeat(keys, message));
}
