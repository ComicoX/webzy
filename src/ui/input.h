#pragma once
namespace ui {
// Remote-control keys the app understands (the platform layer maps raw codes to these).
enum class Key { None, Left, Right, Up, Down, Ok, Back, PlayPause, Rewind, Forward, Red, Green, Yellow, Blue, Guide, ChannelUp, ChannelDown, LastChannel, Digit0, Digit1, Digit2, Digit3, Digit4, Digit5, Digit6, Digit7, Digit8, Digit9 };
inline int digit_value(Key key) { const int n=static_cast<int>(key)-static_cast<int>(Key::Digit0); return n>=0&&n<=9?n:-1; }
}
