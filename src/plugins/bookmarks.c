// Bookmarks: marks on lines, kept for each folder. A line is found again by its text if the file changed meanwhile.
#include "plugin_util.h"

enum { kMost = 1000, kPath = 400, kLabel = 100 };
typedef struct { int32_t line; uint32_t hash, pathSize, labelSize; char path[kPath], label[kLabel]; } Bookmark;
static Bookmark all[kMost];
static int count;
static char buffer[kMost * 64 + (1 << 18)], items[1 << 18];
static NibItem list[kMost];
static NibMark marks[kMost];
static struct { NibDoc doc; uint32_t size; char path[kPath]; } docs[256];

static uint32_t hashOf(const char* s, uint32_t n) { uint32_t h = 2166136261u; for (uint32_t i = 0; i < n; i++) if (s[i] != ' ' && s[i] != '\t') h = (h ^ (unsigned char)s[i]) * 16777619u; return h; }
// Reads a line, or as much as there is room for. Lines beyond that all look the same.
static uint32_t lineText(NibDoc doc, int32_t line, char* out, uint32_t room) { uint32_t n = nib_text(doc, line, 1, out, room); return n > room ? 0 : n; }
static int pathOf(NibDoc doc) { for (int i = 0; i < LEN(docs); i++) if (docs[i].doc == doc && doc) return i; return -1; }
static int isIn(const Bookmark* b, int d) { return b->pathSize == docs[d].size && same(b->path, docs[d].path, b->pathSize); }

static void note(Bookmark* b, NibDoc doc) {  // remembers what the line says
    uint32_t n = lineText(doc, b->line, buffer, sizeof buffer), at = 0;
    b->hash = hashOf(buffer, n);
    while (at < n && (buffer[at] == ' ' || buffer[at] == '\t')) at++;
    b->labelSize = cut(buffer + at, n - at, kLabel);
    copy(b->label, buffer + at, b->labelSize);
}
static void draw(NibDoc doc, int d) {
    uint32_t n = 0;
    for (int i = 0; i < count; i++) if (isIn(&all[i], d)) marks[n++] = (NibMark){{{all[i].line, 0}, {all[i].line, 0}}, NIB_MARK_GUTTER, NIB_ACCENT, {0, 0}};
    nib_marks(doc, nib_revision(doc), 0, 0, 1 << 30, marks, n, "", 0);
}
// One bookmark per line of text: line, hash, path and label with tabs between
static void save(void) {
    uint32_t n = 0;
    for (int i = 0; i < count && n + kPath + kLabel + 40 < sizeof buffer; i++) {
        Bookmark* b = &all[i];
        n += putNumber(buffer + n, b->line);
        buffer[n++] = '\t';
        n += putNumber(buffer + n, (int32_t)(b->hash & 0x7fffffff));
        buffer[n++] = '\t';
        copy(buffer + n, b->path, b->pathSize); n += b->pathSize;
        buffer[n++] = '\t';
        for (uint32_t k = 0; k < b->labelSize; k++) buffer[n++] = b->label[k] == '\t' ? ' ' : b->label[k];
        buffer[n++] = '\n';
    }
    nib_store("lines", 5, buffer, n);
}
static void load(void) {
    count = 0;
    uint32_t n = nib_stored("lines", 5, buffer, sizeof buffer), i = 0;
    if (n > sizeof buffer) return;
    while (i < n && count < kMost) {
        Bookmark* b = &all[count];
        b->line = 0; b->hash = b->pathSize = b->labelSize = 0;
        while (i < n && buffer[i] != '\t') b->line = b->line * 10 + (buffer[i++] - '0');
        for (i++; i < n && buffer[i] != '\t'; i++) b->hash = b->hash * 10 + (uint32_t)(buffer[i] - '0');
        for (i++; i < n && buffer[i] != '\t'; i++) if (b->pathSize < kPath) b->path[b->pathSize++] = buffer[i];
        for (i++; i < n && buffer[i] != '\n'; i++) if (b->labelSize < kLabel) b->label[b->labelSize++] = buffer[i];
        i++;
        if (b->line >= 0 && b->pathSize) count++;
    }
}
static int says(NibDoc doc, int32_t line, uint32_t hash) { return line >= 0 && line < nib_lines(doc) && (hashOf(buffer, lineText(doc, line, buffer, sizeof buffer)) & 0x7fffffff) == (hash & 0x7fffffff); }
static void find(NibDoc doc, int d) {  // the file may have changed while it was closed
    for (int i = 0; i < count; i++) {
        Bookmark* b = &all[i];
        if (!isIn(b, d) || says(doc, b->line, b->hash)) continue;
        int32_t lines = nib_lines(doc), at = -1;
        for (int32_t k = 1; k < 2000 && at < 0; k++) at = says(doc, b->line - k, b->hash) ? b->line - k : says(doc, b->line + k, b->hash) ? b->line + k : -1;
        if (at >= 0) b->line = at; else if (b->line >= lines) b->line = lines - 1;
    }
}
static void removeAt(int i) { for (count--; i < count; i++) all[i] = all[i + 1]; }
static void open(NibDoc doc) {
    int d = pathOf(doc);
    for (int i = 0; i < LEN(docs) && d < 0; i++) if (!docs[i].doc) d = i;
    if (d < 0) return;
    char path[kPath];
    uint32_t n = nib_info(doc, NIB_INFO_PATH, path, kPath);
    if (!n || n > kPath) { docs[d].doc = 0; return; }
    docs[d].doc = doc;
    docs[d].size = n;
    copy(docs[d].path, path, n);
    find(doc, d);
    draw(doc, d);
}
static void changed(const NibEvent* e, int d) {
    int32_t first = e->range.start.line, last = e->range.end.line, was = e->a;
    for (int i = 0; i < count; i++) {
        Bookmark* b = &all[i];
        if (!isIn(b, d) || b->line < first) continue;
        if (b->line >= first + was) { b->line += last - first - was; continue; }
        // Among the changed lines: where its text went, or the same place
        int32_t at = -1;
        for (int32_t l = first; l < last && l < first + 2000 && at < 0; l++) if (says(e->doc, l, b->hash)) at = l;
        b->line = at >= 0 ? at : b->line < last ? b->line : last - 1;
        if (at < 0) note(b, e->doc);
    }
    for (int i = 0; i < count; i++) for (int k = i + 1; k < count; k++) if (all[i].line == all[k].line && isIn(&all[i], d) && isIn(&all[k], d)) removeAt(k--);
    draw(e->doc, d);
}
static void toggle(const NibEvent* e, int d) {
    int32_t line = e->range.start.line;
    int gone = 0;
    for (int i = 0; i < count; i++) if (all[i].line == line && isIn(&all[i], d)) { removeAt(i--); gone = 1; }
    if (!gone) {
        if (count == kMost) { SAY("There are already 1000 bookmarks", 1); return; }
        Bookmark* b = &all[count++];
        b->line = line;
        b->pathSize = docs[d].size;
        copy(b->path, docs[d].path, b->pathSize);
        note(b, e->doc);
    }
    draw(e->doc, d);
    save();
}
static void step(const NibEvent* e, int d, int by) {
    int32_t line = e->range.start.line, best = -1, wrap = -1;
    for (int i = 0; i < count; i++) {
        if (!isIn(&all[i], d)) continue;
        int32_t l = all[i].line;
        if ((l - line) * by > 0 && (best < 0 || (best - l) * by > 0)) best = l;
        if (wrap < 0 || (wrap - l) * by > 0) wrap = l;
    }
    if (best < 0) best = wrap;
    if (best < 0) SAY("No bookmarks in this file", 0);
    else nib_select(e->doc, (NibRange){{best, 0}, {best, 0}});
}
static void pick(void) {
    char folder[kPath];
    uint32_t n = 0, root = nib_info(0, NIB_INFO_FOLDER, folder, kPath);
    for (int i = 0; i < count && n + kPath + kLabel + 20 < sizeof items; i++) {
        Bookmark* b = &all[i];
        list[i].label = (NibText){n, b->labelSize ? b->labelSize : 12};
        copy(items + n, b->labelSize ? b->label : "(empty line)", list[i].label.size); n += list[i].label.size;
        uint32_t skip = root && root < b->pathSize && same(folder, b->path, root) ? root + 1 : 0;
        list[i].detail.at = n;
        copy(items + n, b->path + skip, b->pathSize - skip); n += b->pathSize - skip;
        items[n++] = ':';
        n += putNumber(items + n, b->line + 1);
        list[i].detail.size = n - list[i].detail.at;
    }
    if (!count) SAY("No bookmarks yet", 0);
    else nib_pick(1, "Go to bookmark", 14, list, (uint32_t)count, items, n);
}

