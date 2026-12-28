#include "editor.h"
#include <algorithm>
#include <cstring>
#include <map>
#include "text.h"

// ---------------------------------------------------------------- Finder

static std::string escapeRegex(const std::string& s) {
    std::string r;
    for (char c : s) { if (strchr("\\^$.|?*+()[]{}", c)) r += '\\'; r += c; }
    return r;
}
Finder::Finder(const std::string& q, FindOptions o) : query_(q), folded_(o.matchCase ? q : lower(q)), opt_(o) {
    bool ascii = std::all_of(q.begin(), q.end(), [](unsigned char c) { return c < 0x80; });
    if (q.empty() || (!o.regex && (o.matchCase || ascii))) return;
    auto re = std::make_unique<sys::Regex>(o.regex ? q : escapeRegex(q), o.matchCase, error);
    if (error.empty()) re_ = std::move(re);
}
Finder::~Finder() = default;
bool Finder::next(const std::string& line, size_t from, size_t& st, size_t& en, std::vector<std::pair<int, int>>* groups) const {
    if (!valid()) return false;
    while (from <= line.size()) {
        if (re_) {
            std::vector<std::pair<int, int>> m;
            if (!re_->find(line, from, m)) return false;
            st = m[0].first; en = m[0].second;
            if (en == st) {  // skip empty matches
                if (st >= line.size()) return false;
                from = nextGrapheme(line, st);
                continue;
            }
            if (groups) *groups = std::move(m);
        } else {
            const char *b = line.data(), *hit = nullptr;
            size_t n = folded_.size();
            if (opt_.matchCase) { size_t at = line.find(folded_, from); if (at != line.npos) hit = b + at; }
            else if (line.size() >= n) {
                auto same = [&](const char* p) {
                    for (size_t k = 0; k < n; k++) if ((p[k] >= 'A' && p[k] <= 'Z' ? p[k] + 32 : p[k]) != folded_[k]) return false;
                    return true;
                };
                char lo = folded_[0], up = lo >= 'a' && lo <= 'z' ? lo - 32 : lo;
                for (size_t i = from; i + n <= line.size(); i++)
                    if ((b[i] == lo || b[i] == up) && same(b + i)) { hit = b + i; break; }
            }
            if (!hit) return false;
            st = hit - b; en = st + n;
            if (groups) *groups = {{(int)st, (int)en}};
        }
        if (opt_.wholeWord) {
            auto w = [&](size_t i) { return i < line.size() && isWordByte(line[i]); };
            if ((st && w(st - 1) && w(st)) || (w(en) && w(en - 1))) { from = st + 1; continue; }
        }
        return true;
    }
    return false;
}
std::string Finder::expand(const std::string& r, const std::string& line, const std::vector<std::pair<int, int>>& g) const {
    std::string out;
    for (size_t i = 0; i < r.size(); i++) {
        char c = r[i], n = i + 1 < r.size() ? r[i + 1] : 0;
        if (c == '$' && n == '$') { out += '$'; i++; }
        else if (c == '$' && (isdigit((unsigned char)n) || n == '&')) {
            size_t k = n == '&' ? 0 : n - '0';
            if (k < g.size() && g[k].first >= 0) out.append(line, g[k].first, g[k].second - g[k].first);
            i++;
        } else if (c == '\\' && n == 'n') { out += '\n'; i++; }
        else if (c == '\\' && n == 't') { out += '\t'; i++; }
        else out += c;
    }
    return out;
}

// ---------------------------------------------------------------- basics

Editor::Editor(std::shared_ptr<Document> d) : doc(std::move(d)), cursors{Cursor{}} {
    std::weak_ptr<bool> alive = alive_;
    doc->listeners.push_back([this, alive](const Change& c) { if (!alive.expired()) onChange(c); });
    if (doc->notebook) normalize();
}
Editor::~Editor() = default;

void Editor::onChange(const Change& c) {
    wrap.changed(*doc, c);
    if (!folds_.empty()) {
        // What stays inside a fold leaves it closed. What touches its edge opens it.
        const int more = c.newEnd.line - c.oldEnd.line;
        std::vector<Fold> kept;
        for (auto f : folds_) {
            const bool above = c.oldEnd.line < f.from || (c.oldEnd == Pos{f.from, 0} && c.start.line <= f.from && more);
            if (above) f.from += more, f.to += more;
            else if (c.start.line > f.to) {}
            else if (c.start.line > f.from && c.oldEnd.line <= f.to) f.to += more;
            else if (c.start.line != f.from || c.oldEnd.line != f.from || more) continue;
            if (f.to > f.from) kept.push_back(f);
        }
        setFolds(std::move(kept));
    }
    for (auto& k : cursors) { k.anchor = adjustPos(k.anchor, c); k.head = adjustPos(k.head, c); }
    if (!fill_.order.empty()) {
        // The place being filled in grows with what is typed at its edges, the others make room.
        const int now = fill_.order[fill_.at];
        for (auto& [n, r] : fill_.stops) {
            const bool insert = c.start == c.oldEnd, mine = n == now;
            Range was = r;
            r = {adjustPos(r.start, c), adjustPos(r.end, c)};
            if (mine && c.start == was.start && was.start <= c.oldEnd && c.oldEnd <= was.end) r.start = was.start;
            else if (!mine && insert && c.start == was.end && (was.start < was.end || (n && n < now))) { r.end = was.end; if (was.empty()) r.start = was.start; }
        }
    }
    history_.clear();
    expansions_.clear();
}
void Editor::normalize() {
    Pos keep = cursors[primary].head;
    for (auto& c : cursors) { c.anchor = doc->clamp(c.anchor); c.head = doc->clamp(c.head); }
    if (doc->notebook)  // a selection stays inside the cell it began in
        for (auto& c : cursors) {
            auto& in = doc->cells()[doc->cellAt(c.anchor.line)];
            Pos a{in.first, 0}, z = doc->clamp({in.last, 1 << 30});
            c.anchor = std::clamp(c.anchor, a, z);
            c.head = std::clamp(c.head, a, z);
        }
    keep = doc->notebook ? cursors[primary].head : keep;
    if (cursors.size() > 1) {
        std::sort(cursors.begin(), cursors.end(), [](auto& a, auto& b) { return a.lo() != b.lo() ? a.lo() < b.lo() : a.hi() < b.hi(); });
        std::vector<Cursor> out;
        for (auto& c : cursors) {
            if (!out.empty()) {
                auto& p = out.back();
                bool overlap = c.lo() < p.hi() || (c.lo() == p.hi() && (!c.hasSelection() || !p.hasSelection()));
                if (overlap) {
                    bool fwd = p.head >= p.anchor;
                    Pos lo = p.lo(), hi = std::max(p.hi(), c.hi());
                    p.anchor = fwd ? lo : hi; p.head = fwd ? hi : lo;
                    continue;
                }
            }
            out.push_back(c);
        }
        cursors = std::move(out);
    }
    primary = 0;
    for (size_t i = 0; i < cursors.size(); i++) if (cursors[i].lo() <= keep && keep <= cursors[i].hi()) primary = (int)i;
}
void Editor::pushHistory() {
    if (history_.empty() || history_.back().size() != cursors.size() || history_.back()[0].head != cursors[0].head) history_.push_back(cursors);
    if (history_.size() > 100) history_.erase(history_.begin());
}
void Editor::cursorUndo() {
    if (history_.empty()) return;
    cursors = history_.back();
    history_.pop_back();
    primary = (int)cursors.size() - 1;
    normalize();
}
void Editor::setCursor(Pos p, bool extend) {
    pushHistory();
    doc->breakUndo();
    p = doc->clamp(p);
    Cursor c = cursors[primary];
    c.head = p; c.want = -1;
    if (!extend) c.anchor = p;
    cursors = {c};
    primary = 0;
    expansions_.clear();
    if (doc->notebook) normalize();
}
void Editor::select(Range r) {
    setCursor(r.start);
    cursors[0] = {doc->clamp(r.start), doc->clamp(r.end), -1};
    if (doc->notebook) normalize();
}
void Editor::addCursor(Cursor c) {
    pushHistory();
    for (size_t i = 0; i < cursors.size(); i++)
        if (cursors.size() > 1 && !c.hasSelection() && !cursors[i].hasSelection() && cursors[i].head == c.head) {  // toggle off
            cursors.erase(cursors.begin() + i);
            primary = (int)cursors.size() - 1;
            return;
        }
    cursors.push_back(c);
    primary = (int)cursors.size() - 1;
    normalize();
}
void Editor::singleCursor() {
    Cursor c = main();
    if (cursors.size() == 1) c.anchor = c.head;
    cursors = {c};
    primary = 0;
}

