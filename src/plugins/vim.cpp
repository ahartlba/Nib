// Vim: modes, motions, operators, text objects, registers, marks and macros. Keys arrive one at a time through nib_keys,
// each after everything the last one led to is done, so what this reads of a file is always how it is now.
// A command makes at most one edit. What needs Nib to do something first continues with a step of its own, see "feed".
#include <algorithm>
#include <cstdlib>
#include <deque>
#include <set>
#include "../core/editor.h"
#include "kit.h"

namespace {
using namespace kit;
using Keys = std::vector<std::string>;
enum Mode { Normal, Insert, Visual, VisualLine };
enum { kEx = 1, kForward, kBackward };  // questions
constexpr int kEnd = 1 << 29;

struct Cmd {
    int count = 0;  // 0: none was given
    char reg = 0;
    std::string op, key, arg;
    int times() const { return std::max(count, 1); }
};
struct Move { Pos from, to; bool lines = false, whole = false; };  // lines: whole lines. whole: the letter at the end belongs to it
struct Register { std::string text; bool lines = false; };

bool blank(const std::string& s) { return s.find_first_not_of(" \t") == std::string::npos; }
int firstLetter(const std::string& s) { size_t i = s.find_first_not_of(" \t"); return i == std::string::npos ? std::max(0, (int)prevGrapheme(s, s.size())) : (int)i; }
std::string indentOf(const std::string& s) { size_t i = s.find_first_not_of(" \t"); return s.substr(0, i); }
Pos after(Pos p, const std::string& t) {
    size_t nl = t.rfind('\n');
    if (nl == std::string::npos) return {p.line, p.col + (int)t.size()};
    return {p.line + (int)std::count(t.begin(), t.end(), '\n'), int(t.size() - nl - 1)};
}
std::string repeated(const std::string& s, int n) { std::string r; for (int i = 0; i < n && r.size() < (16u << 20); i++) r += s; return r; }
bool isKey(const std::string& k) { return k.size() > 2 && k[0] == '<' && k.back() == '>'; }

// Vim's way to write a pattern, in that of Nib.
std::string pattern(const std::string& s, bool& exact) {
    std::string r;
    bool very = false;
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        if (c == '\\' && i + 1 < s.size()) {
            char n = s[++i];
            if (n == 'v') very = true;
            else if (n == 'c') exact = false;
            else if (n == 'C') exact = true;
            else if (n == '<' || n == '>') r += "\\b";
            else if (!very && n == '=') r += '?';
            else if (!very && strchr("(){}|+?", n)) r += n;
            else if (n == '/') r += '/';
            else { r += '\\'; r += n; }
        } else if (very && (c == '<' || c == '>')) r += "\\b";
        else if (!very && strchr("(){}|+?", c)) { r += '\\'; r += c; }
        else r += c;
    }
    return r;
}

struct Vim {
    Mode mode = Normal;
    bool on = false, ctrl = true, clip = true, light = true, mac = true;
    NibDoc doc = 0;
    Pos cur;             // the letter the caret is on
    Pos vA, vH;          // where the selection began and the letter it reaches
    Range shown;         // what was selected last
    Range lastVisual;
    Mode lastVisualMode = Visual;
    std::map<int, std::string> cache;
    Keys seq;            // of a command that is not complete
    std::deque<std::string> feed;  // steps still to come: keys of a macro, and those beginning with \3 are this plugin's own
    int steps = 0;
    std::map<char, Register> regs;
    std::map<char, Keys> macros;
    char recording = 0, lastMacro = 0;
    std::map<NibDoc, std::map<char, Pos>> marks;
    struct { char how = 0; std::string what; } found;  // the last f, F, t or T
    std::string search, lastEx;
    bool searchForward = true;
    std::set<NibDoc> lit;
    int want = 0;        // the column that j and k keep to
    Pos wantAt{-1, 0};
    std::map<NibDoc, std::pair<int, int>> views;
    // The last change, for "."
    struct { Cmd cmd; std::string text; bool visual = false, lines = false; int down = 0, along = 0; bool any = false; } last;
    bool replaying = false;
    // Where typing began
    struct { Pos at; std::string tail; int lines = 0, count = 1; } typing;
    std::optional<Cmd> asked;  // what waits for a pattern

    // ------------------------------------------------------------ text

    const std::string& line(int l) { auto i = cache.find(l); if (i == cache.end()) i = cache.emplace(l, textOf(doc, l)).first; return i->second; }
    int lines() { return nib_lines(doc); }
    int size(int l) { return (int)line(l).size(); }
    int lastOf(int l) { auto& s = line(l); return s.empty() ? 0 : (int)prevGrapheme(s, s.size()); }
    Pos onLetter(Pos p) { p.line = std::clamp(p.line, 0, lines() - 1); p.col = std::clamp(p.col, 0, lastOf(p.line)); auto& s = line(p.line); while (p.col && ((unsigned char)s[p.col] & 0xC0) == 0x80) p.col--; return p; }
    Pos behind(Pos p) { return p.col < size(p.line) ? Pos{p.line, (int)nextGrapheme(line(p.line), p.col)} : p; }
    std::string between(Pos a, Pos b) {
        if (a.line == b.line) return line(a.line).substr(a.col, b.col - a.col);
        std::string r = line(a.line).substr(a.col);
        if (b.line - a.line > 1) r += "\n" + textOf(doc, a.line + 1, b.line - a.line - 1);
        return r + "\n" + line(b.line).substr(0, b.col);
    }

    // ------------------------------------------------------------ doing

    void select(Pos a, Pos b) { shown = {a, b}; nib_select(doc, {{a.line, a.col}, {b.line, b.col}}); }
    void change(Pos a, Pos b, const std::string& t) { NibEdit e{{{a.line, a.col}, {b.line, b.col}}, {0, (uint32_t)t.size()}}; nib_edit(doc, nib_revision(doc), &e, 1, t.data(), (uint32_t)t.size()); }
    void put(Pos p, bool keep = false) {  // the caret, on a letter that is there
        p = onLetter(p);
        select(p, p);
        cur = p;
        if (!keep) want = visualColumn(line(p.line), p.col, 4);
        wantAt = p;
    }
    void putRaw(Pos p) { select(p, p); cur = p; wantAt = {-1, 0}; }
    // One edit, and the caret where it began, but not behind the line.
    void changeTo(Pos a, Pos b, const std::string& t, Pos caret) {
        std::string l = t.find('\n') == std::string::npos ? line(a.line).substr(0, a.col) + t + line(b.line).substr(b.col) : "";
        change(a, b, t);
        if (!l.empty() && caret.line == a.line) caret.col = std::min(caret.col, (int)prevGrapheme(l, l.size()));
        putRaw(caret);
    }
    void showSelection() {
        if (mode == VisualLine) { if (vH.line < vA.line) select({vA.line, size(vA.line)}, {vH.line, 0}); else select({vA.line, 0}, {vH.line, size(vH.line)}); }
        else if (vH < vA) select(behind(vA), vH); else select(vA, behind(vH));
        cur = vH;
    }
    void keys() {
        if (!on) { nib_keys(0, "", 0); nib_caret(NIB_CARET_SETTING); status(""); return; }
        std::string k = "escape";
        if (mode != Insert) k += " enter backspace delete tab shift+tab up down left right";
        if (ctrl) {
            k += mode == Insert ? " ctrl+[ ctrl+w ctrl+u" : " ctrl+[ ctrl+w ctrl+u ctrl+d ctrl+f ctrl+b ctrl+e ctrl+y ctrl+r ctrl+o ctrl+i ctrl+a ctrl+x";
            if (mac) k += " ctrl+c";
        }
        nib_keys(mode != Insert, k.data(), (uint32_t)k.size());
        nib_caret(mode == Insert ? NIB_CARET_LINE : NIB_CARET_BLOCK);
        say();
    }
    void say() {
        if (!on) return;
        static const char* const names[] = {"NORMAL", "INSERT", "VISUAL", "V-LINE"};
        std::string s = names[mode];
        if (recording) s += std::string("  @") + recording;
        if (!seq.empty()) { s += "  "; for (auto& k : seq) s += k; }
        status(s);
    }
    void to(Mode m) { if (mode == m) return; if (mode == Visual || mode == VisualLine) { lastVisual = {vA, vH}; lastVisualMode = mode; } mode = m; keys(); }
    void fail() { feed.clear(); seq.clear(); }
    void next(const std::string& step) { feed.push_front("\3" + step); }

