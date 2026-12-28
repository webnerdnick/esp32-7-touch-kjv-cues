#pragma once

// Colours, fonts and small widget helpers shared by the screens. The screen
// is 800x480 landscape; everything is laid out in its pixels.

#include <cstdint>
#include <string>

#include "board.h"
#include "lvgl.h"

namespace ui {

// Palette: near-black background, warm gold for scripture references.
constexpr uint32_t kBg = 0x0B0B0D;
constexpr uint32_t kPanel = 0x16161A;
constexpr uint32_t kPanelHi = 0x202026;
constexpr uint32_t kLine = 0x2A2A30;
constexpr uint32_t kText = 0xE8E6E1;
constexpr uint32_t kTextDim = 0x9A9890;
constexpr uint32_t kTextFaint = 0x66645E;
constexpr uint32_t kGold = 0xF0C860;
constexpr uint32_t kGoldDim = 0x8A7440;
constexpr uint32_t kHighlight = 0x3A3016;  // background of the found verse(s)
constexpr uint32_t kGreen = 0x2E7D32;
constexpr uint32_t kRed = 0xB03030;
constexpr uint32_t kBlue = 0x2E5E9E;

// Colour of a suggestion by where it came from.
uint32_t source_color(const std::string &source);
// "Mentioned" / "Claude" / "Topic" / "Search".
const char *source_title(const std::string &source);

const lv_font_t *font(int px);  // nearest built-in Montserrat: 14-48

lv_obj_t *label(lv_obj_t *parent, int font_px, uint32_t color, const char *text = "");
// A plain container with no style: for layout.
lv_obj_t *box(lv_obj_t *parent);
// Rounded button with centred text. Returns the button; its label is child 0.
lv_obj_t *button(lv_obj_t *parent, const char *text, uint32_t color, lv_event_cb_t cb, int w, int h,
                 int font_px = 20, void *user_data = nullptr);
void button_set_text(lv_obj_t *button, const char *text);

}  // namespace ui
