#!/usr/bin/env python3
"""Convert a MyBible-format verse-by-verse commentary (SQLite3) into the
binary file the 7" reads from its microSD card.

    python tools/make_commentary.py SI-GUZIK.commentaries.SQLite3 data/guzik.bin

Each chapter row in the source is HTML split into numbered sections, such as
"1. (John 3:1-3) Nicodemus comes to Jesus by night." Every section becomes one
record with the verse range from its heading, so the display can find the
comment on any verse.

File layout (little-endian):
    header   "KJVG"  u32 version=1  u32 section_count  u32 index_offset
             u32 text_offset  u32 text_size  u16 title_len  title (ASCII)
    index    section_count x 16 bytes, sorted by book, then row, then order
             in the row:
               u8 book (0-65, KJV order)  u8 flags (1 = first in its row)
               u16 row_chapter
               u16 chapter_from  u8 verse_from  u8 pad
               u16 chapter_to    u16 verse_to
               u32 offset into the text
             A section's length runs to the next section's offset (the last
             one to text_size).
    text     the sections, one after another

Section text is lines separated by "\n". The first character of each line
says what it is:
    T  chapter title          P  intro paragraph (before the first section)
    G  group ("A. Nicodemus and the new birth.")
    H  section heading ("1. (John 3:1-3) Nicodemus comes to Jesus by night.")
    Q  the passage quoted under the heading
    1  "a." point   2  "i." point   3  deeper point or bullet
The text is plain ASCII: the display's fonts have nothing else.
"""

import re
import sqlite3
import struct
import sys
import unicodedata

# MyBible book numbers, in KJV order (our book index 0-65).
MYBIBLE = [10, 20, 30, 40, 50, 60, 70, 80, 90, 100, 110, 120, 130, 140, 150, 160, 190, 220, 230, 240,
           250, 260, 290, 300, 310, 330, 340, 350, 360, 370, 380, 390, 400, 410, 420, 430, 440, 450, 460,
           470, 480, 490, 500, 510, 520, 530, 540, 550, 560, 570, 580, 590, 600, 610, 620, 630, 640, 650,
           660, 670, 680, 690, 700, 710, 720, 730]
BOOK_OF = {n: i for i, n in enumerate(MYBIBLE)}

ASCII = {
    '\u2019': "'", '\u2018': "'", '\u201c': '"', '\u201d': '"', '\u2013': '-', '\u2014': ' - ',
    '\u2026': '...', '\u00b7': '-', '\uf0b7': '-', '\u00ad': '', '\u00bd': '1/2', '\u00bc': '1/4',
    '\u00be': '3/4', '\u00a3': 'L', '\u00a0': ' ', '#': 'No. ',
}


def to_ascii(s):
    # The source puts a space after apostrophes and opening quotes:
    # "God' s", "\u201c Rabbi".
    s = re.sub(r"\u2019 (?=(s|t|re|ve|ll|d|m)\b)", "\u2019", s)
    s = re.sub(r"([\u201c\u2018]) ", r"\1", s)
    out = []
    for ch in s:
        if ch in ASCII:
            out.append(ASCII[ch])
        elif ord(ch) < 128:
            out.append(ch)
        else:
            name = unicodedata.name(ch, '')
            m = re.match(r'GREEK (SMALL|CAPITAL) LETTER (\w+)', name)
            if m:  # transliterate: alpha -> a
                c = m.group(2)[0]
                out.append(c.lower() if m.group(1) == 'SMALL' else c)
            else:
                base = unicodedata.normalize('NFKD', ch).encode('ascii', 'ignore').decode()
                out.append(base or '?')
    return ''.join(out)


HEAD = re.compile(r'^(\d+)\.\s*\(([^)]*)\)\s*(.*)$')
GROUP = re.compile(r'^[A-Z]\.\s+\S')
ROMAN = re.compile(r'^(i{1,3}|iv|v|vi{1,3}|ix|x|xi{1,3}|xiv|xv)\.\s')
LETTER = re.compile(r'^([a-z])\.\s')
DEEP = re.compile(r'^(\(\w+\)|-)\s')


def parse_range(text, chapter):
    """'(John 3:16-4:2)', '(20-22)', '(2 Samuel 2:29-32; 2 Samuel 3:1)' -> (c1, v1, c2, v2)."""
    # Drop book names, with any leading "1 ", "2 ", "3 ".
    s = re.sub(r'(?:\b[1-3]\s+)?[A-Za-z]+\.?', ' ', text)
    points = []
    c = chapter
    for m in re.finditer(r'(\d+)\s*:\s*(\d+)|(\d+)', s):
        if m.group(1):
            c = int(m.group(1))
            points.append((c, int(m.group(2))))
        else:
            points.append((c, int(m.group(3))))
    if not points:
        return None
    a, b = points[0], points[-1]
    if b < a:
        b = a
    return a[0], a[1], b[0], b[1]