    // Replaces a to b, and typing goes on between these two texts.
    void type(Pos a, Pos b, const std::string& before, const std::string& behind_ = "", int count = 1) {
        Pos at = after(a, before);
        std::string tail = behind_.empty() ? line(b.line).substr(b.col) : "";
        int all = lines() - (b.line - a.line) + int(std::count(before.begin(), before.end(), '\n') + std::count(behind_.begin(), behind_.end(), '\n'));
        if (replaying) {
            std::string t = before + repeated(last.text, count) + behind_;
            Pos end = after(a, before + repeated(last.text, count));
            std::string l = (end.line == a.line ? line(a.line).substr(0, a.col) : "") + before + repeated(last.text, count);
            l = l.substr(l.rfind('\n') + 1);
            if (a != b || !t.empty()) change(a, b, t);
            if (end.col) end.col = (int)prevGrapheme(l, std::min<size_t>(end.col, l.size()));
            putRaw(end);
            return to(Normal);
        }
        nib_join(doc, 1);
        if (a != b || !before.empty() || !behind_.empty()) change(a, b, before + behind_);
        select(at, at);
        typing = {at, tail, all, count};
        to(Insert);
    }
    // What was typed since then, if the caret did not wander off.
    std::string typed(Pos head) {
        if (head < typing.at || lines() - typing.lines < head.line - typing.at.line) return "";
        if (lines() == typing.lines && (head.line != typing.at.line || !endsWith(line(head.line).substr(head.col), typing.tail))) return "";
        std::string s = between(typing.at, head);
        return s.size() < 1 << 20 ? s : "";
    }
    void leaveInsert(Pos head) {
        std::string t = typed(head);
        command("leaveSnippet");
        command("closeParameterHints");
        last.text = t;
        if (recording && !t.empty()) macros[recording].push_back("\1" + t);
        marks[doc]['^'] = head;
        Pos end = head;
        std::string l = line(head.line);
        if (std::string more = repeated(t, typing.count - 1); !more.empty()) {
            change(head, head, more);
            end = after(head, more);
            l = l.substr(0, head.col) + more;
            l = l.substr(l.rfind('\n') + 1);
        }
        nib_join(doc, 0);
        if (end.col) end.col = (int)prevGrapheme(l, std::min<size_t>(end.col, l.size()));
        putRaw(end);
        to(Normal);
    }

    // ------------------------------------------------------------ registers

    void keep(char reg, const std::string& text, bool whole, bool yank) {
        if (reg == '_') return;
        Register r{text, whole};
        if (reg == '+' || reg == '*' || (clip && yank && !reg)) nib_copy(text.data(), (uint32_t)text.size());
        if (reg >= 'A' && reg <= 'Z') {
            auto& old = regs[(char)(reg + 32)];
            if (whole && !old.lines && !old.text.empty()) old.text += "\n";
            old.text += text; old.lines |= whole;
            r = old;
        } else if (reg) regs[reg] = r;
        else if (yank) regs['0'] = r;
        else if (whole || text.find('\n') != std::string::npos) { for (char c = '9'; c > '1'; c--) if (auto i = regs.find((char)(c - 1)); i != regs.end()) regs[c] = i->second; regs['1'] = r; }
        else regs['-'] = r;
        regs['"'] = r;
    }

    // ------------------------------------------------------------ searching

    std::unique_ptr<Finder> finder(const std::string& p) {
        bool exact = std::any_of(p.begin(), p.end(), [](unsigned char c) { return isupper(c); });
        std::string q = pattern(p, exact);
        auto f = std::make_unique<Finder>(q, FindOptions{exact, false, true});
        if (!f->valid()) { toast(f->error.empty() ? "There is no pattern" : "The pattern is not valid: " + f->error, true); return nullptr; }
        return f;
    }
    bool seek(bool forward, int n, Pos from, Pos& to) {
        auto f = search.empty() ? nullptr : finder(search);
        if (!f) return false;
        const int all = lines();
        size_t b, e;
        for (to = from; n > 0; n--) {
            bool hit = false;
            for (int k = 0; k <= all && !hit; k++) {
                const int l = ((to.line + (forward ? k : -k)) % all + all) % all;
                auto& s = line(l);
                if (forward) {
                    if (f->next(s, 0, b, e)) for (size_t at = 0; f->next(s, at, b, e); at = e) if (k || (int)b > to.col) { to = {l, (int)b}; hit = true; break; }
                } else {
                    int best = -1;
                    for (size_t at = 0; f->next(s, at, b, e); at = e) if (k || (int)b < to.col) best = (int)b;
                    if (best >= 0) { to = {l, best}; hit = true; }
                }
                if (cache.size() > 20000) cache.clear();
            }
            if (!hit) { toast("Not found: " + search); return false; }
        }
        return true;
    }
    void highlight(bool show) {
        if (!show || !light) { for (auto d : lit) nib_marks(d, nib_revision(d), 0, 0, kEnd, nullptr, 0, "", 0); lit.clear(); return; }
        bool exact = std::any_of(search.begin(), search.end(), [](unsigned char c) { return isupper(c); });
        Finder f(pattern(search, exact), {exact, false, true});
        std::vector<NibMark> v;
        size_t b, e;
        for (int l = 0; l < lines() && v.size() < 5000 && f.valid(); l++) { auto s = textOf(doc, l); for (size_t at = 0; f.next(s, at, b, e); at = e) v.push_back({{{l, (int)b}, {l, (int)e}}, NIB_MARK_BACK, NIB_WARNING, {}}); }
        nib_marks(doc, nib_revision(doc), 0, 0, kEnd, v.data(), (uint32_t)v.size(), "", 0);
        lit.insert(doc);
    }

    // ------------------------------------------------------------ motions

    int kindAt(int l, int col, bool big) { unsigned char c = line(l)[col]; return c == ' ' || c == '\t' ? 0 : big || isWordByte(c) ? 1 : 2; }
    bool step(Pos& p) {  // to the next letter, or an empty line
        int n = (int)(p.col < size(p.line) ? nextGrapheme(line(p.line), p.col) : p.col);
        if (n < size(p.line)) { p.col = n; return true; }
        if (p.line + 1 >= lines()) return false;
        p = {p.line + 1, 0};
        return true;
    }
    bool back(Pos& p) {
        if (p.col > 0) { p.col = (int)prevGrapheme(line(p.line), p.col); return true; }
        if (!p.line) return false;
        p.line--; p.col = lastOf(p.line);
        return true;
    }
    int kind(Pos p, bool big) { return p.col < size(p.line) ? kindAt(p.line, p.col, big) : -1; }  // -1: an empty line
    Pos nextWord(Pos p, bool big) {
        int k = kind(p, big), l = p.line;
        Pos was = p;
        while (step(p)) {
            if (p.line != l) { l = p.line; k = 0; }
            int now = kind(p, big);
            if (now == -1) return p;
            if (now != 0 && now != k) return p;
            if (now == 0) k = 0;
            was = p;
        }
        return {was.line, size(was.line)};
    }
    Pos wordEnd(Pos p, bool big, bool stay = false) {
        if (!stay && !step(p)) return p;
        while (kind(p, big) <= 0) if (!step(p)) return p;
        int k = kind(p, big);
        for (Pos q = p; step(q) && q.line == p.line && kind(q, big) == k;) p = q;
        return p;
    }
    Pos wordBack(Pos p, bool big) {
        if (!back(p)) return p;
        while (kind(p, big) == 0) if (!back(p)) return p;
        int k = kind(p, big);
        for (Pos q = p; k > 0 && back(q) && q.line == p.line && kind(q, big) == k;) p = q;
        return p;
    }
    Pos endBack(Pos p, bool big) {
        int k = kind(p, big), l = p.line;
        while (back(p)) { int now = kind(p, big); if (now == -1 || (now > 0 && (now != k || p.line != l))) return p; if (now == 0) k = 0; }
        return p;
    }
    bool toLetter(char how, const std::string& what, int n, Pos p, Pos& to, bool again) {
        auto& s = line(p.line);
        size_t at = p.col;
        const bool forward = how == 'f' || how == 't';
        if (again && how == 't') at = nextGrapheme(s, at);
        if (again && how == 'T' && at) at = prevGrapheme(s, at);
        for (; n > 0; n--) {
            if (forward) at = at < s.size() ? s.find(what, nextGrapheme(s, at)) : std::string::npos;
            else at = at ? s.rfind(what, at - 1) : std::string::npos;
            if (at == std::string::npos) return false;
        }
        if (how == 't') at = prevGrapheme(s, at);
        if (how == 'T') at = nextGrapheme(s, at);
        to = {p.line, (int)at};
        return true;
    }
    // What in a line is text or a comment, where brackets do not count
    std::map<int, std::vector<std::pair<int, int>>> quoted;
    bool inText(Pos p) {
        auto i = quoted.find(p.line);
        if (i == quoted.end()) {
            std::vector<NibToken> t(nib_tokens(doc, p.line, 1, nullptr, 0));
            nib_tokens(doc, p.line, 1, t.data(), (uint32_t)t.size());
            std::vector<std::pair<int, int>> v;
            for (auto& x : t) if (x.kind == NIB_TOK_STRING || x.kind == NIB_TOK_COMMENT) v.push_back({x.byte, x.byte + x.size});
            i = quoted.emplace(p.line, std::move(v)).first;
        }
        for (auto& [a, b] : i->second) if (p.col >= a && p.col < b) return true;
        return false;
    }
    // From p on, for the bracket that closes (or opens) the one around it. depth 1: p is inside.
    bool bracket(Pos p, char open, char close, bool forward, int depth, Pos& out) {
        const bool text = inText(p);
        do {
            if (p.col >= size(p.line)) continue;
            char c = line(p.line)[p.col];
            if ((c != open && c != close) || inText(p) != text) continue;
            depth += (c == open) == forward ? 1 : -1;
            if (!depth) { out = p; return true; }
        } while (forward ? step(p) : back(p));
        return false;
    }
    bool paragraph(int n, bool forward, Pos p, Pos& to) {
        int l = p.line, all = lines();
        for (; n > 0; n--) {
            while (l >= 0 && l < all && line(l).empty()) l += forward ? 1 : -1;
            while (l >= 0 && l < all && !line(l).empty()) l += forward ? 1 : -1;
        }
        to = l < 0 ? Pos{0, 0} : l >= all ? Pos{all - 1, size(all - 1)} : Pos{l, 0};
        return to != p;
    }
    int column(Pos p) { if (wantAt != p) { want = visualColumn(line(p.line), p.col, 4); wantAt = p; } return want; }