std::string Editor::indentUnit() const { return opt.insertSpaces ? std::string(opt.tabSize, ' ') : "\t"; }

// ---------------------------------------------------------------- movement

static int klass(unsigned char c) { return c == ' ' || c == '\t' ? 0 : isWordByte(c) ? 1 : 2; }

Pos Editor::movePos(Pos p, Unit unit, int dir) const {
    const std::string& s = doc->line(p.line);
    int n = (int)s.size();
    switch (unit) {
        case Char:
            if (dir < 0) return p.col ? Pos{p.line, (int)prevGrapheme(s, p.col)} : p.line ? Pos{p.line - 1, (int)doc->line(p.line - 1).size()} : p;
            return p.col < n ? Pos{p.line, (int)nextGrapheme(s, p.col)} : p.line + 1 < doc->lineCount() ? Pos{p.line + 1, 0} : p;
        case Word:
        case WordPart: {
            bool part = unit == WordPart;
            int i = p.col;
            auto hump = [&](int k) {  // boundary inside an identifier, between k-1 and k
                unsigned char a = s[k - 1], b = s[k];
                return (islower(a) && isupper(b)) || (a == '_' && b != '_') || (isupper(a) && isupper(b) && k + 1 < n && islower((unsigned char)s[k + 1]));
            };
            if (dir < 0) {
                if (!i) return movePos(p, Char, -1);
                while (i && !klass(s[i - 1])) i--;
                if (i) {
                    int k = klass(s[i - 1]);
                    i--;
                    while (i && klass(s[i - 1]) == k && !(part && hump(i))) i--;
                }
            } else {
                if (i == n) return movePos(p, Char, 1);
                while (i < n && !klass(s[i])) i++;
                if (i < n) {
                    int k = klass(s[i]);
                    i++;
                    while (i < n && klass(s[i]) == k && !(part && hump(i))) i++;
                }
            }
            return {p.line, i};
        }
        case LineEdge:
            if (dir > 0) return {p.line, n};
            else {
                int f = (int)std::min(s.find_first_not_of(" \t"), s.size());
                return {p.line, p.col == f ? 0 : f};
            }
        case Doc:
            if (doc->notebook) { auto& c = doc->cells()[doc->cellAt(p.line)]; return dir < 0 ? Pos{c.first, 0} : Pos{c.last, (int)doc->line(c.last).size()}; }
            return dir < 0 ? Pos{0, 0} : doc->end();
        default: return p;
    }
}
// The edge of a row inside a broken line. At that edge already, or in the last row, the edge of the line is next.
Pos Editor::rowEdge(Pos p, int dir) const {
    int row = wrap.rowOf(*doc, p);
    if (dir < 0) return row ? Pos{p.line, wrap.rows(*doc, p.line)[row].start} : p;
    if (row + 1 >= wrap.count(p.line)) return p;
    int last = (int)prevGrapheme(doc->line(p.line), wrap.end(*doc, p.line, row));
    return p.col < last ? Pos{p.line, last} : p;
}
Pos Editor::rowsFrom(Pos p, int by, int& want) const {
    int row = wrap.rowOf(*doc, p), to = wrap.top(p.line) + row + by, lines = doc->lineCount();
    if (want < 0) want = (int)wrap.cell(*doc, p, row, opt.tabSize);
    if (to < 0) return {0, 0};
    if (to >= wrap.top(lines)) { int l = wrap.at(to, lines).first; return {l, (int)doc->line(l).size()}; }
    auto [line, r] = wrap.at(to, lines);
    return wrap.pos(*doc, line, r, want, opt.tabSize);
}
void Editor::move(Unit unit, int dir, bool extend, int count) {
    pushHistory();
    doc->breakUndo();
    expansions_.clear();
    for (auto& c : cursors) {
        if (unit == Line || unit == Page) {
            Pos from = extend ? c.head : dir < 0 ? c.lo() : c.hi();
            c.head = rowsFrom(from, dir * count, c.want);
        } else {
            if (unit == Char && c.hasSelection() && !extend) c.head = dir < 0 ? c.lo() : c.hi();
            else if (Pos edge = unit == LineEdge ? rowEdge(c.head, dir) : c.head; edge != c.head) c.head = edge;
            else for (int i = 0; i < count; i++) {
                c.head = movePos(c.head, unit, dir);
                if (unit != Doc) if (auto* f = foldOver(c.head.line)) c.head = dir > 0 && f->to + 1 < doc->lineCount() ? Pos{f->to + 1, 0} : Pos{f->from, (int)doc->line(f->from).size()};
            }
            c.want = unit == LineEdge && dir > 0 ? 1 << 29 : -1;
        }
        if (doc->notebook && !extend && Notebook::marker(doc->line(c.head.line))) {  // on to the next cell
            int l = c.head.line + (dir < 0 ? -1 : 1);
            if (l < 0) l = 1;
            if (unit == Line || unit == Page) c.head = wrap.pos(*doc, l, dir < 0 ? wrap.count(l) - 1 : 0, c.want, opt.tabSize);
            else c.head = {l, dir < 0 && c.head.line ? (int)doc->line(l).size() : 0};
        }
        if (!extend) c.anchor = c.head;
    }
    normalize();
}
void Editor::selectAll() {
    if (doc->notebook) {
        auto& c = doc->cells()[doc->cellAt(main().head.line)];
        return select({{c.first, 0}, {c.last, (int)doc->line(c.last).size()}});
    }
    select({{0, 0}, doc->end()});
}
void Editor::selectLine() {
    pushHistory();
    for (auto& c : cursors) {
        Pos lo = c.lo(), hi = c.hi();
        c.anchor = {lo.line, 0};
        hi.line = foldedTo(hi.line);
        c.head = hi.line + 1 < doc->lineCount() ? Pos{hi.line + 1, 0} : Pos{hi.line, (int)doc->line(hi.line).size()};
        c.want = -1;
    }
    normalize();
}
Range Editor::wordAt(Pos p) const {
    auto& s = doc->line(p.line);
    int b = p.col, e = p.col, n = (int)s.size();
    if (!n) return {p, p};
    bool lisp = doc->lang->family == Lang::Lisp;
    auto k = [&](int i) { return lisp && strchr("-*+/<>=!?&%$:", s[i]) && s[i] ? 1 : klass(s[i]); };
    int c = b < n && k(b) == 1 ? 1 : b && k(b - 1) == 1 ? 1 : b < n ? k(b) : k(b - 1);
    while (b && k(b - 1) == c) b--;
    while (e < n && k(e) == c) e++;
    return {{p.line, b}, {p.line, e}};
}

// ---------------------------------------------------------------- editing

// make(cursor) returns {edit, caret offset inside the new text or -1 for its end}.
template <class F> void Editor::editEach(Document::Kind kind, F make) {
    std::vector<Edit> edits;
    std::vector<std::pair<int, int>> sel;  // anchor and head offsets into the new text
    for (auto& c : cursors) {
        auto r = make(c);
        if (!edits.empty() && r.edit.range.start < edits.back().range.end) r.edit.range.start = edits.back().range.end;
        if (r.edit.range.end < r.edit.range.start) r.edit.range.end = r.edit.range.start;
        int n = (int)r.edit.text.size();
        int h = r.head < 0 ? n : r.head;
        sel.push_back({r.anchor < 0 ? h : r.anchor, h});
        edits.push_back(std::move(r.edit));
    }
    std::vector<std::string> texts;
    for (auto& e : edits) texts.push_back(e.text);
    doc->beginGroup(cursors, kind);
    auto out = doc->apply(std::move(edits));
    auto at = [&](size_t i, int off) {
        Pos p = out[i].start;
        for (int k = 0; k < off; k++) if (texts[i][k] == '\n') { p.line++; p.col = 0; } else p.col++;
        return p;
    };
    for (size_t i = 0; i < cursors.size(); i++) cursors[i] = {at(i, sel[i].first), at(i, sel[i].second), -1};
    normalize();
    doc->endGroup(cursors);
}
struct Made { Edit edit; int head = -1, anchor = -1; };

