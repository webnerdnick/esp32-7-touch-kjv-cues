#include "remote_mic.h"

#include <atomic>
#include <cstring>
#include <mutex>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "link_proto.h"
#include "link_transport.h"
#include "live.h"
#include "nvs.h"
#include "transcript.h"

static const char *TAG = "remote_mic";

namespace {

RemoteSegmentSink g_on_segment;

std::mutex g_mu;
kjvlink::Peer g_mic;      // guarded by g_mu
bool g_have_mic = false;  // guarded by g_mu
std::string g_name;       // guarded by g_mu
std::atomic<int64_t> g_heard_at{0};
uint32_t g_last_segment = 0;
bool g_any_segment = false;
bool g_was_present = false;
uint32_t g_saved_ip = 0;  // the mic's last address (NVS), to call it directly

uint32_t load_ip()
{
    nvs_handle_t h;
    uint32_t ip = 0;
    if (nvs_open("link", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u32(h, "mic_ip", &ip);
        nvs_close(h);
    }
    return ip;
}

void save_ip(uint32_t ip)
{
    if (!ip || ip == g_saved_ip) return;
    g_saved_ip = ip;
    nvs_handle_t h;
    if (nvs_open("link", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u32(h, "mic_ip", ip);
        nvs_commit(h);
        nvs_close(h);
    }
}

std::string hello(kjvlink::Via via)
{
    return kjvlink::encode_hello(via);
}

void handle(const kjvlink::Packet &p)
{
    uint8_t mac[6];
    kjvlink::Reader r(p.data, p.len);
    const uint8_t type = r.header(mac);
    if (type == (uint8_t)kjvlink::Type::Probe) {
        // A mic board looking for a display: answer it directly.
        uint8_t via = 0;
        r.u8(&via);
        kjvlink::Peer asker;
        memcpy(asker.mac, mac, 6);
        kjvlink::transport_heard(asker, p);
        static int64_t logged_at = 0;
        if (kjvlink::now_ms() - logged_at > 30000) {
            logged_at = kjvlink::now_ms();
            ESP_LOGI(TAG, "probe from mic %02x%02x%02x by %s", mac[3], mac[4], mac[5], kjvlink::via_name(via));
        }
        kjvlink::transport_send(asker, hello(kjvlink::Via::Reply));
        return;
    }
    if (type != (uint8_t)kjvlink::Type::State && type != (uint8_t)kjvlink::Type::Segment) return;
    {
        // Follow whichever mic board spoke last; it's normally the only one.
        std::lock_guard<std::mutex> lock(g_mu);
        if (!g_have_mic || memcmp(g_mic.mac, mac, 6) != 0) {
            ESP_LOGI(TAG, "mic board %02x:%02x:%02x:%02x:%02x:%02x (by %s)", mac[0], mac[1], mac[2], mac[3], mac[4],
                     mac[5], p.ip ? "UDP" : "ESP-NOW");
            g_mic = {};
            memcpy(g_mic.mac, mac, 6);
            g_have_mic = true;
        }
        kjvlink::transport_heard(g_mic, p);
        if (p.ip) save_ip(p.ip);
    }
    g_heard_at = kjvlink::now_ms();

    if (type == (uint8_t)kjvlink::Type::State) {
        kjvlink::State s;
        if (!kjvlink::decode_state(r, &s)) return;
        {
            std::lock_guard<std::mutex> lock(g_mu);
            char name[48];
            snprintf(name, sizeof(name), "AMOLED %s (%02x%02x%02x)", s.board.c_str(), mac[3], mac[4], mac[5]);
            g_name = name;
        }
        live_set_listening(s.listening);
        // Mark starts and stops in the saved transcript, as a local mic would.
        static int8_t was_listening = -1;  // unknown until the first STATE
        if (was_listening >= 0 && s.listening != (bool)was_listening) transcript_listening(s.listening);
        was_listening = s.listening;
        live_set_stt(static_cast<SttState>(s.stt), s.detail.c_str());
        live_set_level(s.level_db);
        // Mirror the transcript only when the mic board's changes, so text
        // added here (the debug console's "say") isn't wiped every second.
        static std::string last_final, last_interim;
        if (s.final_tail != last_final || s.interim != last_interim) {
            last_final = s.final_tail;
            last_interim = s.interim;
            live_set_transcript(s.final_tail, s.interim);
        }
    } else {
        uint32_t id;
        std::string text;
        if (!r.u32(&id) || !r.str(&text)) return;
        if (g_any_segment && id == g_last_segment) return;  // a copy we already have
        g_any_segment = true;
        g_last_segment = id;
        ESP_LOGI(TAG, "segment %u: %s", (unsigned)id, text.c_str());
        if (g_on_segment) g_on_segment(text);
    }
}

void link_task(void *)
{
    int64_t last_hello = 0;
    for (;;) {
        kjvlink::Packet *p = nullptr;
        if (xQueueReceive(kjvlink::g_rx_queue, &p, pdMS_TO_TICKS(200)) == pdTRUE) {
            handle(*p);
            free(p);
        }
        const int64_t now = kjvlink::now_ms();
        if (now - last_hello >= kjvlink::kHelloEveryMs) {
            last_hello = now;
            kjvlink::transport_announce(hello);
            if (!remote_mic_present() && g_saved_ip) kjvlink::udp_send(g_saved_ip, hello(kjvlink::Via::Remembered));
        }
        const bool present = remote_mic_present();
        if (g_was_present && !present) {
            ESP_LOGW(TAG, "mic board went quiet");
            live_set_listening(false);
            live_set_level(-90.0f);
            live_set_stt(SttState::Error, "Mic board not heard: is it on and sending to this display?");
        }
        g_was_present = present;
    }
}

}  // namespace

void remote_mic_start(RemoteSegmentSink on_segment)
{
    g_on_segment = on_segment;
    g_saved_ip = load_ip();
    if (!kjvlink::transport_start(TAG)) {
        live_set_stt(SttState::Error, "Link to the mic board failed to start");
        return;
    }
    live_set_stt(SttState::Connecting, "Looking for the mic board...");
    // Internal-RAM stack: it writes NVS (the mic's address), which a PSRAM stack can't.
    xTaskCreatePinnedToCore(link_task, "remote_mic", 4096, nullptr, 5, nullptr, 0);
}

bool remote_mic_present()
{
    const int64_t at = g_heard_at;
    return at != 0 && kjvlink::now_ms() - at < kjvlink::kPeerTimeoutMs;
}

std::string remote_mic_name()
{
    std::lock_guard<std::mutex> lock(g_mu);
    return remote_mic_present() ? g_name : std::string();
}

void remote_mic_set_listening(bool on)
{
    kjvlink::Peer mic;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        if (!g_have_mic) return;
        mic = g_mic;
    }
    const std::string cmd = kjvlink::encode_command(on);
    kjvlink::transport_send(mic, cmd);
    kjvlink::transport_send(mic, cmd);  // idempotent; a second copy in case one is lost
    live_set_listening(on);             // optimistic; the next STATE confirms
}
