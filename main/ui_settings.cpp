#include "ui_settings.h"

#include <string>

#include "esp_system.h"
#include "lvgl.h"
#include "ota.h"
#include "portal.h"
#include "screen_sleep.h"
#include "sdkconfig.h"
#include "settings.h"
#include "suggest.h"
#include "transcript.h"
#include "ui_theme.h"
#include "wifi.h"
#include "remote_mic.h"
#include "soniox.h"

namespace {

constexpr int kMargin = 24;
constexpr int kTopH = 64;
constexpr int kColW = (kScreenW - 3 * kMargin) / 2;  // two columns
constexpr int kQr = 220;

lv_obj_t *qr(lv_obj_t *parent, int size)
{
    lv_obj_t *q = lv_qrcode_create(parent);
    lv_qrcode_set_size(q, size);
    lv_qrcode_set_dark_color(q, lv_color_black());
    lv_qrcode_set_light_color(q, lv_color_white());
    // White border = quiet zone, so phone cameras pick it up on black.
    lv_obj_set_style_border_color(q, lv_color_white(), 0);
    lv_obj_set_style_border_width(q, 10, 0);
    return q;
}

void set_qr(lv_obj_t *q, std::string &shown, const std::string &data)
{
    if (data == shown) return;
    shown = data;
    lv_qrcode_update(q, data.data(), data.size());
}

uint32_t state_color(PortalState s)
{
    switch (s) {
    case PortalState::Done: return 0x80E080;
    case PortalState::Failed: return 0xFF7060;
    default: return 0xD0D0D0;
    }
}

// ---- first-time setup: QR on the left, steps on the right -----------------------

struct {
    lv_obj_t *step;
    lv_obj_t *qr;
    std::string qr_data;
    lv_obj_t *details;
    lv_obj_t *status;
} g_setup;

void setup_refresh(lv_timer_t *)
{
    const PortalInfo p = portal_info();
    const bool joined = p.clients > 0 || p.state != PortalState::Idle;
    if (!joined) {
        lv_label_set_text(g_setup.step, "1. On your phone, scan the code to join the display's Wi-Fi.");
        set_qr(g_setup.qr, g_setup.qr_data, "WIFI:T:WPA;S:" + p.ap_ssid + ";P:" + p.ap_password + ";;");
        lv_label_set_text_fmt(g_setup.details, "Network   %s\nPassword  %s", p.ap_ssid.c_str(), p.ap_password.c_str());
    } else {
        lv_label_set_text(g_setup.step, "2. The setup page should open on the phone. If it doesn't, scan the code.");
        set_qr(g_setup.qr, g_setup.qr_data, p.url);
        lv_label_set_text_fmt(g_setup.details, "or open  %s", p.url.c_str());
    }
    lv_label_set_text(g_setup.status, p.message.c_str());
    lv_obj_set_style_text_color(g_setup.status, lv_color_hex(state_color(p.state)), 0);
}

// ---- settings ---------------------------------------------------------------------

struct {
    lv_obj_t *screen;
    lv_obj_t *main_screen;
    lv_obj_t *menu;   // the two columns
    lv_obj_t *phone;  // QR + PIN while the LAN page is up
    lv_obj_t *qr;
    std::string qr_data;
    lv_obj_t *url;
    lv_obj_t *pin;
    lv_obj_t *status;
    lv_obj_t *info;
    lv_obj_t *reset_button;
    lv_timer_t *timer;
    lv_timer_t *reset_timer;
    bool reset_armed;
    lv_obj_t *fw_hint;
    lv_obj_t *fw_button;
    lv_timer_t *fw_timer;
} g_set;

void settings_close()
{
    portal_stop();
    if (g_set.timer) lv_timer_delete(g_set.timer);
    if (g_set.reset_timer) lv_timer_delete(g_set.reset_timer);
    if (g_set.fw_timer) lv_timer_delete(g_set.fw_timer);
    lv_obj_t *old = g_set.screen;
    lv_obj_t *main = g_set.main_screen;
    g_set = {};
    lv_screen_load(main);
    lv_obj_delete(old);
}

void on_back(lv_event_t *)
{
    settings_close();
}

void phone_refresh(lv_timer_t *)
{
    const PortalInfo p = portal_info();
    if (p.mode != PortalMode::Lan) return;
    set_qr(g_set.qr, g_set.qr_data, p.url);
    std::string addr = p.url;
    if (addr.rfind("http://", 0) == 0) addr.erase(0, 7);
    if (!addr.empty() && addr.back() == '/') addr.pop_back();
    lv_label_set_text(g_set.url, addr.c_str());
    lv_label_set_text_fmt(g_set.pin, "PIN  %s", p.pin.c_str());
    lv_label_set_text(g_set.status, p.message.c_str());
    lv_obj_set_style_text_color(g_set.status, lv_color_hex(state_color(p.state)), 0);
}

void on_change(lv_event_t *)
{
    if (!wifi_connected()) {
        // The saved Wi-Fi isn't working here: restart into setup mode.
        settings_request_setup();
        esp_restart();
    }
    if (!portal_start_lan(settings_load())) return;
    lv_obj_set_hidden(g_set.menu, true);
    lv_obj_set_hidden(g_set.phone, false);
    phone_refresh(nullptr);
    g_set.timer = lv_timer_create(phone_refresh, 300, nullptr);
}

void disarm_reset(lv_timer_t *)
{
    g_set.reset_armed = false;
    g_set.reset_timer = nullptr;
    ui::button_set_text(g_set.reset_button, "Reset all");
}

void on_reset(lv_event_t *)
{
    if (!g_set.reset_armed) {
        // Two taps, so a stray touch can't wipe the settings.
        g_set.reset_armed = true;
        ui::button_set_text(g_set.reset_button, "Tap again to erase");
        g_set.reset_timer = lv_timer_create(disarm_reset, 4000, nullptr);
        lv_timer_set_repeat_count(g_set.reset_timer, 1);
        return;
    }
    settings_reset();
    esp_restart();
}

bool checked(lv_event_t *e)
{
    return lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED);
}

