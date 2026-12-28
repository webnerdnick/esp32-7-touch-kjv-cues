#include "ui_theme.h"

namespace ui {

uint32_t source_color(const std::string &source)
{
    if (source == "mentioned") return 0x60B0FF;
    if (source == "claude") return 0xB898FF;
    if (source == "topic") return 0xE0A040;
    return 0x80C080;  // search
}

const char *source_title(const std::string &source)
{
    if (source == "mentioned") return "Mentioned";
    if (source == "claude") return "Claude";
    if (source == "topic") return "Topic";
    return "Search";
}

const lv_font_t *font(int px)
{
    if (px <= 14) return &lv_font_montserrat_14;
    if (px <= 16) return &lv_font_montserrat_16;
    if (px <= 18) return &lv_font_montserrat_18;
    if (px <= 20) return &lv_font_montserrat_20;
    if (px <= 22) return &lv_font_montserrat_22;
    if (px <= 24) return &lv_font_montserrat_24;
    if (px <= 26) return &lv_font_montserrat_26;
    if (px <= 28) return &lv_font_montserrat_28;
    if (px <= 32) return &lv_font_montserrat_32;
    if (px <= 40) return &lv_font_montserrat_40;
    return &lv_font_montserrat_48;
}

lv_obj_t *label(lv_obj_t *parent, int font_px, uint32_t color, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font(font_px), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_label_set_text(l, text);
    return l;
}

lv_obj_t *box(lv_obj_t *parent)
{
    lv_obj_t *b = lv_obj_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_set_scrollable(b, false);
    return b;
}

lv_obj_t *button(lv_obj_t *parent, const char *text, uint32_t color, lv_event_cb_t cb, int w, int h, int font_px,
                 void *user_data)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_radius(b, h / 2, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(color), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x303036), LV_STATE_DISABLED);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user_data);
    lv_obj_t *l = label(b, font_px, 0xFFFFFF, text);
    lv_obj_set_style_text_color(l, lv_color_hex(0x707070), LV_STATE_DISABLED);
    lv_obj_center(l);
    return b;
}

void button_set_text(lv_obj_t *button, const char *text)
{
    lv_label_set_text(lv_obj_get_child(button, 0), text);
}

}  // namespace ui
