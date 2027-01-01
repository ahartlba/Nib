// Notebooks: where cells are, their outputs, formatted Markdown and the commands. The text itself is drawn by drawPane.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include "app.h"
#include "html.h"
#include "system.h"
#include "text.h"

static const float kGapCells = 16, kPad = 8, kVideoBar = 28;

// Colours are looked up when drawing, so that a change of theme needs no new layout.
enum Ink { kText, kMuted, kFaint, kAccent, kError, kPanel, kLine, kAnsi = 16, kSyntax = 512, kExact = 0x1000000 };

struct Part {
    enum Kind { Text, Grid, Rect, Rule, Image, Link, More, Formula, Video, Browse } kind;
    Box box;  // Text and Grid: x and the baseline
    int font = 0, ink = kText;
    std::string text;
    size_t image = 0;   // or a video; Browse: which output
    // Text, Grid and Formula: the width and height of the line are in the box, up is from its top to the baseline
    float up = 0;
    size_t at = 0;             // where it is in the text to copy
    std::vector<float> stops;  // Text: the right edge of every character
    std::string formula;       // its key, and the size it is drawn in
    float zoom = 0;
    bool prose() const { return kind == Text || kind == Grid || kind == Formula; }
};
struct Drawn {
    size_t stamp = 0;
    std::vector<Part> parts;
    std::string plain;  // what can be selected and copied
    float height = 0;
    double used = 0;
};
struct NoteImage : LoadedPicture {
    std::shared_ptr<std::string> data;
    std::string path;
    bool svg = false, busy = false;
    float pixels = 0;
    double used = 0;
};
struct NoteVideo {
    std::shared_ptr<std::string> data;
    std::string path, type, error;
    float w = 0, h = 0, wishW = 0, wishH = 0;
    bool loop = false, starts = false, busy = false;
    bool on = false;   // it plays, or would if it could be seen
    double at = 0, used = 0;  // at: where it was when it was closed
    std::unique_ptr<VideoPlayer> player;
    std::pair<float, float> size() const {
        const float ratio = w > 0 && h > 0 ? h / w : 9.f / 16;
        if (wishW > 0 || wishH > 0) return {wishW > 0 ? wishW : wishH / ratio, wishH > 0 ? wishH : wishW * ratio};
        return w > 0 ? std::pair{w, h} : std::pair{320.f, 180.f};
    }
};

struct App::Note {
    std::map<size_t, NoteVideo> videos;
    std::map<std::string, Drawn> drawn;  // by cell, kind and width
    std::map<size_t, NoteImage> images;
    std::set<std::string> expanded, folded;
    int sizes = 0;  // counts pictures whose size became known
    std::string commands;  // \newcommand and the like in the formatted cells
    int commandsRev = -1;
    struct Section { int from, end; std::string source; };  // of a page of Markdown
    std::vector<Section> parts;
    int split = -1;
};

static std::string whole(const Json& j) {
    if (j.isString()) return j.s;
    std::string r;
    for (auto& x : j.a) r += x.str();
    return r;
}
static std::string base64(const std::string& s) {
    std::string r;
    r.reserve(s.size() * 3 / 4);
    unsigned v = 0;
    int bits = 0;
    for (unsigned char c : s) {
        int d = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
        if (d < 0) continue;
        v = v << 6 | d;
        if ((bits += 6) >= 8) { bits -= 8; r += (char)(v >> bits & 255); }
    }
    return r;
}
static std::string withoutColours(std::string_view s) {
    std::string r;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] != 0x1b) { r += s[i]; continue; }
        if (i + 1 < s.size() && s[i + 1] == '[') { i += 2; while (i < s.size() && !(s[i] >= '@' && s[i] <= '~')) i++; }
    }
    return r;
}
// ---------------------------------------------------------------- building what is drawn

struct Flow {
    Canvas& c;
    const Settings& s;
    float width, y = 0;
    int cols;
    float cell, lh, rise;
    const int* code;
    std::vector<Part> parts;
    std::string plain, gap;  // gap: what goes between the last text and the next one when copied
    std::function<size_t(const std::string& source, float& w, float& h)> picture;  // of a Markdown image; 0 when there is none
    struct Maths { std::string key; float w = 0, up = 0, down = 0; };  // in TeX's points
    std::function<bool(const std::string& tex, bool display, Maths& out)> maths;  // false while it cannot be shown

    void rect(Box b, int ink) { Part p{Part::Rect, b}; p.ink = ink; parts.push_back(p); }
    void put(Part p) {
        if (!plain.empty()) plain += gap;
        gap.clear();
        p.at = plain.size();
        plain += p.text;
        parts.push_back(std::move(p));
    }
    void grid(int font, float x, float base, const std::string& t, int ink) {
        if (t.empty()) return;
        Part p{Part::Grid, {x, base, visualColumn(t, t.size(), 4) * cell, lh}, font, ink, t};
        p.up = rise;
        put(std::move(p));
    }
    void letters(int font, float x, float top, float line, const std::string& t, int ink) {
        auto m = c.metrics(font);
        Part p{Part::Text, {x, top + std::round((line + m.ascent - m.descent) / 2), 0, line}, font, ink, t};
        p.up = p.box.y - top;
        for (size_t i = 0; i < t.size();) { i = nextGrapheme(t, i); p.stops.push_back(c.measure(font, std::string_view(t).substr(0, i))); }
        if (!p.stops.empty()) p.box.w = p.stops.back();
        put(std::move(p));
    }

    // Program output, with the colours of terminals. A return without a new line writes over the line, as progress bars do.
    void output(const std::string& all, int ink, bool expanded) {
        size_t n = all.size();
        while (n && (all[n - 1] == '\n' || all[n - 1] == '\r')) n--;
        std::string_view t = std::string_view(all).substr(0, n);
        long lines = std::count(t.begin(), t.end(), '\n') + 1;
        const long head = 25, tail = 10;
        bool cut = !expanded && lines > 45;
        int fg = -1;
        bool bold = false;
        long at = 0;
        for (size_t b = 0; b <= t.size(); at++) {
            size_t e = std::min(t.find('\n', b), t.size());
            if (cut && at == head) {
                Part p{Part::More, {0, y, width, lh + 6}};
                p.text = "Show all " + std::to_string(lines) + " lines";
                parts.push_back(p);
                y += lh + 6;
                size_t back = t.size();
                for (long k = 0; k < tail; k++) back = t.rfind('\n', back - 1);
                for (auto& l : ::split(std::string(t.substr(b, back - b)), '\n')) { size_t r = l.find_last_not_of('\r'); l.resize(r == l.npos ? 0 : r + 1); r = l.rfind('\r'); gap += withoutColours(r == l.npos ? l : l.substr(r + 1)) + "\n"; }
                b = back + 1;
                at = lines - tail - 1;
                fg = -1; bold = false;
                cut = false;
                continue;
            }
            std::string_view l = t.substr(b, e - b);
            while (!l.empty() && l.back() == '\r') l.remove_suffix(1);
            if (size_t r = l.rfind('\r'); r != l.npos) l.remove_prefix(r + 1);
            line(l, ink, fg, bold);
            b = e + 1;
        }
    }
    void line(std::string_view l, int ink, int& fg, bool& bold) {
        int col = 0;
        float x0 = 0;
        std::string run;
        auto flush = [&] { grid(code[bold ? 1 : 0], x0, y + rise, run, fg < 0 ? ink : fg); run.clear(); x0 = col * cell; };
        for (size_t i = 0; i < l.size();) {
            unsigned char ch = l[i];
            if (ch == 0x1b) {
                flush();
                if (i + 1 >= l.size() || l[i + 1] != '[') { i += 2; continue; }
                size_t e = i + 2;
                while (e < l.size() && !(l[e] >= '@' && l[e] <= '~')) e++;
                if (e < l.size() && l[e] == 'm') colours(l.substr(i + 2, e - i - 2), fg, bold);
                i = e + 1;
                continue;
            }
            if (ch < 0x20 && ch != '\t') { i++; continue; }
            size_t n = i + 1;
            int w = 1;
            if (ch >= 0x80 || (n < l.size() && (unsigned char)l[n] >= 0x80)) { std::string near(l.substr(i, 64)); size_t g = nextGrapheme(near, 0); w = graphemeCells(near, 0, g); n = i + g; }
            if (ch == '\t') w = 8 - col % 8;
            if (col + w > cols) { flush(); y += lh; col = 0; x0 = 0; }
            if (ch == '\t') run.append(w, ' '); else run.append(l.substr(i, n - i));
            col += w;
            i = n;
        }
        flush();
        y += lh;
        gap += '\n';
    }
    static void colours(std::string_view codes, int& fg, bool& bold) {
        std::vector<int> v(1);
        for (char ch : codes) if (ch == ';') v.push_back(0); else if (isdigit((unsigned char)ch)) v.back() = std::min(v.back() * 10 + ch - '0', 9999);
        for (size_t i = 0; i < v.size(); i++) {
            int k = v[i];
            if (!k) { fg = -1; bold = false; }
            else if (k == 1) bold = true;
            else if (k == 22) bold = false;
            else if (k == 39) fg = -1;
            else if (k >= 30 && k <= 37) fg = kAnsi + k - 30;
            else if (k >= 90 && k <= 97) fg = kAnsi + k - 82;
            else if ((k == 38 || k == 48) && i + 1 < v.size()) {
                int col = -1;
                if (v[i + 1] == 5 && i + 2 < v.size()) { col = kAnsi + std::min(v[i + 2], 255); i += 2; }
                else if (v[i + 1] == 2 && i + 4 < v.size()) { col = kExact | (v[i + 2] & 255) << 16 | (v[i + 3] & 255) << 8 | (v[i + 4] & 255); i += 4; }
                else break;
                if (k == 38 && col >= 0) fg = col;
            }
        }
    }

    // ---- Markdown
    struct Span { std::string text, link; bool bold = false, italic = false, code = false, math = false, cross = false, stop = false, image = false, display = false; };
    float size() const { return (float)s.fontSize * 1.1f; }
    int prose(float k, bool bold, bool italic) { return c.font({s.uiFontFamily, std::round(size() * k * 2) / 2, bold, italic, true}); }