void Editor::applyEdits(std::vector<Edit> edits) {
    std::sort(edits.begin(), edits.end(), [](auto& a, auto& b) { return a.range.start != b.range.start ? a.range.start < b.range.start : a.range.end < b.range.end; });
    std::vector<Edit> ok;
    for (auto& e : edits) {
        e.range.start = doc->clamp(e.range.start);
        e.range.end = std::max(doc->clamp(e.range.end), e.range.start);
        if (ok.empty() || e.range.start >= ok.back().range.end) ok.push_back(std::move(e));
    }
    if (ok.empty()) return;
    doc->breakUndo();
    doc->beginGroup(cursors);
    doc->apply(std::move(ok));
    normalize();
    doc->endGroup(cursors);
}
bool Editor::inStringOrComment(Pos p) const {
    for (auto& t : doc->tokens(p.line))
        if (t.start < p.col && p.col <= t.start + t.len && (t.kind == Tok::String || t.kind == Tok::Comment))
            return t.kind == Tok::Comment || p.col < t.start + t.len;
    return false;
}
void Editor::insertRaw(const std::string& t) {
    editEach(Document::Other, [&](const Cursor& c) { return Made{{c.range(), t}}; });
}
void Editor::type(const std::string& t) {
    static const std::map<std::string, std::string> pairs = {{"(", ")"}, {"[", "]"}, {"{", "}"}, {"\"", "\""}, {"'", "'"}, {"`", "`"}, {"$", "$"}};
    bool lisp = doc->lang->family == Lang::Lisp;
    auto pair = pairs.find(t);
    bool usePair = opt.autoClose && pair != pairs.end() && !(lisp && (t == "'" || t == "`")) && !(t == "`" && doc->lang->id != "javascript" && doc->lang->id != "typescript" && doc->lang->id != "markdown");
    bool tex = doc->lang->family == Lang::Tex;
    if (tex ? t == "'" || t == "`" || t == "\"" : t == "$") usePair = false;
    if (doc->lang->family == Lang::Plain && (t == "'" || t == "\"")) usePair = false;
    bool blank = !t.empty() && (t[0] == ' ' || t[0] == '\t');
    if (blank) doc->breakUndo();
    editEach(Document::Typing, [&](const Cursor& c) -> Made {
        auto& s = doc->line(c.head.line);
        int col = c.head.col;
        char next = col < (int)s.size() ? s[col] : 0, prev = col ? s[col - 1] : 0;
        if (tex && opt.autoClose && !c.hasSelection() && t.size() == 1) {
            // \left( gets \right), \[ gets \], and typing those closers moves past them.
            std::string before = s.substr(0, col), after = s.substr(col);
            bool slash = prev == '\\' && (col < 2 || s[col - 2] != '\\'), room = after.empty() || strchr(" \t)]}$,.&\\", after[0]);
            if (strchr("([{", t[0]) && room) {
                std::string shut = t == "(" ? ")" : t == "[" ? "]" : "}";
                if (t != "{" && endsWith(before, "\\left")) return {{c.range(), t + "\\right" + shut}, 1};
                if (slash && endsWith(before, "\\left\\")) return {{c.range(), t + "\\right\\" + shut}, 1};
                if (slash) return {{c.range(), t + "\\" + shut}, 1};
            }
            if (strchr(")]}", t[0])) {
                if (endsWith(before, "\\right\\") && startsWith(after, "\\right\\" + t)) return {{{c.head, {c.head.line, col + 8}}, t}};
                if (slash && startsWith(after, "\\" + t)) return {{{c.head, {c.head.line, col + 2}}, t}};
                if (endsWith(before, "\\right") && startsWith(after, "\\right" + t)) return {{{c.head, {c.head.line, col + 7}}, t}};
            }
        }
        if (usePair && c.hasSelection()) {
            std::string in = doc->slice(c.range());
            return {{c.range(), t + in + pair->second}, 1 + (int)in.size(), 1};
        }
        if (!c.hasSelection() && opt.autoClose && t.size() == 1 && strchr(tex ? ")]}$" : ")]}\"'`", t[0]) && next == t[0]) {
            // Type over an existing closer when it is balanced.
            bool over = true;
            if (strchr(")]}", t[0])) over = matchBracket({c.head.line, col}).has_value() || (tex && std::count(s.begin(), s.begin() + col, t == ")" ? '(' : t == "]" ? '[' : '{') > std::count(s.begin(), s.begin() + col, t[0]));
            else over = prev != '\\';
            if (over) return {{{c.head, {c.head.line, col + 1}}, t}};
        }
        if (usePair && !c.hasSelection()) {
            // {{ in an f-string is a brace as text, so the closing one that was added goes away again
            if (t == "{" && prev == '{' && doc->braceAt(c.head) == Document::Brace::Doubled) return {{{c.head, {c.head.line, col + (next == '}')}}, t}};
            bool room = !next || strchr(" \t)]};,:>", next);
            bool quote = t == "\"" || t == "'" || t == "`";
            if (quote) room = room && !isWordByte(prev) && prev != t[0] && prev != '\\' && !inStringOrComment(c.head);
            if (quote && doc->lang->family == Lang::Python && prev && strchr("rbfuRBFU", prev) && (col < 2 || !isWordByte(s[col - 2]))) room = !next || strchr(" \t)]},:", next);
            if (!quote && inStringOrComment(c.head)) room = t == "{" && (room || strchr("\"'", next)) && doc->braceAt(c.head) == Document::Brace::Code;
            if (room) return {{c.range(), t + pair->second}, 1};
        }
        if (t == "}" && !c.hasSelection() && opt.autoIndent && doc->lang->family == Lang::CLike) {
            size_t f = s.find_first_not_of(" \t");
            if (f == std::string::npos || (int)f >= col) {  // closing brace on a blank line lines up with its opener
                int depth = 0;
                for (int l = c.head.line - 1; l >= 0 && l > c.head.line - 5000; l--) {
                    auto& tk = doc->tokens(l);
                    for (size_t k = tk.size(); k-- > 0;) {
                        if (tk[k].kind != Tok::Bracket) continue;
                        char b = doc->line(l)[tk[k].start];
                        if (b == '}') depth++;
                        else if (b == '{' && depth-- == 0) {
                            auto& o = doc->line(l);
                            return {{{{c.head.line, 0}, c.head}, o.substr(0, std::min(o.find_first_not_of(" \t"), o.size())) + "}"}};
                        }
                    }
                }
            }
        }
        return {{c.range(), t}};
    });
    if (tex && t == "}" && opt.autoClose) closeEnvironment();
}
void Editor::insertSnippet(int before, const std::string& body, const SnippetVars& vars) {
    fill_ = {};
    doc->breakUndo();
    std::vector<Edit> edits;
    std::vector<Snippet> made;
    const std::string unit = indentUnit();
    for (auto& k : cursors) {
        Range r = k.range();
        if (!k.hasSelection()) r.start.col = std::max(0, r.start.col - before);
        auto& line = doc->line(r.start.line);
        const std::string indent = line.substr(0, std::min({line.find_first_not_of(" \t"), line.size(), (size_t)r.start.col}));
        // Lines after the first start where this one does, and a tab stands for one step.
        std::string text;
        for (char ch : body) { if (ch == '\r') continue; if (ch == '\t') text += unit; else text += ch; if (ch == '\n') for (char i : indent) text += i; }
        made.push_back(parseSnippet(text, vars));
        edits.push_back({r, made.back().text});
    }
    doc->beginGroup(cursors);
    auto at = doc->apply(std::move(edits));
    Fill f;
    std::vector<Cursor> ends;
    for (size_t i = 0; i < made.size(); i++) {
        auto place = [&](int off) {
            Pos p = at[i].start;
            for (int k = 0; k < off; k++) if (made[i].text[k] == '\n') { p.line++; p.col = 0; } else p.col++;
            return p;
        };
        for (auto& s : made[i].stops) f.stops.push_back({s.number, {place(s.from), place(s.to)}});
        ends.push_back(Cursor::at(at[i].end));
    }
    for (auto& s : f.stops) if (s.first && std::find(f.order.begin(), f.order.end(), s.first) == f.order.end()) f.order.push_back(s.first);
    std::sort(f.order.begin(), f.order.end());
    f.order.push_back(0);
    f.choices = made[0].choices;
    fill_ = std::move(f);
    cursors = ends;
    primary = std::min(primary, (int)cursors.size() - 1);
    toStop();
    doc->endGroup(cursors);
}
void Editor::toStop() {
    std::vector<Cursor> to;
    const int now = fill_.order[fill_.at];
    for (auto& [n, r] : fill_.stops) if (n == now) to.push_back({doc->clamp(r.start), doc->clamp(r.end), -1});
    if (!to.empty()) { cursors = to; primary = 0; normalize(); }
    if (!now) fill_ = {};
}
void Editor::nextStop(int dir) {
    if (fill_.order.empty()) return;
    fill_.at = std::clamp(fill_.at + dir, 0, (int)fill_.order.size() - 1);
    doc->breakUndo();
    toStop();
}
bool Editor::inSnippet() const {
    if (fill_.order.empty()) return false;
    for (auto& [n, r] : fill_.stops) if (r.start <= main().lo() && main().hi() <= r.end) return true;
    return false;
}
const std::vector<std::string>* Editor::stopChoices() const {
    if (!fill_.order.empty()) for (auto& [n, list] : fill_.choices) if (n == fill_.order[fill_.at]) return &list;
    return nullptr;
}
void Editor::replaceBefore(int bytes, const std::string& text) {
    doc->breakUndo();
    editEach(Document::Other, [&](const Cursor& c) { return Made{{{{c.head.line, std::max(0, c.head.col - bytes)}, c.head}, text}}; });
}
void Editor::reindentLisp() {
    doc->breakUndo();
    doc->beginGroup(cursors);
    for (int l = 0; l < doc->lineCount(); l++) {
        auto& s = doc->line(l);
        size_t f = s.find_first_not_of(" \t");
        if (f == std::string::npos) { if (!s.empty() && !inStringOrComment({l, (int)s.size()})) doc->apply({{{{l, 0}, {l, (int)s.size()}}, ""}}); continue; }
        auto& tk = doc->tokens(l);
        if (!tk.empty() && tk[0].start == 0 && (tk[0].kind == Tok::String || tk[0].kind == Tok::Comment)) continue;  // inside a string or block comment
        int want = l ? lispIndent({l, 0}) : 0;
        if (want != (int)f) doc->apply({{{{l, 0}, {l, (int)f}}, std::string(want, ' ')}});
    }
    normalize();
    doc->endGroup(cursors);
}
std::string Editor::copyText(bool& linewise) const {
    std::string out;
    linewise = std::none_of(cursors.begin(), cursors.end(), [](auto& c) { return c.hasSelection(); });
    if (linewise) {
        for (int l : selectedLines()) out += doc->line(l) + "\n";
        return out;
    }
    for (auto& c : cursors) {
        if (!c.hasSelection()) continue;
        if (!out.empty()) out += '\n';
        out += doc->slice(c.range());
    }
    return out;
}
void Editor::cut() {
    bool any = std::any_of(cursors.begin(), cursors.end(), [](auto& c) { return c.hasSelection(); });
    if (!any) return deleteLines();
    doc->breakUndo();
    editEach(Document::Other, [&](const Cursor& c) { return Made{{c.range(), ""}}; });
}
void Editor::paste(const std::string& raw, bool linewise) {
    std::string t;
    for (size_t i = 0; i < raw.size(); i++) {
        if (raw[i] == '\r') { t += '\n'; if (i + 1 < raw.size() && raw[i + 1] == '\n') i++; }
        else if (raw[i]) t += raw[i];
    }
    if (t.empty()) return;
    bool sel = std::any_of(cursors.begin(), cursors.end(), [](auto& c) { return c.hasSelection(); });
    if (linewise && !sel && endsWith(t, "\n")) {
        std::vector<Edit> e;
        for (int l : selectedLines()) e.push_back({{{l, 0}, {l, 0}}, t});
        return applyEdits(e);
    }
    std::string body = t;
    if (endsWith(body, "\n")) body.pop_back();
    auto parts = split(body, '\n');
    size_t i = 0;
    bool spread = cursors.size() > 1 && parts.size() == cursors.size();
    editEach(Document::Other, [&](const Cursor& c) { return Made{{c.range(), spread ? parts[i++] : t}}; });
}

