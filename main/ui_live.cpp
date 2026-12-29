#include "ui_live.h"

#include <ctime>
#include <string>

#include "bible.h"
#include "clock.h"
#include "live.h"
#include "lvgl.h"
#include "sdkconfig.h"
#include "suggest.h"
#include "ui_reader.h"
#include "ui_settings.h"
#include "ui_theme.h"
#include "remote_mic.h"
#include "settings.h"
#include "soniox.h"

namespace {

// Layout (px).
constexpr int kMargin = 10;
constexpr int kTopH = 52;
constexpr int kBottomH = 40;
constexpr int kListW = 248;
constexpr int kMidY = kTopH;
constexpr int kMidH = kScreenH - kTopH - kBottomH;
constexpr int kReaderX = kMargin + kListW + kMargin;
constexpr int kReaderW = kScreenW - kReaderX - kMargin;
constexpr int kListenW = 140;

// Don't pull the reader away to a new verse within this long of someone
// scrolling or tapping it; the new verse waits at the top of the list.
constexpr uint32_t kReadingHoldMs = 45 * 1000;

lv_obj_t *g_status_dot;
lv_obj_t *g_status;
lv_obj_t *g_meter;
lv_obj_t *g_clock;
lv_obj_t *g_list;
lv_obj_t *g_list_empty;
lv_obj_t *g_list_count;
lv_obj_t *g_spans;
lv_span_t *g_final_span;
lv_span_t *g_interim_span;
lv_obj_t *g_listen;
int g_listen_state = -1;
uint32_t g_text_version = UINT32_MAX;

SuggestSnapshot g_suggestions;
int g_selected_id = -1;  // suggestion open in the reader

uint32_t stt_color(SttState s)
{
    switch (s) {
    case SttState::Listening: return 0x60D060;
    case SttState::Error: return 0xFF6050;
    case SttState::Off: return 0x707070;
    default: return 0xFFC040;
    }
}

bool mic_available()
{
    return settings_wired_mic() || remote_mic_present();
}

void set_listening(bool on)
{
    if (settings_wired_mic()) {
        soniox_set_listening(on);
    } else {
        remote_mic_set_listening(on);
    }
}

void open_suggestion(const ShownSuggestion &s)
{
    g_selected_id = s.id;
    ui_reader_show(s.ref, s.label, s.reason, ui::source_color(s.source));
}

void mark_selected()
{
    const uint32_t n = lv_obj_get_child_count(g_list);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t *card = lv_obj_get_child(g_list, i);
        const int id = (int)(intptr_t)lv_obj_get_user_data(card);
        const bool sel = id == g_selected_id;
        lv_obj_set_style_border_color(card, lv_color_hex(sel ? ui::kGold : ui::kLine), 0);
        lv_obj_set_style_bg_color(card, lv_color_hex(sel ? 0x24211A : ui::kPanel), 0);
    }
}

void on_card(lv_event_t *e)
{
    const int id = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target_obj(e));
    for (const ShownSuggestion &s : g_suggestions.items) {
        if (s.id == id) {
            open_suggestion(s);
            mark_selected();
            return;
        }
    }
}

lv_obj_t *make_card(const ShownSuggestion &s)
{
    lv_obj_t *card = lv_obj_create(g_list);
    lv_obj_remove_style_all(card);
    lv_obj_set_size(card, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 10, 0);
    lv_obj_set_style_border_width(card, 2, 0);
    lv_obj_set_style_pad_all(card, 10, 0);
    lv_obj_set_style_pad_row(card, 2, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x2C2A24), LV_STATE_PRESSED);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(card, LV_OBJ_FLAG_SCROLL_ON_FOCUS);
    lv_obj_set_user_data(card, (void *)(intptr_t)s.id);
    lv_obj_add_event_cb(card, on_card, LV_EVENT_CLICKED, nullptr);

    const int inner = kListW - 2 * 10 - 4;
    lv_obj_t *ref = ui::label(card, 22, ui::kGold, s.label.size() > 18 ? s.short_label.c_str() : s.label.c_str());
    lv_obj_set_width(ref, inner);
    lv_label_set_long_mode(ref, LV_LABEL_LONG_MODE_DOTS);

    lv_obj_t *why = ui::label(card, 14, ui::source_color(s.source), "");
    lv_obj_set_width(why, inner);
    lv_label_set_long_mode(why, LV_LABEL_LONG_MODE_DOTS);
    if (s.source == "mentioned" || s.reason == ui::source_title(s.source)) {
        lv_label_set_text(why, ui::source_title(s.source));
    } else {
        lv_label_set_text_fmt(why, "%s " LV_SYMBOL_BULLET " %s", ui::source_title(s.source), s.reason.c_str());
    }

    lv_obj_t *text = ui::label(card, 16, ui::kTextDim, s.text.c_str());
    lv_obj_set_width(text, inner);
    lv_obj_set_height(text, 2 * lv_font_get_line_height(ui::font(16)) + 2);
    lv_label_set_long_mode(text, LV_LABEL_LONG_MODE_DOTS);
    for (lv_obj_t *l : {ref, why, text}) lv_obj_remove_flag(l, LV_OBJ_FLAG_CLICKABLE);
    return card;
}