NIB_PLUGIN(bookmarks) {
    (void)text;
    int d = pathOf(e->doc);
    switch (e->kind) {
        case NIB_START: for (int i = 0; i < LEN(docs); i++) docs[i].doc = 0; load(); break;
        case NIB_FOLDER: load(); for (int i = 0; i < LEN(docs); i++) if (docs[i].doc) open(docs[i].doc); break;
        case NIB_DOC_OPEN: open(e->doc); break;
        case NIB_DOC_CHANGE: if (d >= 0) changed(e, d); break;
        case NIB_DOC_SAVED: if (d >= 0) save(); break;
        case NIB_DOC_CLOSE: if (d >= 0) docs[d].doc = 0; break;
        case NIB_COMMAND:
            if (e->id == 3) { pick(); break; }
            if (!e->doc) break;
            if (d < 0) { SAY("Save the file first", 0); break; }
            if (e->id == 0) toggle(e, d);
            else if (e->id == 1) step(e, d, 1);
            else if (e->id == 2) step(e, d, -1);
            else { for (int i = 0; i < count; i++) if (isIn(&all[i], d)) removeAt(i--); draw(e->doc, d); save(); }
            break;
        case NIB_PICK:
            if (e->a >= 0 && e->a < count) {
                Bookmark* b = &all[e->a];
                uint32_t n = b->pathSize;
                copy(buffer, b->path, n);
                buffer[n++] = ':';
                n += putNumber(buffer + n, b->line + 1);
                nib_open(buffer, n);
            }
            break;
    }
    return 0;
}