int Editor::lispIndent(Pos p) const {
    // Find the innermost open paren before p and align with it.
    int depth = 0;
    for (int l = p.line; l >= 0 && l > p.line - 2000; l--) {
        auto& tk = doc->tokens(l);
        for (size_t k = tk.size(); k-- > 0;) {
            if (tk[k].kind != Tok::Bracket || (l == p.line && tk[k].start >= p.col)) continue;
            auto& s = doc->line(l);
            if (s[tk[k].start] == ')') { depth++; continue; }
            if (depth-- > 0) continue;
            int open = tk[k].start, col = visualColumn(s, open, opt.tabSize);
            size_t e = open + 1;
            while (e < s.size() && !strchr(" \t()", s[e])) e++;
            std::string head = lower(std::string_view(s).substr(open + 1, e - open - 1));
            bool quoted = open && strchr("'`", s[open - 1]);
            if (head.empty() || quoted || !isalpha((unsigned char)head[0]) ) return col + 1;
            // Special forms indent their body by two, calls align with the first argument.
            static const std::unordered_set<std::string> call = {"and", "or", "not", "setf", "setq", "psetf", "if", "return", "return-from", "funcall", "apply", "error", "warn", "signal", "assert", "check-type", "values", "incf", "decf", "push", "pop", "pushnew", "cond"};
            bool special = !call.count(head) && (doc->lang->keywords.count(head) || startsWith(head, "def") || startsWith(head, "with-") || startsWith(head, "do-"));
            size_t arg = s.find_first_not_of(" \t", e);
            int limit = l == p.line ? p.col : (int)s.size();
            if (!special && arg != std::string::npos && (int)arg < limit && s[arg] != ';') return visualColumn(s, arg, opt.tabSize);
            return col + (special ? 2 : 1);
        }
    }
    return 0;
}
// The name in "\begin{name" at the end of a text, or nothing.
static std::string beginName(const std::string& s) {
    size_t b = s.rfind("\\begin{");
    if (b == s.npos || (b && s[b - 1] == '\\')) return "";
    std::string n = s.substr(b + 7);
    return n.find_first_of("{}[]\\ \t") == n.npos ? n : "";
}
// Whether the innermost environment around a line is a plain list.
static bool listAround(const Document& d, int line) {
    int depth = 0;
    for (int l = line - 1; l >= 0 && l > line - 2000; l--) {
        auto& s = d.line(l);
        for (size_t i = s.size(); i-- > 0;) {
            if (s.compare(i, 5, "\\end{") == 0) depth++;
            else if (s.compare(i, 7, "\\begin{") == 0 && depth-- == 0) return s.compare(i, 15, "\\begin{itemize}") == 0 || s.compare(i, 17, "\\begin{enumerate}") == 0;
        }
    }
    return false;
}
bool Editor::closeEnvironment() {
    if (doc->lang->family != Lang::Tex) return false;
    std::vector<std::string> names;
    for (auto& c : cursors) {
        auto& s = doc->line(c.head.line);
        std::string n = c.head.col && s[c.head.col - 1] == '}' ? beginName(s.substr(0, c.head.col - 1)) : "";
        bool shown = !n.empty() && !c.hasSelection() && trim(s.substr(c.head.col)).empty();
        for (auto& t : doc->tokens(c.head.line)) if (t.start < c.head.col && c.head.col <= t.start + t.len && (t.kind == Tok::Comment || t.kind == Tok::String)) shown = false;
        if (shown) {
            // Only when one is missing.
            int open = 0;
            std::string b = "\\begin{" + n + "}", e = "\\end{" + n + "}";
            for (int l = 0; l < doc->lineCount(); l++) {
                auto& x = doc->line(l);
                if (x.find('{') == x.npos) continue;
                size_t stop = x.size();
                for (size_t i = 0; (i = x.find('%', i)) != x.npos; i++) if (!i || x[i - 1] != '\\') { stop = i; break; }
                for (size_t i = 0; (i = x.find(b, i)) < stop; i += b.size()) open++;
                for (size_t i = 0; (i = x.find(e, i)) < stop; i += e.size()) open--;
            }
            shown = open > 0;
        }
        names.push_back(shown ? n : "");
    }
    if (std::all_of(names.begin(), names.end(), [](auto& n) { return n.empty(); })) return false;
    doc->breakUndo();
    size_t i = 0;
    editEach(Document::Other, [&](const Cursor& c) -> Made {
        std::string n = names[i++];
        auto& s = doc->line(c.head.line);
        return {{{c.head, c.head}, n.empty() ? "" : "\n" + s.substr(0, std::min(s.find_first_not_of(" \t"), s.size())) + "\\end{" + n + "}"}, 0};
    });
    return true;
}
void Editor::newline() {
    if (doc->lang->family == Lang::Tex && opt.autoClose && cursors.size() == 1 && !main().hasSelection()) {
        // Enter inside the braces of \begin{name} finishes the environment.
        Pos h = main().head;
        auto& s = doc->line(h.line);
        if (h.col < (int)s.size() && s[h.col] == '}' && !beginName(s.substr(0, h.col)).empty()) setCursor({h.line, h.col + 1});
        closeEnvironment();
    }
    doc->breakUndo();
    std::string unit = indentUnit();
    editEach(Document::Other, [&](const Cursor& c) -> Made {
        Pos p = c.lo();
        auto& s = doc->line(p.line);
        std::string ind;
        if (opt.autoIndent) ind = s.substr(0, std::min<size_t>(std::min(s.find_first_not_of(" \t"), s.size()), p.col));
        auto fam = doc->lang->family;
        Pos end = c.hi();
        auto& es = doc->line(end.line);
        if (opt.autoIndent && fam == Lang::Lisp && !inStringOrComment(p)) {
            while (end.col < (int)es.size() && es[end.col] == ' ') end.col++;
            return {{{p, end}, "\n" + std::string(lispIndent(p), ' ')}};
        }
        if (opt.autoIndent && fam != Lang::Plain && fam != Lang::Markdown) {
            int k = p.col;
            while (k && (s[k - 1] == ' ' || s[k - 1] == '\t')) k--;
            char prev = k ? s[k - 1] : 0, next = end.col < (int)es.size() ? es[end.col] : 0;
            bool quiet = inStringOrComment({p.line, k});
            bool open = prev && strchr("{[(", prev) && !quiet;
            bool colon = fam == Lang::Python && prev == ':' && !quiet;
            if (open && next && ((prev == '{' && next == '}') || (prev == '[' && next == ']') || (prev == '(' && next == ')'))) {
                std::string t = "\n" + ind + unit;
                return {{{p, end}, t + "\n" + ind}, (int)t.size()};
            }
            if (fam == Lang::Tex && !quiet && p == c.hi()) {
                std::string h = s.substr(0, p.col), body = trim(h), name = beginName(h.substr(0, h.empty() ? 0 : h.size() - 1));
                if (endsWith(h, "}") && (name == "itemize" || name == "enumerate")) return {{{p, end}, "\n" + ind + unit + "\\item "}};
                if (body == "\\item" && trim(s.substr(p.col)).empty()) return {{{{p.line, 0}, {p.line, (int)s.size()}}, ind}};  // an empty item ends the list
                if (startsWith(body, "\\item ") && listAround(*doc, p.line)) return {{{p, end}, "\n" + ind + "\\item "}};
            }
            bool env = false;
            if (fam == Lang::Tex && !quiet) {
                std::string h = s.substr(0, p.col);
                size_t at = h.rfind("\\begin{");
                env = at != h.npos && h.find("\\end{", at) == h.npos && h.compare(at, 16, "\\begin{document}") != 0;
            }
            if (open || colon || env) ind += unit;
            else if (fam == Lang::Python && !quiet) {
                std::string w = trim(s.substr(0, p.col));
                w = w.substr(0, w.find_first_of(" ("));
                if ((w == "return" || w == "pass" || w == "break" || w == "continue" || w == "raise") && endsWith(ind, unit)) ind.resize(ind.size() - unit.size());
            }
        }
        return {{{p, end}, "\n" + ind}};
    });
}
void Editor::insertLine(bool above) {
    for (auto& c : cursors) {
        int l = c.head.line;
        if (above && l > 0) l--;
        c = Cursor::at(above && c.head.line == 0 ? Pos{0, 0} : Pos{l, (int)doc->line(l).size()});
        if (above && c.head.line == 0 && c.head.col == 0 && l == 0) c.want = -2;
    }
    if (above && cursors[0].want == -2 && cursors.size() == 1) {
        auto& s = doc->line(0);
        std::string ind = s.substr(0, std::min(s.find_first_not_of(" \t"), s.size()));
        doc->breakUndo();
        editEach(Document::Other, [&](const Cursor& c) { return Made{{c.range(), ind + "\n"}, (int)ind.size()}; });
        return;
    }
    normalize();
    newline();
}
void Editor::backspace(Unit unit) {
    if (unit != Char) doc->breakUndo();
    editEach(unit == Char ? Document::Deleting : Document::Other, [&](const Cursor& c) -> Made {
        if (c.hasSelection()) return {{c.range(), ""}};
        Pos p = c.head;
        auto& s = doc->line(p.line);
        if (unit == LineEdge) return {{{p.col ? Pos{p.line, 0} : movePos(p, Char, -1), p}, ""}};
        if (unit == Char && p.col) {
            char a = s[p.col - 1], b = p.col < (int)s.size() ? s[p.col] : 0;
            if (opt.autoClose && b && ((a == '(' && b == ')') || (a == '[' && b == ']') || (a == '{' && b == '}') || (a == '"' && b == '"') || (a == '$' && b == '$' && doc->lang->family == Lang::Tex) || (a == '\'' && b == '\'')))
                return {{{{p.line, p.col - 1}, {p.line, p.col + 1}}, ""}};
            if (opt.insertSpaces && a == ' ' && s.find_first_not_of(' ') >= (size_t)p.col && doc->lang->family != Lang::Lisp)
                return {{{{p.line, (p.col - 1) / opt.tabSize * opt.tabSize}, p}, ""}};
        }
        return {{{movePos(p, unit, -1), p}, ""}};
    });
}
void Editor::del(Unit unit) {
    if (unit != Char) doc->breakUndo();
    editEach(unit == Char ? Document::Deleting : Document::Other, [&](const Cursor& c) -> Made {
        if (c.hasSelection()) return {{c.range(), ""}};
        Pos p = c.head, e = movePos(p, unit, 1);
        if (e == p) e = movePos(p, Char, 1);
        return {{{p, e}, ""}};
    });
}
std::vector<int> Editor::selectedLines() const {
    std::vector<int> r;
    for (auto& c : cursors) {
        int e = c.hi().line;
        if (c.hasSelection() && c.hi().col == 0 && e > c.lo().line) e--;
        e = foldedTo(e);
        for (int l = c.lo().line; l <= e; l++) if (r.empty() || r.back() < l) r.push_back(l);
    }
    return r;
}
// Length of what Tab moves past at a position, 0 for an ordinary Tab.
static int tabOutLength(const Document& d, Pos p) {
    auto& s = d.line(p.line);
    size_t first = s.find_first_not_of(" \t");
    if (first == std::string::npos || (int)first >= p.col || p.col >= (int)s.size()) return 0;  // indentation and line ends
    if (d.lang->family == Lang::Tex) {
        std::string rest = s.substr(p.col, 16);
        size_t n = startsWith(rest, "\\right") ? 6 : 0;
        if (n < rest.size() && rest[n] == '\\' && n + 1 < rest.size() && strchr(")]}", rest[n + 1])) return (int)n + 2;
        if (n && n < rest.size() && strchr(")]}.|>", rest[n])) return (int)n + 1;
        if (startsWith(rest, "$$")) return 2;
        if (rest[0] == '$') return 1;
    }
    if (strchr(")]}\"'`", s[p.col])) return 1;
    // Punctuation only right after something, so that Tab can still line up a column of "=".
    return strchr(">:=.,;", s[p.col]) && !strchr(" \t", s[p.col - 1]) ? 1 : 0;
}
bool Editor::tabOut() {
    for (auto& c : cursors) if (c.hasSelection() || !tabOutLength(*doc, c.head)) return false;
    doc->breakUndo();
    for (auto& c : cursors) c = Cursor::at({c.head.line, c.head.col + tabOutLength(*doc, c.head)});
    normalize();
    return true;
}
void Editor::tab() {
    if (opt.tabOut && tabOut()) return;
    bool multi = std::any_of(cursors.begin(), cursors.end(), [](auto& c) { return c.lo().line != c.hi().line; });
    if (multi) return indentLines(1);
    editEach(Document::Typing, [&](const Cursor& c) -> Made {
        if (!opt.insertSpaces) return {{c.range(), "\t"}};
        int col = visualColumn(doc->line(c.lo().line), c.lo().col, opt.tabSize);
        return {{c.range(), std::string(opt.tabSize - col % opt.tabSize, ' ')}};
    });
}
void Editor::indentLines(int dir) {
    std::vector<Edit> e;
    for (int l : selectedLines()) {
        auto& s = doc->line(l);
        if (dir > 0) { if (!s.empty()) e.push_back({{{l, 0}, {l, 0}}, indentUnit()}); continue; }
        int k = 0, w = 0;
        while (k < (int)s.size() && w < opt.tabSize && (s[k] == ' ' || s[k] == '\t')) { w += s[k] == '\t' ? opt.tabSize : 1; k++; }
        if (k) e.push_back({{{l, 0}, {l, k}}, ""});
    }
    applyEdits(e);
}
void Editor::toggleComment(std::optional<bool> add) {
    std::string m = doc->langAt(main().head.line)->lineComment;
    if (m.empty()) return doc->langAt(main().head.line)->blockOpen.empty() ? void() : toggleBlockComment();
    auto lines = selectedLines();
    bool all = true, any = false;
    size_t col = std::string::npos;
    std::string probe = doc->lang->family == Lang::Lisp ? ";" : m;
    for (int l : lines) {
        auto& s = doc->line(l);
        size_t f = s.find_first_not_of(" \t");
        if (f == std::string::npos) continue;
        any = true;
        col = std::min(col, f);
        all &= s.compare(f, probe.size(), probe) == 0;
    }
    std::vector<Edit> e;
    bool adding = add.value_or(!(any && all));
    for (int l : lines) {
        auto& s = doc->line(l);
        size_t f = s.find_first_not_of(" \t");
        if (f == std::string::npos) { if (!any && adding) e.push_back({{{l, (int)s.size()}, {l, (int)s.size()}}, m + " "}); continue; }
        if (adding) e.push_back({{{l, (int)col}, {l, (int)col}}, m + " "});
        else if (s.compare(f, probe.size(), probe) == 0) {
            size_t n = f + probe.size();
            if (doc->lang->family == Lang::Lisp) while (n < s.size() && s[n] == ';') n++;
            if (n < s.size() && s[n] == ' ') n++;
            e.push_back({{{l, (int)f}, {l, (int)n}}, ""});
        }
    }
    applyEdits(e);
}
void Editor::toggleBlockComment() {
    const Lang* lang = doc->langAt(main().head.line);
    std::string o = lang->blockOpen, z = lang->blockClose;
    if (o.empty()) return toggleComment();
    std::vector<Edit> e;
    for (auto& c : cursors) {
        std::string t = doc->slice(c.range());
        Pos a = c.lo(), b = c.hi();
        auto &ls = doc->line(a.line), &rs = doc->line(b.line);
        if (startsWith(t, o) && endsWith(t, z) && t.size() >= o.size() + z.size()) {
            e.push_back({{a, {a.line, a.col + (int)o.size()}}, ""});
            e.push_back({{{b.line, b.col - (int)z.size()}, b}, ""});
        } else if (a.col > (int)o.size() && ls.compare(a.col - o.size() - 1, o.size() + 1, o + " ") == 0 && rs.compare(b.col, z.size() + 1, " " + z) == 0) {
            e.push_back({{{a.line, a.col - (int)o.size() - 1}, a}, ""});
            e.push_back({{b, {b.line, b.col + (int)z.size() + 1}}, ""});
        } else {
            e.push_back({{a, a}, o + " "});
            e.push_back({{b, b}, " " + z});
        }
    }
    auto keep = cursors;
    if (keep.size() == 1 && !keep[0].hasSelection() && e.size() == 2 && !e[0].text.empty()) {
        Pos p = keep[0].head;
        applyEdits({{{p, p}, o + "  " + z}});
        setCursor({p.line, p.col + (int)o.size() + 1});
        return;
    }
    applyEdits(e);
}
// Groups of consecutive selected lines as [first, last].
static std::vector<std::pair<int, int>> blocks(const std::vector<int>& l) {
    std::vector<std::pair<int, int>> r;
    for (int i : l) if (!r.empty() && r.back().second == i - 1) r.back().second = i; else r.push_back({i, i});
    return r;
}
void Editor::moveLines(int dir) {
    auto bs = blocks(selectedLines());
    if (dir < 0 ? bs.front().first == 0 : bs.back().second == doc->lineCount() - 1) return;
    if (doc->notebook) for (auto& [a, b] : bs) if (Notebook::marker(doc->line(dir < 0 ? a - 1 : b + 1))) return;
    std::vector<Fold> moved;  // stay closed on the way
    for (auto& [a, b] : bs) {
        const int next = dir < 0 ? a - 1 : b + 1;
        if (auto* f = foldOver(next)) foldLine(f->from, false, true); else foldLine(next, false, true);
        for (auto& f : folds_) if (f.from >= a && f.to <= b) moved.push_back({f.from + dir, f.to + dir});
    }
    std::vector<Edit> e;
    for (auto& [a, b] : bs) {
        int lo = dir < 0 ? a - 1 : a, hi = dir < 0 ? b : b + 1;
        std::string body = doc->slice({{a, 0}, {b, (int)doc->line(b).size()}});
        const std::string& other = doc->line(dir < 0 ? lo : hi);
        e.push_back({{{lo, 0}, {hi, (int)doc->line(hi).size()}}, dir < 0 ? body + "\n" + other : other + "\n" + body});
    }
    auto after = cursors;
    for (auto& c : after) { c.anchor.line += dir; c.head.line += dir; }
    doc->breakUndo();
    doc->beginGroup(cursors);
    // Neighbouring blocks may share a line, so apply them one at a time.
    for (size_t i = 0; i < e.size(); i++) {
        auto& x = e[dir < 0 ? i : e.size() - 1 - i];
        if (i) {
            auto [a, b] = bs[dir < 0 ? i : e.size() - 1 - i];
            int hi = dir < 0 ? b : b + 1;
            std::string body = doc->slice({{a, 0}, {b, (int)doc->line(b).size()}});
            std::string other = doc->line(dir < 0 ? a - 1 : hi);
            x = {{{dir < 0 ? a - 1 : a, 0}, {hi, (int)doc->line(hi).size()}}, dir < 0 ? body + "\n" + other : other + "\n" + body};
        }
        doc->apply({x});
    }
    cursors = after;
    if (!moved.empty()) { auto v = folds_; v.insert(v.end(), moved.begin(), moved.end()); setFolds(std::move(v)); }
    normalize();
    doc->endGroup(cursors);
}
void Editor::copyLines(int dir) {
    std::vector<Edit> e;
    auto after = cursors;
    auto bs = blocks(selectedLines());
    for (auto& [a, b] : bs) {
        std::string body = doc->slice({{a, 0}, {b, (int)doc->line(b).size()}});
        Pos at{b, (int)doc->line(b).size()};
        e.push_back({{at, at}, "\n" + body});
    }
    for (auto& c : after) {
        int shift = 0;
        for (auto& [a, b] : bs) if (c.lo().line >= a && (c.lo().line > b || dir > 0)) shift += b - a + 1;
        c.anchor.line += shift; c.head.line += shift;
    }
    doc->breakUndo();
    doc->beginGroup(cursors);
    doc->apply(e);
    cursors = after;
    normalize();
    doc->endGroup(cursors);
}
void Editor::deleteLines() {
    std::vector<Edit> e;
    std::vector<Cursor> after;
    int gone = 0;
    for (auto& [a, b] : blocks(selectedLines())) {
        Range r{{a, 0}, {b + 1, 0}};
        if (b + 1 >= doc->lineCount()) r = {a ? Pos{a - 1, (int)doc->line(a - 1).size()} : Pos{0, 0}, doc->end()};
        e.push_back({r, ""});
        int want = visualColumn(doc->line(main().head.line), main().head.col, opt.tabSize);
        after.push_back({{a - gone, want}, {a - gone, want}, -1});
        gone += b - a + 1;
    }
    doc->breakUndo();
    doc->beginGroup(cursors);
    doc->apply(e);
    for (auto& c : after) {
        c.head = doc->clamp({c.head.line, 0});
        if (doc->notebook && c.head.line && Notebook::marker(doc->line(c.head.line))) c.head.line--;
        c.head.col = (int)byteFromVisual(doc->line(c.head.line), c.anchor.col, opt.tabSize);
        c.anchor = c.head;
    }
    cursors = after;
    primary = 0;
    normalize();
    doc->endGroup(cursors);
}
void Editor::joinLines() {
    std::vector<Edit> e;
    for (auto& c : cursors) {
        int a = c.lo().line, b = std::max(c.hi().line, a + 1);
        for (int l = a; l < b && l + 1 < doc->lineCount(); l++) {
            auto &s = doc->line(l), &n = doc->line(l + 1);
            size_t k = s.find_last_not_of(" \t"), f = std::min(n.find_first_not_of(" \t"), n.size());
            int end = k == std::string::npos ? 0 : (int)k + 1;
            if (!e.empty() && Pos{l, end} < e.back().range.end) continue;
            e.push_back({{{l, end}, {l + 1, (int)f}}, end && f < n.size() ? " " : ""});
        }
    }
    applyEdits(e);
}
void Editor::transformCase(int mode) {
    std::vector<Edit> e;
    for (auto& c : cursors) {
        Range r = c.hasSelection() ? c.range() : wordAt(c.head);
        std::string t = doc->slice(r);
        bool start = true;
        for (char& ch : t) {
            unsigned char u = ch;
            if (u < 0x80) ch = mode == 0 || (mode == 2 && !start) ? (char)tolower(u) : (char)toupper(u);
            start = !isWordByte(u);
        }
        e.push_back({r, t});
    }
    auto keep = cursors;
    applyEdits(e);
    cursors = keep;
    normalize();
}
void Editor::trimTrailing() {
    std::vector<Edit> e;
    for (int l = 0; l < doc->lineCount(); l++) {
        auto& s = doc->line(l);
        size_t k = s.find_last_not_of(" \t");
        size_t end = k == std::string::npos ? 0 : k + 1;
        if (end < s.size()) e.push_back({{{l, (int)end}, {l, (int)s.size()}}, ""});
    }
    if (!e.empty()) applyEdits(e);
}
void Editor::sortLines(bool desc) {
    std::vector<Edit> e;
    for (auto& [a, b] : blocks(selectedLines())) {
        std::vector<std::string> v;
        for (int l = a; l <= b; l++) v.push_back(doc->line(l));
        std::stable_sort(v.begin(), v.end());
        if (desc) std::reverse(v.begin(), v.end());
        std::string t;
        for (auto& s : v) t += (&s == &v[0] ? "" : "\n") + s;
        e.push_back({{{a, 0}, {b, (int)doc->line(b).size()}}, t});
    }
    applyEdits(e);
}
void Editor::undo() { leaveSnippet(); if (doc->undo(cursors)) { primary = (int)cursors.size() - 1; normalize(); } }
void Editor::redo() { leaveSnippet(); if (doc->redo(cursors)) { primary = (int)cursors.size() - 1; normalize(); } }

