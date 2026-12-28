// Notes in comments: highlights words such as TODO and lists them.
#include "plugin_util.h"

enum { kLines = 400, kPick = 1 };
static char text[1 << 20], words[512], items[1 << 17];
static NibToken tokens[1 << 14];
static NibMark marks[4096];
static NibItem list[2000];
static int32_t places[2000];
static struct { NibDoc doc; int32_t first, last; } views[256];
static uint32_t wordsSize;

// The size of the note at this place in a comment, or 0. The words are kept as JSON: ["TODO", "FIXME"]
static uint32_t noteAt(const char* s, uint32_t at, uint32_t end) {
    if (at && isWord(s[at - 1])) return 0;
    for (uint32_t i = 0; i < wordsSize; i++) {
        if (words[i] != '"') continue;
        uint32_t b = ++i;
        while (i < wordsSize && words[i] != '"') i++;
        uint32_t n = i - b;
        if (n && at + n <= end && same(words + b, s + at, n) && (at + n == end || !isWord(s[at + n]))) return n;
    }
    return 0;
}
// Looks through the lines and calls found for each note, with the text from it to the end of its comment.
typedef int (*Found)(int32_t line, int32_t byte, uint32_t size, const char* rest, uint32_t restSize);
static void search(NibDoc doc, int32_t first, int32_t last, Found found) {
    for (int32_t from = first; from < last;) {
        int32_t n = last - from < kLines ? last - from : kLines;
        uint32_t size, count;
        while ((size = nib_text(doc, from, n, text, sizeof text)) > sizeof text && n > 1) n /= 2;
        while ((count = nib_tokens(doc, from, n, tokens, LEN(tokens))) > (uint32_t)LEN(tokens) && n > 1) n /= 2;
        if (size <= sizeof text && count <= (uint32_t)LEN(tokens)) {
            int32_t line = from;
            uint32_t begin = 0;
            for (uint32_t t = 0; t < count; t++) {
                if (tokens[t].kind != NIB_TOK_COMMENT) continue;
                while (line < tokens[t].line) if (text[begin++] == '\n') line++;
                uint32_t a = begin + (uint32_t)tokens[t].byte, z = a + (uint32_t)tokens[t].size;
                for (uint32_t i = a; i < z; i++) {
                    uint32_t k = noteAt(text, i, z);
                    if (k && !found(line, (int32_t)(i - begin), k, text + i, z - i)) return;
                    if (k) i += k - 1;
                }
            }
        }
        from += n;
    }
}

static uint32_t markCount;
static int addMark(int32_t line, int32_t byte, uint32_t size, const char* rest, uint32_t restSize) {
    (void)rest; (void)restSize;
    for (int kind = 0; kind < 2 && markCount < (uint32_t)LEN(marks); kind++)
        marks[markCount++] = (NibMark){{{line, byte}, {line, byte + (int32_t)size}}, (uint16_t)(kind ? NIB_MARK_COLOUR : NIB_MARK_BACK), NIB_WARNING, {0, 0}};
    return markCount < (uint32_t)LEN(marks);
}
static void show(NibDoc doc, int32_t first, int32_t last) {
    // A little more than what is visible, so that scrolling finds it done.
    first = first > 60 ? first - 60 : 0;
    last += 60;
    if (last > nib_lines(doc)) last = nib_lines(doc);
    markCount = 0;
    search(doc, first, last, addMark);
    nib_marks(doc, nib_revision(doc), 0, first, last, marks, markCount, "", 0);
}

static uint32_t listCount, itemsSize;
static int addItem(int32_t line, int32_t byte, uint32_t size, const char* rest, uint32_t restSize) {
    (void)byte; (void)size;
    if (listCount == (uint32_t)LEN(list) || itemsSize + 200 > sizeof items) return 0;
    NibItem* it = &list[listCount];
    it->label.at = itemsSize;
    it->label.size = cut(rest, restSize, 160);
    copy(items + itemsSize, rest, it->label.size);
    itemsSize += it->label.size;
    it->detail.at = itemsSize;
    copy(items + itemsSize, "line ", 5);
    it->detail.size = 5 + putNumber(items + itemsSize + 5, line + 1);
    itemsSize += it->detail.size;
    places[listCount++] = line;
    return 1;
}
static NibDoc listed;

NIB_PLUGIN(todo) {
    (void)text;
    int at = -1;
    if (e->doc) for (int i = 0; i < LEN(views); i++) if (views[i].doc == e->doc) at = i;
    switch (e->kind) {
        case NIB_START:
            for (int i = 0; i < LEN(views); i++) views[i].doc = 0;
            // fall through
        case NIB_SETTINGS:
            wordsSize = nib_setting("todo.words", 10, words, sizeof words);
            if (wordsSize > sizeof words) wordsSize = 0;
            for (int i = 0; i < LEN(views); i++) if (views[i].doc) show(views[i].doc, views[i].first, views[i].last);
            break;
        case NIB_VIEW:
            for (int i = 0; i < LEN(views) && at < 0; i++) if (!views[i].doc) at = i;
            if (at < 0) at = 0;
            views[at].doc = e->doc;
            views[at].first = e->range.start.line;
            views[at].last = e->range.end.line;
            show(e->doc, views[at].first, views[at].last);
            break;
        case NIB_DOC_OPEN:
        case NIB_DOC_CHANGE:
            if (at >= 0) show(e->doc, views[at].first, views[at].last);
            break;
        case NIB_DOC_CLOSE:
            if (at >= 0) views[at].doc = 0;
            break;
        case NIB_COMMAND:
            if (!e->doc) break;
            listed = e->doc;
            listCount = itemsSize = 0;
            search(e->doc, 0, nib_lines(e->doc), addItem);
            if (!listCount) SAY("No notes in the comments of this file", 0);
            else nib_pick(kPick, "Go to note", 10, list, listCount, items, itemsSize);
            break;
        case NIB_PICK:
            if (e->a >= 0 && e->a < (int32_t)listCount) nib_select(listed, (NibRange){{places[e->a], 0}, {places[e->a], 0}});
            break;
    }
    return 0;
}