    static std::vector<Span> spans(const std::string& t) {
        std::vector<Span> out;
        Span now;
        auto flush = [&] { if (!now.text.empty()) out.push_back(now); now.text.clear(); };
        auto one = [&](Span s) { flush(); s.bold = now.bold; s.italic = now.italic; s.cross = now.cross; out.push_back(std::move(s)); };
        auto has = [&](size_t i, const char* w) { return t.compare(i, strlen(w), w) == 0; };
        for (size_t i = 0; i < t.size();) {
            char ch = t[i];
            if (ch == '\\' && i + 1 < t.size() && t[i + 1] == '\n') { Span s; s.stop = true; one(s); i += 2; continue; }
            if (ch == '\\' && i + 1 < t.size() && ispunct((unsigned char)t[i + 1])) { now.text += t[i + 1]; i += 2; continue; }
            if (ch == '\n') {
                if (now.text.size() > 1 && endsWith(now.text, "  ")) { Span s; s.stop = true; one(s); } else now.text += ' ';
                i++;
                continue;
            }
            if (ch == '`') {
                size_t n = i;
                while (n < t.size() && t[n] == '`') n++;
                size_t e = t.find(t.substr(i, n - i), n);
                if (e != t.npos) { Span s; s.code = true; s.text = trim(t.substr(n, e - n)); one(s); i = e + n - i; continue; }
                now.text += t.substr(i, n - i); i = n;
                continue;
            }
            if (ch == '$') {
                size_t n = has(i, "$$") ? 2 : 1, e = formulaEnd(t, i);
                if (e != t.npos) { Span s; s.math = true; s.display = n == 2; s.text = t.substr(i + n, e - i - 2 * n); one(s); i = e; continue; }
                now.text.append(n, '$'); i += n;
                continue;
            }
            if (ch == '[' || has(i, "![")) {
                bool pic = ch == '!';
                size_t a = i + pic + 1, e = a;
                for (int depth = 1; e < t.size(); e++) { if (t[e] == '\\') e++; else if (t[e] == '[') depth++; else if (t[e] == ']' && !--depth) break; }
                if (e + 1 < t.size() && t[e + 1] == '(') {
                    size_t z = e + 2;
                    for (int depth = 1; z < t.size(); z++) { if (t[z] == '(') depth++; else if (t[z] == ')' && !--depth) break; }
                    if (z < t.size()) {
                        std::string url = trim(t.substr(e + 2, z - e - 2));
                        if (size_t q = url.find(" \""); q != url.npos) url = trim(url.substr(0, q));
                        if (pic) { Span s; s.image = true; s.link = url; s.text = t.substr(a, e - a); one(s); }
                        else for (auto& s : spans(t.substr(a, e - a))) { if (s.link.empty()) s.link = url; s.bold |= now.bold; s.italic |= now.italic; flush(); out.push_back(s); }
                        i = z + 1;
                        continue;
                    }
                }
            }
            bool angle = ch == '<' && (has(i + 1, "http://") || has(i + 1, "https://"));
            if (angle || has(i, "http://") || has(i, "https://")) {
                size_t a = i + angle, e = t.find_first_of(angle ? ">" : " \n\t<>)\"", a);
                e = std::min(e, t.size());
                if (!angle) while (e > a && strchr(".,;:!?", t[e - 1])) e--;
                Span s; s.text = s.link = t.substr(a, e - a); one(s);
                i = e + (angle && e < t.size());
                continue;
            }
            if (has(i, "<!--")) { size_t e = t.find("-->", i); i = e == t.npos ? t.size() : e + 3; continue; }
            if (ch == '<' && i + 1 < t.size() && (isalpha((unsigned char)t[i + 1]) || t[i + 1] == '/')) {
                size_t e = t.find('>', i);
                if (e != t.npos) {
                    std::string tag = lower(t.substr(i + 1, t.find_first_of(" />", i + 2) - i - 1));
                    if (tag == "br") { Span s; s.stop = true; one(s); }
                    else if (tag == "b" || tag == "strong" || tag == "/b" || tag == "/strong") { flush(); now.bold = tag[0] != '/'; }
                    else if (tag == "i" || tag == "em" || tag == "/i" || tag == "/em") { flush(); now.italic = tag[0] != '/'; }
                    i = e + 1;
                    continue;
                }
            }
            if (has(i, "~~")) { flush(); if (now.cross || t.find("~~", i + 2) != t.npos) now.cross = !now.cross; i += 2; continue; }
            if (ch == '*' || ch == '_') {
                size_t n = i + 1 < t.size() && t[i + 1] == ch ? 2 : 1;
                bool& on = n == 2 ? now.bold : now.italic;
                bool before = i > 0 && !isspace((unsigned char)t[i - 1]), after = i + n < t.size() && !isspace((unsigned char)t[i + n]);
                bool inWord = ch == '_' && i > 0 && isWordByte(t[i - 1]) && i + n < t.size() && isWordByte(t[i + n]);
                if (!inWord && (on ? before : after && t.find(std::string(n, ch), i + n) != t.npos)) { flush(); on = !on; i += n; continue; }
                now.text.append(n, ch); i += n;
                continue;
            }
            if (ch == '&') {
                bool done = false;
                for (auto& [name, v] : {std::pair<const char*, const char*>{"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&nbsp;", "\u00a0"}}) if (has(i, name)) { now.text += v; i += strlen(name); done = true; break; }
                if (done) continue;
            }
            now.text += ch;
            i++;
        }
        flush();
        return out;
    }
    // Sets words in lines of at most w. Returns the width used; y moves below the last line.
    float words(const std::vector<Span>& list, float x0, float w, float k, bool heading, int ink, bool measure = false) {
        float line = std::round(size() * k * 1.55f), x = 0, most = 0, was = y;
        size_t from = parts.size(), row = from;  // row: the first part of this line
        bool any = false;
        float up = 0, down = 0;  // what formulas need above and below the line
        auto feed = [&] {
            for (size_t i = row; up > 0 && i < parts.size(); i++) parts[i].box.y += up;
            most = std::max(most, x); y += line + up + down; x = up = down = 0; any = false; row = parts.size();
        };
        for (auto& sp : list) {
            if (sp.stop) { feed(); if (!measure) gap = "\n"; continue; }
            if (sp.image) {
                float iw = 0, ih = 0;
                size_t id = picture ? picture(sp.link, iw, ih) : 0;
                if (id) {
                    if (any) feed();
                    float f = std::min(1.f, w / std::max(1.f, iw));
                    Part p{Part::Image, {x0, y + 2, iw * f, ih * f}};
                    p.image = id;
                    parts.push_back(p);
                    y += ih * f + 6;
                    most = std::max(most, iw * f);
                    row = parts.size();
                    continue;
                }
            }
            if (Maths f; sp.math && maths && maths(sp.text, sp.display, f)) {
                if (f.key.empty()) continue;  // only defines commands
                if (sp.display && !measure) {
                    if (any) feed();
                    display(f, sp.text, x0, w, ink);
                    row = parts.size();
                    most = w;
                    continue;
                }
                auto m = c.metrics(prose(k, heading, false));
                float z = std::min(zoom() * k, w / std::max(1.f, f.w)), ww = f.w * z, base = std::round((line + m.ascent - m.descent) / 2);
                if (any && x + ww > w) feed();
                up = std::max(up, std::ceil(f.up * z + 2 - base));
                down = std::max(down, std::ceil(f.down * z + 2 - (line - base)));
                if (!measure) set(f, "$" + sp.text + "$", x0 + x, y + base, z, ink);
                x += ww;
                any = true;
                continue;
            }
            bool mono = sp.code || sp.math;
            int f = mono ? c.font({s.fontFamily, std::round(size() * k * 0.92f * 2) / 2, heading, sp.math, false}) : prose(k, heading || sp.bold, sp.italic);
            std::string text = sp.image ? "[" + (sp.text.empty() ? sp.link : sp.text) + "]" : sp.text;
            int col = !sp.link.empty() ? kAccent : sp.math ? kSyntax + (int)Tok::Constant : ink;
            float space = c.measure(f, " ");
            for (size_t i = 0; i < text.size();) {
                if (text[i] == ' ') { if (any) { x += space; if (!measure) gap = " "; } while (i < text.size() && text[i] == ' ') i++; continue; }
                size_t e = std::min(text.find(' ', i), text.size());
                if (mono && c.measure(f, text.substr(i)) + 8 <= w) e = text.size();  // code stays in one piece
                std::string word = text.substr(i, e - i);
                float ww = c.measure(f, word), pad = sp.code ? 4 : 0;
                if (any && x + ww + 2 * pad > w) feed();
                if (ww > w) {  // longer than a line
                    size_t n = 0;
                    while (n < word.size()) { size_t g = nextGrapheme(word, n); if (n && c.measure(f, word.substr(0, g)) > w) break; n = g; }
                    word.resize(n);
                    ww = c.measure(f, word);
                    e = i + n;
                }
                if (!measure) {
                    if (sp.code) rect({x0 + x, y + line * 0.12f, ww + 2 * pad, line * 0.76f}, kPanel);
                    letters(f, x0 + x + pad, y, line, word, col);
                    if (sp.cross) { Part p{Part::Rule, {x0 + x, y + line * 0.53f, ww, 1}}; p.ink = col; parts.push_back(p); }
                    if (!sp.link.empty() && !sp.image) { Part p{Part::Link, {x0 + x, y, ww, line}}; p.text = sp.link; parts.push_back(p); }
                }
                x += ww + 2 * pad;
                any = true;
                i = e;
            }
        }
        if (any || list.empty()) feed();
        if (measure) { y = was; parts.resize(from); } else if (!list.empty()) gap = "\n";
        return most;
    }
    // Computer Modern looks small beside the fonts of the system.
    float zoom() const { return size() / 10 * 1.12f; }
    void set(const Maths& f, const std::string& source, float x, float base, float z, int ink) {
        Part p{Part::Formula, {x, base, f.w * z, (f.up + f.down) * z}, 0, ink, source};
        p.up = f.up * z;
        p.formula = f.key;
        p.zoom = z;
        put(std::move(p));
    }
    void display(const Maths& f, const std::string& tex, float x0, float w, int ink) {
        float z = std::min(zoom(), w / std::max(1.f, f.w)), pad = size() * 0.45f;
        set(f, "$$" + tex + "$$", x0 + std::max(0.f, (w - f.w * z) / 2), y + pad + f.up * z, z, ink);
        y += (f.up + f.down) * z + 2 * pad;
        gap = "\n";
    }
    void codeBlock(const std::vector<std::string>& lines, const std::string& lang, float x0, float w) {
        std::string id = lower(lang);
        const Lang* l = langById(id == "py" || id == "ipython" || id == "python3" ? "python" : id == "sh" || id == "bash" || id == "shell" || id == "console" ? "shellscript" : id == "c++" ? "cpp" : id == "js" ? "javascript" : id == "lisp" ? "commonlisp" : id);
        if (!l) l = plainLang();
        size_t at = parts.size();
        float top = y;
        rect({}, kPanel);
        y += 7;
        int state = 0, room = std::max(4, int((w - 20) / cell));
        for (auto& raw : lines) {
            std::string t;
            for (char ch : raw) if (ch == '\t') t.append(4, ' '); else if ((unsigned char)ch >= 0x20) t += ch;
            std::vector<Token> toks;
            state = lexLine(*l, t, state, &toks);
            // A row for every piece that fits
            size_t b = 0;
            do {
                size_t e = b;
                int used = 0;
                while (e < t.size()) { size_t g = nextGrapheme(t, e); int cw = graphemeCells(t, e, g); if (used + cw > room) break; used += cw; e = g; }
                if (e == b && b < t.size()) e = nextGrapheme(t, b);
                size_t k = b;
                auto piece = [&](size_t z, int ink) { if (z > k) grid(code[0], x0 + 10 + visualColumn(t.substr(b), k - b, 4) * cell, y + rise, t.substr(k, z - k), ink); k = std::max(k, z); };
                for (auto& tk : toks) {
                    size_t ts = tk.start, te = tk.start + tk.len;
                    if (te <= b || ts >= e) continue;
                    piece(std::clamp(ts, b, e), kText);
                    piece(std::min(te, e), kSyntax + (int)tk.kind);
                }
                piece(e, kText);
                y += lh;
                b = e;
            } while (b < t.size());
            gap += '\n';
        }
        y += 7;
        parts[at].box = {x0, top, w, y - top};
        y += size() * 0.6f;
    }
    static bool rule(const std::string& t) {
        if (t.empty() || !strchr("-*_", t[0])) return false;
        int n = 0;
        for (char ch : t) { if (ch == t[0]) n++; else if (ch != ' ') return false; }
        return n >= 3;
    }
    // Where the text of a list item starts, or 0
    static size_t item(const std::string& l, std::string& bullet) {
        size_t i = l.find_first_not_of(' '), b = i;
        if (i == l.npos) return 0;
        if (strchr("-*+", l[i])) i++;
        else { while (i < l.size() && isdigit((unsigned char)l[i])) i++; if (i == b || i - b > 9 || i >= l.size() || !strchr(".)", l[i])) return 0; i++; }
        if (i < l.size() && l[i] != ' ') return 0;
        bullet = isdigit((unsigned char)l[b]) ? l.substr(b, i - b - 1) + "." : "\u2022";
        return std::min(l.find_first_not_of(' ', i), l.size());
    }
    static std::vector<std::string> cellsOf(std::string l) {
        l = trim(l);
        if (startsWith(l, "|")) l.erase(0, 1);
        std::vector<std::string> r(1);
        for (size_t i = 0; i < l.size(); i++) {
            if (l[i] == '\\' && i + 1 < l.size() && l[i + 1] == '|') { r.back() += '|'; i++; }
            else if (l[i] == '|') { if (i + 1 < l.size()) r.emplace_back(); }
            else r.back() += l[i];
        }
        for (auto& x : r) x = trim(x);
        return r;
    }
    static bool tableRule(const std::string& l) { return l.find('-') != l.npos && l.find('|') != l.npos && l.find_first_not_of(" |:-") == l.npos; }

