#include "debug_shot.h"

#include <cstdio>
#include <cstring>
#include <string>

#include "display.h"
#include "driver/uart.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "live.h"
#include "lvgl.h"
#include "mbedtls/base64.h"
#include "miniz.h"

static const char *TAG = "debug";

namespace {

DebugSayFn g_on_say;

struct Out {
    uint8_t *data;
    size_t len;
    size_t cap;
};

mz_bool put(const void *buf, int len, void *user)
{
    Out *o = static_cast<Out *>(user);
    if (o->len + len > o->cap) return MZ_FALSE;
    memcpy(o->data + o->len, buf, len);
    o->len += len;
    return MZ_TRUE;
}

void shot()
{
    lv_draw_buf_t *snap = nullptr;
    if (display_lock(2000)) {
        snap = lv_snapshot_take(lv_screen_active(), LV_COLOR_FORMAT_RGB565);
        display_unlock();
    }
    if (!snap) {
        printf("SHOT-FAIL snapshot\n");
        return;
    }
    const uint32_t w = snap->header.w, h = snap->header.h, stride = snap->header.stride;
    const size_t raw = (size_t)stride * h;

    auto *comp = static_cast<tdefl_compressor *>(heap_caps_malloc(sizeof(tdefl_compressor), MALLOC_CAP_SPIRAM));
    Out out = {static_cast<uint8_t *>(heap_caps_malloc(raw, MALLOC_CAP_SPIRAM)), 0, raw};
    bool ok = comp && out.data;
    if (ok) {
        tdefl_init(comp, put, &out, 128 | TDEFL_WRITE_ZLIB_HEADER);
        ok = tdefl_compress_buffer(comp, snap->data, raw, TDEFL_FINISH) == TDEFL_STATUS_DONE;
    }
    if (ok) {
        // Other tasks' log lines would land in the middle of the data.
        esp_log_level_set("*", ESP_LOG_NONE);
        printf("SHOT-BEGIN %u %u %u\n", (unsigned)w, (unsigned)h, (unsigned)stride);
        unsigned char line[260];
        for (size_t i = 0; i < out.len; i += 192) {
            size_t n = 0;
            const size_t chunk = out.len - i < 192 ? out.len - i : 192;
            mbedtls_base64_encode(line, sizeof(line), &n, out.data + i, chunk);
            fwrite(line, 1, n, stdout);
            fputc('\n', stdout);
        }
        printf("SHOT-END %u\n", (unsigned)out.len);
        fflush(stdout);
        esp_log_level_set("*", ESP_LOG_INFO);
    } else {
        printf("SHOT-FAIL compress\n");
    }
    heap_caps_free(comp);
    heap_caps_free(out.data);
    lv_draw_buf_destroy(snap);
}

void console_task(void *)
{
    std::string line;
    for (;;) {
        uint8_t c;
        if (uart_read_bytes(UART_NUM_0, &c, 1, portMAX_DELAY) != 1) continue;
        if (c != '\n' && c != '\r') {
            if (line.size() < 512) line += (char)c;
            continue;
        }
        if (line == "shot") {
            shot();
        } else if (line.rfind("tap ", 0) == 0) {
            int x = 0, y = 0;
            if (sscanf(line.c_str() + 4, "%d %d", &x, &y) == 2) display_inject_tap(x, y);
        } else if (line.rfind("say ", 0) == 0 && g_on_say) {
            const std::string text = line.substr(4);
            live_append_final(" " + text);
            g_on_say(text);
        }
        line.clear();
    }
}

}  // namespace

void debug_shot_start(DebugSayFn on_say)
{
    g_on_say = on_say;
    if (uart_driver_install(UART_NUM_0, 1024, 0, 0, nullptr, 0) != ESP_OK) {
        ESP_LOGW(TAG, "console input unavailable");
        return;
    }
    xTaskCreatePinnedToCoreWithCaps(console_task, "debug", 16384, nullptr, 2, nullptr, 0, MALLOC_CAP_SPIRAM);
    ESP_LOGI(TAG, "debug console: shot | tap <x> <y> | say <text>");
}
