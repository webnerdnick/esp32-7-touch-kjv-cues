#pragma once

// Chapter reader: a whole chapter of the KJV, scrollable, with the verse (or
// range) that was found highlighted and scrolled into view. Previous/next
// chapter, page up/down, text size, and a button back to the found verse
// after wandering off. Call everything with the display lock held.

#include <cstdint>
#include <string>

#include "kjv/bible_data.h"
#include "lvgl.h"

void ui_reader_create(lv_obj_t *parent, const kjv::BibleData *bible, int x, int y, int w, int h);

// Open `ref`'s chapter with verses ref.verse..end_verse highlighted.
// `label` ("John 3:16") and `why` (e.g. "Mentioned") go in the header.
void ui_reader_show(const kjv::VerseRef &ref, const std::string &label, const std::string &why, uint32_t why_color);

// Nothing found yet: the welcome text instead of a chapter.
void ui_reader_show_empty(const char *text);

// Milliseconds since the reader was last scrolled or tapped. The main
// screen won't jump to a new verse while someone is reading.
uint32_t ui_reader_idle_ms();