    void markdown(const std::vector<std::string>& in, float x0, float w, int depth = 0) {
        w = std::max(w, 40.f);
        const float after = size() * 0.6f;
        size_t n = in.size();
        std::string bullet;
        for (size_t i = 0; i < n;) {
            std::string t = trim(in[i]);
            if (t.empty()) { i++; continue; }
            if (startsWith(t, "```") || startsWith(t, "~~~")) {
                std::string mark = t.substr(0, 3), lang = trim(t.substr(t.find_first_not_of(t[0]) == t.npos ? t.size() : t.find_first_not_of(t[0])));
                size_t ind = in[i].find_first_not_of(' ');
                std::vector<std::string> body;
                for (i++; i < n && !startsWith(trim(in[i]), mark); i++) body.push_back(in[i].substr(std::min(ind, std::min(in[i].find_first_not_of(' '), in[i].size()))));
                i++;
                codeBlock(body, lang.substr(0, lang.find_first_of(" {")), x0, w);
                continue;
            }
            bool dollars = startsWith(t, "$$"), begin = startsWith(t, "\\begin{");  // of a displayed formula or anything else
            if (dollars || begin) {
                std::vector<std::string> body;
                std::string stop = dollars ? "$$" : "\\end{" + t.substr(7, t.find('}') - 6);
                std::string rest = dollars ? t.substr(2) : t, tail;
                bool closed = false;
                while (true) {
                    if (size_t e = rest.find(stop); e != rest.npos) { tail = trim(rest.substr(e + stop.size())); rest = rest.substr(0, dollars ? e : e + stop.size()); closed = true; }
                    if (!trim(rest).empty()) body.push_back(rest);
                    i++;
                    if (closed || i >= n) break;
                    rest = in[i];
                }
                std::string tex;
                for (auto& l : body) tex += (tex.empty() ? "" : "\n") + l;
                if (Maths f; closed && maths && (dollars || formulaBlock(t)) && maths(tex, true, f)) {
                    if (!f.key.empty()) { display(f, tex, x0, w, kText); y += after * 0.6f; }
                } else codeBlock(body, "latex", x0, w);
                if (!tail.empty()) { words(spans(tail), x0, w, 1, false, kText); y += after; }
                continue;
            }
            size_t h = t.find_first_not_of('#');
            if (t[0] == '#' && h != t.npos && h <= 6 && t[h] == ' ') {
                static const float k[] = {1.9f, 1.5f, 1.25f, 1.1f, 1, 1};
                std::string title = trim(t.substr(h));
                if (size_t z = title.find_last_not_of('#'); z != title.npos && z + 1 < title.size() && title[z] == ' ') title = trim(title.substr(0, z));
                if (y > 0) y += after;
                words(spans(title), x0, w, k[h - 1], true, kText);
                y += after * 0.7f;
                i++;
                continue;
            }
            if (rule(t)) { Part p{Part::Rule, {x0, y + 8, w, 1}}; p.ink = kLine; parts.push_back(p); y += 18; i++; continue; }
            if (t[0] == '>') {
                std::vector<std::string> body;
                for (; i < n && !trim(in[i]).empty(); i++) { std::string l = trim(in[i]); body.push_back(l[0] == '>' ? l.substr(l.size() > 1 && l[1] == ' ' ? 2 : 1) : l); }
                float top = y;
                if (depth < 8) markdown(body, x0 + 16, w - 16, depth + 1);
                rect({x0 + 2, top, 3, y - top - after}, kLine);
                continue;
            }
            if (size_t text = item(in[i], bullet)) {
                size_t ind = in[i].find_first_not_of(' ');
                bool loose = false;
                while (i < n && (text = item(in[i], bullet)) && in[i].find_first_not_of(' ') < ind + 2) {
                    std::vector<std::string> body = {in[i].substr(text)};
                    for (i++; i < n; i++) {
                        std::string next;
                        size_t lead = in[i].find_first_not_of(' ');
                        if (lead == in[i].npos) { if (i + 1 < n && in[i + 1].find_first_not_of(' ') != in[i + 1].npos && in[i + 1].find_first_not_of(' ') >= ind + 2) { body.push_back(""); loose = true; continue; } break; }
                        if (lead < ind + 2 && (item(in[i], next) || trim(in[i - 1]).empty() || strchr("#>", in[i][lead]))) break;
                        body.push_back(in[i].substr(std::min(lead, text)));
                    }
                    int f = prose(1, false, false);
                    float line = std::round(size() * 1.55f), indent = std::max(20.f, c.measure(f, bullet) + 9);
                    bool task = body[0].size() > 2 && body[0][0] == '[' && body[0][2] == ']';
                    if (task) {
                        Part p{Part::Rect, {x0 + 3, y + line / 2 - 5.5f, 11, 11}};
                        p.ink = body[0][1] == ' ' ? kLine : kAccent;
                        parts.push_back(p);
                        body[0] = trim(body[0].substr(3));
                    } else { letters(f, x0 + (bullet.size() > 3 || isdigit((unsigned char)bullet[0]) ? 0.f : 6.f), y, line, bullet, kMuted); gap = " "; }
                    float top = y;
                    if (depth < 8) markdown(body, x0 + indent, w - indent, depth + 1);
                    if (y == top) y += line; else y -= loose ? 0 : after - 2;
                    if (i < n && trim(in[i]).empty() && i + 1 < n && item(in[i + 1], bullet)) { i++; loose = true; }
                }
                y += after;
                continue;
            }
            if (t.find('|') != t.npos && i + 1 < n && tableRule(trim(in[i + 1]))) { table(in, i, x0, w); y += after; continue; }
            // A paragraph, up to an empty line or the start of something else
            std::string para;
            int heading = 0;
            for (; i < n; i++) {
                std::string l = trim(in[i]);
                if (l.empty()) break;
                if (!para.empty()) {
                    if (l.find_first_not_of('=') == l.npos || (l.find_first_not_of('-') == l.npos && l.size() > 1)) { heading = l[0] == '=' ? 1 : 2; i++; break; }
                    if (rule(l) || startsWith(l, "```") || startsWith(l, "~~~") || startsWith(l, "$$") || formulaBlock(l) || l[0] == '>' || (l[0] == '#' && l.find("# ") != l.npos && l.find("# ") < 6)) break;
                    if (std::string b; item(in[i], b) && (!isdigit((unsigned char)l[0]) || b == "1.")) break;
                    para += '\n';
                }
                size_t a = in[i].find_first_not_of(" \t");
                para += in[i].substr(a);
            }
            if (heading && y > 0) y += after;
            auto list = spans(para);
            if (list.empty()) continue;  // a comment
            words(list, x0, w, heading == 1 ? 1.9f : heading == 2 ? 1.5f : 1, heading > 0, kText);
            y += after;
        }
    }
    void table(const std::vector<std::string>& in, size_t& i, float x0, float w) {
        std::vector<std::vector<std::string>> rows = {cellsOf(in[i])};
        auto rules = cellsOf(in[i + 1]);
        for (i += 2; i < in.size() && in[i].find('|') != std::string::npos; i++) rows.push_back(cellsOf(in[i]));
        size_t n = std::min<size_t>(rows[0].size(), 40);
        std::vector<float> wide(n, 20);
        for (size_t r = 0; r < rows.size(); r++) for (size_t k = 0; k < n && k < rows[r].size(); k++) wide[k] = std::max(wide[k], words(spans(rows[r][k]), 0, 1e6f, 1, r == 0, kText, true) + 1);
        float total = 0;
        for (float v : wide) total += v + 24;
        if (total > w) { float k = std::max(0.1f, (w - 24 * n) / (total - 24 * n)); total = 0; for (float& v : wide) { v = std::max(24.f, v * k); total += v + 24; } }
        for (size_t r = 0; r < rows.size(); r++) {
            float top = y, low = y, x = x0;
            for (size_t k = 0; k < n; k++) {
                y = top + 3;
                auto list = spans(k < rows[r].size() ? rows[r][k] : "");
                bool right = k < rules.size() && endsWith(rules[k], ":"), mid = right && startsWith(rules[k], ":");
                float shift = right ? std::max(0.f, wide[k] - words(list, 0, wide[k] + 1, 1, r == 0, kText, true)) * (mid ? 0.5f : 1) : 0;
                std::string before = list.empty() ? gap : "";
                words(list, x + 12 + shift, wide[k] + 1, 1, r == 0, kText);
                gap = before + (k + 1 < n ? "\t" : "\n");
                low = std::max(low, y);
                x += wide[k] + 24;
            }
            y = low + 3;
            Part p{Part::Rule, {x0, y, total, 1}};
            p.ink = kLine;
            parts.push_back(p);
        }
        y += 6;
    }
};

// ---------------------------------------------------------------- places

double App::lineTop(const Editor& e, int line) const {
    if (!e.doc->notebook || e.note.cells.empty()) return e.wrap.top(line) * (double)lineH_;
    auto& cells = e.doc->cells();
    int i = std::min(e.doc->cellAt(line), (int)e.note.cells.size() - 1);
    auto& b = e.note.cells[i];
    if (b.formatted) return b.text;
    return b.text + (e.wrap.top(std::max(line, cells[i].first)) - e.wrap.top(cells[i].first)) * (double)lineH_;
}
std::pair<int, int> App::rowAtY(const Editor& e, double y) const {
    int lines = e.doc->lineCount();
    if (!e.doc->notebook || e.note.cells.empty()) return e.wrap.at((int)std::clamp(std::floor(y / lineH_), -1.0, 2e9), lines);
    auto& cells = e.doc->cells();
    int n = (int)std::min(cells.size(), e.note.cells.size()), i = 0;
    while (i + 1 < n && y >= e.note.cells[i + 1].top + kGapCells / 2) i++;
    int k = e.note.cells[i].formatted ? 0 : (int)std::floor((y - e.note.cells[i].text) / lineH_), first = e.wrap.top(cells[i].first);
    return e.wrap.at(std::clamp(first + k, first, e.wrap.top(cells[i].last + 1) - 1), lines);
}
std::pair<float, double> App::spotOf(const Editor& e, Pos p) const {
    int row = e.wrap.rowOf(*e.doc, p);
    return {(float)(e.wrap.cell(*e.doc, p, row, e.opt.tabSize) * cell_), lineTop(e, p.line) + row * (double)lineH_};
}
double App::textHeight(const Editor& e) const { return e.doc->notebook ? e.note.height : e.wrap.top(e.doc->lineCount()) * (double)lineH_; }
double App::mostScroll(const Editor& e, float view) const {
    if (e.doc->notebook) return std::max(0.0, e.note.height - std::max(view * 0.4, 60.0));
    return std::max(0.0, (e.wrap.top(e.doc->lineCount()) - 1) * (double)lineH_);
}
bool App::lineShown(const Editor& e, int line) const {
    if (!e.doc->notebook) return true;
    if (Notebook::marker(e.doc->line(line))) return false;
    int i = e.doc->cellAt(line);
    return i >= (int)e.note.cells.size() || !e.note.cells[i].formatted;
}
std::string App::placeName(const Document& d, int line) const {
    if (!d.notebook) return d.name() + ":" + std::to_string(line + 1);
    int i = d.cellAt(line);
    return d.name() + ", cell " + std::to_string(i + 1) + ":" + std::to_string(line - d.cells()[i].first + 1);
}
int App::cellIndex(const Editor& e) const { return e.doc->cellAt(e.main().head.line); }
App::Note& App::noteOf(Document& d) {
    auto& n = notes_[&d];
    if (!n) n = std::make_shared<Note>();
    return *n;
}
void App::dropNote(Document* d) {
    stopKernel(d);
    if (part_.doc == d) part_ = {};
    auto it = notes_.find(d);
    if (it == notes_.end()) return;
    for (auto& [h, v] : it->second->images) if (v.image) platform_.dropImage(v.image);
    notes_.erase(it);
}
void App::trimNotes(bool lost) {
    // What the last frame showed is still on the screen, however long ago that was, as after a while in another app.
    auto unused = [this](double used, double most) { return used < last_ && now_ - used > most; };
    std::erase_if(formulas_, [&](auto& x) {
        auto& f = x.second;
        if (lost) f.shots.clear();
        std::erase_if(f.shots, [&](auto& s) { if (!unused(s.used, 5)) return false; if (s.id) platform_.dropImage(s.id); return true; });
        return f.done && f.shots.empty() && unused(f.used, 600);
    });
    for (auto& [d, n] : notes_) {
        // Pictures that a cell still shows, even if it was never scrolled to. Their parts keep only the number.
        std::set<size_t> shown;
        for (auto& [key, x] : n->drawn) for (auto& p : x.parts) if (p.kind == Part::Image || p.kind == Part::Video) shown.insert(p.image);
        std::erase_if(n->images, [&](auto& x) {
            auto& v = x.second;
            if (lost) v.image = 0;
            if (v.busy || !unused(v.used, 30)) return false;
            if (v.image) platform_.dropImage(v.image);
            v.image = 0;
            return !shown.count(x.first) && now_ - v.used > 300;  // left over from an output that is gone
        });
        std::erase_if(n->videos, [&](auto& x) {
            auto& v = x.second;
            if (v.busy || !unused(v.used, 30)) return false;
            if (v.player) { v.at = v.player->at(); v.player.reset(); }
            return !shown.count(x.first) && now_ - v.used > 300;
        });
        std::erase_if(n->drawn, [&](auto& x) { return unused(x.second.used, 30); });
    }
}

// A picture of an output or a Markdown cell. The size is read from PNGs at once, so that nothing jumps.
static size_t addImage(std::map<size_t, NoteImage>& all, const std::string& mime, const std::string& data) {
    size_t id = std::hash<std::string>{}(data) | 1;
    if (all.count(id)) return id;
    NoteImage v;
    v.svg = mime == "image/svg+xml";
    v.data = std::make_shared<std::string>(v.svg ? data : base64(data));
    auto* p = (const unsigned char*)v.data->data();
    if (!v.svg && v.data->size() > 24 && !memcmp(p, "\x89PNG", 4)) {
        v.w = (float)(p[16] << 24 | p[17] << 16 | p[18] << 8 | p[19]);
        v.h = (float)(p[20] << 24 | p[21] << 16 | p[22] << 8 | p[23]);
        if (!(v.w > 0 && v.h > 0 && v.w < 1e5f && v.h < 1e5f)) v.w = v.h = 0;
    }
    all[id] = std::move(v);
    return id;
}
static size_t addVideo(std::map<size_t, NoteVideo>& all, const HtmlVideo& q, const std::string& folder) {
    std::string path = q.source;
    if (q.base64.empty()) {
        if (path.find("://") != path.npos) return 0;  // on the network: only the browser goes there
        if (!sys::isAbsolute(path)) { if (folder.empty()) return 0; path = folder + "/" + path; }
    }
    const size_t id = std::hash<std::string>{}(q.base64.empty() ? "file:" + path : q.base64) | 1;
    auto& v = all[id];
    if (!v.data && v.path.empty()) {
        if (q.base64.empty()) v.path = path; else v.data = std::make_shared<std::string>(base64(q.base64));
        v.starts = q.starts;
    }
    v.type = q.type; v.loop = q.loop;
    v.wishW = q.w; v.wishH = q.h;
    return id;
}
static size_t stampOf(std::initializer_list<double> v) {
    size_t h = 17;
    for (double x : v) h = h * 1000003 ^ std::hash<double>{}(x);
    return h;
}

// ---------------------------------------------------------------- formulas

