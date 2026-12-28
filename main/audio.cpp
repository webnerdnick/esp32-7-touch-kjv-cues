#include "audio.h"

#include <cmath>

#include "driver/i2s_std.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "live.h"
#include "sdkconfig.h"

static const char *TAG = "audio";

namespace {

AudioSink g_sink;
i2s_chan_handle_t g_rx;

bool open_mic()
{
    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan.dma_desc_num = 6;
    chan.dma_frame_num = 320;  // 20 ms per DMA buffer
    if (i2s_new_channel(&chan, nullptr, &g_rx) != ESP_OK) return false;

    // The INMP441 sends 24-bit samples left-justified in 32-bit slots, on
    // the channel its L/R pin selects.
    i2s_std_config_t cfg = {};
    cfg.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(kAudioSampleRate);
    cfg.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_MONO);
#if CONFIG_KJV_MIC_RIGHT
    cfg.slot_cfg.slot_mask = I2S_STD_SLOT_RIGHT;
#else
    cfg.slot_cfg.slot_mask = I2S_STD_SLOT_LEFT;
#endif
    cfg.gpio_cfg.mclk = I2S_GPIO_UNUSED;
    cfg.gpio_cfg.bclk = (gpio_num_t)CONFIG_KJV_MIC_BCLK_GPIO;
    cfg.gpio_cfg.ws = (gpio_num_t)CONFIG_KJV_MIC_WS_GPIO;
    cfg.gpio_cfg.dout = I2S_GPIO_UNUSED;
    cfg.gpio_cfg.din = (gpio_num_t)CONFIG_KJV_MIC_DATA_GPIO;
    if (i2s_channel_init_std_mode(g_rx, &cfg) != ESP_OK) return false;
    return i2s_channel_enable(g_rx) == ESP_OK;
}

void mic_task(void *)
{
    if (!open_mic()) {
        ESP_LOGE(TAG, "microphone (I2S) init failed");
        live_set_stt(SttState::Error, "Microphone failed to start");
        vTaskDelete(nullptr);
        return;
    }
    ESP_LOGI(TAG, "INMP441 on SCK %d, WS %d, SD %d: %d Hz mono, gain +%d dB", CONFIG_KJV_MIC_BCLK_GPIO,
             CONFIG_KJV_MIC_WS_GPIO, CONFIG_KJV_MIC_DATA_GPIO, kAudioSampleRate, 6 * CONFIG_KJV_MIC_GAIN_SHIFT);

    static int32_t raw[kAudioChunkSamples];
    static int16_t pcm[kAudioChunkSamples];
    // 24-bit sample in the top of the slot: >> 8 is the sample, a further
    // >> 8 is 16-bit full scale. Each bit of gain is one less shift.
    constexpr int kShift = 16 - CONFIG_KJV_MIC_GAIN_SHIFT;
    float dc = 0;  // the INMP441 has a small DC offset; a slow high-pass removes it
    int chunks = 0;
    float peak_db = -90.0f;
    bool all_zero_logged = false;
    while (true) {
        size_t got = 0;
        if (i2s_channel_read(g_rx, raw, sizeof(raw), &got, 1000) != ESP_OK || got != sizeof(raw)) {
            ESP_LOGW(TAG, "read failed or short (%u bytes)", (unsigned)got);
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        double sum = 0;
        bool any = false;
        for (size_t i = 0; i < kAudioChunkSamples; i++) {
            any |= raw[i] != 0;
            float v = (float)(raw[i] >> kShift);
            dc += 0.0005f * (v - dc);
            v -= dc;
            v = v > 32767.0f ? 32767.0f : v < -32768.0f ? -32768.0f : v;
            pcm[i] = (int16_t)v;
            sum += (double)v * v;
        }
        if (!any && !all_zero_logged) {
            // Every sample exactly 0: no data on SD. Wiring, the UART
            // switch, or the L/R channel setting.
            ESP_LOGW(TAG, "microphone sends only zeros: check wiring, the UART1/UART2 switch (UART2), and L/R");
            all_zero_logged = true;
        }
        const float rms = sqrtf((float)(sum / kAudioChunkSamples));
        const float db = rms > 0.5f ? 20.0f * log10f(rms / 32768.0f) : -90.0f;
        live_set_level(db);
        peak_db = db > peak_db ? db : peak_db;
        if (++chunks % 50 == 0) {  // every 5 s
            ESP_LOGI(TAG, "level: last %.1f dBFS, 5s peak %.1f dBFS", db, peak_db);
            peak_db = -90.0f;
        }
        if (g_sink) g_sink(pcm, kAudioChunkSamples);
    }
}

}  // namespace

void audio_start(AudioSink sink)
{
    g_sink = sink;
    xTaskCreatePinnedToCore(mic_task, "mic", 4096, nullptr, 6, nullptr, 1);
}