    enum How { No, Yes, Failed };
    // Where a motion leads. No: it is none.
    How motion(const Cmd& c, Pos p, Move& m) {
        const std::string& k = c.key;
        const int n = c.times();
        const bool op = !c.op.empty();
        m.from = m.to = p;
        auto down = [&](int by) { int l = std::clamp(p.line + by, 0, lines() - 1), col = column(p); m.lines = true; m.to = onLetter({l, (int)byteFromVisual(line(l), std::min(col, 1 << 20), 4)}); return l == p.line && by ? Failed : Yes; };
        auto lineStart = [&](int l) { m.lines = true; l = std::clamp(l, 0, lines() - 1); m.to = {l, firstLetter(line(l))}; return Yes; };
        if (k == "h" || k == "<left>" || k == "<backspace>") { for (int i = 0; i < n && m.to.col; i++) m.to.col = (int)prevGrapheme(line(p.line), m.to.col); return m.to == p ? Failed : Yes; }
        if (k == "l" || k == "<right>" || k == " ") {
            for (int i = 0; i < n && m.to.col < (op ? size(p.line) : lastOf(p.line)); i++) m.to.col = (int)nextGrapheme(line(p.line), m.to.col);
            return m.to == p ? Failed : Yes;
        }
        if (k == "j" || k == "<down>") return down(n);
        if (k == "k" || k == "<up>") return down(-n);
        if (k == "<enter>" || k == "+") return p.line + n < lines() ? lineStart(p.line + n) : Failed;
        if (k == "-") return p.line >= n ? lineStart(p.line - n) : Failed;
        if (k == "_") return lineStart(p.line + n - 1);
        if (k == "0") { m.to.col = 0; return Yes; }
        if (k == "^") { m.to.col = firstLetter(line(p.line)); return Yes; }
        if (k == "$") { m.to.line = std::min(p.line + n - 1, lines() - 1); m.to.col = op ? size(m.to.line) : lastOf(m.to.line); return Yes; }
        if (k == "g_") { auto& s = line(p.line); size_t e = s.find_last_not_of(" \t"); m.to.col = e == std::string::npos ? 0 : (int)prevGrapheme(s, e + 1); m.whole = true; return Yes; }
        if (k == "|") { m.to = onLetter({p.line, (int)byteFromVisual(line(p.line), n - 1, 4)}); return Yes; }
        if (k == "gg") return lineStart(c.count ? c.count - 1 : 0);
        if (k == "G") return lineStart(c.count ? c.count - 1 : lines() - 1);
        if (k == "H" || k == "L" || k == "M") {
            auto [a, z] = views[doc];
            z = std::max(a, std::min(z, lines()) - 1);
            return lineStart(k == "H" ? std::min(a + n - 1, z) : k == "L" ? std::max(z - n + 1, a) : (a + z) / 2);
        }
        if (k == "w" || k == "W") {
            // cw changes the word alone and leaves the space after it
            if (c.op == "c" && kind(p, k == "W") > 0) { m.to = wordEnd(p, k == "W", true); for (int i = 1; i < n; i++) m.to = wordEnd(m.to, k == "W"); m.whole = true; return Yes; }
            for (int i = 0; i < n; i++) m.to = nextWord(m.to, k == "W");
            if (op) while (m.to.line > p.line && blank(line(m.to.line).substr(0, m.to.col))) m.to = {m.to.line - 1, size(m.to.line - 1)};
            return m.to == p ? Failed : Yes;
        }
        if (k == "b" || k == "B") { for (int i = 0; i < n; i++) m.to = wordBack(m.to, k == "B"); return m.to == p ? Failed : Yes; }
        if (k == "e" || k == "E") { for (int i = 0; i < n; i++) m.to = wordEnd(m.to, k == "E"); m.whole = true; return Yes; }
        if (k == "ge" || k == "gE") { for (int i = 0; i < n; i++) m.to = endBack(m.to, k == "gE"); m.whole = true; return Yes; }
        if (k == "{" || k == "}") return paragraph(n, k == "}", p, m.to) ? Yes : Failed;
        if (k == "f" || k == "F" || k == "t" || k == "T") { found = {k[0], c.arg}; m.whole = k == "f" || k == "t"; return toLetter(k[0], c.arg, n, p, m.to, false) ? Yes : Failed; }
        if (k == ";" || k == ",") {
            if (!found.how) return Failed;
            char how = k == ";" ? found.how : (char)(isupper((unsigned char)found.how) ? tolower((unsigned char)found.how) : toupper((unsigned char)found.how));
            m.whole = how == 'f' || how == 't';
            return toLetter(how, found.what, n, p, m.to, true) ? Yes : Failed;
        }
        if (k == "%") {
            if (c.count) return lineStart(std::min(c.count, 100) * lines() / 100 - (c.count * lines() % 100 == 0));
            auto& s = line(p.line);
            for (int i = p.col; i < (int)s.size(); i++) {
                const char* all = "()[]{}";
                const char* at = strchr(all, s[i]);
                if (!s[i] || !at) continue;
                bool open = (at - all) % 2 == 0;
                m.whole = true;
                return bracket({p.line, i}, open ? *at : at[-1], open ? at[1] : *at, open, 0, m.to) ? Yes : Failed;
            }
            return Failed;
        }
        if (k == "/" || k == "?") { search = c.arg; searchForward = k == "/"; if (!seek(searchForward, n, p, m.to)) return Failed; highlight(true); return Yes; }
        if (k == "n" || k == "N") { if (!seek(searchForward == (k == "n"), n, p, m.to)) return Failed; if (!lit.count(doc)) highlight(true); return Yes; }
        if (k == "*" || k == "#") {
            auto& s = line(p.line);
            int a = p.col;
            while (a < (int)s.size() && !isWordByte(s[a])) a++;
            if (a >= (int)s.size()) return Failed;
            int b = a;
            while (a > 0 && isWordByte(s[a - 1])) a--;
            while (b < (int)s.size() && isWordByte(s[b])) b++;
            search = "\\<" + s.substr(a, b - a) + "\\>";
            searchForward = k == "*";
            if (!seek(searchForward, n, {p.line, a}, m.to)) return Failed;
            highlight(true);
            return Yes;
        }
        if (k == "'" || k == "`") {
            char w = c.arg == "'" ? '`' : c.arg[0];
            auto& all = marks[doc];
            if (w == '<' || w == '>') all[w] = w == '<' ? std::min(lastVisual.start, lastVisual.end) : std::max(lastVisual.start, lastVisual.end);
            auto i = all.find(w);
            if (i == all.end()) { toast("There is no mark " + c.arg); return Failed; }
            if (k == "'") return lineStart(i->second.line);
            m.to = onLetter(i->second);
            return Yes;
        }
        if (k == "<ctrl+d>" || k == "<ctrl+u>") { auto [a, z] = views[doc]; int half = std::max(1, (z - a) / 2); return down(k == "<ctrl+d>" ? half : -half); }
        if (k == "<ctrl+f>" || k == "<ctrl+b>") { auto [a, z] = views[doc]; int page = std::max(1, z - a - 2) * n; return down(k == "<ctrl+f>" ? page : -page); }
        return No;
    }
    // iw, a", i{ and the like
    How object(const Cmd& c, Pos p, Move& m) {
        const bool all = c.key == "a";
        const char w = c.arg[0];
        int n = c.times();
        if (w == 'w' || w == 'W') {
            auto& s = line(p.line);
            if (s.empty()) return Failed;
            int a = p.col, b = p.col, k = kindAt(p.line, a, w == 'W');
            while (a > 0 && kindAt(p.line, (int)prevGrapheme(s, a), w == 'W') == k) a = (int)prevGrapheme(s, a);
            auto run = [&] { if (b >= (int)s.size()) return; int k = kindAt(p.line, b, w == 'W'); while (b < (int)s.size() && kindAt(p.line, b, w == 'W') == k) b = (int)nextGrapheme(s, b); };
            for (run(); n > 1; n--) run();
            if (all) {
                int before = b;
                run();
                if (k != 0 && (before == b || kindAt(p.line, before, w == 'W') != 0)) { b = before; while (a > 0 && kindAt(p.line, a - 1, w == 'W') == 0) a--; }
            }
            m.from = {p.line, a}; m.to = {p.line, b};
            return Yes;
        }
        if (w == 'p') {
            int a = p.line, b = p.line;
            bool empty = blank(line(a));
            while (a > 0 && blank(line(a - 1)) == empty) a--;
            while (b + 1 < lines() && blank(line(b + 1)) == empty) b++;
            if (all) { int was = b; while (b + 1 < lines() && blank(line(b + 1)) != empty) b++; if (was == b) while (a > 0 && blank(line(a - 1)) != empty) a--; }
            m = {{a, 0}, {b, 0}, true, false};
            return Yes;
        }
        if (w == '"' || w == '\'' || w == '`') {
            auto& s = line(p.line);
            int open = -1;
            for (int i = 0; i < (int)s.size(); i++) {
                if (s[i] == '\\') { i++; continue; }
                if (s[i] != w) continue;
                if (open < 0) { open = i; continue; }
                if (i >= p.col) {
                    int a = open + !all, b = i + all;
                    if (all) { int e = b; while (e < (int)s.size() && (s[e] == ' ' || s[e] == '\t')) e++; if (e > b) b = e; else while (a > 0 && (s[a - 1] == ' ' || s[a - 1] == '\t')) a--; }
                    m.from = {p.line, a}; m.to = {p.line, b};
                    return Yes;
                }
                open = -1;
            }
            return Failed;
        }
        if (w == 't') {
            std::string s = textOf(doc, 0, lines());
            if (s.size() > 8 << 20) return Failed;
            size_t at = p.col;
            for (int l = 0; l < p.line; l++) at = l ? s.find('\n', at) + 1 : 0;
            at = 0;
            for (int l = 0; l < p.line; l++) at = s.find('\n', at) + 1;
            at += p.col;
            struct Tag { std::string name; size_t from, to; };
            std::vector<Tag> open;
            for (size_t i = 0; (i = s.find('<', i)) != std::string::npos;) {
                size_t e = s.find('>', i);
                if (e == std::string::npos) break;
                bool close = s[i + 1] == '/';
                size_t a = i + 1 + close, z = a;
                while (z < e && (isWordByte(s[z]) || strchr("-:.", s[z]))) z++;
                if (z == a || s[e - 1] == '/') { i++; continue; }
                std::string name = s.substr(a, z - a);
                if (!close) open.push_back({name, i, e + 1});
                else {
                    while (!open.empty() && open.back().name != name) open.pop_back();
                    if (!open.empty()) {
                        Tag t = open.back();
                        open.pop_back();
                        if (t.from <= at && at <= e && --n <= 0) {
                            size_t from = all ? t.from : t.to, to = all ? e + 1 : i;
                            m.from = after({0, 0}, s.substr(0, from)); m.to = after({0, 0}, s.substr(0, to));
                            return Yes;
                        }
                    }
                }
                i = e + 1;
            }
            return Failed;
        }
        char open = 0, close = 0;
        if (w == '(' || w == ')' || w == 'b') { open = '('; close = ')'; }
        if (w == '{' || w == '}' || w == 'B') { open = '{'; close = '}'; }
        if (w == '[' || w == ']') { open = '['; close = ']'; }
        if (w == '<' || w == '>') { open = '<'; close = '>'; }
        if (!open) return Failed;
        Pos a = p, b;
        char here = p.col < size(p.line) ? line(p.line)[p.col] : 0;
        for (int i = 0; i < n; i++) {
            Pos from = a;
            if (i || here == close) { if (!back(from)) return Failed; } else if (here == open) { continue; }
            if (!bracket(from, open, close, false, 1, a)) return Failed;
        }
        if (!bracket(a, open, close, true, 0, b)) return Failed;
        if (all) { m.from = a; m.to = behind(b); return Yes; }
        m.from = behind(a); m.to = b;
        if (m.from.col == size(m.from.line) && m.from.line < m.to.line) {  // brackets on lines of their own: the lines between them
            if (blank(line(b.line).substr(0, b.col))) { if (b.line - a.line < 2) { m.to = m.from; return Yes; } m = {{a.line + 1, 0}, {b.line - 1, 0}, true, false}; }
        }
        return Yes;
    }