const App::Formula* App::formula(const std::string& commands, const std::string& source) {
    auto [it, fresh] = formulas_.try_emplace(commands + source);
    auto& f = it->second;
    f.used = now_;
    if (fresh) wanted_.push_back({commands, source});
    return f.done && f.at.page && f.at.error.empty() ? &f : nullptr;
}
void App::startFormulas() {
    // Those with the same commands go together. A few dozen take LaTeX hardly longer than one.
    while (!wanted_.empty()) {
        std::vector<std::pair<std::string, std::string>> run;
        std::string commands = wanted_[0].first;
        std::erase_if(wanted_, [&](auto& x) { if (x.first != commands || run.size() >= 80) return false; run.push_back(x); return true; });
        formulaRuns_.push_back(std::move(run));
    }
    if (formulaBusy_ || formulaRuns_.empty()) return;
    formulaBusy_ = true;
    auto run = std::move(formulaRuns_.front());
    formulaRuns_.erase(formulaRuns_.begin());
    std::vector<std::string> sources;
    for (auto& x : run) sources.push_back(x.second);
    compileFormulas(sources, run[0].first, [this, run, a = alive()](std::shared_ptr<std::string> pdf, std::vector<FormulaPage> pages) {
        if (a.expired()) return;
        formulaBusy_ = false;
        // One that stops LaTeX takes the ones after it along. It is found by trying the halves again.
        std::vector<std::pair<std::string, std::string>> again;
        for (size_t i = 0; i < run.size(); i++) {
            auto it = formulas_.find(run[i].first + run[i].second);
            if (it == formulas_.end()) continue;
            if (pages[i].again && run.size() > 1) { again.push_back(run[i]); continue; }
            it->second.pdf = pdf;
            it->second.at = pages[i];
            it->second.done = true;
        }
        if (again.size() > 1) formulaRuns_.push_back({again.begin() + again.size() / 2, again.end()});
        if (!again.empty()) { again.resize(std::max<size_t>(1, again.size() / 2)); formulaRuns_.push_back(std::move(again)); }
        formulaRev_++;
        touch();
    });
}
void App::drawFormula(Canvas& c, const std::string& key, float x, float baseline, float k) {
    auto it = formulas_.find(key);
    if (it == formulas_.end()) { formulaRev_++; return touch(); }  // not seen for long: it is made again
    if (!it->second.pdf) return;
    auto& f = it->second;
    f.used = now_;
    const float point = 72 / 72.27f, scale = k * c.scale / point;  // a PDF has larger points than TeX
    Color ink = theme().text;
    auto same = [](Color a, Color b) { return a.r == b.r && a.g == b.g && a.b == b.b; };
    Formula::Shot* shot = nullptr;
    for (auto& s : f.shots) if (same(s.ink, ink) && (std::fabs(s.scale - scale) < 0.001f || (zoomPending_ && !shot))) shot = &s;  // stretched while the size is changing
    if (!shot) {
        Formula::Shot s;
        s.id = platform_.loadFormula(*f.pdf, f.at.page, scale, ink, s.w, s.h);
        s.scale = scale;
        s.ink = ink;
        f.shots.push_back(s);
        shot = &f.shots.back();
    }
    shot->used = now_;
    if (!shot->id) return;
    float fit = scale / shot->scale / c.scale;
    auto snap = [&](float v) { return std::round(v * c.scale) / c.scale; };
    c.image(shot->id, {snap(x - kFormulaBorder * k), snap(baseline - (f.at.up + kFormulaBorder) * k), shot->w * fit, shot->h * fit});
}

// ---------------------------------------------------------------- layout

static Drawn* fresh(std::map<std::string, Drawn>& all, const std::string& key, size_t stamp, double now, bool& build) {
    auto& d = all[key];
    d.used = now;
    build = d.stamp != stamp;
    d.stamp = stamp;
    return &d;
}
Drawn* App::drawnMarkdown(Canvas& c, Document& d, const std::string& key, const std::string& source, const std::string& folder, const Json& attached, float width) {
    auto& n = noteOf(d);
    auto& s = config_.settings;
    auto m = c.metrics(fontCode_[0]);
    float lh = std::round((float)s.fontSize * 1.45f);
    auto flow = [&] { return Flow{c, s, width, 0, std::max(8, int(width / cell_)), cell_, lh, std::round((lh + m.ascent - m.descent) / 2), fontCode_, {}, {}, {}, nullptr, nullptr}; };
    std::string tail = "/" + std::to_string((int)width);
    const bool math = s.markdownMath && sys::kPdf && sys::canConfine();
    if (math && d.notebook && n.commandsRev != d.revision) {
        n.commandsRev = d.revision;
        n.commands.clear();
        for (auto& cell : d.cells()) if (cell.type == 'm') n.commands += formulaCommands(cellSource(d, cell));
    }
    auto maths = [&](const std::string& tex, bool display, Flow::Maths& out) {
        if (!math) return false;
        std::string source = formulaSource(tex, display);
        if (source.empty()) return !formulaCommands(tex).empty();
        auto* f = formula(n.commands, source);
        if (!f) return false;
        out = {n.commands + source, f->at.w, f->at.up, f->at.down};
        return true;
    };

    size_t base = stampOf({width, s.fontSize, cell_, c.scale, (double)n.sizes, (double)formulaRev_, (double)math, (double)std::hash<std::string>{}(s.uiFontFamily + s.fontFamily)});
    bool build;
    auto* v = fresh(n.drawn, key + "m" + tail, base * 31 ^ std::hash<std::string>{}(source + n.commands), now_, build);
    if (build) {
        Flow f = flow();
        f.maths = maths;
        f.picture = [&](const std::string& link, float& w, float& h) -> size_t {
            size_t id = 0;
            if (startsWith(link, "attachment:")) {
                auto& a = attached[link.substr(11)];
                if (a.o.empty()) return 0;
                id = addImage(n.images, a.o[0].first, whole(a.o[0].second));
            } else if (startsWith(link, "data:image/")) {
                size_t semi = link.find(";base64,");
                if (semi == link.npos) return 0;
                id = addImage(n.images, "image/png", link.substr(semi + 8));
            } else if (link.find("://") == link.npos && !folder.empty()) {
                std::string file = sys::isAbsolute(link) ? link : folder + "/" + link;
                if (!fileExists(file) || (!isPicture(file) && !isSvg(file))) return 0;
                id = std::hash<std::string>{}("file:" + file) | 1;
                if (!n.images.count(id)) {
                    NoteImage v;
                    v.path = file;
                    v.svg = isSvg(file);
                    if (v.svg) v.data = std::make_shared<std::string>(readTextFile(file));
                    n.images[id] = std::move(v);
                }
            }
            if (!id) return 0;
            auto& v = n.images[id];
            w = v.w > 0 ? v.w : 120;
            h = v.w > 0 ? v.h : 80;
            return id;
        };
        f.markdown(::split(source, '\n'), 0, width);
        if (f.parts.empty() && !trim(source).empty()) f.codeBlock(::split(trim(source), '\n'), "latex", 0, width);  // only defines commands
        if (f.parts.empty()) { f.words({{std::string(d.view ? "Nothing here yet" : "Empty Markdown cell"), "", false, true}}, 0, width, 1, false, kFaint); }
        v->parts = std::move(f.parts);
        v->plain = std::move(f.plain);
        v->height = std::max(f.y, lineH_);
    }
    return v;
}
// A page of formatted Markdown: one part for each heading, so that only those that changed are laid out again.
void App::drawPreview(Canvas& c, int pi) {
    auto& p = panes_[pi];
    auto& e = *p.current();
    Document& d = *e.doc;
    auto& t = theme();
    auto& n = noteOf(d);
    const float most = config_.settings.centeredColumns * cell_, wide = std::min(p.box.w - 72, most);
    p.textX = std::round(p.box.x + (p.box.w - wide) / 2);
    p.cellEnd = p.textX + wide + 10;
    if (n.commandsRev != d.revision) { n.commandsRev = d.revision; n.commands = formulaCommands(d.text()); }
    if (n.split != d.revision) {
        n.split = d.revision;
        n.parts.clear();
        bool fence = false;
        std::string part;
        int from = 0;
        auto close = [&](int l) { if (!trim(part).empty() || n.parts.empty()) n.parts.push_back({from, l, part}); part.clear(); from = l; };
        int first = 0;  // what stands between lines of --- at the start is not text
        if (d.line(0) == "---") for (int l = 1; l < d.lineCount(); l++) if (d.line(l) == "---") { first = l + 1; break; }
        for (int l = from = first; l < d.lineCount(); l++) {
            auto& s = d.line(l);
            std::string begin = trim(s.substr(0, 8));
            if (startsWith(begin, "```") || startsWith(begin, "~~~")) fence = !fence;
            if (!fence && !s.empty() && s[0] == '#' && l > from) close(l);
            part += s + "\n";
        }
        close(d.lineCount());
    }
    double y = 18;
    e.note.cells.clear();
    std::map<size_t, int> twice;
    for (auto& q : n.parts) {
        CellBox b;
        size_t h = std::hash<std::string>{}(q.source);
        b.key = "p" + std::to_string(h) + "_" + std::to_string(twice[h]++);
        b.top = b.text = y;
        auto* v = drawnMarkdown(c, d, b.key, q.source, d.view->base, Json(), wide);
        b.out = b.bottom = y + v->height;
        b.formatted = true;
        y = b.bottom + 14;
        e.note.cells.push_back(b);
    }
    e.note.height = e.note.end = y + 20;
    const double room = std::max(0.0, e.note.height - p.code.h);
    if (e.note.reveal > 0) {  // the line that was asked for goes to the upper part of the pane
        int line = e.note.reveal - 1;
        for (size_t i = 0; i < n.parts.size(); i++) if (auto& q = n.parts[i]; line < q.end || i + 1 == n.parts.size()) {
            double part = std::clamp((line - q.from) / (double)std::max(1, q.end - q.from), 0.0, 1.0);
            e.targetY = line ? e.note.cells[i].top + part * (e.note.cells[i].bottom - e.note.cells[i].top) - 40 : 0;
            break;
        }
        e.note.reveal = 0;
    }
    e.targetY = std::clamp(e.targetY, 0.0, room);
    if (std::fabs(e.targetY - e.scrollY) < 0.4 || !config_.settings.smoothScrolling || platform_.reduceMotion()) e.scrollY = e.targetY;
    else { moving_ = true; e.scrollY += (e.targetY - e.scrollY) * (1 - std::exp(-24.0 * dt_)); }
    const double sy = std::round(e.scrollY * c.scale) / c.scale;
    overPart_ = false;
    hots_.push_back({p.code, layer_, [this, pi](const Mouse&) { if (pi != activePane_) { activePane_ = pi; find_.rev = -1; updateTitle(); } focus_ = Focus::Editor; part_ = {}; },
        [this, pi](float, float dy) { if (auto* e = panes_[pi].current()) e->targetY += dy; }, false});
    c.pushClip(p.code);
    for (size_t i = 0; i < n.parts.size(); i++) {
        auto& b = e.note.cells[i];
        const float top = p.code.y + (float)(b.top - sy), low = p.code.y + (float)(b.bottom - sy);
        if (low < p.code.y || top > p.code.bottom()) continue;
        Box r{p.textX - 8, std::max(top, p.code.y), wide + 16, std::min(low, p.code.bottom()) - std::max(top, p.code.y)};
        hots_.push_back({r, layer_, [this, pi, i, key = b.key](const Mouse& m) {
            auto* e = panes_[pi].current();
            if (!e || !e->doc->view) return;
            if (pi != activePane_) { activePane_ = pi; find_.rev = -1; updateTitle(); }
            focus_ = Focus::Editor;
            auto& n = noteOf(*e->doc);
            if (m.clicks == 2 && m.cmd == false && i < n.parts.size() && e->doc->view->opened) {
                auto& b = e->note.cells[i];
                double part = std::clamp((m.y - panes_[pi].code.y + e->scrollY - b.top) / std::max(1.0, b.bottom - b.top), 0.0, 0.999);
                return e->doc->view->opened(n.parts[i].from + int(part * (n.parts[i].end - n.parts[i].from)));
            }
            partDown(pi, key, false, m);
        }, nullptr, false});
        drawParts(c, d, b.key, false, p.textX, top, p.code);
    }
    c.popClip();
    if (room > 0) {
        Box track{p.box.right() - 11, p.code.y + 4, 9, p.code.h - 8};
        float th = std::max(28.f, track.h * p.code.h / (float)e.note.height), ty = track.y + (track.h - th) * (float)(sy / room);
        c.rect({track.x + 2, ty, 5, th}, t.faint.alpha(0.35f), 2.5f);
    }
}
void App::layoutCells(Canvas& c, Pane& p, Editor& e) {
    Document& d = *e.doc;
    auto& n = noteOf(d);
    auto& cells = d.cells();
    auto& s = config_.settings;
    float width = std::max(80.f, p.cellEnd - 10 - p.textX);
    auto m = c.metrics(fontCode_[0]);
    float lh = std::round((float)s.fontSize * 1.45f);
    auto flow = [&] { return Flow{c, s, width, 0, std::max(8, int(width / cell_)), cell_, lh, std::round((lh + m.ascent - m.descent) / 2), fontCode_, {}, {}, {}, nullptr, nullptr}; };
    std::string tail = "/" + std::to_string((int)width);
    const bool math = s.markdownMath && sys::kPdf && sys::canConfine();
    if (math && n.commandsRev != d.revision) {
        n.commandsRev = d.revision;
        n.commands.clear();
        for (auto& cell : cells) if (cell.type == 'm') n.commands += formulaCommands(cellSource(d, cell));
    }
    auto maths = [&](const std::string& tex, bool display, Flow::Maths& out) {
        if (!math) return false;
        std::string source = formulaSource(tex, display);
        if (source.empty()) return !formulaCommands(tex).empty();
        auto* f = formula(n.commands, source);
        if (!f) return false;
        out = {n.commands + source, f->at.w, f->at.up, f->at.down};
        return true;
    };

    // Growing outputs above must not move what is being looked at.
    auto old = e.note.cells;
    std::string hold;
    double held = 0;
    for (auto& b : old) {
        if (b.bottom <= e.scrollY) continue;
        hold = b.key; held = b.top;
        if (b.top >= e.scrollY || b.key == e.note.at) break;  // the first that is there from its start
    }
    e.note.cells.clear();
    double y = 0;
    for (auto& cell : cells) {
        CellBox b;
        b.key = cell.key;
        b.top = y;
        b.text = y + kGapCells;
        auto& r = d.notebook->record(cell.key);
        bool inside = false;
        for (auto& k : e.cursors) inside |= k.head.line >= cell.first && k.head.line <= cell.last;
        b.formatted = cell.type == 'm' && (e.note.command || !inside);
        size_t base = stampOf({width, s.fontSize, cell_, c.scale, (double)n.sizes, (double)formulaRev_, (double)math, (double)std::hash<std::string>{}(s.uiFontFamily + s.fontFamily)});
        if (b.formatted) {
            auto* v = drawnMarkdown(c, d, cell.key, cellSource(d, cell), dirName(d.path), r.json["attachments"], width);
            y = b.text + v->height;
            b.out = y;
        } else {
            b.text += kPad;
            b.out = b.text + (e.wrap.top(cell.last + 1) - e.wrap.top(cell.first)) * (double)lineH_ + kPad;
            y = b.out;
        }
        auto& outs = r.json["outputs"].a;
        if (cell.type == 'c' && !outs.empty()) {
            bool open = n.expanded.count(cell.key), folded = n.folded.count(cell.key), build;
            auto* v = fresh(n.drawn, cell.key + "o" + tail, base * 31 ^ stampOf({(double)r.rev, (double)open, (double)folded, (double)outs.size()}), now_, build);
            if (build) {
                Flow f = flow();
                f.maths = maths;
                if (folded) {
                    Part more{Part::More, {0, 0, width, lh + 6}};
                    more.text = "Show output";
                    f.parts.push_back(more);
                    f.y = lh + 6;
                } else for (auto& o : outs) {
                    std::string type = o["output_type"].str();
                    if (f.y > 0) f.y += 4;
                    if (type == "stream") f.output(whole(o["text"]), o["name"].str() == "stderr" ? kMuted : kText, open);
                    else if (type == "error") {
                        std::string trace;
                        for (auto& x : o["traceback"].a) trace += (trace.empty() ? "" : "\n") + x.str();
                        if (trim(trace).empty()) f.output(o["ename"].str() + ": " + o["evalue"].str(), kError, open);
                        else f.output(trace, kText, open);
                    } else {
                        const Json& data = o["data"];
                        const Json* pic = nullptr;
                        std::string mime;
                        for (auto* k : {"image/svg+xml", "image/png", "image/jpeg", "image/gif", "image/webp", "image/bmp"}) if (!pic && (pic = data.find(k))) mime = k;
                        const std::string html = !pic && data.find("text/html") ? whole(data["text/html"]) : "";
                        std::string plain = data.find("text/plain") ? whole(data["text/plain"]) : "";
                        bool video = false;
                        if (auto film = html.empty() ? std::nullopt : videoIn(html)) {
                            video = true;
                            const size_t id = platform_.playsVideos() ? addVideo(n.videos, *film, d.path.empty() ? "" : dirName(d.path)) : 0;
                            if (id && n.videos[id].error.empty()) {
                                auto& v = n.videos[id];
                                if (v.starts && !v.player && !v.used && ranNow(d, cell.key) && !platform_.reduceMotion()) v.on = true;
                                v.starts = false;
                                auto [w, h] = v.size();
                                float k = std::min(1.f, width / w);
                                Part q{Part::Video, {0, f.y + 2, w * k, h * k + kVideoBar}};
                                q.image = id;
                                f.parts.push_back(q);
                                f.y += h * k + kVideoBar + 6;
                                continue;
                            }
                            if (id) f.output(n.videos[id].error, kMuted, open);
                        }
                        if (!html.empty() && isStandIn(plain)) { plain = withoutTags(html); if (video) plain.clear(); }
                        if (pic) {
                            size_t id = addImage(n.images, mime, whole(*pic));
                            auto& v = n.images[id];
                            float w = v.w > 0 ? v.w : 160, h = v.w > 0 ? v.h : 100;
                            const Json& wish = o["metadata"][mime];
                            if (double ww = wish["width"].num(), hh = wish["height"].num(); ww > 0 && hh > 0) { w = (float)ww; h = (float)hh; }
                            float k = std::min(1.f, width / w);
                            Part q{Part::Image, {0, f.y + 2, w * k, h * k}};
                            q.image = id;
                            f.parts.push_back(q);
                            f.y += h * k + 6;
                        } else if (data.find("text/markdown")) f.markdown(::split(whole(data["text/markdown"]), '\n'), 0, width);
                        else if (const Json* tex = data.find("text/latex"); math && tex && startsWith(trim(whole(*tex)), "$")) f.markdown(::split(whole(*tex), '\n'), 0, width);  // as SymPy gives it
                        else if (data.find("text/plain")) { if (!trim(plain).empty()) f.output(plain, kText, open); }
                        else if (data.find("text/latex")) f.output(whole(data["text/latex"]), kText, open);
                        else if (data.find("text/html")) f.output(withoutTags(whole(data["text/html"])), kText, open);
                        else if (!data.o.empty()) f.output("[" + data.o[0].first + " cannot be shown here]", kFaint, open);
                        if (!html.empty() && needsBrowser(html, data.find("text/plain") ? whole(data["text/plain"]) : "")) {
                            if (f.y > 0) f.y += 4;
                            Part q{Part::Browse, {0, f.y, width, lh + 6}};
                            q.text = video ? "Play in Browser" : "Open in Browser";
                            q.image = &o - outs.data();
                            f.parts.push_back(q);
                            f.y += lh + 6;
                        }
                    }
                }
                v->parts = std::move(f.parts);
                v->plain = std::move(f.plain);
                v->height = f.y;
            }
            if (v->height > 0) { b.out += 8; y = b.out + v->height + 2; }
        }
        b.bottom = y;
        e.note.cells.push_back(b);
    }
    startFormulas();
    e.note.end = y;
    e.note.height = y + 52;
    std::string at = cells[d.cellAt(e.main().head.line)].key;
    for (auto& b : e.note.cells) if (b.key == hold && b.top != held) {
        e.scrollY = std::max(0.0, e.scrollY + b.top - held);
        e.targetY = std::max(0.0, e.targetY + b.top - held);
    }
    e.note.at = at;
    // Showing the caret had to wait until its place was known.
    if (int how = e.note.reveal) {
        e.note.reveal = 0;
        auto& b = e.note.cells[d.cellAt(e.main().head.line)];
        double top = b.formatted ? b.text : spotOf(e, e.main().head).second, low = top + lineH_, view = p.code.h, margin = std::min(3.0 * lineH_, view / 4);
        if (e.note.command || b.formatted) { top = b.top; low = b.bottom + 8; margin = 0; }
        if (how == 2 && (top < e.targetY + margin || low > e.targetY + view - margin)) e.targetY = top - view * 0.4;
        else if (top - margin < e.targetY || low - top > view) e.targetY = low - top > view && top > e.targetY && top < e.targetY + view * 0.6 ? e.targetY : top - margin;
        else if (low + margin > e.targetY + view) e.targetY = low + margin - view;
    }
    e.targetY = std::clamp(e.targetY, 0.0, mostScroll(e, p.code.h));
}