void rebuild_list()
{
    lv_obj_clean(g_list);
    for (const ShownSuggestion &s : g_suggestions.items) make_card(s);
    lv_obj_set_hidden(g_list_empty, !g_suggestions.items.empty());
    if (g_suggestions.items.empty()) {
        lv_label_set_text(g_list_count, "");
    } else {
        lv_label_set_text_fmt(g_list_count, "%u", (unsigned)g_suggestions.items.size());
    }
    mark_selected();
}

void on_settings(lv_event_t *)
{
    ui_settings_open();
}

void on_listen(lv_event_t *)
{
    if (!mic_available()) return;
    set_listening(!live_get().listening);
}

void refresh(lv_timer_t *)
{
    const LiveSnapshot s = live_get();
    const bool mic = mic_available();

    // Status line.
    std::string status = s.detail;
    if (!settings_wired_mic()) {
        const std::string name = remote_mic_name();
        if (!name.empty()) status = name + "  " LV_SYMBOL_BULLET "  " + status;
    }
    if (s.net != NetState::Connected) status = std::string(LV_SYMBOL_WARNING " Wi-Fi  ") + status;
    lv_label_set_text(g_status, status.c_str());
    lv_obj_set_style_bg_color(g_status_dot, lv_color_hex(stt_color(s.stt)), 0);

    lv_obj_set_hidden(g_meter, !s.listening);
    const int v = (int)LV_CLAMP(0.0f, (s.level_db + 60.0f) * 2.0f, 100.0f);
    lv_bar_set_value(g_meter, v, LV_ANIM_OFF);

    if (clock_valid()) {
        const time_t now = time(nullptr);
        tm t;
        localtime_r(&now, &t);
        int h = t.tm_hour % 12;
        lv_label_set_text_fmt(g_clock, "%d:%02d", h ? h : 12, t.tm_min);
    }

    // Listen / Stop.
    const int state = !mic ? 2 : s.listening ? 1 : 0;
    if (state != g_listen_state) {
        g_listen_state = state;
        ui::button_set_text(g_listen, state == 2   ? "No mic"
                                      : state == 1 ? LV_SYMBOL_STOP "  Stop"
                                                   : LV_SYMBOL_PLAY "  Listen");
        lv_obj_set_style_bg_color(g_listen, lv_color_hex(state == 1 ? ui::kRed : ui::kGreen), 0);
        lv_obj_set_state(g_listen, LV_STATE_DISABLED, state == 2);
    }

    // New verses: newest at the top of the list, and into the reader unless
    // someone is reading.
    if (suggest_version() != g_suggestions.version) {
        g_suggestions = suggest_get();
        if (!g_suggestions.items.empty() && ui_reader_idle_ms() >= kReadingHoldMs) {
            open_suggestion(g_suggestions.items.front());
        }
        rebuild_list();
        lv_obj_scroll_to_y(g_list, 0, LV_ANIM_ON);
    }

    // Transcript: committed text light, words still being decided dim.
    if (s.text_version != g_text_version) {
        g_text_version = s.text_version;
        const size_t start = s.final_text.find_first_not_of(' ');
        const char *final_text = start == std::string::npos ? "" : s.final_text.c_str() + start;
        lv_spangroup_set_span_text(g_spans, g_final_span, final_text);
        std::string interim = s.interim_text;
        if (!interim.empty() && *final_text) interim.insert(0, " ");
        lv_spangroup_set_span_text(g_spans, g_interim_span, interim.c_str());
        lv_spangroup_refresh(g_spans);
        lv_obj_align(g_spans, LV_ALIGN_BOTTOM_LEFT, 0, 0);  // newest words in view
    }
}

