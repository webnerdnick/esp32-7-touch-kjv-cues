#pragma once

// Development aid: type "shot" on the serial console (UART0, 115200) and the
// screen comes back as zlib-compressed RGB565, base64, between
// "SHOT-BEGIN <w> <h> <stride>" and "SHOT-END" lines. tools/screenshot.py
// turns it into a PNG. "tap <x> <y>" presses the screen there, and
// "say <text>" feeds text to the verse engine as if it had been heard.
// Only in builds with CONFIG_KJV_DEBUG_CONSOLE.

#include <string>

using DebugSayFn = void (*)(const std::string &text);
void debug_shot_start(DebugSayFn on_say);