// ---------------------------------------------------------------- selecting text in outputs and formatted cells

// Places are offsets into Drawn::plain, which does not depend on the width.
static size_t offsetAt(const Part& p, float x, float cell) {
    if (p.kind == Part::Formula) return x < p.box.x + p.box.w / 2 ? p.at : p.at + p.text.size();  // in one piece
    float left = p.box.x, from = 0;
    size_t i = 0, k = 0;
    while (i < p.text.size()) {
        size_t n = nextGrapheme(p.text, i);
        float to = p.kind == Part::Text ? p.stops[k++] : from + graphemeCells(p.text, i, n) * cell;
        if (x < left + (from + to) / 2) break;
        from = to;
        i = n;
    }
    return p.at + i;
}
static float edgeOf(const Part& p, size_t offset, float cell) {
    size_t n = std::min(offset > p.at ? offset - p.at : 0, p.text.size()), k = 0;
    if (p.kind == Part::Formula) return p.box.x + (n ? p.box.w : 0);
    if (p.kind == Part::Grid) return p.box.x + visualColumn(p.text, n, 4) * cell;
    float x = 0;
    for (size_t i = 0; i < n && k < p.stops.size(); i = nextGrapheme(p.text, i)) x = p.stops[k++];
    return p.box.x + x;
}
static const Drawn* drawnIn(const std::map<std::string, Drawn>& all, const Pane& p, const std::string& key, bool output) {
    auto it = all.find(key + (output ? "o/" : "m/") + std::to_string((int)std::max(80.f, p.cellEnd - 10 - p.textX)));
    return it == all.end() ? nullptr : &it->second;
}
std::pair<size_t, size_t> App::partSpan(const Mouse& m) {
    auto& p = panes_[dragPane_];
    auto& e = *p.current();
    auto* v = drawnIn(noteOf(*e.doc).drawn, p, part_.key, part_.output);
    if (!v) return {0, 0};
    float x = m.x - p.textX, y = m.y - p.code.y + (float)e.scrollY;
    for (auto& b : e.note.cells) if (b.key == part_.key) y -= (float)(part_.output ? b.out : b.text);
    const Part* best = nullptr;
    float down = 0, side = 0;
    for (auto& q : v->parts) {
        if (!q.prose()) continue;
        float top = q.box.y - q.up, dy = std::max({0.f, top - y, y - top - q.box.h}), dx = std::max({0.f, q.box.x - x, x - q.box.right()});
        if (!best || dy < down || (dy == down && dx < side)) { best = &q; down = dy; side = dx; }
    }
    if (!best) return {0, 0};
    size_t a = offsetAt(*best, x, cell_), b = a;
    auto& s = v->plain;
    if (part_.clicks == 2 && best->kind == Part::Formula) return {best->at, best->at + best->text.size()};
    if (part_.clicks == 2) {
        if (a == best->at + best->text.size() && a > best->at) a--;
        while (a > 0 && (s[a] & 0xC0) == 0x80) a--;
        b = nextGrapheme(s, a);
        if (isWordByte(s[a])) { while (a > 0 && isWordByte(s[a - 1])) a--; while (b < s.size() && isWordByte(s[b])) b++; }
    } else if (part_.clicks > 2) {
        a = a ? s.rfind('\n', a - 1) + 1 : 0;  // npos + 1 is 0
        b = std::min(s.find('\n', b), s.size());
    }
    return {a, b};
}
// The mouse went down on an output, or on a formatted cell. The cell is chosen already.
void App::partDown(int pane, const std::string& key, bool output, const Mouse& m) {
    auto* e = panes_[pane].current();
    bool more = m.shift && part_.doc == e->doc.get() && part_.key == key && part_.output == output;
    dragPane_ = pane;
    if (!more) part_ = {e->doc.get(), key, output, std::clamp(m.clicks, 1, 3)};
    auto [a, b] = partSpan(m);
    if (!more) { part_.from = a; part_.to = b; }
    part_.a = std::min(part_.from, a);
    part_.b = std::max(part_.to, b);
    drag_ = Drag::Part;
}
void App::partDrag(const Mouse& m) {
    auto& p = panes_[dragPane_];
    auto* e = p.current();
    if (!e || e->doc.get() != part_.doc) return;
    auto [a, b] = partSpan(m);
    part_.a = std::min(part_.from, a);
    part_.b = std::max(part_.to, b);
    if (m.y < p.code.y) e->targetY -= lineH_; else if (m.y > p.code.bottom()) e->targetY += lineH_;
}
std::string App::partText() const {
    auto* e = panes_[activePane_].current();
    if (part_.a >= part_.b || !e || e->doc.get() != part_.doc || !e->note.command || (!e->note.page && e->doc->cells()[cellIndex(*e)].key != part_.key)) return "";
    auto it = notes_.find(part_.doc);
    auto* v = it == notes_.end() ? nullptr : drawnIn(it->second->drawn, panes_[activePane_], part_.key, part_.output);
    return v && part_.a < v->plain.size() ? v->plain.substr(part_.a, part_.b - part_.a) : "";
}

// ---------------------------------------------------------------- drawing