// ---------------------------------------------------------------- multiple cursors

void Editor::addCursorVertical(int dir) {
    pushHistory();
    auto& edge = dir < 0 ? cursors.front() : cursors.back();
    int want = edge.want, row = rowAt(edge.head) + dir;
    if (row < 0 || row >= wrap.top(doc->lineCount())) return;
    Cursor c = Cursor::at(rowsFrom(edge.head, dir, want));
    c.want = want;
    cursors.push_back(c);
    primary = (int)cursors.size() - 1;
    normalize();
}
void Editor::addNextMatch() {
    if (!main().hasSelection()) {
        pushHistory();
        for (auto& c : cursors) if (!c.hasSelection()) { Range r = wordAt(c.head); c = {r.start, r.end, -1}; }
        normalize();
        return;
    }
    std::string q = doc->slice(main().range());
    if (q.find('\n') != std::string::npos) return;
    Finder f(q, {true, false, false});
    Pos from = cursors[primary].hi();
    int n = doc->lineCount();
    for (int k = 0; k <= n; k++) {
        int l = (from.line + k) % n;
        size_t s, e, at = k ? 0 : from.col;
        while (f.next(doc->line(l), at, s, e)) {
            Range r{{l, (int)s}, {l, (int)e}};
            if (std::none_of(cursors.begin(), cursors.end(), [&](auto& c) { return c.range() == r; })) {
                pushHistory();
                cursors.push_back({r.start, r.end, -1});
                primary = (int)cursors.size() - 1;
                normalize();
                return;
            }
            at = e;
        }
    }
}
void Editor::selectAllMatches() {
    Range r = main().hasSelection() ? main().range() : wordAt(main().head);
    std::string q = doc->slice(r);
    if (q.empty() || q.find('\n') != std::string::npos) return;
    auto all = findAll(Finder(q, {true, !main().hasSelection(), false}));
    if (all.empty()) return;
    pushHistory();
    cursors.clear();
    primary = 0;
    for (auto& m : all) { if (m == r) primary = (int)cursors.size(); cursors.push_back({m.start, m.end, -1}); }
}
void Editor::cursorsAtLineEnds() {
    pushHistory();
    std::vector<Cursor> r;
    for (int l : selectedLines()) r.push_back(Cursor::at({l, (int)doc->line(l).size()}));
    cursors = r;
    primary = (int)r.size() - 1;
}
void Editor::columnSelect(Pos a, double ac, Pos h, double hc) {
    std::vector<Cursor> r;
    int from = rowAt(a), to = rowAt(h), step = to < from ? -1 : 1;
    for (int k = from;; k += step) {
        auto [l, row] = wrap.at(k, doc->lineCount());
        Pos x = wrap.pos(*doc, l, row, ac, opt.tabSize), y = wrap.pos(*doc, l, row, hc, opt.tabSize);
        if (x != y || ac == hc || k == from) r.push_back({x, y, -1});
        if (k == to) break;
    }
    cursors = r;
    primary = (int)r.size() - 1;
    normalize();
}

