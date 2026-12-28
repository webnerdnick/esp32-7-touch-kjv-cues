#include "display.h"

#include <atomic>

#include "board.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_rgb.h"
#include "esp_lcd_touch_gt911.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_lvgl_port.h"
#include "screen_sleep.h"

static const char *TAG = "display";

namespace {

// Timing and pins from Waveshare's ESP-IDF example for this board
// (09_lvgl_v9_demo, waveshare_rgb_lcd_port.h).
constexpr uint32_t kPixelClockHz = 16 * 1000 * 1000;
constexpr int kBounceLines = 10;  // in internal RAM, refilled from the PSRAM frame buffer

constexpr int kHsync = 46, kVsync = 3, kDe = 5, kPclk = 7;
// DATA0..15: B3-B7, G2-G7, R3-R7.
constexpr int kData[16] = {14, 38, 18, 17, 10, 39, 0, 45, 48, 47, 21, 1, 2, 42, 41, 40};

lv_indev_t *g_input;
lv_indev_read_cb_t g_raw_read;
bool g_swallow;  // the touch that woke the screen: hidden from LVGL until lifted
std::atomic<int64_t> g_inject_until{0};  // debug console taps
std::atomic<int32_t> g_inject_x{0}, g_inject_y{0};

void read_touch(lv_indev_t *indev, lv_indev_data_t *data)
{
    g_raw_read(indev, data);
    if (esp_timer_get_time() < g_inject_until) {
        data->point.x = g_inject_x;
        data->point.y = g_inject_y;
        data->state = LV_INDEV_STATE_PRESSED;
    }
    const bool down = data->state == LV_INDEV_STATE_PRESSED;
    if (down && screen_asleep()) {
        screen_wake();
        g_swallow = true;
    }
    if (g_swallow) {
        if (!down) g_swallow = false;
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

esp_lcd_panel_handle_t new_rgb_panel()
{
    esp_lcd_rgb_panel_config_t cfg = {};
    cfg.clk_src = LCD_CLK_SRC_DEFAULT;
    cfg.timings.pclk_hz = kPixelClockHz;
    cfg.timings.h_res = kScreenW;
    cfg.timings.v_res = kScreenH;
    cfg.timings.hsync_pulse_width = 4;
    cfg.timings.hsync_back_porch = 8;
    cfg.timings.hsync_front_porch = 8;
    cfg.timings.vsync_pulse_width = 4;
    cfg.timings.vsync_back_porch = 8;
    cfg.timings.vsync_front_porch = 8;
    cfg.timings.flags.pclk_active_neg = 1;
    cfg.data_width = 16;
    cfg.bits_per_pixel = 16;
    cfg.num_fbs = 2;  // LVGL draws into one while the other is scanned out
    cfg.bounce_buffer_size_px = kScreenW * kBounceLines;
    cfg.hsync_gpio_num = kHsync;
    cfg.vsync_gpio_num = kVsync;
    cfg.de_gpio_num = kDe;
    cfg.pclk_gpio_num = kPclk;
    cfg.disp_gpio_num = -1;  // backlight is on the expander
    for (int i = 0; i < 16; i++) cfg.data_gpio_nums[i] = kData[i];
    cfg.flags.fb_in_psram = 1;

    esp_lcd_panel_handle_t panel = nullptr;
    ESP_ERROR_CHECK(esp_lcd_new_rgb_panel(&cfg, &panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
    return panel;
}

esp_lcd_touch_handle_t new_touch()
{
    esp_lcd_panel_io_handle_t io = nullptr;
    // ESP_LCD_TOUCH_IO_I2C_GT911_CONFIG(), spelled out: the macro isn't valid C++.
    esp_lcd_panel_io_i2c_config_t io_cfg = {};
    io_cfg.dev_addr = ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS;
    io_cfg.scl_speed_hz = 400000;
    io_cfg.control_phase_bytes = 1;
    io_cfg.dc_bit_offset = 0;
    io_cfg.lcd_cmd_bits = 16;
    io_cfg.flags.disable_control_phase = 1;
    if (esp_lcd_new_panel_io_i2c(board_i2c(), &io_cfg, &io) != ESP_OK) {
        ESP_LOGE(TAG, "touch I2C io failed");
        return nullptr;
    }
    esp_lcd_touch_config_t cfg = {};
    cfg.x_max = kScreenW;
    cfg.y_max = kScreenH;
    cfg.rst_gpio_num = GPIO_NUM_NC;  // reset is on the expander (board_init)
    cfg.int_gpio_num = GPIO_NUM_NC;  // polled
    esp_lcd_touch_handle_t tp = nullptr;
    if (esp_lcd_touch_new_i2c_gt911(io, &cfg, &tp) != ESP_OK) {
        ESP_LOGE(TAG, "GT911 not found");
        return nullptr;
    }
    return tp;
}

}  // namespace

lv_display_t *display_start()
{
    lvgl_port_cfg_t port_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    port_cfg.task_stack = 12 * 1024;
    port_cfg.task_affinity = 1;  // Wi-Fi lives on core 0
    port_cfg.task_max_sleep_ms = 100;
    ESP_ERROR_CHECK(lvgl_port_init(&port_cfg));

    esp_lcd_panel_handle_t panel = new_rgb_panel();

    lvgl_port_display_cfg_t cfg = {};
    cfg.panel_handle = panel;
    cfg.buffer_size = kScreenW * kScreenH;
    cfg.double_buffer = true;
    cfg.hres = kScreenW;
    cfg.vres = kScreenH;
    cfg.color_format = LV_COLOR_FORMAT_RGB565;
    cfg.flags.direct_mode = 1;
    lvgl_port_display_rgb_cfg_t rgb_cfg = {};
    rgb_cfg.flags.bb_mode = 1;
    rgb_cfg.flags.avoid_tearing = 1;
    lv_display_t *disp = lvgl_port_add_disp_rgb(&cfg, &rgb_cfg);
    if (!disp) {
        ESP_LOGE(TAG, "lvgl_port_add_disp_rgb failed");
        return nullptr;
    }

    if (esp_lcd_touch_handle_t tp = new_touch()) {
        lvgl_port_touch_cfg_t touch_cfg = {};
        touch_cfg.disp = disp;
        touch_cfg.handle = tp;
        g_input = lvgl_port_add_touch(&touch_cfg);
    }
    if (g_input) {
        if (display_lock()) {
            g_raw_read = lv_indev_get_read_cb(g_input);
            lv_indev_set_read_cb(g_input, read_touch);
            display_unlock();
        }
    } else {
        ESP_LOGE(TAG, "no touch input");
    }

    ESP_LOGI(TAG, "%dx%d RGB panel at %u MHz, 2 frame buffers in PSRAM", kScreenW, kScreenH,
             (unsigned)(kPixelClockHz / 1000000));
    return disp;
}

lv_indev_t *display_input()
{
    return g_input;
}

bool display_lock(uint32_t timeout_ms)
{
    return lvgl_port_lock(timeout_ms);
}

void display_unlock()
{
    lvgl_port_unlock();
}

void display_set_on(bool on)
{
    board_backlight(on);
}

void display_inject_tap(int x, int y)
{
    g_inject_x = x;
    g_inject_y = y;
    g_inject_until = esp_timer_get_time() + 120 * 1000;
}
