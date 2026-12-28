#pragma once

// A verse-by-verse commentary read from the microSD card: guzik.bin, built by
// tools/make_commentary.py, at the card's root or in /kjv. The verse index is
// loaded once; a chapter's text is read from the card when it's asked for.
// Safe to call from any task.

#include <string>
#include <vector>

struct CommentarySection {
    int chapter_from, verse_from, chapter_to, verse_to;
    // Lines, each starting with its kind: T title, P intro, G group, H section
    // heading, Q quoted passage, 0-3 point depth (see make_commentary.py).
    std::string text;
};

struct CommentaryChapter {
    enum class Status { Ok, NoCard, NoFile, NoComment } status = Status::NoCard;
    std::string source;                      // "David Guzik's Verse by Verse Commentary"
    std::vector<CommentarySection> sections;  // in order
    int first_index = 0;                     // index of sections[0] within its chapter's sections
    int total = 0;                           // sections in the chapter
    int target = -1;                         // the section on the asked verse, or -1
};

// The commentary on `chapter` of `book` (0-65, KJV order) that covers
// `verse` (0 for none). Long chapters come back in a window of at most about
// `max_lines` lines around the verse; `from` (a section index from an earlier
// call's first_index/total) moves the window instead.
CommentaryChapter commentary_chapter(int book, int chapter, int verse, int max_lines = 160, int from = -1);

// Forget the loaded index, after the file on the card was replaced.
void commentary_reload();