static void triangle(Canvas& c, float x, float y, float size, Color col) {
    for (float i = 0; i < size; i += 0.5f) { float h = (size - i) * 0.62f; c.rect({x + i, y - h, 0.75f, 2 * h}, col); }
}
void App::drawParts(Canvas& c, Document& d, const std::string& key, bool output, float x, float y, const Box& clip) {
    auto& t = theme();
    auto& n = noteOf(d);
    float width = 0;
    Drawn* v = nullptr;
    for (auto& [k, x2] : n.drawn) if (x2.used == now_ && startsWith(k, key + (output ? "o/" : "m/"))) if (!v || std::fabs(atof(k.c_str() + key.size() + 2) - (clip.right() - 24 - x)) < std::fabs(width - (clip.right() - 24 - x))) { v = &x2; width = (float)atof(k.c_str() + key.size() + 2); }
    if (!v) return;
    auto colour = [&](int k) -> Color {
        if (k & kExact) return {(k >> 16 & 255) / 255.f, (k >> 8 & 255) / 255.f, (k & 255) / 255.f, 1};
        if (k >= kSyntax) return t.syntax[k - kSyntax];
        if (k >= kAnsi + 16) {
            k -= kAnsi;
            if (k < 232) { k -= 16; auto f = [](int x) { return x ? (55 + 40 * x) / 255.f : 0.f; }; return {f(k / 36), f(k / 6 % 6), f(k % 6), 1}; }
            float g = (8 + (k - 232) * 10) / 255.f;
            return {g, g, g, 1};
        }
        if (k >= kAnsi) return t.ansi[k - kAnsi];
        return k == kMuted ? t.muted : k == kFaint ? t.faint : k == kAccent ? t.accent : k == kError ? t.error : k == kPanel ? t.panel : k == kLine ? t.border : t.text;
    };
    auto sm = c.metrics(fontSmall_);
    auto seen = [&](Box b) { Box r{std::max(b.x, clip.x), std::max(b.y, clip.y), 0, 0}; r.w = std::min(b.right(), clip.right()) - r.x; r.h = std::min(b.bottom(), clip.bottom()) - r.y; return r; };
    bool chosen = part_.doc == &d && part_.key == key && part_.output == output && !partText().empty();
    for (auto& p : v->parts) {
        Box b{x + p.box.x, y + p.box.y, p.box.w, p.box.h};
        bool text = p.prose();
        if (text ? b.y - p.up + b.h < clip.y || b.y - p.up > clip.bottom() : b.bottom() < clip.y || b.y > clip.bottom()) continue;
        if (text) {
            if (mouse_.y >= b.y - p.up && mouse_.y < b.y - p.up + b.h && mouse_.x >= b.x && mouse_.x < b.right()) overPart_ = true;
            if (chosen && part_.a < p.at + p.text.size() && part_.b > p.at) {
                float from = edgeOf(p, part_.a, cell_), to = edgeOf(p, part_.b, cell_);
                // The space before the next word belongs to it
                if (part_.b > p.at + p.text.size()) for (size_t k = &p - v->parts.data() + 1; k < v->parts.size(); k++) if (auto& q = v->parts[k]; q.prose()) { if (q.box.y == p.box.y && q.box.x > to && part_.b >= q.at) to = q.box.x; break; }
                c.rect({x + from, b.y - p.up, to - from, b.h}, t.selection);
            }
        }
        if (p.kind == Part::Formula) drawFormula(c, p.formula, b.x, b.y, p.zoom);
        else if (p.kind == Part::Text) c.text(p.font, b.x, b.y, p.text, colour(p.ink));
        else if (p.kind == Part::Grid) c.grid(p.font, b.x, b.y, cell_, p.text, colour(p.ink));
        else if (p.kind == Part::Rect) c.rect(b, colour(p.ink), p.box.w < 4 ? 1.5f : p.box.h < 30 ? 4.f : 8.f);
        else if (p.kind == Part::Rule) c.line(b.x, b.y + 0.5f, b.right(), b.y + 0.5f, colour(p.ink), 1);
        else if (p.kind == Part::Link) {
            bool web = startsWith(p.text, "http://") || startsWith(p.text, "https://");
            if (hot(seen(b), [this, web, link = p.text, dir = d.view ? d.view->base : dirName(d.path)](const Mouse&) {
                if (web) return platform_.openUrl(link);
                std::string file = link.substr(0, link.find('#'));
                if (file.empty()) return;
                if (!sys::isAbsolute(file)) file = dir + "/" + file;
                if (fileExists(file) && !isDir(file)) openFile(file); else toast(link + " was not found");
            })) c.line(b.x, b.bottom() - 3, b.right(), b.bottom() - 3, t.accent, 1);
        } else if (p.kind == Part::More) {
            float w = c.measure(fontSmall_, p.text) + 20;
            Box r{b.x, b.y + 2, w, b.h - 4};
            bool over = hot(seen(r), [this, raw = &d, key](const Mouse&) { if (!notes_.count(raw)) return; auto& n = noteOf(*raw); if (!n.folded.erase(key)) n.expanded.insert(key); });
            c.rect(r, over ? t.selection : t.currentLine, 6);
            c.text(fontSmall_, r.x + 10, r.y + (r.h + sm.ascent - sm.descent) / 2, p.text, t.muted);
        } else if (p.kind == Part::Browse) {
            Box r{b.x, b.y + 2, c.measure(fontSmall_, p.text) + 20, b.h - 4};
            auto menu = hots_.back().menu;  // of the output this is on
            bool over = hot(seen(r), [this, raw = &d, key, i = (int)p.image](const Mouse&) { if (notes_.count(raw)) browseOutput(*raw, key, i); });
            if (output) hots_.back().menu = menu;
            c.rect(r, over ? t.selection : t.currentLine, 6);
            c.text(fontSmall_, r.x + 10, r.y + (r.h + sm.ascent - sm.descent) / 2, p.text, t.muted);
        } else if (p.kind == Part::Video) {
            drawVideo(c, d, key, p.image, b, clip);
        } else if (p.kind == Part::Image) {
            auto it = n.images.find(p.image);
            if (it == n.images.end()) continue;
            auto& v = it->second;
            v.used = now_;
            float pixels = v.w > 0 ? b.w / v.w * c.scale : c.scale;
            if (!v.busy && v.error.empty() && (!v.image || (v.svg && pixels > v.pixels * 1.05f))) {
                v.busy = true;
                PictureRequest q{v.path, v.svg ? v.data : nullptr, pixels, v.svg ? nullptr : v.data};
                if (std::string why; !q.svg && !q.data && remote::is(q.path)) { q.data = std::make_shared<std::string>(); sys::readFile(q.path, *q.data, why); }
                platform_.loadPicture(q, [this, id = p.image, pixels, w = std::weak_ptr<Note>(notes_[&d]), a = alive()](LoadedPicture r) {
                    if (a.expired()) return;
                    auto n = w.lock();
                    auto it = n ? n->images.find(id) : decltype(n->images.begin()){};
                    if (!n || it == n->images.end()) { if (r.image) platform_.dropImage(r.image); return; }
                    auto& v = it->second;
                    if (v.image) platform_.dropImage(v.image);
                    if (v.w != r.w || v.h != r.h) n->sizes++;
                    static_cast<LoadedPicture&>(v) = r;
                    v.busy = false;
                    v.pixels = pixels;
                    touch();
                });
            }
            if (v.image) {
                // Dark lines on nothing would vanish on a dark theme, light ones on a light theme.
                if (!v.opaque && v.pale != t.dark) c.rect(b, v.pale ? Color{0.16f, 0.17f, 0.17f, 1} : Color{1, 1, 1, 1}, 4);
                c.image(v.image, b);
            } else if (!v.error.empty()) c.text(fontSmall_, b.x, b.y + 16, v.error, t.muted);
        }
    }
}
// The picture, and below it a button, a slider and the time.
void App::drawVideo(Canvas& c, Document& d, const std::string& key, size_t id, Box b, const Box& clip) {
    auto& t = theme();
    auto& n = noteOf(d);
    auto it = n.videos.find(id);
    if (it == n.videos.end()) return;
    auto& v = it->second;
    v.used = now_;
    if (!v.player && !v.busy && v.error.empty()) {
        if (std::string why; !v.data && remote::is(v.path)) {  // from the other computer, without holding up the window
            v.busy = true;
            std::thread([this, path = v.path, id, w = std::weak_ptr<Note>(notes_[&d]), a = alive()] {
                auto data = std::make_shared<std::string>();
                std::string why;
                auto info = sys::fileInfo(path);
                if (info && info->size > 200LL << 20) why = "it is larger than 200 MB";
                else sys::readFile(path, *data, why);
                postMain([this, data, why, id, w, a] {
                    if (a.expired()) return;
                    auto n = w.lock();
                    auto it = n ? n->videos.find(id) : decltype(n->videos.begin()){};
                    if (!n || it == n->videos.end()) return;
                    it->second.busy = false;
                    if (why.empty()) it->second.data = data; else { it->second.error = "The video cannot be read: " + why; n->sizes++; }
                    touch();
                });
            }).detach();
        } else {
            v.player = platform_.openVideo({v.path, v.type, v.data, v.loop});
            if (v.player && v.at > 0) v.player->seek(v.at);
        }
    }
    const bool held = drag_ == Drag::Video && slide_.doc == &d && slide_.id == id;
    auto* p = v.player.get();
    if (p) {
        if (const bool on = v.on && !held; on != p->playing()) p->play(on);
        if (p->update()) moving_ = true;
        if (v.on && !held && !p->playing()) v.on = false;  // it came to its end
        if (!p->error.empty()) { v.error = p->error; v.player.reset(); n.sizes++; touch(); return; }
        if (p->ready && (v.w != p->w || v.h != p->h)) { v.w = p->w; v.h = p->h; n.sizes++; touch(); }
    }
    auto seen = [&](Box b) { Box r{std::max(b.x, clip.x), std::max(b.y, clip.y), 0, 0}; r.w = std::min(b.right(), clip.right()) - r.x; r.h = std::min(b.bottom(), clip.bottom()) - r.y; return r; };
    const auto menu = hots_.empty() ? nullptr : hots_.back().menu;  // of the output this is on
    auto press = [this, raw = &d, id](const Mouse&) {
        if (!notes_.count(raw)) return;
        auto& all = noteOf(*raw).videos;
        if (auto it = all.find(id); it != all.end()) it->second.on = !it->second.on;
        touch();
    };
    Box film{b.x, b.y, b.w, b.h - kVideoBar}, bar{b.x, film.bottom(), std::max(b.w, std::min(240.f, clip.right() - 24 - b.x)), kVideoBar};
    if (p && p->image()) c.image(p->image(), film); else c.rect(film, t.panel, 4);
    const bool over = hot(seen(film), press);
    hots_.back().menu = menu;
    if (!v.on && !held && p && p->image()) {
        const float r = std::min({22.f, film.w / 4, film.h / 4}), x = film.x + film.w / 2, y = film.y + film.h / 2;
        c.rect({x - r, y - r, 2 * r, 2 * r}, Color{0, 0, 0, over ? 0.7f : 0.5f}, r);
        triangle(c, x - r * 0.3f, y, r * 0.8f, {1, 1, 1, 1});
    }
    const float mid = bar.y + bar.h / 2;
    Box button{bar.x, mid - 11, 24, 22};
    const bool on = hot(seen(button), press);
    hots_.back().menu = menu;
    if (on) c.rect(button, t.currentLine, 6);
    const Color ink = on ? t.text : t.muted;
    if (v.on) { c.rect({button.x + 8, mid - 5, 3, 10}, ink, 1); c.rect({button.x + 14, mid - 5, 3, 10}, ink, 1); } else triangle(c, button.x + 9, mid, 9, ink);
    const double length = p ? p->length : 0, at = p ? std::min(p->at(), length) : 0;
    auto clock = [](double s) { char r[32]; snprintf(r, sizeof r, "%d:%02d", int(s) / 60, int(s) % 60); return std::string(r); };
    const std::string time = clock(at) + " / " + clock(length);
    auto m = c.metrics(fontSmall_);
    const float wide = c.measure(fontSmall_, clock(length) + " / " + clock(length));
    c.text(fontSmall_, bar.right() - wide, mid + (m.ascent - m.descent) / 2, time, t.muted);
    Box track{bar.x + 34, mid - 1.5f, bar.w - wide - 48, 3};
    const float done = length > 0 ? float(at / length) * track.w : 0;
    c.rect(track, t.border, 1.5f);
    if (done > 1) c.rect({track.x, track.y, done, track.h}, t.accent, 1.5f);
    const bool grip = hot(seen({track.x - 6, mid - 10, track.w + 12, 20}), [this, raw = &d, id, track](const Mouse& m) {
        if (!notes_.count(raw)) return;
        slide_ = {raw, id, track};
        drag_ = Drag::Video;
        slideVideo(m.x);
    });
    hots_.back().menu = menu;
    const float r = grip || held ? 6 : 4;
    c.rect({track.x + done - r, mid - r, 2 * r, 2 * r}, t.accent, r);
}
void App::slideVideo(float x) {
    auto n = notes_.find(slide_.doc);
    if (n == notes_.end()) return;
    auto it = n->second->videos.find(slide_.id);
    if (it == n->second->videos.end() || !it->second.player) return;
    auto& p = *it->second.player;
    p.seek(std::clamp((x - slide_.track.x) / std::max(1.f, slide_.track.w), 0.f, 1.f) * p.length);
    touch();
}
// What was scrolled out of sight waits there, and so does everything while the window is covered.
void App::pauseUnseen() {
    for (auto& [d, n] : notes_) for (auto& [id, v] : n->videos)
        if (v.player && v.player->playing() && (v.used < last_ || now_ - last_ > 1)) v.player->play(false);
}
std::string App::videoState(const Editor& e) const {
    std::string r;
    auto it = notes_.find(e.doc.get());
    if (it == notes_.end()) return r;
    for (auto& [id, v] : it->second->videos) {
        char s[120];
        auto* p = v.player.get();
        if (!p) snprintf(s, sizeof s, "%s", v.error.empty() ? "closed" : "failed");
        else snprintf(s, sizeof s, "%s %.1f of %.1f, %dx%d", !p->image() ? "loading" : p->playing() ? "playing" : "paused", p->at(), p->length, (int)p->w, (int)p->h);
        r += (r.empty() ? "" : " | ") + std::string(s);
    }
    return r;
}
// The pages stay for a day, so that the browser can load them again.
void App::browseOutput(Document& d, const std::string& key, int output) {
    std::string html;
    auto& all = d.notebook->record(key).json["outputs"].a;
    for (size_t i = 0; i < all.size(); i++) if ((output < 0 || output == (int)i) && all[i]["data"].find("text/html")) html += whole(all[i]["data"]["text/html"]) + "\n";
    if (html.empty()) return toast("This cell has no output for the browser");
    const std::string page = browserPage(html, d.name(), d.path.empty() || remote::is(d.path) ? "" : dirName(d.path)), dir = platform_.stateDir() + "/pages";
    sys::here::makeFolders(dir);
    const auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    for (auto& x : sys::here::entries(dir)) {
        auto info = sys::here::fileInfo(dir + "/" + x.name);
        if (endsWith(x.name, ".html") && info && now - info->modified > 86400LL * 1000000000) sys::here::removeFile(dir + "/" + x.name);
    }
    char name[40];
    snprintf(name, sizeof name, "/%016llx.html", (unsigned long long)std::hash<std::string>{}(page));
    if (std::string why; !sys::here::saveFile(dir + name, page, why)) return toast("Could not write the page: " + why, true);
    browsed_ = page;
    if (!platform_.browse(dir + name)) toast("No browser could open the page", true);
}
void App::drawCells(Canvas& c, int pi, double sy) {
    auto& p = panes_[pi];
    auto& t = theme();
    auto& e = *p.current();
    Document& d = *e.doc;
    auto& cells = d.cells();
    auto sm = c.metrics(fontSmall_);
    bool focused = pi == activePane_ && focus_ == Focus::Editor;
    int now = cellIndex(e);
    bool blocked = drag_ != Drag::None;
    for (auto& h : lastHots_) if (h.layer > 0 && h.box.has(mouse_.x, mouse_.y)) blocked = true;
    bool inside = mouseIn_ && !blocked && p.code.has(mouse_.x, mouse_.y);
    float left = p.textX - 14, right = p.cellEnd;
    auto screen = [&](double y) { return p.code.y + (float)(y - sy); };
    auto clipped = [&](Box b) { float a = std::max(b.y, p.code.y), z = std::min(b.bottom(), p.code.bottom()); return Box{b.x, a, b.w, std::max(0.f, z - a)}; };
    auto pick = [this, pi](int i, bool edit) {
        if (pi >= (int)panes_.size() || !panes_[pi].current() || !panes_[pi].current()->doc->notebook) return;
        if (activePane_ != pi) { activePane_ = pi; find_.rev = -1; updateTitle(); }
        focus_ = Focus::Editor;
        selectCell(*panes_[pi].current(), i, edit);
    };
    auto menu = [this, pick, pi](int i, bool output = false) { return [this, pick, i, pi, output] {
        // The menu leaves a selection in this cell alone
        if (activePane_ != pi || focus_ != Focus::Editor || partText().empty() || cellIndex(*editor()) != i) pick(i, false);
        cellMenu(output);
    }; };
    auto grab = [this, pick, pi](int i, std::string key, bool output, const Mouse& m) {
        auto was = part_;
        pick(i, false);
        auto* e = panes_[pi].current();
        if (!e || i >= (int)e->doc->cells().size() || e->doc->cells()[i].key != key) return;
        e->note.reveal = 0;  // it is under the mouse already
        part_ = was;
        partDown(pi, key, output, m);
    };
    overPart_ = false;
    // Buttons that add a cell, between two and at the end
    auto adders = [&](float y, int at, bool always) {
        if (!always && !(inside && std::fabs(mouse_.y - y) < 9 && mouse_.x > left)) return;
        float x = left;
        for (auto& [label, type] : {std::pair<const char*, char>{"+ Code", 'c'}, {"+ Markdown", 'm'}}) {
            float w = c.measure(fontSmall_, label) + 18;
            Box b{x, y - 10, w, 20};
            bool over = hot(clipped(b), [this, pick, at, type = type, pi](const Mouse&) {
                pick(std::max(0, at - 1), false);
                if (auto* e = panes_[pi].current()) { insertCell(*e, at, type); e->note.command = false; afterCommand(true); }
            });
            if (!always || over) c.rect(b, over ? t.selection : t.panel, 6);
            c.text(fontSmall_, x + 9, y + (sm.ascent - sm.descent) / 2, label, over ? t.text : t.muted);
            x += w + 6;
        }
    };
    int hovered = -1;
    for (int i = 0; i < (int)cells.size(); i++) {
        auto& b = e.note.cells[i];
        if (b.bottom < sy - 30) continue;
        if (b.top > sy + p.code.h + 30) break;
        auto& cell = cells[i];
        bool code = cell.type == 'c', chosen = i == now;
        bool over = inside && mouse_.y >= screen(b.top + kGapCells / 2) && mouse_.y < screen(b.bottom + kGapCells / 2);
        if (over) hovered = i;
        float top = screen(b.top + kGapCells), rowsHigh = (float)((e.wrap.top(cell.last + 1) - e.wrap.top(cell.first)) * (double)lineH_ + kPad), textEnd = screen(b.text) + rowsHigh;
        if (b.formatted) {
            Box r{left, top - 4, right - left, screen(b.out) - top + 6};
            if (chosen && focused) c.frame(r, t.border.alpha(0.7f), 8);
            hots_.push_back({clipped(r), layer_, [pick, grab, i, key = cell.key](const Mouse& m) { if (m.clicks > 1) pick(i, true); else grab(i, key, false, m); }, nullptr, false, menu(i)});
            drawParts(c, d, cell.key, false, p.textX, screen(b.text), p.code);
        } else {
            Box r{left, top, right - left, textEnd - top};
            c.rect(r, t.panel, 8);
            c.frame(r, chosen && focused && e.note.command ? t.accent.alpha(0.55f) : t.border.alpha(0.7f), 8);
        }
        if (chosen) c.rect({left - 6, top + 2, 2.5f, std::max(8.f, screen(b.formatted ? b.out : b.out > textEnd ? b.text + rowsHigh : b.out) - top - 4)}, focused ? t.accent : t.border, 1.25f);
        auto& r = d.notebook->record(cell.key);
        if (code) {
            // To the left: how often it ran, or a button that runs it
            double took = -1;
            char state = cellState(d, cell.key, &took);
            float gy = screen(b.text) + lineH_ / 2, gx = left - 14;
            Box g{gx - 32, gy - 12, 34, 24};
            bool on = hot(clipped(g), [this, pick, i, pi, state](const Mouse&) {
                pick(i, false);
                auto* e = panes_[pi].current();
                if (!e) return;
                if (state == 'r') interruptKernel(*e->doc); else runCells(*e->doc, i, i + 1);
            });
            std::string count = state == 'r' || state == 'w' ? "[*]" : r.json["execution_count"].isNumber() ? "[" + r.json["execution_count"].dump() + "]" : "";
            if (state == 'r' && (on || over)) c.rect({gx - 10, gy - 4.5f, 9, 9}, on ? t.accent : t.muted, 1.5f);
            else if (on || (over && state != 'w') || (count.empty() && chosen)) triangle(c, gx - 10, gy, 10, on ? t.accent : t.muted);
            else c.text(fontSmall_, gx - c.measure(fontSmall_, count), gy + (sm.ascent - sm.descent) / 2, count, state == 'r' ? t.accent : state == 'e' ? t.error : t.faint);
            // To the right: how long it took, and everything else
            if (over || chosen) {
                Box dots{right - 32, top + 4, 26, 20};
                bool o2 = hot(clipped(dots), [this, f = menu(i)](const Mouse&) { platform_.after(0, [f, a = alive()] { if (!a.expired()) f(); }); });
                if (o2) c.rect(dots, t.currentLine, 6);
                for (int k = -1; k <= 1; k++) c.rect({dots.x + 12 + k * 5.f, dots.y + 9, 2, 2}, o2 ? t.text : t.muted, 1);
                if (took >= 0) {
                    char s[32];
                    if (took < 60) snprintf(s, sizeof s, took < 10 ? "%.1f s" : "%.0f s", took); else snprintf(s, sizeof s, "%d min %d s", int(took / 60), int(took) % 60);
                    float w = c.measure(fontSmall_, s);
                    if (cell.last == cell.first ? visualColumn(d.line(cell.first), d.line(cell.first).size(), 4) * cell_ < dots.x - w - 16 - p.textX : true)
                        c.text(fontSmall_, dots.x - w - 8, dots.y + 10 + (sm.ascent - sm.descent) / 2, s, t.faint);
                }
            }
        }
        if (code && !r.json["outputs"].a.empty()) {
            Box o{left, screen(b.out) - 4, right - left, (float)(b.bottom - b.out) + 6};
            hots_.push_back({clipped(o), layer_, [grab, i, key = cell.key](const Mouse& m) { grab(i, key, true, m); }, nullptr, false, menu(i, true)});
            drawParts(c, d, cell.key, true, p.textX, screen(b.out), p.code);
        }
        if (!code && !b.formatted && over) {
            std::string label = cell.type == 'm' ? "Markdown" : "Raw";
            float w = c.measure(fontSmall_, label);
            c.text(fontSmall_, right - w - 10, top + 16, label, t.faint);
        }
    }
    (void)hovered;
    overPart_ = overPart_ && inside;
    for (int i = 0; i < (int)cells.size(); i++) if (float y = screen(e.note.cells[i].top + kGapCells / 2); y > p.code.y - 4 && y < p.code.bottom()) adders(y, i, false);
    if (float y = screen(e.note.end + 26); y < p.code.bottom() + 12) adders(y, (int)cells.size(), true);
}