void build_top(lv_obj_t *scr)
{
    lv_obj_t *top = ui::box(scr);
    lv_obj_set_size(top, kScreenW, kTopH);

    lv_obj_t *title = ui::label(top, 22, ui::kGold, "KJV Cues");
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 18, 0);

    g_status_dot = ui::box(top);
    lv_obj_set_size(g_status_dot, 12, 12);
    lv_obj_set_style_radius(g_status_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(g_status_dot, LV_OPA_COVER, 0);
    lv_obj_align(g_status_dot, LV_ALIGN_LEFT_MID, 150, 0);

    g_status = ui::label(top, 16, ui::kTextDim, "");
    lv_obj_set_width(g_status, 380);
    lv_label_set_long_mode(g_status, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_align(g_status, LV_ALIGN_LEFT_MID, 172, 0);

    g_meter = lv_bar_create(top);
    lv_obj_set_size(g_meter, 90, 8);
    lv_bar_set_range(g_meter, 0, 100);
    lv_obj_set_style_bg_color(g_meter, lv_color_hex(0x26262C), LV_PART_MAIN);
    lv_obj_set_style_bg_color(g_meter, lv_color_hex(0x40A0FF), LV_PART_INDICATOR);
    lv_obj_align(g_meter, LV_ALIGN_RIGHT_MID, -150, 0);

    g_clock = ui::label(top, 20, ui::kText, "");
    lv_obj_align(g_clock, LV_ALIGN_RIGHT_MID, -76, 0);

    lv_obj_t *gear = ui::button(top, LV_SYMBOL_SETTINGS, ui::kPanelHi, on_settings, 52, 40, 20);
    lv_obj_align(gear, LV_ALIGN_RIGHT_MID, -12, 0);
}

void build_list(lv_obj_t *scr)
{
    lv_obj_t *head = ui::label(scr, 14, ui::kTextFaint, "VERSES FOUND");
    lv_obj_set_pos(head, kMargin + 6, kMidY + 2);
    g_list_count = ui::label(scr, 14, ui::kTextFaint, "");
    lv_obj_set_pos(g_list_count, kMargin + kListW - 30, kMidY + 2);

    g_list = ui::box(scr);
    lv_obj_set_pos(g_list, kMargin, kMidY + 22);
    lv_obj_set_size(g_list, kListW, kMidH - 22);
    lv_obj_set_scrollable(g_list, true);
    lv_obj_set_scroll_dir(g_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(g_list, LV_SCROLLBAR_MODE_ACTIVE);
    lv_obj_set_flex_flow(g_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(g_list, 8, 0);
    lv_obj_set_style_pad_right(g_list, 2, 0);

    g_list_empty = ui::label(scr, 16, ui::kTextFaint,
                             "Verses appear here as they come up in conversation.\n\n"
                             "Say a reference, like\n\"John 3:16\", or just talk.");
    lv_obj_set_width(g_list_empty, kListW - 20);
    lv_label_set_long_mode(g_list_empty, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_line_space(g_list_empty, 4, 0);
    lv_obj_set_pos(g_list_empty, kMargin + 8, kMidY + 40);
}

void build_bottom(lv_obj_t *scr)
{
    const int y = kScreenH - kBottomH;
    lv_obj_t *rule = ui::box(scr);
    lv_obj_set_style_bg_opa(rule, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(rule, lv_color_hex(ui::kLine), 0);
    lv_obj_set_pos(rule, kMargin, y + 2);
    lv_obj_set_size(rule, kScreenW - 2 * kMargin, 1);

    // Transcript: the last line, older text clipped off the top.
    const int text_w = kScreenW - 3 * kMargin - kListenW - 10;
    lv_obj_t *area = ui::box(scr);
    lv_obj_set_pos(area, kMargin + 8, y + 11);
    lv_obj_set_size(area, text_w, 20);
    g_spans = lv_spangroup_create(area);
    lv_obj_set_width(g_spans, text_w);
    lv_obj_set_height(g_spans, LV_SIZE_CONTENT);
    lv_obj_set_style_text_font(g_spans, ui::font(16), 0);
    lv_obj_set_style_text_line_space(g_spans, 4, 0);
    g_final_span = lv_spangroup_add_span(g_spans);
    lv_style_set_text_color(lv_span_get_style(g_final_span), lv_color_hex(0xB8B6B0));
    g_interim_span = lv_spangroup_add_span(g_spans);
    lv_style_set_text_color(lv_span_get_style(g_interim_span), lv_color_hex(0x6C6A64));
    lv_obj_align(g_spans, LV_ALIGN_BOTTOM_LEFT, 0, 0);

    g_listen = ui::button(scr, LV_SYMBOL_PLAY "  Listen", ui::kGreen, on_listen, kListenW, 32, 16);
    lv_obj_align(g_listen, LV_ALIGN_BOTTOM_RIGHT, -kMargin, -3);
}

}  // namespace

void ui_live_build()
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_clean(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(ui::kBg), 0);
    lv_obj_set_scrollable(scr, false);

    build_top(scr);
    build_list(scr);
    ui_reader_create(scr, bible_open(), kReaderX, kMidY, kReaderW, kMidH);
    ui_reader_show_empty(settings_wired_mic()
                             ? "When a verse comes up, its whole chapter opens here with the verse highlighted.\n\n"
                               "Tap Listen to start."
                             : "When a verse comes up, its whole chapter opens here with the verse highlighted.\n\n"
                               "Turn on the AMOLED KJV Cues board on the same Wi-Fi, then tap Listen.");
    build_bottom(scr);

    g_suggestions = {};
    g_selected_id = -1;
    g_listen_state = -1;
    g_text_version = UINT32_MAX;
    refresh(nullptr);
    lv_timer_create(refresh, 100, nullptr);
}