void on_sleep_switch(lv_event_t *e) { screen_sleep_set_enabled(checked(e)); }
void on_transcript_switch(lv_event_t *e) { transcript_set_enabled(checked(e)); }
void on_claude_switch(lv_event_t *e) { suggest_set_claude(checked(e)); }
void on_silence_switch(lv_event_t *e)
{
    soniox_set_silence_pause(checked(e));
    settings_set_silence_pause(checked(e));
}

// The microphone is chosen at boot: save and restart.
void on_wired_mic_switch(lv_event_t *e)
{
    settings_set_wired_mic(checked(e));
    esp_restart();
}

void info_refresh()
{
    const Settings s = settings_load();
    const std::string joined = wifi_ssid();
    const size_t saved = settings_networks().size();
    std::string wifi = joined.empty() ? "not connected" : joined + "  " + wifi_ip();
    std::string mic;
    if (settings_wired_mic()) {
        mic = "Soniox key:  " + (s.soniox_key.empty() ? std::string("none") : settings_key_hint(s.soniox_key));
    } else {
        mic = remote_mic_name();
        if (mic.empty()) mic = "not found";
        mic = "Mic board:  " + mic;
    }
    lv_label_set_text_fmt(g_set.info, "Wi-Fi:  %s  (%u saved)\n%s\nAnthropic key:  %s\nVersion:  %s", wifi.c_str(),
                          (unsigned)saved, mic.c_str(),
                          s.anthropic_key.empty() ? "none" : settings_key_hint(s.anthropic_key).c_str(),
                          ota_running_version());
}

void fw_refresh(lv_timer_t *)
{
    const OtaInfo o = ota_info();
    const char *button = nullptr;  // hidden while busy
    char hint[96];
    switch (o.state) {
    case OtaState::Idle:
        snprintf(hint, sizeof(hint), "Installed: %s", ota_running_version());
        button = "Check";
        break;
    case OtaState::Checking: snprintf(hint, sizeof(hint), "Checking for updates..."); break;
    case OtaState::UpToDate:
        snprintf(hint, sizeof(hint), "%s is the latest", ota_running_version());
        button = "Check";
        break;
    case OtaState::Available:
        snprintf(hint, sizeof(hint), "%s available (now %s)", o.latest.c_str(), ota_running_version());
        button = "Update";
        break;
    case OtaState::Downloading: snprintf(hint, sizeof(hint), "Downloading %s: %d%%", o.latest.c_str(), o.percent); break;
    case OtaState::Restarting: snprintf(hint, sizeof(hint), "Installed. Restarting..."); break;
    case OtaState::Failed:
        snprintf(hint, sizeof(hint), "%s", o.message.c_str());
        button = "Retry";
        break;
    }
    lv_label_set_text(g_set.fw_hint, hint);
    lv_obj_set_hidden(g_set.fw_button, button == nullptr);
    if (button) ui::button_set_text(g_set.fw_button, button);
    lv_obj_set_style_bg_color(g_set.fw_button, lv_color_hex(o.state == OtaState::Available ? ui::kGreen : ui::kBlue), 0);
    info_refresh();
}

