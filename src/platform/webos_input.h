#pragma once
#include <cstddef>
#include <cstdint>
#include "ui/input.h"

namespace platform {
// LG's firmware SDL keyboard event has an extra word before state/keysym.
// Explicit layout selection, never reinterpret a stock SDL event as an LG event.
enum class KeyLayout { Stock, Lg };
struct RemoteKey {
    ui::Key key = ui::Key::None;
    bool repeat = false;
    bool released = false;
    bool exit = false;
    uint32_t scancode = 0, sym = 0;
};
RemoteKey decode_remote_key(const void* bytes, size_t size, KeyLayout layout);
}
