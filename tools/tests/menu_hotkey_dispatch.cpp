#include "skeet/input/runtime.hpp"
#include <cassert>

// Host-side seams for the native window and cursor services. The dispatch and
// key-bitmap implementations under test are the real production translation
// units; only the side effects that require Windows/CS:GO are replaced.
namespace skeet::input {
int toggle_count = 0;
void Runtime::toggle_menu() { ++toggle_count; }
}
namespace skeet::ui {
bool MenuWindow::dispatch(WindowMessage&) { return false; }
void MenuWindow::finish_resize() {}
}

int main() {
    using namespace skeet;
    using namespace skeet::input;

    int disabled = 0;
    Runtime runtime(disabled);
    RegisteredHotkey hotkey{};
    hotkey.binding.packed = 0x2e << 2; // Delete, the default menu hotkey
    runtime.menu_hotkey = &hotkey;

    auto send = [&](std::uint32_t message, std::uint32_t key_data = 0) {
        ui::WindowMessage input{0, {message, 0x2e, key_data}};
        (void)runtime.dispatch(input);
    };

    // A fresh key-down toggles once. Both Windows' previous-state bit and the
    // bitmap fallback suppress subsequent key-down messages while it is held.
    send(0x100);
    assert(toggle_count == 1);
    send(0x100, 0x40000000u);
    assert(toggle_count == 1);
    send(0x100);
    assert(toggle_count == 1);

    // Release and press again: this is a new request and must still toggle.
    send(0x101);
    send(0x100);
    assert(toggle_count == 2);

    // If the close has completed while the key remains held, another repeat
    // must not be mistaken for a fresh request to reopen the menu.
    send(0x101);
    runtime.keys[0x2e >> 5] = std::uint32_t(1) << (0x2e & 31);
    send(0x100, 0x40000000u);
    assert(toggle_count == 2);

    // An unrelated key never invokes the menu toggle.
    ui::WindowMessage other{0, {0x100, 0x70, 0}};
    (void)runtime.dispatch(other);
    assert(toggle_count == 2);
}