void on_fw_button(lv_event_t *)
{
    if (ota_info().state == OtaState::Available) {
        ota_install();
    } else {
        ota_check();
    }
    fw_refresh(nullptr);
}

// A row: title, hint underneath, control on the right.
lv_obj_t *row(lv_obj_t *parent, const char *title, const char *hint, lv_obj_t **hint_out = nullptr)
{
    lv_obj_t *r = ui::box(parent);
    lv_obj_set_size(r, kColW, 62);
    lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(r, 1, 0);
    lv_obj_set_style_border_color(r, lv_color_hex(ui::kLine), 0);
    lv_obj_t *t = ui::label(r, 20, ui::kText, title);
    lv_obj_align(t, LV_ALIGN_LEFT_MID, 4, -11);
    lv_obj_t *h = ui::label(r, 14, ui::kTextDim, hint);
    lv_obj_set_size(h, kColW - 130, 18);  // one line: DOTS needs a fixed height
    lv_label_set_long_mode(h, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_align(h, LV_ALIGN_LEFT_MID, 4, 14);
    if (hint_out) *hint_out = h;
    return r;
}

lv_obj_t *switch_row(lv_obj_t *parent, const char *title, const char *hint, bool on, lv_event_cb_t cb)
{
    lv_obj_t *r = row(parent, title, hint);
    lv_obj_t *sw = lv_switch_create(r);
    lv_obj_set_size(sw, 70, 36);
    lv_obj_align(sw, LV_ALIGN_RIGHT_MID, -4, 0);
    lv_obj_set_style_bg_color(sw, lv_color_hex(ui::kGreen), (lv_style_selector_t)LV_PART_INDICATOR | LV_STATE_CHECKED);
    if (on) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, cb, LV_EVENT_VALUE_CHANGED, nullptr);
    return sw;
}

lv_obj_t *column(lv_obj_t *parent, int x)
{
    lv_obj_t *c = ui::box(parent);
    lv_obj_set_pos(c, x, 0);
    lv_obj_set_size(c, kColW, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c, 4, 0);
    return c;
}

}  // namespace

