// A small plugin to start from. README.md says how to build and install it.
#include "nib_plugin.h"

static char text[1 << 20];
static NibMark marks[1000];
static uint16_t colour;

static int isLetter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c & 0x80); }
static char low(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

// Goes through lines first to last, last not included. Marks "the the", and returns the number of words.
static uint32_t check(NibDoc doc, int32_t first, int32_t last) {
    uint32_t size = nib_text(doc, first, last - first, text, sizeof text), words = 0, found = 0;
    if (size > sizeof text) return 0;  // too much for our buffer, and nothing was written
    int32_t line = first;
    uint32_t begin = 0, before = 0, beforeSize = 0;  // where the line begins, and the word before this one
    for (uint32_t i = 0; i < size;) {
        if (text[i] == '\n') { line++; begin = ++i; beforeSize = 0; continue; }
        if (!isLetter(text[i])) { if (text[i] != ' ') beforeSize = 0; i++; continue; }
        uint32_t at = i, same = 1;
        while (i < size && isLetter(text[i])) i++;
        words++;
        for (uint32_t k = 0; k < i - at && same; k++) same = beforeSize == i - at && low(text[at + k]) == low(text[before + k]);
        if (same && found < 1000) marks[found++] = (NibMark){{{line, (int32_t)(at - begin)}, {line, (int32_t)(i - begin)}}, NIB_MARK_UNDERLINE, colour, {0, 0}};
        before = at;
        beforeSize = i - at;
    }
    nib_marks(doc, nib_revision(doc), 0, first, last, marks, found, "", 0);
    return words;
}

NIB_PLUGIN(repeats) {
    (void)text;
    switch (e->kind) {
        case NIB_START:
        case NIB_SETTINGS: {
            char value[32];  // JSON, so "warning" comes with its quotes
            uint32_t n = nib_setting("repeats.colour", 14, value, sizeof value);
            colour = n > 1 && n <= sizeof value && value[1] == 'e' ? NIB_ERROR : NIB_WARNING;
            break;
        }
        case NIB_VIEW: check(e->doc, e->range.start.line, e->range.end.line); break;           // what became visible
        case NIB_DOC_CHANGE: check(e->doc, e->range.start.line, e->range.end.line); break;     // what is new
        case NIB_COMMAND: {
            char out[40] = "Words: ", digits[12];
            uint32_t n = check(e->doc, 0, nib_lines(e->doc)), k = 0, size = 7;
            do digits[k++] = (char)('0' + n % 10); while (n /= 10);
            while (k) out[size++] = digits[--k];
            nib_toast(out, size, 0);
            break;
        }
    }
    return 0;
}
