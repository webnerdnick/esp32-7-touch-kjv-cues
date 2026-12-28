#include "ui_reader.h"

#include <algorithm>
#include <string>
#include <vector>

#include "commentary.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include "ui_theme.h"

static const char *TAG = "reader";

namespace {

const kjv::BibleData *g_bible;

lv_obj_t *g_root;
lv_obj_t *g_title;      // "John 3"
lv_obj_t *g_controls;  // back / prev / next
lv_obj_t *g_found;      // "Found 3:16 · Mentioned"
lv_obj_t *g_prev;
lv_obj_t *g_next;
lv_obj_t *g_back;       // back to the found verse
lv_obj_t *g_smaller;
lv_obj_t *g_larger;
lv_obj_t *g_text;       // scrolling column of verses
lv_obj_t *g_page_up;
lv_obj_t *g_page_down;
lv_obj_t *g_empty;
std::vector<lv_obj_t *> g_verses;

// Tabs: the chapter, or the commentary on it.
enum class Tab { Scripture, Commentary };
Tab g_tab = Tab::Scripture;
lv_obj_t *g_tab_buttons[2];
lv_obj_t *g_source;  // the commentary's name, beside the tabs
lv_obj_t *g_notes;   // scrolling column of commentary
struct NoteHeading {
    lv_obj_t *label;
    int chapter, verse;  // where the section starts
};
std::vector<NoteHeading> g_note_heads;
int g_notes_first = 0;       // window of sections shown, as commentary_chapter() gave it
bool g_notes_scrolled = false;  // scrolled by hand since built

// What's on screen, and what was found.
int g_book = -1, g_chapter = 0;
kjv::VerseRef g_hit;  // book 0..65; verse 0 = nothing found yet
bool g_has_hit = false;

// Default is 20 px (the old smallest), with two smaller steps below it.
constexpr int kSizes[] = {16, 18, 20, 24, 28, 32};
constexpr int kNoteSizes[] = {14, 16, 18, 20, 22, 26};  // commentary is denser
constexpr int kDefaultSize = 2;
int g_size = kDefaultSize;  // index into kSizes; saved in NVS
int64_t g_touched_at = 0;

void touched()
{
    g_touched_at = esp_timer_get_time();
}

void load_size()
{
    nvs_handle_t h;
    if (nvs_open("ui", NVS_READONLY, &h) == ESP_OK) {
        uint8_t v;
        if (nvs_get_u8(h, "text_size2", &v) == ESP_OK && v < sizeof(kSizes) / sizeof(kSizes[0])) g_size = v;
        nvs_close(h);
    }
}

void save_size()
{
    nvs_handle_t h;
    if (nvs_open("ui", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "text_size2", (uint8_t)g_size);
        nvs_commit(h);
        nvs_close(h);
    }
}

bool highlighted(int verse)
{
    if (!g_has_hit || g_hit.book != g_book || g_hit.chapter != g_chapter) return false;
    const int last = g_hit.end_verse ? g_hit.end_verse : g_hit.verse;
    return verse >= g_hit.verse && verse <= last;
}

void style_verse(lv_obj_t *l, bool hit)
{
    lv_obj_set_style_text_font(l, ui::font(kSizes[g_size]), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(hit ? 0xFFFFFF : 0xC9C7C0), 0);
    lv_obj_set_style_bg_opa(l, hit ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(l, hit ? 4 : 0, 0);
}

std::string verse_markup(int verse, bool hit)
{
    const int32_t idx = g_bible->verse_index(g_book, g_chapter, verse);
    std::string text;
    if (idx >= 0) {
        const std::string_view t = g_bible->verse_text((uint32_t)idx);
        text.reserve(t.size() + 24);
        for (char c : t) {
            if (c != '#') text += c;  // '#' would start a colour tag
        }
    }
    char num[24];
    snprintf(num, sizeof(num), "#%06X %d#  ", (unsigned)(hit ? ui::kGold : ui::kGoldDim), verse);
    return num + text;
}

void update_header()
{
    const std::string_view book = g_bible->book_name(g_book);
    lv_label_set_text_fmt(g_title, "%.*s %d", (int)book.size(), book.data(), g_chapter);
    const bool on_hit = g_has_hit && g_hit.book == g_book && g_hit.chapter == g_chapter;
    lv_obj_set_hidden(g_back, !g_has_hit || on_hit);
    lv_obj_set_hidden(g_found, !g_has_hit);
    const bool first = g_book == 0 && g_chapter == 1;
    const bool last = g_book == kjv::BibleData::kBooks - 1 && g_chapter == g_bible->chapter_count(g_book);
    lv_obj_set_state(g_prev, LV_STATE_DISABLED, first);
    lv_obj_set_state(g_next, LV_STATE_DISABLED, last);
    lv_obj_set_state(g_smaller, LV_STATE_DISABLED, g_size == 0);
    lv_obj_set_state(g_larger, LV_STATE_DISABLED, g_size == (int)(sizeof(kSizes) / sizeof(kSizes[0])) - 1);
}

// Scroll so the first highlighted verse sits a little below the top, with
// the verse before it peeking in for context.
void scroll_to_hit(bool animate)
{
    lv_obj_update_layout(g_text);
    for (size_t i = 0; i < g_verses.size(); i++) {
        if (!highlighted((int)i + 1)) continue;
        int32_t y = lv_obj_get_y(g_verses[i]) - lv_obj_get_height(g_text) / 5;
        if (y < 0) y = 0;
        lv_obj_scroll_to_y(g_text, y, animate ? LV_ANIM_ON : LV_ANIM_OFF);
        return;
    }
    lv_obj_scroll_to_y(g_text, 0, LV_ANIM_OFF);
}

void build_chapter()
{
    const int64_t t0 = esp_timer_get_time();
    lv_obj_clean(g_text);
    g_verses.clear();
    const int n = g_bible->verse_count(g_book, g_chapter);
    g_verses.reserve(n);
    const int32_t inner = lv_obj_get_content_width(g_text);
    for (int v = 1; v <= n; v++) {
        const bool hit = highlighted(v);
        lv_obj_t *l = lv_label_create(g_text);
        lv_obj_set_width(l, inner);
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
        lv_label_set_recolor(l, true);
        lv_obj_set_style_text_line_space(l, 4, 0);
        lv_obj_set_style_pad_hor(l, 12, 0);
        lv_obj_set_style_pad_ver(l, 6, 0);
        lv_obj_set_style_radius(l, 8, 0);
        lv_obj_set_style_bg_color(l, lv_color_hex(ui::kHighlight), 0);
        lv_obj_set_style_border_color(l, lv_color_hex(ui::kGold), 0);
        lv_obj_set_style_border_side(l, LV_BORDER_SIDE_LEFT, 0);
        style_verse(l, hit);
        lv_label_set_text(l, verse_markup(v, hit).c_str());
        g_verses.push_back(l);
    }
    update_header();
    ESP_LOGI(TAG, "chapter %d:%d, %d verses, built in %lld ms", g_book, g_chapter, n,
             (esp_timer_get_time() - t0) / 1000);
}

lv_obj_t *active_view()
{
    return g_tab == Tab::Commentary ? g_notes : g_text;
}

// The first verse showing at the top of the chapter view.
int first_visible_verse()
{
    const int32_t top = lv_obj_get_scroll_y(g_text);
    for (size_t i = 0; i < g_verses.size(); i++) {
        if (lv_obj_get_y(g_verses[i]) + lv_obj_get_height(g_verses[i]) > top) return (int)i + 1;
    }
    return 1;
}

lv_obj_t *note_label(const char *text, int px, uint32_t color, int indent)
{
    lv_obj_t *l = lv_label_create(g_notes);
    lv_obj_set_width(l, lv_pct(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(l, ui::font(px), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_obj_set_style_text_line_space(l, 3, 0);
    lv_obj_set_style_pad_left(l, indent, 0);
    lv_label_set_text(l, text);
    return l;
}

void build_notes(int verse, int from);

void on_notes_more(lv_event_t *e)
{
    touched();
    build_notes(0, (int)(intptr_t)lv_event_get_user_data(e));
}

void notes_more_button(const char *text, int from)
{
    lv_obj_t *b = ui::button(g_notes, text, ui::kPanelHi, on_notes_more, 260, 44, 18, (void *)(intptr_t)from);
    lv_obj_set_style_margin_ver(b, 6, 0);
}

// One line of a section, by its kind (see make_commentary.py).
void note_line(char kind, const std::string &text, bool target)
{
    const int body = kNoteSizes[g_size];
    switch (kind) {
    case 'T':
        note_label(text.c_str(), body + 4, ui::kGold, 0);
        return;
    case 'G': {
        lv_obj_t *l = note_label(text.c_str(), body + 2, ui::kGoldDim, 0);
        lv_obj_set_style_margin_top(l, 8, 0);
        return;
    }
    case 'H': {
        lv_obj_t *l = note_label(text.c_str(), body + 2, target ? 0xFFFFFF : ui::kText, 10);
        lv_obj_set_style_margin_top(l, 10, 0);
        lv_obj_set_style_pad_ver(l, 6, 0);
        lv_obj_set_style_pad_right(l, 10, 0);
        lv_obj_set_style_radius(l, 8, 0);
        lv_obj_set_style_border_color(l, lv_color_hex(target ? ui::kGold : ui::kGoldDim), 0);
        lv_obj_set_style_border_side(l, LV_BORDER_SIDE_LEFT, 0);
        lv_obj_set_style_border_width(l, 4, 0);
        if (target) {
            lv_obj_set_style_bg_color(l, lv_color_hex(ui::kHighlight), 0);
            lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
        }
        g_note_heads.back().label = l;
        return;
    }
    case 'Q': {
        lv_obj_t *l = note_label(text.c_str(), body, ui::kTextDim, 14);
        lv_obj_set_style_border_color(l, lv_color_hex(ui::kLine), 0);
        lv_obj_set_style_border_side(l, LV_BORDER_SIDE_LEFT, 0);
        lv_obj_set_style_border_width(l, 2, 0);
        lv_obj_set_style_margin_left(l, 10, 0);
        return;
    }
    default: {
        const int level = kind >= '0' && kind <= '3' ? kind - '0' : 0;
        static constexpr int kIndent[] = {0, 0, 28, 56};
        // "a. Key phrase: comment": the phrase Guzik is commenting on, in gold.
        std::string markup;
        const size_t colon = text.find(':');
        const size_t dot = text.find(". ");
        if (level >= 1 && dot != std::string::npos && dot <= 5 && colon != std::string::npos && colon < 160 &&
            colon > dot) {
            char hex[8];
            snprintf(hex, sizeof(hex), "%06X", (unsigned)ui::kGold);
            markup = text.substr(0, dot + 2) + "#" + hex + " " + text.substr(dot + 2, colon - dot - 1) + "#" +
                     text.substr(colon + 1);
        }
        lv_obj_t *l = note_label(markup.empty() ? text.c_str() : markup.c_str(), body, 0xC9C7C0, kIndent[level]);
        if (!markup.empty()) lv_label_set_recolor(l, true);
        lv_obj_set_style_margin_top(l, 4, 0);
        return;
    }
    }
}

void notes_message(const std::string &text)
{
    lv_obj_t *l = note_label(text.c_str(), 20, ui::kTextDim, 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_margin_top(l, 50, 0);
}

// Fill the commentary tab for the chapter on screen. `verse` picks the
// section to open at (0: none); `from` instead starts at that section index.
void build_notes(int verse, int from)
{
    const int64_t t0 = esp_timer_get_time();
    lv_obj_clean(g_notes);
    g_note_heads.clear();
    g_notes_scrolled = false;
    if (g_book < 0) {
        notes_message("Once a verse is found, the commentary on it opens here.");
        return;
    }
    const CommentaryChapter c = commentary_chapter(g_book, g_chapter, verse, 100, from);
    lv_label_set_text(g_source, c.source.c_str());
    const std::string_view book = g_bible->book_name(g_book);
    switch (c.status) {
    case CommentaryChapter::Status::NoCard:
        notes_message("No microSD card found.\n\nThe commentary is read from guzik.bin on the card.");
        return;
    case CommentaryChapter::Status::NoFile:
        notes_message("guzik.bin isn't on the microSD card.\n\nMake it with tools/make_commentary.py and copy it to "
                      "the card.");
        return;
    case CommentaryChapter::Status::NoComment:
        notes_message("This commentary has nothing on " + std::string(book) + " " + std::to_string(g_chapter) + ".");
        return;
    case CommentaryChapter::Status::Ok:
        break;
    }
    if (c.first_index > 0) notes_more_button(LV_SYMBOL_UP "  Earlier sections", std::max(0, c.first_index - 6));
    lv_obj_t *target_head = nullptr;
    for (size_t i = 0; i < c.sections.size(); i++) {
        const CommentarySection &sec = c.sections[i];
        const bool target = (int)i == c.target;
        g_note_heads.push_back({nullptr, sec.chapter_from, sec.verse_from});
        size_t at = 0;
        while (at < sec.text.size()) {
            size_t end = sec.text.find('\n', at);
            if (end == std::string::npos) end = sec.text.size();
            if (end > at) note_line(sec.text[at], sec.text.substr(at + 1, end - at - 1), target);
            at = end + 1;
        }
        if (target) target_head = g_note_heads.back().label;
        if (!g_note_heads.back().label) g_note_heads.pop_back();  // a section with no heading
    }
    const int next = c.first_index + (int)c.sections.size();
    if (next < c.total) notes_more_button(LV_SYMBOL_DOWN "  Later sections", next);
    g_notes_first = c.first_index;

    lv_obj_update_layout(g_notes);
    lv_obj_scroll_to_y(g_notes, target_head ? std::max<int32_t>(0, lv_obj_get_y(target_head) - 12) : 0,
                       LV_ANIM_OFF);
    ESP_LOGI(TAG, "commentary %d:%d, sections %d-%d of %d, built in %lld ms", g_book, g_chapter, c.first_index,
             next - 1, c.total, (esp_timer_get_time() - t0) / 1000);
}

// The verse to open the commentary at: the found verse if it's in view, else
// the verse at the top of the chapter view.
int verse_in_view()
{
    const bool hit_here = g_has_hit && g_hit.book == g_book && g_hit.chapter == g_chapter;
    if (hit_here && g_hit.verse >= 1 && g_hit.verse <= (int)g_verses.size()) {
        lv_obj_t *l = g_verses[g_hit.verse - 1];
        const int32_t top = lv_obj_get_scroll_y(g_text), bottom = top + lv_obj_get_height(g_text);
        const int32_t y = lv_obj_get_y(l);
        if (y + lv_obj_get_height(l) > top && y < bottom) return g_hit.verse;
    }
    return first_visible_verse();
}

void show_tab(Tab tab)
{
    const Tab was = g_tab;
    g_tab = tab;
    for (int i = 0; i < 2; i++) {
        const bool on = (int)tab == i;
        lv_obj_set_style_text_color(g_tab_buttons[i], lv_color_hex(on ? ui::kGold : ui::kTextDim), 0);
        lv_obj_set_style_border_width(g_tab_buttons[i], on ? 3 : 0, 0);
    }
    lv_obj_set_hidden(g_source, tab != Tab::Commentary);
    if (g_book < 0) {
        // Nothing open yet: the welcome text, or a word about the commentary.
        lv_obj_set_hidden(g_empty, tab == Tab::Commentary);
        lv_obj_set_hidden(g_notes, tab != Tab::Commentary);
        if (tab == Tab::Commentary) build_notes(0, -1);
        return;
    }
    if (tab == Tab::Commentary) {
        if (was != Tab::Commentary) build_notes(verse_in_view(), -1);
        lv_obj_set_hidden(g_text, true);
        lv_obj_set_hidden(g_notes, false);
    } else {
        lv_obj_set_hidden(g_notes, true);
        lv_obj_set_hidden(g_text, false);
        // Back from reading the commentary: the verses it was about.
        if (was == Tab::Commentary && g_notes_scrolled && !g_note_heads.empty()) {
            const int32_t top = lv_obj_get_scroll_y(g_notes);
            const NoteHeading *at = &g_note_heads[0];
            for (const NoteHeading &h : g_note_heads) {
                if (lv_obj_get_y(h.label) <= top + 40) at = &h;
            }
            if (at->chapter == g_chapter && at->verse >= 1 && at->verse <= (int)g_verses.size()) {
                lv_obj_update_layout(g_text);
                lv_obj_scroll_to_y(g_text, std::max<int32_t>(0, lv_obj_get_y(g_verses[at->verse - 1]) - 10),
                                   LV_ANIM_OFF);
            }
        }
    }
}

void on_tab(lv_event_t *e)
{
    touched();
    show_tab((Tab)(intptr_t)lv_event_get_user_data(e));
}

void on_notes_scroll(lv_event_t *)
{
    touched();
    g_notes_scrolled = true;
}

void open_chapter(int book, int chapter, bool to_hit, bool animate)
{
    for (lv_obj_t *o : {g_controls, g_page_up, g_page_down, g_smaller, g_larger}) lv_obj_set_hidden(o, false);
    lv_obj_set_hidden(g_text, g_tab != Tab::Scripture);
    lv_obj_set_hidden(g_notes, g_tab != Tab::Commentary);
    lv_obj_set_hidden(g_empty, true);
    g_book = book;
    g_chapter = chapter;
    build_chapter();
    if (to_hit) {
        scroll_to_hit(animate);
    } else {
        lv_obj_scroll_to_y(g_text, 0, LV_ANIM_OFF);
    }
    if (g_tab == Tab::Commentary) build_notes(to_hit ? g_hit.verse : 0, -1);
}

void step_chapter(int dir)
{
    if (g_book < 0) return;
    int book = g_book, chapter = g_chapter + dir;
    if (chapter < 1) {
        if (book == 0) return;
        book--;
        chapter = g_bible->chapter_count(book);
    } else if (chapter > g_bible->chapter_count(book)) {
        if (book == kjv::BibleData::kBooks - 1) return;
        book++;
        chapter = 1;
    }
    const bool to_hit = g_has_hit && g_hit.book == book && g_hit.chapter == chapter;
    open_chapter(book, chapter, to_hit, false);
}

void on_prev(lv_event_t *) { touched(); step_chapter(-1); }
void on_next(lv_event_t *) { touched(); step_chapter(+1); }

void on_back(lv_event_t *)
{
    touched();
    if (g_has_hit) open_chapter(g_hit.book, g_hit.chapter, true, false);
}

void on_page(lv_event_t *e)
{
    touched();
    const int dir = (int)(intptr_t)lv_event_get_user_data(e);
    lv_obj_t *view = active_view();
    const int32_t step = lv_obj_get_height(view) - 2 * kSizes[g_size];
    lv_obj_scroll_by_bounded(view, 0, -dir * step, LV_ANIM_ON);
}

void restyle()
{
    // Keep the verse at the top of the view in place across the change.
    int keep = -1;
    const int32_t top = lv_obj_get_scroll_y(g_text);
    for (size_t i = 0; i < g_verses.size(); i++) {
        if (lv_obj_get_y(g_verses[i]) + lv_obj_get_height(g_verses[i]) > top) {
            keep = (int)i;
            break;
        }
    }
    for (size_t i = 0; i < g_verses.size(); i++) style_verse(g_verses[i], highlighted((int)i + 1));
    lv_obj_update_layout(g_text);
    if (keep >= 0) lv_obj_scroll_to_y(g_text, lv_obj_get_y(g_verses[keep]), LV_ANIM_OFF);
    update_header();
}

void on_size(lv_event_t *e)
{
    touched();
    const int dir = (int)(intptr_t)lv_event_get_user_data(e);
    const int n = (int)(sizeof(kSizes) / sizeof(kSizes[0]));
    const int next = g_size + dir;
    if (next < 0 || next >= n) return;
    g_size = next;
    save_size();
    restyle();
    if (g_tab == Tab::Commentary && g_book >= 0) {
        // Rebuild at the section at the top of the view.
        const int32_t top = lv_obj_get_scroll_y(g_notes);
        int verse = 0;
        for (const NoteHeading &h : g_note_heads) {
            if (lv_obj_get_y(h.label) <= top + 40 && h.chapter == g_chapter) verse = h.verse;
        }
        build_notes(verse, verse ? -1 : g_notes_first);
    }
}

void on_text_event(lv_event_t *)
{
    touched();
}

lv_obj_t *small_button(lv_obj_t *parent, const char *text, lv_event_cb_t cb, intptr_t arg, int w = 64)
{
    lv_obj_t *b = ui::button(parent, text, ui::kPanelHi, cb, w, 44, 20, (void *)arg);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(ui::kLine), 0);
    return b;
}

}  // namespace

void ui_reader_create(lv_obj_t *parent, const kjv::BibleData *bible, int x, int y, int w, int h)
{
    g_bible = bible;
    load_size();
    g_verses.clear();
    g_book = -1;
    g_has_hit = false;

    g_root = ui::box(parent);
    lv_obj_set_pos(g_root, x, y);
    lv_obj_set_size(g_root, w, h);
    lv_obj_set_style_bg_color(g_root, lv_color_hex(ui::kPanel), 0);
    lv_obj_set_style_bg_opa(g_root, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(g_root, 14, 0);
    lv_obj_set_style_clip_corner(g_root, true, 0);

    // Tabs along the top: the chapter, or the commentary on it.
    constexpr int kTabsH = 38;
    lv_obj_t *tabs = ui::box(g_root);
    lv_obj_set_size(tabs, w, kTabsH);
    lv_obj_set_style_bg_color(tabs, lv_color_hex(ui::kBg), 0);
    lv_obj_set_style_bg_opa(tabs, LV_OPA_COVER, 0);
    const char *const kTabNames[] = {"Scripture", "Commentary"};
    for (int i = 0; i < 2; i++) {
        lv_obj_t *b = lv_button_create(tabs);
        lv_obj_set_size(b, 150, kTabsH);
        lv_obj_set_pos(b, 8 + i * 154, 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_radius(b, 0, 0);
        lv_obj_set_style_border_side(b, LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_color(b, lv_color_hex(ui::kGold), 0);
        lv_obj_set_style_text_font(b, ui::font(18), 0);
        lv_obj_add_event_cb(b, on_tab, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, kTabNames[i]);
        lv_obj_center(l);
        g_tab_buttons[i] = b;
    }
    g_source = ui::label(tabs, 14, ui::kTextFaint, "");
    lv_obj_set_size(g_source, w - 2 * 154 - 30, 18);
    lv_label_set_long_mode(g_source, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_align(g_source, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(g_source, LV_ALIGN_RIGHT_MID, -14, 0);

    // Header: title and what was found on the left, controls on the right.
    constexpr int kHeaderH = 58;
    lv_obj_t *header = ui::box(g_root);
    lv_obj_set_pos(header, 0, kTabsH);
    lv_obj_set_size(header, w, kHeaderH);
    lv_obj_set_style_border_side(header, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(header, 1, 0);
    lv_obj_set_style_border_color(header, lv_color_hex(ui::kLine), 0);

    // Controls first, so the title gets whatever width is left.
    constexpr int kBtn = 56, kGap = 8;
    g_controls = ui::box(header);
    lv_obj_set_size(g_controls, LV_SIZE_CONTENT, 44);
    lv_obj_set_flex_flow(g_controls, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(g_controls, kGap, 0);
    lv_obj_align(g_controls, LV_ALIGN_RIGHT_MID, -12, 0);
    g_back = small_button(g_controls, LV_SYMBOL_REFRESH, on_back, 0, kBtn);
    lv_obj_set_style_bg_color(g_back, lv_color_hex(0x4A3C18), 0);
    g_prev = small_button(g_controls, LV_SYMBOL_LEFT, on_prev, 0, kBtn);
    g_next = small_button(g_controls, LV_SYMBOL_RIGHT, on_next, 0, kBtn);
    const int text_w = w - 18 - (3 * kBtn + 2 * kGap) - 12 - 14;

    g_title = ui::label(header, 28, ui::kGold, "");
    lv_obj_set_size(g_title, text_w, 34);
    lv_label_set_long_mode(g_title, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_pos(g_title, 18, 3);
    g_found = ui::label(header, 14, ui::kTextDim, "");
    lv_obj_set_size(g_found, text_w, 18);
    lv_label_set_long_mode(g_found, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_pos(g_found, 18, 36);

    // Verses: a scrolling column.
    g_text = ui::box(g_root);
    lv_obj_set_pos(g_text, 0, kTabsH + kHeaderH);
    lv_obj_set_size(g_text, w, h - kTabsH - kHeaderH);
    lv_obj_set_scrollable(g_text, true);
    lv_obj_set_scroll_dir(g_text, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(g_text, LV_SCROLLBAR_MODE_ACTIVE);
    lv_obj_set_flex_flow(g_text, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_left(g_text, 10, 0);
    lv_obj_set_style_pad_right(g_text, 70, 0);  // room for the page buttons
    lv_obj_set_style_pad_ver(g_text, 10, 0);
    lv_obj_set_style_pad_row(g_text, 2, 0);
    lv_obj_add_event_cb(g_text, on_text_event, LV_EVENT_SCROLL_BEGIN, nullptr);
    lv_obj_add_event_cb(g_text, on_text_event, LV_EVENT_PRESSED, nullptr);

    // Commentary: another scrolling column in the same place.
    g_notes = ui::box(g_root);
    lv_obj_set_pos(g_notes, 0, kTabsH + kHeaderH);
    lv_obj_set_size(g_notes, w, h - kTabsH - kHeaderH);
    lv_obj_set_scrollable(g_notes, true);
    lv_obj_set_scroll_dir(g_notes, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(g_notes, LV_SCROLLBAR_MODE_ACTIVE);
    lv_obj_set_flex_flow(g_notes, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(g_notes, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_left(g_notes, 16, 0);
    lv_obj_set_style_pad_right(g_notes, 74, 0);  // room for the page buttons
    lv_obj_set_style_pad_ver(g_notes, 10, 0);
    lv_obj_set_style_pad_row(g_notes, 2, 0);
    lv_obj_add_event_cb(g_notes, on_notes_scroll, LV_EVENT_SCROLL_BEGIN, nullptr);
    lv_obj_add_event_cb(g_notes, on_text_event, LV_EVENT_PRESSED, nullptr);
    lv_obj_set_hidden(g_notes, true);

    // Text size and page up / down, floating down the right edge.
    g_smaller = ui::button(g_root, "A-", ui::kPanelHi, on_size, 52, 52, 20, (void *)(intptr_t)-1);
    lv_obj_align(g_smaller, LV_ALIGN_BOTTOM_RIGHT, -10, -196);
    g_larger = ui::button(g_root, "A+", ui::kPanelHi, on_size, 52, 52, 20, (void *)(intptr_t)1);
    lv_obj_align(g_larger, LV_ALIGN_BOTTOM_RIGHT, -10, -134);
    g_page_up = ui::button(g_root, LV_SYMBOL_UP, ui::kPanelHi, on_page, 52, 52, 22, (void *)(intptr_t)-1);
    lv_obj_align(g_page_up, LV_ALIGN_BOTTOM_RIGHT, -10, -72);
    g_page_down = ui::button(g_root, LV_SYMBOL_DOWN, ui::kPanelHi, on_page, 52, 52, 22, (void *)(intptr_t)1);
    lv_obj_align(g_page_down, LV_ALIGN_BOTTOM_RIGHT, -10, -10);

    g_empty = ui::label(g_root, 22, ui::kTextDim, "");
    lv_obj_set_width(g_empty, w - 80);
    lv_label_set_long_mode(g_empty, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(g_empty, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_line_space(g_empty, 8, 0);
    lv_obj_center(g_empty);

    lv_label_set_text(g_title, "King James Bible");
    lv_obj_set_hidden(g_found, true);
    show_tab(Tab::Scripture);
}

void ui_reader_show(const kjv::VerseRef &ref, const std::string &label, const std::string &why, uint32_t why_color)
{
    if (!g_bible || ref.book >= kjv::BibleData::kBooks) return;
    g_hit = ref;
    g_has_hit = true;
    char hex[8];
    snprintf(hex, sizeof(hex), "%06X", (unsigned)why_color);
    lv_label_set_recolor(g_found, true);
    std::string found = "Found " + label + "   #" + hex + " " LV_SYMBOL_BULLET " ";
    for (char c : why) {
        if (c != '#') found += c;
    }
    found += "#";
    lv_label_set_text(g_found, found.c_str());
    open_chapter(ref.book, ref.chapter, true, false);
}

void ui_reader_show_empty(const char *text)
{
    lv_label_set_text(g_empty, text);
    lv_obj_set_hidden(g_empty, g_tab == Tab::Commentary);
    for (lv_obj_t *o : {g_text, g_controls, g_page_up, g_page_down, g_smaller, g_larger}) lv_obj_set_hidden(o, true);
}

uint32_t ui_reader_idle_ms()
{
    if (!g_touched_at) return UINT32_MAX;
    return (uint32_t)((esp_timer_get_time() - g_touched_at) / 1000);
}