    // ------------------------------------------------------------ operators

    // b is not included, except as a line
    void apply(const std::string& op, Pos a, Pos b, bool whole, char reg, int times, Pos back) {
        std::string text = whole ? textOf(doc, a.line, b.line - a.line + 1) + "\n" : between(a, b);
        marks[doc]['['] = a; marks[doc][']'] = b;
        const bool yank = op == "y";
        if (yank || op == "d" || op == "c") keep(reg, text, whole, yank);
        if (yank) { if (b.line - a.line > 1) toast(plural(b.line - a.line + 1, "line") + " copied"); return put(back); }
        if (op == "d") {
            if (!whole) return changeTo(a, b, "", a);
            const int all = lines();
            if (b.line + 1 < all) { int col = firstLetter(line(b.line + 1)); change({a.line, 0}, {b.line + 1, 0}, ""); return putRaw({a.line, col}); }
            if (a.line) { int col = firstLetter(line(a.line - 1)); change({a.line - 1, size(a.line - 1)}, {b.line, size(b.line)}, ""); return putRaw({a.line - 1, col}); }
            change({0, 0}, {b.line, size(b.line)}, "");
            return putRaw({0, 0});
        }
        if (op == "c") {
            if (!whole) return type(a, b, "");
            int col = blank(line(a.line)) ? 0 : (int)indentOf(line(a.line)).size();
            return type({a.line, col}, {b.line, size(b.line)}, "");
        }
        if (op == "gu" || op == "gU" || op == "g~") {
            if (whole) { a.col = 0; b.col = size(b.line); text = between(a, b); }
            for (auto& c : text) { bool up = c >= 'A' && c <= 'Z', low = c >= 'a' && c <= 'z'; if (up && op != "gU") c += 32; else if (low && op != "gu") c -= 32; }
            change(a, b, text);
            return putRaw(back);
        }
        if (op == ">" || op == "<" || op == "gc") {
            select({a.line, 0}, {b.line, whole || b.col ? size(b.line) : 0});
            for (int i = 0; i < (op == "gc" ? 1 : times); i++) command(op == ">" ? "editor.action.indentLines" : op == "<" ? "editor.action.outdentLines" : "editor.action.commentLine");
            next("first " + std::to_string(a.line));
        }
    }
    void remember(const Cmd& c, bool visual = false) {
        if (replaying) return;
        last.cmd = c; last.any = true; last.visual = visual; last.text.clear();
        if (visual) { Pos a = std::min(vA, vH), b = std::max(vA, vH); last.lines = mode == VisualLine; last.down = b.line - a.line; last.along = last.down ? b.col : (int)graphemes(a, b); }
    }
    size_t graphemes(Pos a, Pos b) { size_t n = 0; for (size_t i = a.col; (int)i < b.col; i = nextGrapheme(line(a.line), i)) n++; return n; }