// The row of buttons above the cells. Those that do not fit are in the menu at its end.
void App::drawNoteBar(Canvas& c, int pi) {
    auto& p = panes_[pi];
    auto& t = theme();
    std::string k = kernelState(*p.current()->doc);
    bool busy = k == "busy" || k == "starting";
    auto m = c.metrics(fontSmall_);
    float x = p.textX - 14, h = 24, y = p.code.y - kNoteBar + 3, end = p.cellEnd - 32;
    auto button = [&](Box b, const std::string& cmd) {
        bool over = hot(b, [this, pi, cmd](const Mouse&) {
            if (pi >= (int)panes_.size() || !panes_[pi].current()) return;
            if (activePane_ != pi) { activePane_ = pi; find_.rev = -1; updateTitle(); }
            focus_ = Focus::Editor;
            run(cmd);
        });
        if (over) c.rect(b, t.currentLine, 6);
        return over;
    };
    struct Item { const char* label; const char* cmd; int icon; };  // icon: 1 runs, 2 stops
    std::vector<Item> items = {busy ? Item{"Interrupt", "notebook.cancelExecution", 2} : Item{"Run All", "notebook.execute", 1}, {"Restart", "jupyter.restartkernel", 0}, {"Clear Outputs", "notebook.clearAllCellsOutputs", 0}, {"+ Code", "notebook.cell.insertCodeCellBelow", 0}, {"+ Markdown", "notebook.cell.insertMarkdownCellBelow", 0}};
    for (auto& i : items) {
        float icon = i.icon ? 15 : 0, w = c.measure(fontSmall_, i.label) + 20 + icon;
        if (x + w > end) break;
        bool over = button({x, y, w, h}, i.cmd);
        Color col = i.icon ? t.accent : over ? t.text : t.muted;
        if (i.icon == 1) triangle(c, x + 10, y + h / 2, 9, col); else if (i.icon == 2) c.rect({x + 10, y + h / 2 - 4, 8, 8}, col, 1.5f);
        c.text(fontSmall_, x + 10 + icon, y + (h + m.ascent - m.descent) / 2, i.label, i.icon || over ? t.text : t.muted);
        x += w + 2;
    }
    Box dots{p.cellEnd - 30, y, 30, h};
    bool over = button(dots, "notebook.kernelMenu");
    for (int i = -1; i <= 1; i++) c.rect({dots.x + 14 + i * 5.f, dots.y + 11, 2, 2}, over ? t.text : t.muted, 1);
}

// ---------------------------------------------------------------- commands

void App::selectCell(Editor& e, int i, bool edit) {
    part_ = {};
    auto& cells = e.doc->cells();
    i = std::clamp(i, 0, (int)cells.size() - 1);
    if (i != cellIndex(e) || e.cursors.size() > 1 || e.main().hasSelection()) e.setCursor({cells[i].first, 0});
    e.note.command = !edit;
    e.note.reveal = 1;
    closeSuggest();
    hover_.open = false;
    touch();
}
void App::cellMenu(bool output) {
    auto* e = editor();
    if (!e || !e->doc->notebook) return;
    char type = e->doc->cells()[cellIndex(*e)].type;
    std::vector<std::pair<std::string, std::string>> m, first;
    if (!partText().empty()) first = {{"Copy", "notebook.cellOutput.copySelection"}};
    if (type == 'c') m = {{"Run Cell", "notebook.cell.execute"}, {"Run Cells Above", "notebook.cell.executeCellsAbove"}, {"Run Cell and Below", "notebook.cell.executeCellAndBelow"}, {"", ""}};
    else m = {{"Edit", "notebook.cell.edit"}, {"", ""}};
    m.insert(m.end(), {{"Cut Cell", "notebook.cell.cut"}, {"Copy Cell", "notebook.cell.copy"}, {"Paste Cell Below", "notebook.cell.pasteBelow"}, {"Delete Cell", "notebook.cell.delete"}, {"", ""},
        {"Move Up", "notebook.cell.moveUp"}, {"Move Down", "notebook.cell.moveDown"}, {"Split at Caret", "notebook.cell.split"}, {"Join With Cell Below", "notebook.cell.joinBelow"}, {"", ""}});
    m.push_back(type == 'c' ? std::pair<std::string, std::string>{"Change to Markdown", "notebook.cell.changeToMarkdown"} : std::pair<std::string, std::string>{"Change to Code", "notebook.cell.changeToCode"});
    if (type == 'c' && !e->doc->notebook->record(e->doc->cells()[cellIndex(*e)].key).json["outputs"].a.empty())
    {
        std::vector<std::pair<std::string, std::string>> o = {{"Copy Output", "notebook.cellOutput.copy"}, {"Show or Hide Output", "notebook.cell.toggleOutputs"}, {"Clear Output", "notebook.cell.clearOutputs"}};
        for (auto& x : e->doc->notebook->record(e->doc->cells()[cellIndex(*e)].key).json["outputs"].a) if (x["data"].find("text/html")) { o.insert(o.begin() + 1, {"Open Output in Browser", "notebook.cellOutput.openInBrowser"}); break; }
        if (output) first.insert(first.end(), o.begin(), o.end());
        else { m.push_back({"", ""}); m.insert(m.end(), o.begin(), o.end()); }
    }
    if (!first.empty()) { first.push_back({"", ""}); m.insert(m.begin(), first.begin(), first.end()); }
    std::vector<std::string> labels;
    for (auto& [l, id] : m) labels.push_back(l);
    int i = platform_.menu(labels);
    if (i >= 0 && i < (int)m.size() && !m[i].second.empty()) run(m[i].second);
}
std::string App::outputText(Document& d, const std::string& key) const {
    std::string r;
    for (auto& o : d.notebook->record(key).json["outputs"].a) {
        std::string s = o.find("text") ? whole(o["text"]) : o.find("traceback") ? "" : whole(o["data"]["text/plain"]);
        if (s.empty() && o.find("data")) for (auto* k : {"text/markdown", "text/latex", "text/html"}) if (s.empty() && o["data"].find(k)) s = k == std::string("text/html") ? withoutTags(whole(o["data"][k])) : whole(o["data"][k]);
        for (auto& x : o["traceback"].a) s += x.str() + "\n";
        if (o.find("data") && o["data"].find("text/html") && isStandIn(s)) if (std::string t = withoutTags(whole(o["data"]["text/html"])); !t.empty()) s = t;
        if (!r.empty() && r.back() != '\n') r += '\n';
        r += withoutColours(s);
    }
    return r;
}
struct CellClip { char type; std::string source; Json json; };

