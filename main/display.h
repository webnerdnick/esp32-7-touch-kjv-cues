#pragma once

#include <cstdint>

#include "lvgl.h"

// The 800x480 RGB panel and GT911 touch, driven by LVGL through
// esp_lvgl_port. Two frame buffers in PSRAM, LVGL drawing straight into
// them (direct mode), swapped at vsync so nothing tears.
// Call after board_init().
lv_display_t *display_start();
lv_indev_t *display_input();  // null if touch failed to start

// LVGL lock for any task other than LVGL's own. timeout_ms 0 = wait forever.
bool display_lock(uint32_t timeout_ms = 0);
void display_unlock();

// Screen sleep: backlight off/on. While off, the touch that wakes the screen
// is not passed on (it doesn't press whatever is under the finger).
void display_set_on(bool on);

// Debug: press the screen at (x, y) for a moment, as if touched.
void display_inject_tap(int x, int y);