    void paste(const Cmd& c, bool behindIt) {
        if (c.reg == '+' || c.reg == '*') {
            if (behindIt) { Pos p = behind(cur); select(p, p); }
            command("editor.action.clipboardPasteAction");
            return next("fix");
        }
        auto i = regs.find(c.reg ? (char)tolower((unsigned char)c.reg) : '"');
        if (i == regs.end() || i->second.text.empty()) return fail();
        std::string t = repeated(i->second.text, c.times());
        if (i->second.lines) {
            int l = cur.line + behindIt, col = firstLetter(t.substr(0, t.find('\n')));
            if (behindIt) { t.pop_back(); change({cur.line, size(cur.line)}, {cur.line, size(cur.line)}, "\n" + t); } else change({l, 0}, {l, 0}, t);
            return putRaw({l, col});
        }
        Pos at = behindIt ? behind(cur) : cur, end = after(at, t);
        change(at, at, t);
        if (end.line != at.line) return putRaw(at);
        putRaw({at.line, at.col + (int)prevGrapheme(t, t.size())});
    }

    // ------------------------------------------------------------ reading keys

    static bool digit(const std::string& k, int so) { return k.size() == 1 && ((k[0] >= '1' && k[0] <= '9') || (k[0] == '0' && so)); }
    enum Read { More, Bad, Ready };
    Read read(Cmd& c) const {
        size_t i = 0;
        const bool visual = mode == Visual || mode == VisualLine;
        auto more = [&] { return i >= seq.size(); };
        auto number = [&](int& n) { while (!more() && digit(seq[i], n)) n = std::min(99999, n * 10 + (seq[i++][0] - '0')); };
        int second = 0;
        while (true) {
            number(c.count);
            if (more()) return More;
            if (seq[i] != "\"") break;
            if (++i >= seq.size()) return More;
            c.reg = seq[i++][0];
        }
        std::string k = seq[i++];
        auto pair = [&](const std::string& first) { if (more()) return false; k = first + (isKey(seq[i]) ? seq[i].substr(1, seq[i].size() - 2) : seq[i]); i++; return true; };
        if (k == "g" || k == "z" || k == "Z" || k == "<ctrl+w>") if (!pair(k)) return More;
        static const std::set<std::string> ops = {"d", "c", "y", ">", "<", "gu", "gU", "g~", "gc"};
        if (!visual && ops.count(k)) {
            c.op = k;
            number(second);
            if (more()) return More;
            k = seq[i++];
            if (k == "g") { if (!pair("g")) return More; }
            if (k == c.op || (c.op.size() == 2 && k == c.op.substr(1))) { c.key = "line"; k.clear(); }
            else if (k == "i" || k == "a") { if (more()) return More; c.arg = seq[i++]; }
        } else if (visual && (k == "i" || k == "a")) { if (more()) return More; c.arg = seq[i++]; }
        if (second) c.count = std::max(c.count, 1) * second;
        if (!k.empty()) c.key = k;
        static const std::set<std::string> args = {"f", "F", "t", "T", "'", "`", "r", "m", "@"};
        if (args.count(c.key) || (c.key == "q" && !recording)) { if (more()) return More; c.arg = seq[i++]; if (isKey(c.arg)) { if (c.arg != "<enter>" || c.key != "r") return Bad; c.arg = "\n"; } }
        return Ready;
    }
    void question(int id, const char* title, const std::string& text) { nib_prompt(id, title, (uint32_t)strlen(title), text.data(), (uint32_t)text.size()); }