// ---------------------------------------------------------------- brackets

std::optional<Pos> Editor::matchBracket(Pos p, Pos* self) const {
    auto code = [&](int l, int col) {
        for (auto& t : doc->tokens(l)) if (t.start == col) return t.kind == Tok::Bracket;
        return false;
    };
    auto& s = doc->line(p.line);
    int at = -1;
    for (int c : {p.col, p.col - 1}) if (c >= 0 && c < (int)s.size() && strchr("()[]{}", s[c]) && code(p.line, c)) { at = c; break; }
    if (at < 0) return {};
    if (self) *self = {p.line, at};
    const char* all = "()[]{}";
    int k = int(strchr(all, s[at]) - all), dir = k % 2 ? -1 : 1, depth = 0;
    char me = all[k], other = all[k ^ 1];
    for (int l = p.line, seen = 0; l >= 0 && l < doc->lineCount() && seen < 20000; l += dir, seen++) {
        auto& tk = doc->tokens(l);
        auto& t = doc->line(l);
        for (size_t i = 0; i < tk.size(); i++) {
            auto& x = tk[dir > 0 ? i : tk.size() - 1 - i];
            if (x.kind != Tok::Bracket || (l == p.line && (dir > 0 ? x.start < at : x.start > at))) continue;
            if (t[x.start] == me) depth++;
            else if (t[x.start] == other && --depth == 0) return Pos{l, x.start};
        }
    }
    return {};
}
void Editor::jumpBracket() {
    pushHistory();
    for (auto& c : cursors) if (auto m = matchBracket(c.head)) c = Cursor::at(*m);
    normalize();
}
void Editor::expandSelection() {
    expansions_.push_back(cursors);
    auto keep = expansions_;
    for (auto& c : cursors) {
        if (!c.hasSelection()) {
            Range w = wordAt(c.head);
            if (!w.empty() && !trim(doc->slice(w)).empty()) { c = {w.start, w.end, -1}; continue; }
        }
        // Grow to the inside of the enclosing bracket pair, then to the pair itself.
        Pos lo = c.lo(), hi = c.hi();
        int depth = 0;
        bool done = false;
        for (int l = lo.line; l >= 0 && l > lo.line - 5000 && !done; l--) {
            auto tk = doc->tokens(l);
            for (size_t k = tk.size(); k-- > 0 && !done;) {
                if (tk[k].kind != Tok::Bracket || (l == lo.line && tk[k].start >= lo.col)) continue;
                char ch = doc->line(l)[tk[k].start];
                if (strchr(")]}", ch)) { depth++; continue; }
                if (depth-- > 0) continue;
                depth = 0;
                auto m = matchBracket({l, tk[k].start});
                if (!m || *m < hi) continue;
                Pos in{l, tk[k].start + 1};
                if (in == lo && *m == hi) c = {{l, tk[k].start}, {m->line, m->col + 1}, -1};
                else c = {in, *m, -1};
                done = true;
            }
        }
        if (!done) c = {{0, 0}, doc->end(), -1};
    }
    normalize();
    expansions_ = keep;
}
void Editor::shrinkSelection() {
    if (expansions_.empty()) return;
    cursors = expansions_.back();
    expansions_.pop_back();
    primary = (int)cursors.size() - 1;
    normalize();
}