def split_title(line):
    """'Exodus 1 - ISRAEL IN EGYPTA. Israel's a...' -> title, rest lines."""
    m = re.match(r'^(.*? - .*?)A\. (?=[A-Z])', line)
    if m:
        return m.group(1).strip(), ['A. ' + line[m.end():]]
    m = re.match(r'^(.*? - .*?[A-Z]{2,})(?=[A-Z][a-z]|\d)', line)
    if m:
        return m.group(1).strip(), [line[m.end():]]
    m = re.match(r'^(.*? - [^a-z]*?)\s*(?=\.\s|$)', line)
    if m and m.end() < len(line):
        return m.group(1).strip(), [line[m.end():].lstrip('. ')]
    return line.strip(), []


def convert_row(book, chapter, html):
    text = re.sub(r'</?p>', '', html)
    # Section numbers glued to the previous text: "OF THE TRIBES2. (Joshua 19:1-9)"
    text = re.sub(r'(?<=[A-Za-z.])(\d+\.\s\((?:[1-3]\s)?[A-Z][a-z]*\.?\s*\d)', r'<br/>\1', text)
    raw = [to_ascii(x).strip() for x in text.split('<br/>')]
    raw = [x for x in raw if x]
    if not raw:
        return []
    title, rest = split_title(raw[0])
    lines = rest + raw[1:]

    sections = []  # [range, [lines]]
    preface = ['T' + title]
    group = None
    last_letter = None
    cur = None
    after_head = False
    prev_range = None
    for ln in lines:
        m = HEAD.match(ln)
        if m:
            rng = parse_range(m.group(2), prev_range[2] if prev_range else chapter)
            if rng is None:
                rng = (prev_range[2], prev_range[3] + 1, prev_range[2], prev_range[3] + 1) if prev_range \
                    else (chapter, 1, chapter, 1)
            prev_range = rng
            cur = [rng, []]
            if not sections:
                cur[1].extend(preface)
            if group:
                cur[1].append('G' + group)
                group = None
            # The quoted passage is sometimes glued on: "...land animals.Then God said, ..."
            glued = re.search(r'[.?!]["\']?(?=["A-Z][a-zA-Z])', m.group(3)) if len(ln) > 120 else None
            if glued:
                cut = len(ln) - len(m.group(3)) + glued.end()
                cur[1].append('H' + ln[:cut])
                cur[1].append('Q' + ln[cut:])
            else:
                cur[1].append('H' + ln)
            sections.append(cur)
            after_head = not glued
            last_letter = None
            continue
        if GROUP.match(ln) and len(ln) < 200:
            group = ln
            if cur is None:
                preface.append('G' + ln)
                group = None
            continue
        if cur is None:
            preface.append('P' + ln)
            continue
        if after_head:
            cur[1].append('Q' + ln)
            after_head = False
            continue
        if group:  # a group heading belongs with the next section, but text came first
            cur[1].append('G' + group)
            group = None
        lm = LETTER.match(ln)
        if ROMAN.match(ln) and not (lm and last_letter and ord(lm.group(1)) == ord(last_letter) + 1):
            level = '2'
        elif lm:
            level = '1'
            last_letter = lm.group(1)
        elif DEEP.match(ln):
            level = '3'
        else:
            level = '1' if last_letter else '0'
        cur[1].append(level + ln)
    if not sections:
        # No numbered sections (a short book in one piece): one section for the chapter.
        sections.append([(chapter, 1, chapter, 999), preface])
    return [(book, chapter, rng, '\n'.join(body)) for rng, body in sections]


def main():
    src, dst = sys.argv[1], sys.argv[2]
    db = sqlite3.connect(src)
    info = dict(db.execute('select name, value from info'))
    rows = db.execute('select book_number, chapter_number_from, text from commentaries '
                      'order by book_number, chapter_number_from').fetchall()
    records = []
    for number, chapter, html in rows:
        book = BOOK_OF.get(int(number))
        if book is None:
            print(f'skipping unknown book number {number}', file=sys.stderr)
            continue
        for i, (b, ch, rng, text) in enumerate(convert_row(book, int(chapter), html)):
            records.append((b, ch, i == 0, rng, text.encode('ascii')))
    records.sort(key=lambda r: (r[0], r[1]))  # stable: keeps order within a row

    title = to_ascii(info.get('description', 'Commentary')).encode('ascii')[:200]
    head_size = 24 + 2 + len(title)
    index_off = (head_size + 3) & ~3
    text_off = index_off + 16 * len(records)
    index = bytearray()
    blob = bytearray()
    for b, ch, first, (c1, v1, c2, v2), text in records:
        index += struct.pack('<BBHHBBHHI', b, 1 if first else 0, ch, c1, min(v1, 255), 0, c2,
                             min(v2, 999), len(blob))
        blob += text
    with open(dst, 'wb') as f:
        f.write(b'KJVG' + struct.pack('<IIIII', 1, len(records), index_off, text_off, len(blob)))
        f.write(struct.pack('<H', len(title)) + title)
        f.write(b'\0' * (index_off - head_size))
        f.write(index)
        f.write(blob)

    books = sorted({r[0] for r in records})
    missing = [i for i in range(66) if i not in books]
    print(f'{len(records)} sections, {len(rows)} chapter rows, {len(books)} books, '
          f'{text_off + len(blob)} bytes -> {dst}')
    if missing:
        print(f'books with no commentary (KJV index): {missing}')


if __name__ == '__main__':
    main()