    // A complete command
    void run(Cmd c) {
        const bool visual = mode == Visual || mode == VisualLine;
        if ((c.key == "/" || c.key == "?") && c.arg.empty()) {
            if (!feed.empty() && feed.front()[0] == '\2') { c.arg = feed.front().substr(1); feed.pop_front(); }
            else { asked = c; return question(c.key == "/" ? kForward : kBackward, c.key == "/" ? "Search forward" : "Search backward", ""); }
        }
        const Pos was = cur;
        Move m;
        if (!c.op.empty()) {
            if (c.key == "line") m = {cur, {cur.line + c.times() - 1, 0}, true, false};
            else {
                How h = c.key == "i" || c.key == "a" ? object(c, cur, m) : motion(c, cur, m);
                if (h != Yes) return fail();
            }
            Pos a = m.from, b = m.to;
            if (m.lines) { if (b.line < a.line) std::swap(a, b); if (b.line >= lines()) return fail(); a.col = 0; }
            else {
                if (b < a) std::swap(a, b);
                if (m.whole) b = behind(b);
                else if (b.line > a.line && !b.col && c.key != "i" && c.key != "a") {  // it ends before a line, so not in it
                    b = {b.line - 1, size(b.line - 1)};
                    if (blank(line(a.line).substr(0, a.col)) && c.op != "c") m.lines = true;
                }
                if (a == b && !m.lines && c.op != "c") return fail();
            }
            if (c.op != "y") remember(c);
            Pos home = c.op == "y" && m.lines ? Pos{a.line, was.col} : m.lines && c.op != "y" ? Pos{a.line, was.line == a.line ? was.col : 0} : a;
            return apply(c.op, a, b, m.lines, c.reg, c.key == "line" ? 1 : 1, home);
        }
        if (visual) {
            if (c.key == "i" || c.key == "a") {
                if (object(c, vH, m) != Yes) return fail();
                if (m.lines && mode == Visual) to(VisualLine);
                vA = m.from; vH = m.to;
                if (!m.lines && vA < vH) back(vH);
                return showSelection();
            }
            if (onSelection(c)) return;
        }
        if (!visual && !c.count && (c.key == "j" || c.key == "k" || c.key == "<up>" || c.key == "<down>")) {
            // Nib knows about folded and broken lines; the column is set after that
            column(cur);
            command(c.key == "j" || c.key == "<down>" ? "cursorDown" : "cursorUp");
            return next("column " + std::to_string(cur.line));
        }
        How h = motion(c, cur, m);
        if (h == Failed) return fail();
        if (h == Yes) {
            static const std::set<std::string> far = {"gg", "G", "/", "?", "n", "N", "*", "#", "%", "'", "`", "H", "L", "M", "{", "}"};
            if (far.count(c.key)) marks[doc]['`'] = cur;
            const bool keepColumn = c.key == "j" || c.key == "k" || c.key == "<up>" || c.key == "<down>" || c.key[0] == '<';
            if (visual) {
                int w = want;
                vH = onLetter(m.to);
                showSelection();
                wantAt = vH;
                want = c.key == "$" ? kEnd : keepColumn ? w : visualColumn(line(vH.line), vH.col, 4);
                return;
            }
            put(m.to, keepColumn && c.key != "<left>" && c.key != "<right>");
            if (c.key == "$") want = kEnd;
            return;
        }
        other(c);
    }
    // With something selected. False: it is not about the selection.
    bool onSelection(const Cmd& c) {
        const std::string& k = c.key;
        Pos a = std::min(vA, vH), b = std::max(vA, vH);
        bool whole = mode == VisualLine;
        if (k == "<escape>" || (k == "v" && mode == Visual) || (k == "V" && whole)) { Pos p = vH; to(Normal); put(p); return true; }
        if (k == "v") { to(Visual); showSelection(); return true; }
        if (k == "V") { to(VisualLine); showSelection(); return true; }
        if (k == "o" || k == "O") { std::swap(vA, vH); showSelection(); return true; }
        if (k == ":") { to(Normal); question(kEx, "Command", "'<,'>"); return true; }
        static const std::map<std::string, std::string> same = {{"d", "d"}, {"x", "d"}, {"X", "D"}, {"D", "D"}, {"<delete>", "d"}, {"<backspace>", "d"}, {"c", "c"}, {"s", "c"}, {"S", "C"}, {"C", "C"}, {"R", "C"}, {"y", "y"}, {"Y", "Y"},
            {"u", "gu"}, {"U", "gU"}, {"~", "g~"}, {"gu", "gu"}, {"gU", "gU"}, {"g~", "g~"}, {">", ">"}, {"<", "<"}, {"gc", "gc"}};
        if (auto i = same.find(k); i != same.end()) {
            std::string op = i->second;
            if (op == "D" || op == "C" || op == "Y") { whole = true; op = (char)tolower(op[0]); }
            if (op != "y") remember(c, true);
            Pos end = b.col < size(b.line) ? behind(b) : b.line + 1 < lines() && !whole ? Pos{b.line + 1, 0} : Pos{b.line, size(b.line)};
            if (op == "c" && end.line > b.line) end = {b.line, size(b.line)};
            if (op != "c") to(Normal);
            Pos home = whole ? Pos{a.line, op == "y" ? (vA.line <= vH.line ? vA.col : vH.col) : 0} : a;
            if (whole) { a.col = 0; end = {b.line, 0}; }
            apply(op, a, end, whole, c.reg, c.times(), home);
            return true;
        }
        if (k == "p" || k == "P") {
            auto i = regs.find(c.reg ? c.reg : '"');
            if (i == regs.end()) { fail(); return true; }
            Register r = i->second;
            remember(c, true);
            to(Normal);
            Pos end = whole ? Pos{b.line, size(b.line)} : behind(b);
            if (whole) a.col = 0;
            std::string old = between(a, end) + (whole ? "\n" : ""), t = repeated(r.text, c.times());
            if (r.lines && whole) t.pop_back(); else if (r.lines) t = "\n" + t;
            if (k == "p") keep(0, old, whole, false);
            change(a, end, t);
            putRaw(r.lines ? Pos{a.line + !whole, 0} : t.find('\n') == std::string::npos && !t.empty() ? Pos{a.line, a.col + (int)prevGrapheme(t, t.size())} : a);
            return true;
        }
        if (k == "r") {
            remember(c, true);
            to(Normal);
            Pos end = whole ? Pos{b.line, size(b.line)} : behind(b);
            if (whole) a.col = 0;
            std::string t = between(a, end), r;
            for (size_t i = 0; i < t.size();) { size_t e = nextGrapheme(t, i); r += t[i] == '\n' ? "\n" : c.arg; i = e; }
            change(a, end, r);
            putRaw(a);
            return true;
        }
        if (k == "J" || k == "gJ") { remember(c, true); to(Normal); join(a.line, std::max(b.line, a.line + 1), k == "J"); return true; }
        if (k == "<ctrl+w>" || k == "<tab>" || k == "<shift+tab>") return true;
        return false;
    }
    void join(int a, int b, bool spaces) {
        b = std::min(b, lines() - 1);
        if (b <= a) return fail();
        std::string t = line(a);
        size_t caret = t.size();
        for (int l = a + 1; l <= b; l++) {
            std::string s = line(l);
            if (spaces) {
                s = trim(s);
                while (!t.empty() && (t.back() == ' ' || t.back() == '\t') && s.empty()) t.pop_back();
                if (!s.empty() && !t.empty() && t.back() != ' ' && t.back() != '\t' && s[0] != ')') t += ' ';
            }
            caret = !t.empty() && t.back() == ' ' ? t.size() - 1 : t.size();
            t += s;
        }
        change({a, 0}, {b, size(b)}, t);
        putRaw({a, std::min((int)caret, t.empty() ? 0 : (int)prevGrapheme(t, t.size()))});
    }
    void number(int by) {
        auto& s = line(cur.line);
        size_t a = cur.col;
        while (a > 0 && a < s.size() && isdigit((unsigned char)s[a]) && isdigit((unsigned char)s[a - 1])) a--;
        while (a < s.size() && !isdigit((unsigned char)s[a])) a++;
        if (a >= s.size()) return fail();
        size_t b = a;
        while (b < s.size() && isdigit((unsigned char)s[b])) b++;
        if (b - a > 17) return fail();
        size_t width = b - a;
        if (a > 0 && s[a - 1] == '-') a--;
        long long v = atoll(s.substr(a, b - a).c_str()) + by;
        std::string t = std::to_string(v < 0 ? -v : v);
        if (s[a == b - width ? a : a + 1] == '0' && t.size() < width) t.insert(0, width - t.size(), '0');
        if (v < 0) t = "-" + t;
        change({cur.line, (int)a}, {cur.line, (int)b}, t);
        putRaw({cur.line, int(a + t.size() - 1)});
    }
    void other(const Cmd& c) {
        const std::string& k = c.key;
        const int n = c.times();
        auto as = [&](const char* op, const char* key) { Cmd x = c; x.op = op; x.key = key; run(x); };
        const int len = size(cur.line);
        if (k == "i") { remember(c); return type(cur, cur, "", "", n); }
        if (k == "a") { remember(c); Pos p = behind(cur); return type(p, p, "", "", n); }
        if (k == "I") { remember(c); Pos p{cur.line, blank(line(cur.line)) ? len : firstLetter(line(cur.line))}; return type(p, p, "", "", n); }
        if (k == "A") { remember(c); Pos p{cur.line, len}; return type(p, p, "", "", n); }
        if (k == "gi") { auto& all = marks[doc]; auto i = all.find('^'); Pos p = i == all.end() ? cur : i->second; p.line = std::min(p.line, lines() - 1); p.col = std::min(p.col, size(p.line)); return type(p, p, ""); }
        if (k == "o" || k == "O") {
            remember(c);
            nib_join(doc, 1);
            command(k == "o" ? "editor.action.insertLineAfter" : "editor.action.insertLineBefore");
            return next(replaying ? "replay" : "insert");
        }
        if (k == "x" || k == "<delete>") return as("d", "l");
        if (k == "X") return as("d", "h");
        if (k == "D") return as("d", "$");
        if (k == "C") return as("c", "$");
        if (k == "s") { if (!len) { remember(c); return type(cur, cur, ""); } return as("c", "l"); }
        if (k == "S") return as("c", "line");
        if (k == "Y") return as("y", "line");
        if (k == "p" || k == "P") { remember(c); return paste(c, k == "p"); }
        if (k == "u") { for (int i = 0; i < n; i++) command("undo"); return next("fix"); }
        if (k == "<ctrl+r>") { for (int i = 0; i < n; i++) command("redo"); return next("fix"); }
        if (k == "J" || k == "gJ") { remember(c); return join(cur.line, cur.line + std::max(n, 2) - 1, k == "J"); }
        if (k == "<ctrl+a>" || k == "<ctrl+x>") { remember(c); return number(k == "<ctrl+a>" ? n : -n); }
        if (k == "r") {
            Pos b = cur;
            for (int i = 0; i < n; i++) { if (b.col >= len) return fail(); b = behind(b); }
            remember(c);
            if (c.arg == "\n") { change(cur, b, "\n"); return putRaw({cur.line + 1, 0}); }
            change(cur, b, repeated(c.arg, n));
            return putRaw({cur.line, cur.col + (int)c.arg.size() * (n - 1)});
        }
        if (k == "~") {
            Pos b = cur;
            for (int i = 0; i < n && b.col < len; i++) b = behind(b);
            if (b == cur) return fail();
            remember(c);
            std::string t = between(cur, b);
            for (auto& x : t) if (isalpha((unsigned char)x) && (unsigned char)x < 128) x ^= 32;
            return changeTo(cur, b, t, b);
        }
        if (k == ".") {
            if (!last.any) return fail();
            replaying = true;
            Cmd again = last.cmd;
            if (c.count) again.count = c.count;
            if (last.visual) {
                mode = last.lines ? VisualLine : Visual;
                vA = cur;
                vH = onLetter({cur.line + last.down, last.down ? last.along : cur.col});
                if (!last.down) for (int i = 0; i < last.along; i++) vH = onLetter(behind(vH));
                onSelection(again);
                if (mode != Normal) to(Normal);
            } else run(again);
            replaying = false;
            return;
        }
        if (k == "v" || k == "V") { vA = vH = cur; to(k == "v" ? Visual : VisualLine); return showSelection(); }
        if (k == "gv") { if (lastVisual.start.line >= lines() || lastVisual.end.line >= lines()) return; vA = onLetter(lastVisual.start); vH = onLetter(lastVisual.end); to(lastVisualMode); return showSelection(); }
        if (k == "m") { marks[doc][c.arg[0]] = cur; return; }
        if (k == "q") {
            if (recording) { auto& m = macros[recording]; if (!m.empty()) m.pop_back(); recording = 0; } else { recording = (char)tolower((unsigned char)c.arg[0]); macros[recording].clear(); }
            return;
        }
        if (k == "@") {
            char w = c.arg == "@" ? lastMacro : c.arg[0];
            auto i = macros.find(w);
            if (i == macros.end() || i->second.empty() || w == recording) return fail();
            lastMacro = w;
            if ((size_t)n * i->second.size() + feed.size() > 200000) return fail();
            for (int j = 0; j < n; j++) feed.insert(feed.begin(), i->second.begin(), i->second.end());
            return;
        }
        if (k == ":" && !feed.empty() && feed.front()[0] == '\2') { std::string s = feed.front().substr(1); feed.pop_front(); return ex(s); }
        if (k == ":") return question(kEx, "Command", c.count ? ".,.+" + std::to_string(c.count - 1) : "");
        if (k == "<escape>" || k == "<ctrl+[>" || k == "<ctrl+c>") { command("closeOverlay"); return put(cur); }
        static const std::map<std::string, const char*> nib = {
            {"gd", "editor.action.revealDefinition"}, {"gr", "editor.action.goToReferences"}, {"K", "editor.action.showHover"}, {"<ctrl+o>", "workbench.action.navigateBack"}, {"<ctrl+i>", "workbench.action.navigateForward"}, {"<tab>", "workbench.action.navigateForward"},
            {"gt", "workbench.action.nextEditor"}, {"gT", "workbench.action.previousEditor"}, {"zz", "nib.caretToCentre"}, {"z.", "nib.caretToCentre"}, {"zt", "nib.caretToTop"}, {"zb", "nib.caretToBottom"},
            {"za", "editor.toggleFold"}, {"zo", "editor.unfold"}, {"zc", "editor.fold"}, {"zO", "editor.unfoldRecursively"}, {"zC", "editor.foldRecursively"}, {"zR", "editor.unfoldAll"}, {"zM", "editor.foldAll"},
            {"<ctrl+e>", "scrollLineDown"}, {"<ctrl+y>", "scrollLineUp"}, {"<ctrl+w>h", "workbench.action.focusLeftGroup"}, {"<ctrl+w>l", "workbench.action.focusRightGroup"}, {"<ctrl+w>k", "workbench.action.focusAboveGroup"}, {"<ctrl+w>j", "workbench.action.focusBelowGroup"},
            {"<ctrl+w>s", "workbench.action.splitEditorDown"}, {"<ctrl+w>v", "workbench.action.splitEditor"}, {"<ctrl+w>q", "workbench.action.closeActiveEditor"}, {"<ctrl+w>c", "workbench.action.closeActiveEditor"}, {"ZQ", "workbench.action.closeActiveEditor"}};
        std::string w = k;
        if (startsWith(w, "<ctrl+w>") && w.size() > 9) w = "<ctrl+w>" + std::string(w.find("left") != w.npos ? "h" : w.find("right") != w.npos ? "l" : w.find("up") != w.npos ? "k" : w.find("down") != w.npos ? "j" : w.substr(w.size() - 1));
        if (auto i = nib.find(w); i != nib.end()) { for (int j = 0; j < (k[0] == '<' ? std::min(n, 100) : 1); j++) command(i->second); return; }
        if (k == "ZZ") { command("workbench.action.files.save"); return command("workbench.action.closeActiveEditor"); }
        fail();
    }