// ---------------------------------------------------------------- find

bool Editor::find(const Finder& f, bool fwd, bool fromStart) {
    if (!f.valid()) return false;
    Pos from = fwd ? (fromStart ? main().lo() : main().hi()) : main().lo();
    int n = doc->lineCount();
    for (int k = 0; k <= n; k++) {
        int l = ((from.line + (fwd ? k : -k)) % n + n) % n;
        auto& s = doc->line(l);
        size_t b, e, at = 0;
        std::optional<Range> hit;
        if (fwd) {
            if (f.next(s, k ? 0 : from.col, b, e)) hit = Range{{l, (int)b}, {l, (int)e}};
        } else {
            while (f.next(s, at, b, e)) {
                if (k == 0 && (int)e > from.col) break;
                hit = Range{{l, (int)b}, {l, (int)e}};
                at = e;
            }
        }
        if (hit) { select(*hit); return true; }
    }
    return false;
}
std::vector<Range> Editor::findAll(const Finder& f, int limit) const {
    std::vector<Range> r;
    if (!f.valid()) return r;
    for (int l = 0; l < doc->lineCount(); l++) {
        size_t b, e, at = 0;
        while (f.next(doc->line(l), at, b, e)) {
            r.push_back({{l, (int)b}, {l, (int)e}});
            if ((int)r.size() >= limit) return r;
            at = e;
        }
    }
    return r;
}
bool Editor::replaceOne(const Finder& f, const std::string& with, bool regex) {
    size_t b, e;
    std::vector<std::pair<int, int>> g;
    Range r = main().range();
    auto& s = doc->line(r.start.line);
    if (r.start.line == r.end.line && !r.empty() && f.next(s, r.start.col, b, e, &g) && (int)b == r.start.col && (int)e == r.end.col) {
        std::string t = regex ? f.expand(with, s, g) : with;
        cursors = {main()};
        primary = 0;
        doc->breakUndo();
        insertRaw(t);
    }
    return find(f, true);
}
int Editor::replaceAll(const Finder& f, const std::string& with, bool regex) {
    std::vector<Edit> e;
    if (!f.valid()) return 0;
    std::vector<std::pair<int, int>> g;
    for (int l = 0; l < doc->lineCount(); l++) {
        size_t b, z, at = 0;
        auto& s = doc->line(l);
        while (f.next(s, at, b, z, &g)) {
            e.push_back({{{l, (int)b}, {l, (int)z}}, regex ? f.expand(with, s, g) : with});
            at = z;
        }
    }
    int n = (int)e.size();
    if (n) applyEdits(std::move(e));
    return n;
}