void App::registerNotebooks() {
    auto cell = [&](const std::string& id, const std::string& title, std::function<void(Editor&, int)> f) {
        add(id, "Notebook: " + title, [this, f] {
            auto* e = editor();
            if (!e || !e->doc->notebook) return toast("Open a notebook first");
            f(*e, cellIndex(*e));
            e->note.reveal = 1;
            hover_.open = false;
            closeSuggest();
            updateTitle();
        });
    };
    auto type = [](Editor& e, int i) { return e.doc->cells()[i].type; };
    auto count = [](Editor& e) { return (int)e.doc->cells().size(); };
    add("ipynb.newUntitledIpynb", "New Jupyter Notebook", [this] {
        auto d = std::make_shared<Document>();
        d->untitled = "untitled-" + std::to_string(++untitled_) + ".ipynb";
        d->makeNotebook();
        show(d)->note.command = false;
        focus_ = Focus::Editor;
    });
    cell("notebook.cell.execute", "Run Cell", [=, this](Editor& e, int i) { if (type(e, i) == 'c') runCells(*e.doc, i, i + 1); else e.note.command = true; });
    cell("notebook.cell.executeAndSelectBelow", "Run Cell and Select Below", [=, this](Editor& e, int i) {
        bool editing = !e.note.command;
        runCells(*e.doc, i, i + 1);
        if (i + 1 == count(e)) { insertCell(e, i + 1, 'c'); e.note.command = false; }
        else selectCell(e, i + 1, editing && type(e, i + 1) == 'c');
    });
    cell("notebook.cell.executeAndInsertBelow", "Run Cell and Insert Below", [=, this](Editor& e, int i) { runCells(*e.doc, i, i + 1); insertCell(e, i + 1, 'c'); e.note.command = false; });
    cell("notebook.execute", "Run All Cells", [=, this](Editor& e, int) { runCells(*e.doc, 0, count(e)); });
    cell("notebook.cell.executeCellsAbove", "Run Cells Above", [this](Editor& e, int i) { runCells(*e.doc, 0, i); });
    cell("notebook.cell.executeCellAndBelow", "Run Cell and Below", [=, this](Editor& e, int i) { runCells(*e.doc, i, count(e)); });
    cell("notebook.cancelExecution", "Interrupt", [this](Editor& e, int) { interruptKernel(*e.doc); });
    cell("jupyter.restartkernel", "Restart Kernel", [this](Editor& e, int) { stopKernel(e.doc.get()); startKernel(*e.doc); });
    cell("jupyter.restartkernelandrunallcells", "Restart Kernel and Run All Cells", [=, this](Editor& e, int) { stopKernel(e.doc.get()); runCells(*e.doc, 0, count(e)); });
    cell("jupyter.restartkernelandrunuptoselectedcell", "Restart Kernel and Run Up To Selected Cell", [this](Editor& e, int i) { stopKernel(e.doc.get()); runCells(*e.doc, 0, i + 1); });
    cell("jupyter.restartkernelandclearoutputs", "Restart Kernel and Clear All Outputs", [this](Editor& e, int) {
        stopKernel(e.doc.get());
        for (auto& c : e.doc->cells()) if (c.type == 'c') clearOutputs(*e.doc, c.key);
        startKernel(*e.doc);
    });
    cell("notebook.cell.collapseAllCellOutputs", "Hide All Outputs", [this](Editor& e, int) { for (auto& c : e.doc->cells()) if (c.type == 'c') noteOf(*e.doc).folded.insert(c.key); });
    cell("notebook.cell.expandAllCellOutputs", "Show All Outputs", [this](Editor& e, int) { noteOf(*e.doc).folded.clear(); });
    for (int n = 1; n <= 6; n++) cell("notebook.cell.changeToHeading" + std::to_string(n), "Change Cell to Heading " + std::to_string(n), [n](Editor& e, int i) { headCell(e, i, n); });
    cell("notebook.stopKernel", "Shut Down Kernel", [this](Editor& e, int) { stopKernel(e.doc.get()); });
    cell("notebook.clearAllCellsOutputs", "Clear All Outputs", [this](Editor& e, int) { for (auto& c : e.doc->cells()) if (c.type == 'c') clearOutputs(*e.doc, c.key); });
    cell("notebook.cell.clearOutputs", "Clear Cell Output", [this](Editor& e, int i) { clearOutputs(*e.doc, e.doc->cells()[i].key); });
    cell("notebook.cell.toggleOutputs", "Show or Hide Cell Output", [this](Editor& e, int i) { auto& n = noteOf(*e.doc); auto& k = e.doc->cells()[i].key; if (!n.folded.erase(k)) n.folded.insert(k); });
    cell("notebook.cellOutput.openInBrowser", "Open Cell Output in Browser", [this](Editor& e, int i) { browseOutput(*e.doc, e.doc->cells()[i].key, -1); });
    cell("notebook.cellOutput.copy", "Copy Cell Output", [this](Editor& e, int i) { platform_.setClipboard(outputText(*e.doc, e.doc->cells()[i].key)); });
    add("notebook.cellOutput.copySelection", "Notebook: Copy Selected Output", [this] { if (std::string s = partText(); !s.empty()) platform_.setClipboard(s); });
    cell("notebook.cell.insertCodeCellAbove", "Insert Code Cell Above", [](Editor& e, int i) { insertCell(e, i, 'c'); e.note.command = false; });
    cell("notebook.cell.insertCodeCellBelow", "Insert Code Cell Below", [](Editor& e, int i) { insertCell(e, i + 1, 'c'); e.note.command = false; });
    cell("notebook.cell.insertMarkdownCellAbove", "Insert Markdown Cell Above", [](Editor& e, int i) { insertCell(e, i, 'm'); e.note.command = false; });
    cell("notebook.cell.insertMarkdownCellBelow", "Insert Markdown Cell Below", [](Editor& e, int i) { insertCell(e, i + 1, 'm'); e.note.command = false; });
    cell("notebook.cell.delete", "Delete Cell", [](Editor& e, int i) { deleteCell(e, i); e.note.command = true; });
    cell("notebook.cell.moveUp", "Move Cell Up", [](Editor& e, int i) { moveCell(e, i, -1); });
    cell("notebook.cell.moveDown", "Move Cell Down", [](Editor& e, int i) { moveCell(e, i, 1); });
    cell("notebook.cell.changeToCode", "Change Cell to Code", [](Editor& e, int i) { changeCell(e, i, 'c'); });
    cell("notebook.cell.changeToMarkdown", "Change Cell to Markdown", [](Editor& e, int i) { changeCell(e, i, 'm'); });
    cell("notebook.cell.changeToRaw", "Change Cell to Raw", [](Editor& e, int i) { changeCell(e, i, 'r'); });
    cell("notebook.cell.split", "Split Cell", [](Editor& e, int) { splitCell(e); });
    cell("notebook.cell.joinAbove", "Join With Previous Cell", [](Editor& e, int i) { joinCells(e, i - 1); });
    cell("notebook.cell.joinBelow", "Join With Next Cell", [](Editor& e, int i) { joinCells(e, i); });
    cell("notebook.cell.edit", "Edit Cell", [](Editor& e, int) { e.note.command = false; });
    cell("notebook.cell.quitEdit", "Stop Editing Cell", [](Editor& e, int) { e.singleCursor(); e.setCursor(e.main().head); e.note.command = true; });
    cell("notebook.focusPreviousEditor", "Select Previous Cell", [this](Editor& e, int i) { selectCell(e, i - 1, false); });
    cell("notebook.focusNextEditor", "Select Next Cell", [this](Editor& e, int i) { selectCell(e, i + 1, false); });
    cell("notebook.focusTop", "Select First Cell", [this](Editor& e, int) { selectCell(e, 0, false); });
    cell("notebook.focusBottom", "Select Last Cell", [=, this](Editor& e, int) { selectCell(e, count(e) - 1, false); });
    static CellClip clip{0, "", {}};
    auto copy = [this](Editor& e, int i) {
        auto c = e.doc->cells()[i];
        clip = {c.type, cellSource(*e.doc, c), e.doc->notebook->record(c.key).json};
        std::erase_if(clip.json.o, [](auto& m) { return m.first == "id"; });
        platform_.setClipboard(clip.source);
    };
    auto paste = [this](Editor& e, int at) {
        std::string text = platform_.clipboard();
        if (!clip.type || clip.source != text) {  // something from elsewhere
            if (text.empty()) return;
            std::erase(text, Notebook::kMark);
            std::erase(text, '\r');
            insertCell(e, at, 'c', text);
        } else {
            std::string key = e.doc->notebook->newKey();
            e.doc->notebook->record(key).json = clip.json;
            insertCell(e, at, clip.type, clip.source, key);
        }
        e.note.command = true;
    };
    cell("notebook.cell.copy", "Copy Cell", copy);
    cell("notebook.cell.cut", "Cut Cell", [copy](Editor& e, int i) { copy(e, i); deleteCell(e, i); e.note.command = true; });
    cell("notebook.cell.pasteBelow", "Paste Cell Below", [paste](Editor& e, int i) { paste(e, i + 1); });
    cell("notebook.cell.pasteAbove", "Paste Cell Above", [paste](Editor& e, int i) { paste(e, i); });
    cell("notebook.kernelMenu", "Kernel\u2026", [this](Editor& e, int) {
        bool on = kernelState(*e.doc) != "off";
        std::vector<std::pair<std::string, std::string>> m = {{"Run All Cells", "notebook.execute"}, {"Run Cells Above", "notebook.cell.executeCellsAbove"}, {"Run Cell and Below", "notebook.cell.executeCellAndBelow"}, {"", ""}};
        if (on) m.insert(m.end(), {{"Interrupt", "notebook.cancelExecution"}});
        m.insert(m.end(), {{"Restart Kernel", "jupyter.restartkernel"}, {"Restart and Run All", "jupyter.restartkernelandrunallcells"}, {"Restart and Run Up To Here", "jupyter.restartkernelandrunuptoselectedcell"}, {"Restart and Clear All Outputs", "jupyter.restartkernelandclearoutputs"}});
        if (on) m.push_back({"Shut Down Kernel", "notebook.stopKernel"});
        m.insert(m.end(), {{"", ""}, {"Clear All Outputs", "notebook.clearAllCellsOutputs"}, {"Hide All Outputs", "notebook.cell.collapseAllCellOutputs"}, {"Show All Outputs", "notebook.cell.expandAllCellOutputs"}});
        platform_.after(0, [this, m, a = alive()] {
            if (a.expired()) return;
            std::vector<std::string> labels;
            for (auto& x : m) labels.push_back(x.first);
            int i = platform_.menu(labels);
            if (i >= 0 && i < (int)m.size() && !m[i].second.empty()) run(m[i].second);
        });
    });
}
int App::plotsShown(const Editor& e) const {
    auto it = notes_.find(e.doc.get());
    return it == notes_.end() ? 0 : (int)std::count_if(it->second->images.begin(), it->second->images.end(), [](auto& x) { return x.second.image != 0; });
}
Json App::notebookState(const Editor& e) const {
    Document& d = *e.doc;
    Json j = Json::array();
    for (auto& c : d.cells()) {
        auto& r = d.notebook->record(c.key);
        std::string s(1, c.type);
        if (r.json["execution_count"].isNumber()) s += r.json["execution_count"].dump();
        s += " " + cellSource(d, c);
        if (c.type == 'c') for (auto& o : r.json["outputs"].a) {
            std::string t = o["output_type"].str() == "error" ? o["ename"].str() + ": " + o["evalue"].str() : o.find("text") ? whole(o["text"]) : whole(o["data"]["text/plain"]);
            for (auto& [mime, v] : o["data"].o) if (startsWith(mime, "image/")) t += "(" + mime + ")";
            s += " => " + trim(t);
        }
        j.a.push_back(s);
    }
    return j;
}