void ui_setup_build()
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_clean(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(ui::kBg), 0);
    lv_obj_set_scrollable(scr, false);

    g_setup.qr = qr(scr, 300);
    g_setup.qr_data.clear();
    lv_obj_align(g_setup.qr, LV_ALIGN_LEFT_MID, 60, 0);

    const int x = 60 + 300 + 20 + 50;
    const int w = kScreenW - x - 40;
    lv_obj_t *title = ui::label(scr, 32, ui::kGold, "Set up KJV Cues");
    lv_obj_set_pos(title, x, 70);

    g_setup.step = ui::label(scr, 22, ui::kText);
    lv_obj_set_width(g_setup.step, w);
    lv_label_set_long_mode(g_setup.step, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_pos(g_setup.step, x, 130);

    g_setup.details = ui::label(scr, 22, ui::kGold);
    lv_obj_set_width(g_setup.details, w);
    lv_obj_set_pos(g_setup.details, x, 240);

    g_setup.status = ui::label(scr, 18, 0xD0D0D0);
    lv_obj_set_width(g_setup.status, w);
    lv_label_set_long_mode(g_setup.status, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_pos(g_setup.status, x, 330);

    setup_refresh(nullptr);
    lv_timer_create(setup_refresh, 300, nullptr);
}

bool ui_settings_is_open()
{
    return g_set.screen != nullptr;
}

void ui_settings_open()
{
    if (g_set.screen) return;
    g_set.main_screen = lv_screen_active();
    lv_obj_t *scr = g_set.screen = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(ui::kBg), 0);
    lv_obj_set_scrollable(scr, false);

    // Top: Back on the left, title.
    lv_obj_t *back = ui::button(scr, LV_SYMBOL_LEFT "  Back", ui::kPanelHi, on_back, 140, 46, 20);
    lv_obj_set_pos(back, kMargin - 8, 10);
    lv_obj_t *title = ui::label(scr, 28, ui::kGold, "Settings");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 16);

    g_set.menu = ui::box(scr);
    lv_obj_set_pos(g_set.menu, kMargin, kTopH + 8);
    lv_obj_set_size(g_set.menu, kScreenW - 2 * kMargin, kScreenH - kTopH - 16);
    lv_obj_set_scrollable(g_set.menu, true);
    lv_obj_set_scroll_dir(g_set.menu, LV_DIR_VER);

    // Left column: what's set up, phone setup, firmware, reset.
    lv_obj_t *left = column(g_set.menu, 0);
    g_set.info = ui::label(left, 16, ui::kTextDim);
    lv_obj_set_width(g_set.info, kColW);
    lv_label_set_long_mode(g_set.info, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_line_space(g_set.info, 8, 0);
    lv_obj_set_style_pad_bottom(g_set.info, 12, 0);
    info_refresh();

    lv_obj_t *phone_row = row(left, "Wi-Fi and keys", "Change them from a phone");
    lv_obj_t *change = ui::button(phone_row, "Phone setup", ui::kBlue, on_change, 150, 44, 18);
    lv_obj_align(change, LV_ALIGN_RIGHT_MID, -4, 0);

    lv_obj_t *fw_row = row(left, "Firmware", "", &g_set.fw_hint);
    g_set.fw_button = ui::button(fw_row, "Check", ui::kBlue, on_fw_button, 110, 44, 18);
    lv_obj_align(g_set.fw_button, LV_ALIGN_RIGHT_MID, -4, 0);
    fw_refresh(nullptr);
    g_set.fw_timer = lv_timer_create(fw_refresh, 500, nullptr);

    lv_obj_t *reset_row = row(left, "Reset", "Erase Wi-Fi and keys");
    g_set.reset_button = ui::button(reset_row, "Reset all", 0x7A2828, on_reset, 170, 44, 18);
    lv_obj_align(g_set.reset_button, LV_ALIGN_RIGHT_MID, -4, 0);

    // Right column: switches.
    lv_obj_t *right = column(g_set.menu, kColW + kMargin);
    switch_row(right, "Wired mic", settings_wired_mic() ? "INMP441 here; off: AMOLED board"
                                                        : "Off: AMOLED board; restarts",
               settings_wired_mic(), on_wired_mic_switch);
    if (settings_wired_mic()) {
        switch_row(right, "Pause on silence", "Disconnect Soniox after 15 s quiet", soniox_silence_pause(),
                   on_silence_switch);
    }
    switch_row(right, "Screen sleep", "Backlight off after 3 min idle", screen_sleep_enabled(), on_sleep_switch);
    const ClaudeState claude = suggest_claude_state();
    const char *claude_hint = claude == ClaudeState::NoKey         ? "Needs an Anthropic key"
                              : claude == ClaudeState::KeyRejected ? "Key rejected: check it"
                                                                   : "Claude picks verses by meaning";
    lv_obj_t *claude_sw =
        switch_row(right, "Claude suggestions", claude_hint, claude == ClaudeState::On, on_claude_switch);
    if (claude == ClaudeState::NoKey) lv_obj_add_state(claude_sw, LV_STATE_DISABLED);
    switch_row(right, "Save transcripts",
               transcript_card_present() ? "One file a day on the microSD card" : "No microSD card found",
               transcript_enabled(), on_transcript_switch);

    // Phone panel: QR on the left, address and PIN on the right.
    g_set.phone = ui::box(scr);
    lv_obj_set_pos(g_set.phone, 0, kTopH);
    lv_obj_set_size(g_set.phone, kScreenW, kScreenH - kTopH);
    lv_obj_set_hidden(g_set.phone, true);
    g_set.qr = qr(g_set.phone, kQr);
    lv_obj_align(g_set.qr, LV_ALIGN_LEFT_MID, 90, -10);
    const int x = 90 + kQr + 20 + 60;
    lv_obj_t *hint = ui::label(g_set.phone, 20, ui::kTextDim, "Scan on a phone on the same Wi-Fi, or open:");
    lv_obj_set_width(hint, kScreenW - x - 20);
    lv_label_set_long_mode(hint, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_pos(hint, x, 40);
    g_set.url = ui::label(g_set.phone, 40, 0xFFFFFF);
    lv_obj_set_pos(g_set.url, x, 100);
    g_set.pin = ui::label(g_set.phone, 48, ui::kGold);
    lv_obj_set_pos(g_set.pin, x, 180);
    g_set.status = ui::label(g_set.phone, 18, 0xD0D0D0);
    lv_obj_set_width(g_set.status, kScreenW - x - 30);
    lv_label_set_long_mode(g_set.status, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_pos(g_set.status, x, 270);

    lv_screen_load(scr);
}