    // ------------------------------------------------------------ commands after a colon

    bool place(const std::string& s, size_t& i, int& l) {  // 12, ., $, 'a, with +2 or -2
        bool any = false;
        l = cur.line;
        if (i < s.size() && isdigit((unsigned char)s[i])) { long v = 0; while (i < s.size() && isdigit((unsigned char)s[i])) v = std::min(v * 10 + (s[i++] - '0'), 100000000l); l = (int)v - 1; any = true; }
        else if (i < s.size() && s[i] == '.') { i++; any = true; }
        else if (i < s.size() && s[i] == '$') { i++; l = lines() - 1; any = true; }
        else if (i + 1 < s.size() && s[i] == '\'') {
            char w = s[i + 1];
            Pos a = std::min(lastVisual.start, lastVisual.end), b = std::max(lastVisual.start, lastVisual.end);
            if (w == '<') l = a.line; else if (w == '>') l = b.line; else if (marks[doc].count(w)) l = marks[doc][w].line; else return false;
            i += 2; any = true;
        }
        while (i < s.size() && (s[i] == '+' || s[i] == '-')) { int sign = s[i++] == '+' ? 1 : -1; int v = 0; bool d = false; while (i < s.size() && isdigit((unsigned char)s[i])) { v = std::min(v * 10 + (s[i++] - '0'), 100000000); d = true; } l += sign * (d ? v : 1); any = true; }
        l = std::clamp(l, 0, lines() - 1);
        return any;
    }
    void ex(std::string s) {
        s = trim(s);
        if (!s.empty() && s[0] == ':') s = trim(s.substr(1));
        if (s.empty()) return;
        lastEx = s;
        size_t i = 0;
        int a = cur.line, b = cur.line;
        bool range = false;
        if (s[0] == '%') { a = 0; b = lines() - 1; i = 1; range = true; }
        else if (place(s, i, a)) { range = true; b = a; if (i < s.size() && s[i] == ',') { i++; if (!place(s, i, b)) b = cur.line; } if (b < a) std::swap(a, b); }
        std::string rest = trim(s.substr(i));
        if (rest.empty()) { marks[doc]['`'] = cur; return put({b, firstLetter(line(b))}); }
        size_t e = 0;
        while (e < rest.size() && isalpha((unsigned char)rest[e])) e++;
        std::string name = rest.substr(0, e), arg = trim(rest.substr(e));
        bool force = !arg.empty() && arg[0] == '!';
        if (force) arg = trim(arg.substr(1));
        if (!e) { if (rest[0] == '>' || rest[0] == '<') return apply(rest.substr(0, 1), {a, 0}, {b, 0}, true, 0, (int)rest.find_last_not_of(" ") + 1, {a, 0}); name = rest; }
        auto is = [&](const char* shortest, const char* all) { return startsWith(all, name) && startsWith(name, shortest); };
        auto file = [&](const std::string& p) { std::string dir = info(doc, NIB_INFO_PATH); dir = dir.substr(0, dir.rfind('/')); return p[0] == '/' || (p.size() > 1 && p[1] == ':') ? p : dir + "/" + p; };
        if (is("s", "substitute")) return substitute(a, b, arg);
        if (is("w", "write") || name == "up") { if (!arg.empty()) return toast("Use Save As… to write to another file", true); return command("workbench.action.files.save"); }
        if (name == "wq" || is("x", "xit") || is("exi", "exit")) { command("workbench.action.files.save"); return command("workbench.action.closeActiveEditor"); }
        if (is("wa", "wall")) return command("workbench.action.files.saveAll");
        if (is("q", "quit") || is("clo", "close") || is("bd", "bdelete")) return command("workbench.action.closeActiveEditor");
        if (is("qa", "qall")) return command("workbench.action.closeWindow");
        if (name == "wqa" || name == "xa") { command("workbench.action.files.saveAll"); return command("workbench.action.closeWindow"); }
        if (is("e", "edit")) { if (arg.empty()) return nib_reload(doc); return open(file(arg)); }
        if (is("sp", "split") || is("vs", "vsplit") || is("vsp", "vsplit")) { command(name[0] == 'v' ? "workbench.action.splitEditor" : "workbench.action.splitEditorDown"); if (!arg.empty()) open(file(arg)); return; }
        if (is("bn", "bnext") || is("tabn", "tabnext")) return command("workbench.action.nextEditor");
        if (is("bp", "bprevious") || is("tabp", "tabprevious") || is("bN", "bNext")) return command("workbench.action.previousEditor");
        if (is("noh", "nohlsearch")) return highlight(false);
        if (is("u", "undo")) { command("undo"); return next("fix"); }
        if (is("red", "redo")) { command("redo"); return next("fix"); }
        if (is("d", "delete") || is("y", "yank")) { Cmd c; c.op = name[0]; return apply(c.op, {a, 0}, {b, 0}, true, arg.empty() ? 0 : arg[0], 1, {a, 0}); }
        if (is("j", "join")) return join(a, range && b > a ? b : a + 1, true);
        if (name == "format") return command("editor.action.formatDocument");
        toast("There is no command :" + name, true);
    }
    void substitute(int a, int b, const std::string& s) {
        if (s.empty() || isalnum((unsigned char)s[0])) return toast("Write it as :s/old/new/ or :%s/old/new/g", true);
        std::vector<std::string> part(1);
        for (size_t i = 1; i < s.size(); i++) {
            if (s[i] == '\\' && i + 1 < s.size()) { if (s[i + 1] != s[0]) part.back() += s[i]; part.back() += s[++i]; continue; }
            if (s[i] == s[0] && part.size() < 3) part.push_back(""); else part.back() += s[i];
        }
        part.resize(3);
        const bool all = part[2].find('g') != std::string::npos;
        if (!part[0].empty()) search = part[0];
        std::string p = search;
        if (part[2].find('i') != std::string::npos) p += "\\c";
        auto f = finder(p);
        if (!f) return;
        std::string with;
        for (size_t i = 0; i < part[1].size(); i++) {
            char c = part[1][i], n = i + 1 < part[1].size() ? part[1][i + 1] : 0;
            if (c == '\\' && n >= '0' && n <= '9') { with += '$'; with += n; i++; }
            else if (c == '\\' && (n == 'r' || n == 'n')) { with += "\\n"; i++; }
            else if (c == '\\' && n == 't') { with += "\\t"; i++; }
            else if (c == '\\' && n) { with += n == '$' ? "$$" : std::string(1, n); i++; }
            else if (c == '&') with += "$&";
            else if (c == '$') with += "$$";
            else with += c;
        }
        std::vector<NibEdit> v;
        Block text;
        int hit = 0, lastLine = a, extra = 0;
        for (int l = a; l <= b; l++) {
            std::string t = textOf(doc, l);
            size_t from, to;
            std::vector<std::pair<int, int>> g;
            int had = (int)v.size();
            // Nib finds no empty matches, but these two are how text is put at the ends of lines
            if (search == "$" || search == "^") { v.push_back({{{l, search == "$" ? (int)t.size() : 0}, {l, search == "$" ? (int)t.size() : 0}}, text.add(f->expand(with, t, {{0, 0}}))}); hit++; lastLine = l; continue; }
            for (size_t at = 0; f->next(t, at, from, to, &g); at = to) {
                std::string n = f->expand(with, t, g);
                extra += (int)std::count(n.begin(), n.end(), '\n');
                v.push_back({{{l, (int)from}, {l, (int)to}}, text.add(n)});
                if (!all) break;
            }
            if ((int)v.size() > had) { hit++; lastLine = l; }
        }
        if (v.empty()) { fail(); return toast("Not found: " + search); }
        nib_edit(doc, nib_revision(doc), v.data(), (uint32_t)v.size(), text.s.data(), (uint32_t)text.s.size());
        putRaw({lastLine + extra, 0});
        toast(plural(v.size(), "replacement") + " in " + plural(hit, "line"));
    }

