// KJV Cues on the Waveshare ESP32-S3-Touch-LCD-7 (800x480, landscape).
//
// Speech -> text comes either from an AMOLED KJV Cues board over ESP-NOW/UDP
// (the default) or from an INMP441 wired to this board plus Soniox
// (Settings > Wired mic, read at boot). Either way each committed sentence
// goes to the suggestion engine, and verses open in the chapter reader.
//
// With no Wi-Fi saved (or after "Phone setup" with no working network), it
// boots into setup instead: its own Wi-Fi network and a setup page for a
// phone (portal.cpp).

#include "bible.h"
#include "board.h"
#include "clock.h"
#include "display.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "live.h"
#include "lvgl.h"
#include "nvs_flash.h"
#include "ota.h"
#include "portal.h"
#include "screen_sleep.h"
#include "sdkconfig.h"
#include "settings.h"
#include "suggest.h"
#include "transcript.h"
#include "ui_live.h"
#include "ui_settings.h"
#include "ui_theme.h"
#include "wifi.h"
#if CONFIG_KJV_DEBUG_CONSOLE
#include "debug_shot.h"
#endif
#include "audio.h"
#include "remote_mic.h"
#include "soniox.h"

static const char *TAG = "kjv";

namespace {

void init_nvs()
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
}

void on_segment(const std::string &segment)
{
    transcript_text(segment);
    suggest_feed(segment);
}

constexpr int kSplashMs = 1500;  // minimum time the title is up
constexpr int kFadeMs = 300;
int64_t g_splash_at;
lv_obj_t *g_splash;

void start_display()
{
    if (!display_start()) return;
    if (display_lock()) {
        lv_obj_t *scr = lv_screen_active();
        lv_obj_set_style_bg_color(scr, lv_color_hex(ui::kBg), 0);
        g_splash = ui::box(scr);
        lv_obj_set_size(g_splash, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(g_splash, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(g_splash, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(g_splash, 14, 0);
        ui::label(g_splash, 48, ui::kGold, "KJV Cues");
        ui::label(g_splash, 24, ui::kTextDim, ota_running_version());
        lv_obj_center(g_splash);
        lv_obj_fade_in(g_splash, 500, 0);
        display_unlock();
    }
    // First frame drawn, then the backlight: no flash of garbage at power-on.
    vTaskDelay(pdMS_TO_TICKS(60));
    display_set_on(true);
    g_splash_at = esp_timer_get_time();
}

void finish_display(void (*build)())
{
    const int shown_ms = (int)((esp_timer_get_time() - g_splash_at) / 1000);
    if (shown_ms < kSplashMs - kFadeMs) vTaskDelay(pdMS_TO_TICKS(kSplashMs - kFadeMs - shown_ms));
    if (g_splash && display_lock()) {
        lv_obj_fade_out(g_splash, kFadeMs, 0);
        display_unlock();
        vTaskDelay(pdMS_TO_TICKS(kFadeMs));
    }
    if (display_lock()) {
        g_splash = nullptr;
        build();
        screen_sleep_start();
        display_unlock();
    }
}

const char *reset_reason_text()
{
    switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "power on";
    case ESP_RST_SW: return "restart";
    case ESP_RST_PANIC: return "crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return "watchdog";
    case ESP_RST_BROWNOUT: return "low power (brownout)";
    case ESP_RST_USB: return "USB";
    case ESP_RST_EXT: return "reset pin";
    default: return "other";
    }
}

}  // namespace

extern "C" void app_main(void)
{
    ESP_LOGI(TAG, "KJV Cues 7\" %s starting", ota_running_version());
    init_nvs();
    live_init();
    board_log_system_info();
    board_init();

    const Settings settings = settings_load();
    if (settings.wifi_ssid.empty() || settings_take_setup_request()) {
        ESP_LOGI(TAG, "starting setup");
        start_display();
        finish_display(ui_setup_build);
        portal_start_setup(settings);
        ota_mark_good();  // screen and setup page are up
        return;
    }
    start_display();

    // Load the Bible while the title is showing.
    if (const kjv::BibleData *bible = bible_open()) {
        suggest_start(*bible, settings.anthropic_key);
    } else {
        live_set_stt(SttState::Error, "Bible data missing: idf.py bible-flash");
    }
    finish_display(ui_live_build);
    transcript_start();
#if CONFIG_KJV_DEBUG_CONSOLE
    // UART0 is GPIO43/44, which the wired mic takes over.
    if (!settings_wired_mic()) debug_shot_start(on_segment);
#endif
    const bool wired = settings_wired_mic();
    ESP_LOGI(TAG, "%s started; last reset: %s", ota_running_version(), reset_reason_text());

    if (wired) audio_start(soniox_send_pcm);

    // No saved network left (all forgotten) for a minute: restart into
    // setup. With saved networks it keeps retrying them instead, since a
    // busy access point can refuse a few attempts in a row.
    wifi_start(60 * 1000, [] {
        settings_request_setup();
        esp_restart();
    });

    if (!wired) {
        remote_mic_start(on_segment);
        while (!wifi_wait_connected(30000)) {
            ESP_LOGW(TAG, "still waiting for Wi-Fi");
        }
        ota_mark_good();
        clock_start();
    } else if (settings.soniox_key.empty()) {
        live_set_stt(SttState::Off, "No Soniox key: add it in Settings > Phone setup");
        ota_mark_good();
        return;
    } else {
        while (!wifi_wait_connected(30000)) {
            ESP_LOGW(TAG, "still waiting for Wi-Fi");
        }
        ota_mark_good();  // screen up and Wi-Fi joined: this version works
        clock_start();
        soniox_set_silence_pause(settings_silence_pause());
        soniox_start(settings.soniox_key, on_segment);
    }

    ESP_LOGI(TAG, "free internal: %u KB, free psram: %u KB",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
}
