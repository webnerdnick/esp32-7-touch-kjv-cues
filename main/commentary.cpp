#include "commentary.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>

#include "esp_log.h"
#include "esp_timer.h"
#include "transcript.h"

namespace {

const char *TAG = "commentary";
const char *const kPaths[] = {"/sdcard/guzik.bin", "/sdcard/kjv/guzik.bin"};
constexpr int64_t kRetryUs = 15 * 1000000;  // look for the file again this often

struct Entry {
    uint8_t book, flags;
    uint16_t row, c1;
    uint8_t v1, pad;
    uint16_t c2, v2;
    uint32_t offset;
};
static_assert(sizeof(Entry) == 16, "index entry layout");

std::mutex g_mu;
bool g_loaded = false;
int64_t g_tried_at = 0;
const char *g_path = nullptr;
std::string g_source;
std::vector<Entry> g_index;  // malloc goes to PSRAM for blocks this size
uint32_t g_text_offset = 0, g_text_size = 0;

uint32_t u32(const uint8_t *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

// Under g_mu, with the card held.
bool load_index()
{
    for (const char *path : kPaths) {
        FILE *f = fopen(path, "rb");
        if (!f) continue;
        uint8_t head[26];
        bool ok = fread(head, 1, sizeof(head), f) == sizeof(head) && memcmp(head, "KJVG", 4) == 0 &&
                  u32(head + 4) == 1;
        if (ok) {
            const uint32_t count = u32(head + 8), index_at = u32(head + 12);
            g_text_offset = u32(head + 16);
            g_text_size = u32(head + 20);
            const uint16_t title_len = head[24] | head[25] << 8;
            g_source.assign(title_len, '\0');
            ok = fread(g_source.data(), 1, title_len, f) == title_len;
            g_index.resize(count);
            ok = ok && fseek(f, index_at, SEEK_SET) == 0 &&
                 fread(g_index.data(), sizeof(Entry), count, f) == count;
        }
        fclose(f);
        if (!ok) {
            ESP_LOGW(TAG, "%s is not a commentary file this firmware reads", path);
            g_index.clear();
            continue;
        }
        g_path = path;
        ESP_LOGI(TAG, "%s: %u sections, \"%s\"", path, (unsigned)g_index.size(), g_source.c_str());
        return true;
    }
    return false;
}

uint32_t end_of(size_t i)
{
    return i + 1 < g_index.size() ? g_index[i + 1].offset : g_text_size;
}

bool covers(const Entry &e, int chapter, int verse)
{
    const int at = chapter * 1000 + verse;
    return e.c1 * 1000 + e.v1 <= at && at <= e.c2 * 1000 + e.v2;
}

}  // namespace

CommentaryChapter commentary_chapter(int book, int chapter, int verse, int max_lines, int from)
{
    CommentaryChapter out;
    std::lock_guard<std::mutex> lock(g_mu);
    const bool have_card = transcript_with_card([&] {
        if (!g_loaded && (!g_tried_at || esp_timer_get_time() - g_tried_at > kRetryUs)) {
            g_tried_at = esp_timer_get_time();
            g_loaded = load_index();
        }
        if (!g_loaded) {
            out.status = CommentaryChapter::Status::NoFile;
            return;
        }
        out.source = g_source;

        // The chapter's row: its own, or the row of a section reaching into it
        // (some rows cover several chapters, such as 1 Chronicles 4-8).
        const auto first = std::lower_bound(g_index.begin(), g_index.end(), book,
                                            [](const Entry &e, int b) { return e.book < b; });
        size_t lo = SIZE_MAX;
        for (auto it = first; it != g_index.end() && it->book == book; ++it) {
            if (it->row == chapter) {
                lo = it - g_index.begin();
                break;
            }
        }
        if (lo == SIZE_MAX) {
            for (auto it = first; it != g_index.end() && it->book == book; ++it) {
                if (it->c1 <= chapter && chapter <= it->c2) {
                    lo = it - g_index.begin();
                    break;
                }
            }
        }
        if (lo == SIZE_MAX) {
            out.status = CommentaryChapter::Status::NoComment;
            return;
        }
        const uint16_t row = g_index[lo].row;
        while (lo > 0 && g_index[lo - 1].book == book && g_index[lo - 1].row == row) lo--;
        size_t hi = lo;
        while (hi < g_index.size() && g_index[hi].book == book && g_index[hi].row == row) hi++;
        out.total = (int)(hi - lo);

        // The section on the verse: the narrowest one covering it.
        int target = -1;
        if (verse > 0) {
            int best_span = INT32_MAX;
            for (size_t i = lo; i < hi; i++) {
                const Entry &e = g_index[i];
                const int span = (e.c2 - e.c1) * 1000 + e.v2 - e.v1;
                if (covers(e, chapter, verse) && span < best_span) {
                    best_span = span;
                    target = (int)(i - lo);
                }
            }
        }
        if (target < 0 && verse > 0) {
            // Between sections: the last one starting before the verse.
            for (size_t i = lo; i < hi; i++) {
                if (g_index[i].c1 * 1000 + g_index[i].v1 <= chapter * 1000 + verse) target = (int)(i - lo);
            }
        }

        // A window of sections, grown around the start until it's long
        // enough. Sizes in bytes stand in for lines (about 250 bytes each).
        const uint32_t budget = (uint32_t)max_lines * 250;
        size_t a = lo + std::clamp(from >= 0 ? from : std::max(target, 0), 0, out.total - 1), b = a + 1;
        uint32_t used = end_of(a) - g_index[a].offset;
        for (bool grew = true; grew;) {
            grew = false;
            if (b < hi && used + end_of(b) - g_index[b].offset <= budget) {
                used += end_of(b) - g_index[b].offset;
                b++;
                grew = true;
            }
            // Before the start only when centred on a verse, so the verse's
            // section sits a little way in, with what leads up to it.
            if (from < 0 && a > lo && used + end_of(a - 1) - g_index[a - 1].offset <= budget / 3) {
                a--;
                used += end_of(a) - g_index[a].offset;
                grew = true;
            }
        }

        std::string blob(end_of(b - 1) - g_index[a].offset, '\0');
        FILE *f = fopen(g_path, "rb");
        const bool ok = f && fseek(f, g_text_offset + g_index[a].offset, SEEK_SET) == 0 &&
                        fread(blob.data(), 1, blob.size(), f) == blob.size();
        if (f) fclose(f);
        if (!ok) {
            ESP_LOGW(TAG, "read failed");
            g_loaded = false;  // the card may have changed; load again next time
            g_index.clear();
            out.status = CommentaryChapter::Status::NoFile;
            return;
        }
        for (size_t i = a; i < b; i++) {
            const Entry &e = g_index[i];
            out.sections.push_back({e.c1, e.v1, e.c2, e.v2,
                                    blob.substr(e.offset - g_index[a].offset, end_of(i) - e.offset)});
        }
        out.first_index = (int)(a - lo);
        out.target = target >= 0 ? target - out.first_index : -1;
        if (out.target >= (int)out.sections.size()) out.target = -1;
        out.status = CommentaryChapter::Status::Ok;
    });
    if (!have_card) {
        out.status = CommentaryChapter::Status::NoCard;
        g_loaded = false;  // a card put in later may be a different one
        g_tried_at = 0;
        g_index.clear();
    }
    return out;
}

void commentary_reload()
{
    std::lock_guard<std::mutex> lock(g_mu);
    g_loaded = false;
    g_tried_at = 0;
    g_index.clear();
}