// ---------------------------------------------------------------- folding

void Editor::setFolds(std::vector<Fold> v) {
    std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.from != b.from ? a.from < b.from : a.to > b.to; });
    v.erase(std::unique(v.begin(), v.end(), [](auto& a, auto& b) { return a.from == b.from; }), v.end());
    folds_ = std::move(v);
    std::vector<std::pair<int, int>> gone;
    for (auto& f : folds_) {
        if (gone.empty() || f.from + 1 > gone.back().second + 1) gone.push_back({f.from + 1, f.to});
        else gone.back().second = std::max(gone.back().second, f.to);
    }
    wrap.hide(*doc, gone);
}
const std::vector<int>& Editor::foldable() {
    if (foldable_.rev != doc->revision || (int)foldable_.ends.size() != doc->lineCount()) foldable_ = {doc->revision, foldEnds(*doc)};
    return foldable_.ends;
}
int Editor::foldedTo(int line) const {
    for (auto& f : folds_) { if (f.from > line) break; if (f.from == line) line = f.to; }
    return line;
}
const Fold* Editor::foldOver(int line) const {
    for (auto& f : folds_) { if (f.from >= line) break; if (f.to >= line) return &f; }
    return nullptr;
}
bool Editor::openFolds() {
    if (folds_.empty()) return false;
    auto v = folds_;
    std::erase_if(v, [&](auto& f) { return std::any_of(cursors.begin(), cursors.end(), [&](auto& c) { return c.head.line > f.from && c.head.line <= f.to; }); });
    if (v.size() == folds_.size()) return false;
    setFolds(std::move(v));
    return true;
}
void Editor::foldLine(int line, bool on, bool inner) {
    auto v = folds_;
    if (on) {
        auto& end = foldable();
        if (line < 0 || line >= (int)end.size() || end[line] <= line) return;
        for (int l = line; l <= (inner ? end[line] : line); l++) if (end[l] > l) v.push_back({l, end[l]});
    } else {
        auto own = std::find_if(v.begin(), v.end(), [&](auto& f) { return f.from == line; });
        if (own == v.end()) return;
        const Fold f = *own;
        std::erase_if(v, [&](auto& x) { return x.from == line || (inner && x.from > f.from && x.from <= f.to); });
    }
    setFolds(std::move(v));
    if (on) for (auto& c : cursors) if (auto* f = foldOver(c.head.line)) c = Cursor::at({f->from, (int)doc->line(f->from).size()});
    normalize();
}
void Editor::fold(Folding what) {
    auto closed = [&](int l) { return std::any_of(folds_.begin(), folds_.end(), [&](auto& f) { return f.from == l; }); };
    if (what == UnfoldAll) return setFolds({});
    if (what == FoldSelection) {
        auto v = folds_;
        for (auto& c : cursors) {
            Pos lo = c.lo(), hi = c.hi();
            if (hi.col == 0 && hi.line > lo.line) hi.line--;
            if (hi.line > lo.line) { v.push_back({lo.line, hi.line}); c = Cursor::at({lo.line, (int)doc->line(lo.line).size()}); }
        }
        setFolds(std::move(v));
        return normalize();
    }
    std::vector<int> lines;
    auto& end = foldable();
    if (what == FoldAll || what == FoldComments) {
        for (int l = 0; l < (int)end.size(); l++) if (end[l] > l && (what == FoldAll || (!doc->tokens(l).empty() && doc->tokens(l)[0].kind == Tok::Comment))) lines.push_back(l);
        auto v = folds_;
        for (int l : lines) v.push_back({l, end[l]});
        setFolds(std::move(v));
        for (auto& c : cursors) if (auto* f = foldOver(c.head.line)) c = Cursor::at({f->from, (int)doc->line(f->from).size()});
        return normalize();
    }
    for (auto& c : cursors) lines.push_back(c.head.line);
    for (int line : lines) {
        if (what == UnfoldHere || what == UnfoldInner || (what == ToggleFold && closed(line))) { foldLine(line, false, what == UnfoldInner); continue; }
        // The smallest part around the line that is not closed yet
        for (int l = line; l >= 0; l--) if (end[l] >= line && end[l] > l && !closed(l)) { foldLine(l, true, what == FoldInner); break; }
    }
}
void Editor::foldLevel(int level) {
    auto& end = foldable();
    auto v = folds_;
    std::vector<int> around;  // where the parts around a line end
    for (int l = 0; l < (int)end.size(); l++) {
        while (!around.empty() && around.back() < l) around.pop_back();
        if (end[l] <= l) continue;
        around.push_back(end[l]);
        if ((int)around.size() == level && std::none_of(cursors.begin(), cursors.end(), [&](auto& c) { return c.head.line > l && c.head.line <= end[l]; })) v.push_back({l, end[l]});
    }
    setFolds(std::move(v));
}
