// Follows .editorconfig files: https://spec.editorconfig.org
#include "plugin_util.h"

enum { kPath = 2000, kFiles = 40 };
static char data[1 << 18];
static NibDoc docs[256];
static struct { uint32_t at, size, dir; } files[kFiles];  // dir: how much of the path is its folder

static char low(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
static int is(const char* s, uint32_t n, const char* word) { uint32_t i = 0; for (; i < n && word[i]; i++) if (low(s[i]) != word[i]) return 0; return i == n && !word[i]; }

// Whether a pattern covers a path: * ? [abc] [!abc] ** {a,b} {1..9}. rest: what has to follow after the end of p, for { }
typedef struct Rest { const char *p, *end; const struct Rest* next; } Rest;
static int budget;  // patterns such as *a*a*a*a* could take forever
static int match(const char* p, const char* pe, const Rest* rest, const char* s, const char* se) {
    if (--budget < 0) return 0;
    while (p == pe) { if (!rest) return s == se; p = rest->p; pe = rest->end; rest = rest->next; }
    if (*p == '*') {
        int deep = p + 1 < pe && p[1] == '*';
        p += deep ? 2 : 1;
        for (;; s++) {
            if (match(p, pe, rest, s, se)) return 1;
            if (s == se || (!deep && *s == '/')) return 0;
        }
    }
    if (*p == '{') {
        const char *q = p + 1, *close = 0;
        int depth = 1, comma = 0;
        for (; q < pe && !close; q++) {
            if (*q == '\\') { q++; continue; }
            if (*q == '{') depth++;
            if (*q == ',' && depth == 1) comma = 1;
            if (*q == '}' && !--depth) close = q;
        }
        if (close && comma) {
            Rest after = {close + 1, pe, rest};
            const char* b = p + 1;
            depth = 0;
            for (q = b; q <= close; q++) {
                if (*q == '\\') { q++; continue; }
                if (*q == '{') depth++;
                if ((*q == ',' && !depth) || q == close) { if (match(b, q, &after, s, se)) return 1; b = q + 1; }
                else if (*q == '}') depth--;
            }
            return 0;
        }
        if (close) {
            long long n[2] = {0, 0};
            int which = 0, sign = 1, digits = 0, good = 1;
            for (q = p + 1; q <= close && good; q++) {
                if (*q == '-' && !digits) sign = -1;
                else if (*q >= '0' && *q <= '9' && digits < 9) { n[which] = n[which] * 10 + (*q - '0'); digits++; }
                else if (digits && ((!which && *q == '.' && q[1] == '.') || (which && q == close))) { n[which] *= sign; sign = 1; digits = 0; if (!which) q++; which++; }
                else good = 0;
            }
            if (good && which == 2) {
                long long v = 0, lo = n[0] < n[1] ? n[0] : n[1], hi = n[0] < n[1] ? n[1] : n[0];
                int minus = s < se && *s == '-';
                const char* b = s + minus;
                const char* t = b;
                while (t < se && *t >= '0' && *t <= '9' && t - b < 9) v = v * 10 + (*t++ - '0');
                if (minus) v = -v;
                return t > b && v >= lo && v <= hi && match(close + 1, pe, rest, t, se);
            }
        }
    }
    if (s == se) return 0;
    if (*p == '?') return *s != '/' && match(p + 1, pe, rest, s + 1, se);
    if (*p == '[') {
        const char* q = p + 1;
        int no = q < pe && (*q == '!' || *q == '^'), hit = 0;
        if (no) q++;
        const char* b = q;
        for (; q < pe && (*q != ']' || q == b); q++) {
            if (q + 2 < pe && q[1] == '-' && q[2] != ']') { if (*s >= q[0] && *s <= q[2]) hit = 1; q += 2; }
            else if (*q == *s) hit = 1;
        }
        if (q < pe) return *s != '/' && hit != no && match(q + 1, pe, rest, s + 1, se);
    }
    if (*p == '\\' && p + 1 < pe) p++;
    return *p == *s && match(p + 1, pe, rest, s + 1, se);
}
static int covers(const char* p, uint32_t n, const char* path, uint32_t size) {  // path: from the folder of the file on
    int slash = 0;
    for (uint32_t i = 0; i < n; i++) slash |= p[i] == '/';
    budget = 20000;
    if (slash) return *p == '/' ? match(p + 1, p + n, 0, path, path + size) : match(p, p + n, 0, path, path + size);
    uint32_t name = size;
    while (name && path[name - 1] != '/') name--;
    return match(p, p + n, 0, path + name, path + size);
}

typedef struct { int value[NIB_OPT_COUNT], indent, tab; } Found;
static void line(Found* f, const char* k, uint32_t kn, const char* v, uint32_t vn) {
    int number = 0, unset = is(v, vn, "unset"), yes = unset ? -1 : is(v, vn, "true") ? 1 : is(v, vn, "false") ? 0 : -2;
    for (uint32_t i = 0; i < vn && number >= 0; i++) number = v[i] >= '0' && v[i] <= '9' && number < 1000 ? number * 10 + (v[i] - '0') : -1;
    if (is(k, kn, "indent_style")) { if (unset || is(v, vn, "tab") || is(v, vn, "space")) f->value[NIB_OPT_INSERT_SPACES] = unset ? -1 : is(v, vn, "space"); }
    else if (is(k, kn, "indent_size")) f->indent = unset ? -1 : is(v, vn, "tab") ? 0 : number > 0 ? number : f->indent;
    else if (is(k, kn, "tab_width")) f->tab = unset ? -1 : number > 0 ? number : f->tab;
    else if (is(k, kn, "trim_trailing_whitespace")) { if (yes > -2) f->value[NIB_OPT_TRIM_TRAILING] = yes; }
    else if (is(k, kn, "insert_final_newline")) { if (yes > -2) f->value[NIB_OPT_FINAL_NEWLINE] = yes; }
    else if (is(k, kn, "end_of_line")) { if (unset || is(v, vn, "lf") || is(v, vn, "crlf")) f->value[NIB_OPT_CRLF] = unset ? -1 : is(v, vn, "crlf"); }
}
// Goes through a file. Without f it only says whether this is the topmost one.
static int parse(const char* s, uint32_t n, const char* path, uint32_t size, Found* f) {
    int root = 0, inside = 0, head = 1;
    for (uint32_t i = 0; i < n;) {
        uint32_t b = i, e;
        while (i < n && s[i] != '\n') i++;
        for (e = i++; e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r'); ) e--;
        if (b == 0 && e >= 3 && same(s, "\xEF\xBB\xBF", 3)) b = 3;
        while (b < e && (s[b] == ' ' || s[b] == '\t')) b++;
        if (b == e || s[b] == '#' || s[b] == ';') continue;
        if (s[b] == '[' && s[e - 1] == ']') { head = 0; inside = f && covers(s + b + 1, e - b - 2, path, size); continue; }
        uint32_t eq = b;
        while (eq < e && s[eq] != '=') eq++;
        if (eq == e) continue;
        uint32_t ke = eq, v = eq + 1;
        while (ke > b && (s[ke - 1] == ' ' || s[ke - 1] == '\t')) ke--;
        while (v < e && (s[v] == ' ' || s[v] == '\t')) v++;
        for (uint32_t k = v; k + 1 < e; k++) if ((s[k] == ' ' || s[k] == '\t') && (s[k + 1] == '#' || s[k + 1] == ';')) { e = k; break; }
        if (head && is(s + b, ke - b, "root")) root = is(s + v, e - v, "true");
        if (inside) line(f, s + b, ke - b, s + v, e - v);
    }
    return root;
}
static void apply(NibDoc doc) {
    static char path[kPath + 20], name[kPath + 20];
    uint32_t size = nib_info(doc, NIB_INFO_PATH, path, kPath), used = 0;
    if (!size || size > kPath) return;
    int count = 0;
    for (uint32_t dir = size; dir > 0 && count < kFiles;) {
        for (dir--; dir > 0 && path[dir] != '/';) dir--;
        if (path[dir] != '/') break;
        copy(name, path, dir + 1);
        copy(name + dir + 1, ".editorconfig", 13);
        int32_t n = nib_read(name, dir + 14, data + used, (uint32_t)sizeof data - used);
        if (n < 0 || (uint32_t)n > sizeof data - used) continue;
        files[count].at = used; files[count].size = (uint32_t)n; files[count++].dir = dir + 1;
        used += (uint32_t)n;
        if (parse(data + files[count - 1].at, (uint32_t)n, 0, 0, 0)) break;
    }
    Found f = {{0}, -1, -1};
    for (int i = 0; i < NIB_OPT_COUNT; i++) f.value[i] = -1;
    while (count--) parse(data + files[count].at, files[count].size, path + files[count].dir, size - files[count].dir, &f);  // the nearest one last
    f.value[NIB_OPT_TAB_SIZE] = f.indent > 0 ? f.indent : f.tab;
    for (int i = 0; i < NIB_OPT_COUNT; i++) nib_option(doc, i, f.value[i]);
}

NIB_PLUGIN(editorconfig) {
    (void)text;
    if (e->kind == NIB_START) for (int i = 0; i < LEN(docs); i++) docs[i] = 0;
    if (e->kind == NIB_DOC_CLOSE) for (int i = 0; i < LEN(docs); i++) if (docs[i] == e->doc) docs[i] = 0;
    if (e->kind == NIB_DOC_OPEN) {
        int at = -1;
        for (int i = 0; i < LEN(docs); i++) if (docs[i] == e->doc || (!docs[i] && at < 0)) at = i;
        if (at >= 0) docs[at] = e->doc;
        apply(e->doc);
    }
    if (e->kind == NIB_DOC_SAVED) {
        char path[kPath];
        uint32_t n = nib_info(e->doc, NIB_INFO_PATH, path, kPath);
        if (n >= 14 && n <= kPath && same(path + n - 14, "/.editorconfig", 14)) for (int i = 0; i < LEN(docs); i++) if (docs[i]) apply(docs[i]);
    }
    return 0;
}