    // ------------------------------------------------------------ events

    void own(const std::string& s, Pos head) {  // one of the steps that wait for Nib
        size_t sp = s.find(' ');
        std::string name = s.substr(0, sp);
        int n = sp == std::string::npos ? 0 : atoi(s.c_str() + sp);
        if (name == "fix") put(head);
        else if (name == "first") put({n, firstLetter(line(std::min(n, lines() - 1)))});
        else if (name == "column") { if (head.line == n) put(head); else put({head.line, (int)byteFromVisual(line(head.line), std::min(want, 1 << 20), 4)}, true); }
        else if (name == "insert") { typing = {head, line(head.line).substr(head.col), lines(), 1}; to(Insert); }
        else if (name == "replay") { replaying = true; type(head, head, ""); replaying = false; nib_join(doc, 0); }
    }
    void key(const std::string& k, Pos head) {
        if (mode == Insert) {
            if (k == "<ctrl+w>") return command("deleteWordLeft");
            if (k == "<ctrl+u>") return command("deleteAllLeft");
            if (k[0] == '\1') { change(head, head, k.substr(1)); Pos p = after(head, k.substr(1)); return select(p, p); }
            if (isKey(k)) leaveInsert(head);
            return;
        }
        std::string x = k == "<ctrl+[>" || k == "<ctrl+c>" ? "<escape>" : k;
        if (x == "<escape>" && !seq.empty()) { seq.clear(); return; }
        seq.push_back(x);
        Cmd c;
        Read r = read(c);
        if (r == More) return;
        seq.clear();
        if (r == Bad) return fail();
        run(c);
    }
    // Where Nib has the caret, in this plugin's words
    void look(Pos anchor, Pos head) {
        cache.clear();
        quoted.clear();
        if (mode == Insert) return;
        Range now{anchor, head};
        if (now == shown && mode != Normal) return;
        if (anchor == head) {
            if (mode != Normal) to(Normal);
            Pos p = onLetter(head);
            if (p != head) wantAt = {-1, 0};
            cur = p;
            return;
        }
        // Selected with the mouse, or in another way that Nib has
        vA = anchor <= head ? anchor : onLetter(anchor); vH = head;
        if (anchor < head) back(vH); else back(vA);
        cur = vH;
        if (mode == Normal) to(Visual);
    }
    void press(const NibEvent& e) {
        if (e.doc != doc) { doc = e.doc; seq.clear(); if (mode != Normal) { mode = Normal; shown = {}; keys(); } }
        Pos anchor{e.range.start.line, e.range.start.byte}, head{e.range.end.line, e.range.end.byte};
        std::string s = said();
        if (s.empty() && !e.a && !feed.empty() && feed.front() == "\3fix" && mode == Normal) anchor = head = std::min(anchor, head);  // undo also brings back what was selected
        look(anchor, head);
        if (s.empty() && !e.a) {
            if (feed.empty()) return;
            std::string k = feed.front();
            feed.pop_front();
            if (k[0] == '\3') own(k.substr(1), head); else key(k, head);
        } else {
            feed.clear();
            steps = 0;
            Keys all;
            if (!e.a) all = {"<" + s + ">"}; else for (size_t i = 0; i < s.size();) { size_t n = nextGrapheme(s, i); all.push_back(s.substr(i, n - i)); i = n; }
            if (recording) macros[recording].insert(macros[recording].end(), all.begin(), all.end());
            const bool rec = recording;
            key(all[0], head);
            if (rec && mode == Normal && !all.empty() && !macros[recording].empty() && macros[recording].back()[0] == '\1') std::swap(macros[recording].back(), macros[recording][macros[recording].size() - 2]);  // what was typed comes before Escape
            for (size_t i = 1; i < all.size(); i++) feed.push_back(all[i]);
        }
        proceed();
    }
    void proceed() {
        if (!feed.empty() && ++steps < 1000000) nib_again(); else feed.clear();
        say();
    }
    void configure() {
        bool now = setting("vim.enabled");
        ctrl = setting("vim.ctrlKeys"); clip = setting("vim.yankToClipboard"); light = setting("vim.highlightSearch");
        mac = info(0, NIB_INFO_SYSTEM) == "macos";
        if (!now && on) highlight(false);
        if (now != on) { mode = Normal; seq.clear(); }
        const bool was = on;
        on = now;
        if (on || was) keys();
    }
    void event(const NibEvent& e) {
        switch (e.kind) {
            case NIB_START: case NIB_SETTINGS: configure(); break;
            case NIB_COMMAND: { const char* v = on ? "false" : "true"; nib_set("vim.enabled", 11, v, (uint32_t)strlen(v)); toast(on ? "Vim is off" : "Vim is on"); break; }
            case NIB_KEY: if (on) press(e); break;
            case NIB_PICK: {
                if (!on || !doc) break;
                std::string s = said();
                cache.clear(); quoted.clear();
                if (recording && !s.empty()) macros[recording].push_back("\2" + s);
                if (e.id == kEx) ex(s);
                else if (asked) { Cmd c = *asked; asked.reset(); c.arg = s.empty() ? search : s; if (!c.arg.empty()) run(c); }
                proceed();
                break;
            }
            case NIB_SELECTION: if (on && doc && e.doc != doc && mode != Normal) { mode = Normal; seq.clear(); doc = e.doc; shown = {}; keys(); } break;
            case NIB_VIEW: views[e.doc] = {e.range.start.line, e.range.end.line}; break;
            case NIB_DOC_CHANGE: {
                int by = e.range.end.line - e.range.start.line - e.a;
                if (by) if (auto i = marks.find(e.doc); i != marks.end()) for (auto& [c, p] : i->second) if (p.line >= e.range.start.line + e.a) p.line += by;
                break;
            }
            case NIB_DOC_CLOSE: marks.erase(e.doc); views.erase(e.doc); lit.erase(e.doc); if (doc == e.doc) { doc = 0; if (mode != Normal) to(Normal); } break;
            default: break;
        }
    }
};
std::unique_ptr<Vim> vim;
}

extern "C" NIB_PLUGIN(vim) {
    (void)text;
    if (e->kind == NIB_START) vim = std::make_unique<Vim>();
    if (vim) vim->event(*e);
    if (e->kind == NIB_STOP) vim.reset();
    return 0;
}
