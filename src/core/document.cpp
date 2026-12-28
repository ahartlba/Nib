#include "document.h"
#include "page.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include "system.h"
#include "text.h"

Pos adjustPos(Pos p, const Change& c) {
    if (p < c.start) return p;
    if (p >= c.oldEnd) {
        if (p.line == c.oldEnd.line) return {c.newEnd.line, c.newEnd.col + p.col - c.oldEnd.col};
        return {p.line + c.newEnd.line - c.oldEnd.line, p.col};
    }
    return std::min(p, c.newEnd);
}

Document::Document() : lines_(1), states_(1), cache_(512) { lang = plainLang(); }

std::string Document::name() const {
    if (path.empty()) return untitled.empty() ? "untitled" : untitled;
    return path.substr(path.rfind('/') + 1);
}
void Document::detectLang() {
    lang = langForFile(path, lines_[0]);
    if (notebook) if (lang = langById(notebook->language()); !lang) lang = plainLang();
    lexed_ = 0; depth_ = {0}; revision++;
}

void Document::stamp() {
    auto f = sys::fileInfo(path);
    mtime_ = f ? f->modified : 0;
    size_ = f ? f->size : 0;
}
bool Document::changedOnDisk() const {
    auto f = path.empty() ? std::nullopt : sys::fileInfo(path);
    return f && (f->modified != mtime_ || f->size != size_);
}

static bool readFile(const std::string& path, std::string& out, std::string& error) {
    if (!sys::readFile(path, out, error)) return false;
    if (memchr(out.data(), 0, std::min<size_t>(out.size(), 65536))) { error = "looks like a binary file"; return false; }
    return true;
}

void Document::parse(std::string_view t) {
    bom_ = startsWith(t, "\xEF\xBB\xBF");
    if (bom_) t.remove_prefix(3);
    lines_.clear();
    size_t nl = t.find('\n');
    crlf = nl != std::string_view::npos && nl > 0 && t[nl - 1] == '\r';
    size_t i = 0;
    while (true) {
        const void* p = i < t.size() ? memchr(t.data() + i, '\n', t.size() - i) : nullptr;
        size_t e = p ? (const char*)p - t.data() : t.size();
        size_t n = e - i;
        if (crlf && p && n && t[e - 1] == '\r') n--;
        lines_.emplace_back(t.substr(i, n));
        if (!p) break;
        i = e + 1;
    }
    states_.assign(lines_.size(), 0);
    lexed_ = 0;
    depth_ = {0};
    revision++;
    // Guess indentation from the first few hundred indented lines.
    int tabs = 0, votes[9] = {}, prev = 0;
    for (int l = 0; l < std::min<int>(lineCount(), 2000); l++) {
        auto& s = lines_[l];
        size_t k = s.find_first_not_of(' ');
        if (k == std::string::npos) continue;
        if (s[k] == '\t') { tabs++; continue; }
        int d = std::abs((int)k - prev);
        if (d >= 2 && d <= 8) votes[d]++;
        prev = (int)k;
    }
    int best = 0;
    for (int w : {2, 4, 8, 3}) if (votes[w] > votes[best]) best = w;
    guessedIndent = best;
    guessedTabs = tabs > 0 && tabs > votes[best];
}
void Document::setText(std::string_view t) {
    parse(t);
    undo_.clear(); redo_.clear();
    savedAt_ = 0;
    forcedDirty_ = false;
    detectLang();
}
std::shared_ptr<Document> Document::picture(const std::string& path) {
    auto d = std::make_shared<Document>();
    d->path = path;
    d->binary = true;
    d->stamp();
    d->setText("");
    return d;
}
std::shared_ptr<Document> Document::open(const std::string& path, std::string& error) {
    std::string t;
    if (!readFile(path, t, error)) return nullptr;
    return fromText(path, std::move(t));
}
std::shared_ptr<Document> Document::fromText(const std::string& path, std::string t) {
    auto d = std::make_shared<Document>();
    d->path = path;
    d->stamp();
    if (isNotebook(path)) {
        auto n = std::make_shared<Notebook>();
        std::string cells, why;
        if (n->load(t, cells, why)) { d->notebook = n; t = std::move(cells); }
        else d->notice = "Shown as text, because " + why;
    }
    d->setText(t);
    return d;
}
void Document::makeNotebook() {
    notebook = std::make_shared<Notebook>();
    std::string text, error;
    notebook->load("", text, error);
    setText(text);
}
bool Document::reload(std::string& error) {
    if (binary) { stamp(); revision++; return true; }
    std::string t;
    if (!readFile(path, t, error)) return false;
    stamp();
    if (!replaceAll(std::move(t), error)) return false;
    breakUndo();
    savedAt_ = (long)undo_.size();
    forcedDirty_ = false;
    return true;
}
bool Document::restore(std::string t, long long modified, long long size, std::string& error) {
    if (!replaceAll(std::move(t), error)) return false;
    breakUndo();
    // Another state of the file shows as a change on disk
    if (modified) { mtime_ = modified; size_ = size; }
    if (notebook) forcedDirty_ = true;  // outputs are not in the text
    return true;
}
bool Document::replaceAll(std::string t, std::string& error) {
    if (notebook) {
        auto n = std::make_shared<Notebook>();
        std::string cells;
        if (!n->load(t, cells, error)) return false;
        for (auto& [k, r] : n->records) { auto old = notebook->records.find(k); r.rev = old == notebook->records.end() ? 0 : old->second.rev + 1; }
        for (auto& [k, r] : notebook->records) n->records.emplace(k, r);  // for undo
        *notebook = std::move(*n);
        t = std::move(cells);
    }
    Document fresh;
    fresh.parse(t);
    crlf = fresh.crlf; bom_ = fresh.bom_;
    // Replace only the changed middle, as an undoable edit.
    int a = 0, b0 = lineCount(), b1 = fresh.lineCount();
    while (a < b0 && a < b1 && lines_[a] == fresh.lines_[a]) a++;
    if (a == b0 && a == b1) return true;
    while (b0 > a && b1 > a && lines_[b0 - 1] == fresh.lines_[b1 - 1]) b0--, b1--;
    Range r; std::string ins;
    for (int i = a; i < b1; i++) { ins += fresh.lines_[i]; ins += '\n'; }
    if (b0 < lineCount()) r = {{a, 0}, {b0, 0}};
    else {
        r = {{a, 0}, end()};
        if (!ins.empty()) ins.pop_back();
        if (a >= lineCount()) { r.start = r.end; ins = "\n" + ins; }
        else if (b1 == a && a > 0) r.start = {a - 1, (int)lines_[a - 1].size()};
    }
    breakUndo();
    beginGroup({});
    structural = true;
    apply({{r, ins}});
    structural = false;
    endGroup({});
    return true;
}
std::string Document::text() const {
    std::string out;
    size_t n = lines_.size() * 2;
    for (auto& l : lines_) n += l.size();
    out.reserve(n);
    for (size_t i = 0; i < lines_.size(); i++) {
        if (i) out += '\n';
        out += lines_[i];
    }
    return out;
}
std::string Document::bytes() const {
    if (notebook) return notebook->dump(*this);
    std::string out = bom_ ? "\xEF\xBB\xBF" : "";
    for (size_t i = 0; i < lines_.size(); i++) {
        if (i) out += crlf ? "\r\n" : "\n";
        out += lines_[i];
    }
    return out;
}
bool Document::save(std::string& error) {
    if (binary) { error = "pictures cannot be edited"; return false; }
    if (!sys::saveFile(path, bytes(), error)) return false;
    stamp();
    savedAt_ = (long)undo_.size();
    forcedDirty_ = false;
    mergeable_ = false;
    return true;
}

Pos Document::clamp(Pos p) const {
    p.line = std::clamp(p.line, 0, lineCount() - 1);
    p.col = std::clamp(p.col, 0, (int)lines_[p.line].size());
    return p;
}
std::string Document::slice(Range r) const {
    if (r.start.line == r.end.line) return lines_[r.start.line].substr(r.start.col, r.end.col - r.start.col);
    std::string out = lines_[r.start.line].substr(r.start.col);
    for (int i = r.start.line + 1; i < r.end.line; i++) { out += '\n'; out += lines_[i]; }
    out += '\n';
    out.append(lines_[r.end.line], 0, r.end.col);
    return out;
}

void Document::replaceRaw(Range r, std::string_view text, std::string* removed) {
    if (removed) *removed = slice(r);
    Change c{r.start, r.end, {}, utf16Length(std::string_view(lines_[r.start.line]).substr(0, r.start.col)),
             utf16Length(std::string_view(lines_[r.end.line]).substr(0, r.end.col)), std::string(text)};
    std::string tail = lines_[r.end.line].substr(r.end.col);
    std::vector<std::string> add;
    size_t nl = text.find('\n');
    std::string& first = lines_[r.start.line];
    first.resize(r.start.col);
    first.append(text.substr(0, nl));
    while (nl != std::string_view::npos) {
        text.remove_prefix(nl + 1);
        nl = text.find('\n');
        add.emplace_back(text.substr(0, nl));
    }
    c.newEnd = {r.start.line + (int)add.size(), (int)(add.empty() ? first.size() : add.back().size())};
    (add.empty() ? first : add.back()) += tail;

    int oldN = r.end.line - r.start.line, newN = (int)add.size();
    int at = r.start.line + 1, common = std::min(oldN, newN);
    int oldState = states_[r.end.line];
    std::move(add.begin(), add.begin() + common, lines_.begin() + at);
    if (newN > oldN) {
        lines_.insert(lines_.begin() + at + common, std::make_move_iterator(add.begin() + common), std::make_move_iterator(add.end()));
        states_.insert(states_.begin() + at + common, newN - common, 0);
    } else if (oldN > newN) {
        lines_.erase(lines_.begin() + at + common, lines_.begin() + at + oldN);
        states_.erase(states_.begin() + at + common, states_.begin() + at + oldN);
    }
    // Re-lex the touched lines. If the state after them is unchanged, everything below stays valid.
    if ((int)depth_.size() > r.start.line + 1) depth_.resize(r.start.line + 1);
    if (r.start.line < lexed_) {
        bool tailValid = r.end.line < lexed_;
        int below = lexed_ + newN - oldN;
        lexed_ = r.start.line;
        ensureLexed(c.newEnd.line);
        if (tailValid && states_[c.newEnd.line] == oldState) lexed_ = below;
    }
    revision++;
    for (auto& set : diagnostics)
        for (auto& d : set.second) d.range = {adjustPos(d.range.start, c), adjustPos(d.range.end, c)};
    for (auto& f : listeners) f(c);
}

std::vector<Range> Document::apply(std::vector<Edit> edits) {
    std::vector<Range> out(edits.size());
    if (view) {
        refused = true;
        for (size_t i = 0; i < edits.size(); i++) out[i] = {edits[i].range.start, edits[i].range.start};
        return out;
    }
    if (notebook && !structural) protectCells(edits);
    bool own = groupDepth_ == 0;
    if (own) beginGroup({});
    for (size_t i = edits.size(); i-- > 0;) {
        auto& e = edits[i];
        Op op{e.range.start, {}, e.text};
        if (e.range.empty() && e.text.empty()) continue;
        replaceRaw(e.range, e.text, &op.removed);
        open_.ops.push_back(std::move(op));
    }
    // Map each range to its final place, accounting for the edits before it.
    int dLine = 0, dCol = 0, colLine = -1;
    for (size_t i = 0; i < edits.size(); i++) {
        auto map = [&](Pos p) { return Pos{p.line + dLine, p.line == colLine ? p.col + dCol : p.col}; };
        Pos s = map(edits[i].range.start), e = s;
        for (char ch : edits[i].text) if (ch == '\n') { e.line++; e.col = 0; } else e.col++;
        out[i] = {s, e};
        Pos oe = edits[i].range.end;
        dLine = e.line - oe.line;
        dCol = e.col - oe.col;
        colLine = oe.line;
    }
    if (own) endGroup({});
    return out;
}
void Document::beginGroup(const std::vector<Cursor>& before, Kind kind) {
    if (groupDepth_++) return;
    open_ = Group{{}, before, {}, kind};
}
void Document::endGroup(const std::vector<Cursor>& after) {
    if (--groupDepth_) return;
    if (open_.ops.empty()) return;
    open_.after = after;
    if (savedAt_ > (long)undo_.size()) savedAt_ = -1;  // the saved state was undone and is now gone
    redo_.clear();
    bool merge = mergeable_ && !undo_.empty() && open_.kind != Other && undo_.back().kind == open_.kind && (long)undo_.size() != savedAt_;
    if (merge) {
        auto& g = undo_.back();
        std::move(open_.ops.begin(), open_.ops.end(), std::back_inserter(g.ops));
        g.after = open_.after;
    } else undo_.push_back(std::move(open_));
    mergeable_ = undo_.back().kind != Other;
}
void Document::joinUndo(long from) {
    mergeable_ = false;
    if (groupDepth_ || from < 0 || (long)undo_.size() < from + 2) return;
    auto& g = undo_[from];
    for (size_t i = from + 1; i < undo_.size(); i++) std::move(undo_[i].ops.begin(), undo_[i].ops.end(), std::back_inserter(g.ops));
    g.after = undo_.back().after;
    g.kind = Other;
    if (savedAt_ > from) savedAt_ = savedAt_ == (long)undo_.size() ? from + 1 : -1;
    undo_.resize(from + 1);
}
static Pos advance(Pos p, const std::string& t) {
    size_t nl = t.rfind('\n');
    if (nl == std::string::npos) return {p.line, p.col + (int)t.size()};
    return {p.line + (int)std::count(t.begin(), t.end(), '\n'), (int)(t.size() - nl - 1)};
}
bool Document::undo(std::vector<Cursor>& cursors) {
    if (undo_.empty()) return false;
    Group g = std::move(undo_.back());
    undo_.pop_back();
    for (size_t i = g.ops.size(); i-- > 0;) {
        auto& op = g.ops[i];
        replaceRaw({op.start, advance(op.start, op.inserted)}, op.removed, nullptr);
    }
    if (!g.before.empty()) cursors = g.before;
    redo_.push_back(std::move(g));
    mergeable_ = false;
    return true;
}
bool Document::redo(std::vector<Cursor>& cursors) {
    if (redo_.empty()) return false;
    Group g = std::move(redo_.back());
    redo_.pop_back();
    for (auto& op : g.ops) replaceRaw({op.start, advance(op.start, op.removed)}, op.inserted, nullptr);
    if (!g.after.empty()) cursors = g.after;
    undo_.push_back(std::move(g));
    mergeable_ = false;
    return true;
}

const Lang* Document::langAt(int line) const {
    if (!notebook) return lang;
    char t = cells()[cellAt(line)].type;
    return t == 'c' ? lang : t == 'm' ? langById("markdown") : plainLang();
}
// Cells of a notebook are read one by one: the state says which kind of cell a line is in.
int Document::lex(int l, std::vector<Token>* out) {
    int state = l ? states_[l - 1] : 0;
    if (!notebook) return lexLine(*lang, lines_[l], state, out);
    const int kText = 1 << 28, kRaw = 1 << 29;
    if (Notebook::marker(lines_[l])) return lines_[l][1] == 'm' ? kText : lines_[l][1] == 'r' ? kRaw : 0;
    if (state & kRaw) return kRaw;
    if (state & kText) return lexLine(*langById("markdown"), lines_[l], state & ~kText, out) | kText;
    return lexLine(*lang, lines_[l], state, out);
}
const std::vector<Notebook::Cell>& Document::cells() const {
    if (cellsRev_ == revision) return cells_;
    cellsRev_ = revision;
    cells_.clear();
    if (!notebook) return cells_;
    for (int l = 0; l < lineCount(); l++) {
        if (Notebook::marker(lines_[l]) && lines_[l].size() > 1) cells_.push_back({lines_[l][1], lines_[l].substr(2), l, l + 1, l});
        else if (!cells_.empty()) cells_.back().last = l;
    }
    return cells_;
}
int Document::cellAt(int line) const {
    auto& c = cells();
    auto it = std::upper_bound(c.begin(), c.end(), line, [](int l, const Notebook::Cell& x) { return l < x.head; });
    return std::max(0, (int)(it - c.begin()) - 1);
}
// What a brace typed into an f-string would do, tried out on a copy of the line.
Document::Brace Document::braceAt(Pos p) {
    if (lang->family != Lang::Python || (notebook && langAt(p.line) != lang)) return Brace::Plain;
    tokens(p.line);  // the states up to here are known then
    auto is = [&](const char* typed, int col, Tok kind) {
        std::string s = lines_[p.line];
        std::vector<Token> t;
        lexLine(*lang, s.insert(p.col, typed), p.line ? states_[p.line - 1] : 0, &t);
        return std::any_of(t.begin(), t.end(), [&](auto& x) { return x.kind == kind && x.start <= col && col < x.start + x.len; });
    };
    if (p.col && lines_[p.line][p.col - 1] == '{' && is("{", p.col - 1, Tok::String)) return Brace::Doubled;
    return is("{}", p.col, Tok::Bracket) ? Brace::Code : Brace::Plain;
}
bool Document::openBrackets(int line, int from) const {
    int state = 0, depth = 0;
    std::vector<Token> t;
    for (int l = from; l < line; l++) {
        t.clear();
        state = lexLine(*lang, lines_[l], state, &t);
        for (auto& x : t) if (x.kind == Tok::Bracket) depth = std::max(0, depth + (strchr("([{", lines_[l][x.start]) ? 1 : -1));
    }
    return state || depth;
}
// Keeps the borders between cells whole. Edits that end at a border stop before it, those that cross one are left out.
void Document::protectCells(std::vector<Edit>& edits) const {
    Pos before;  // end of the edit before
    for (auto& e : edits) {
        Pos &a = e.range.start, &z = e.range.end;
        auto mark = [&](int l) { return Notebook::marker(lines_[l]); };
        auto eol = [&](int l) { return Pos{l, (int)lines_[l].size()}; };
        bool insert = a == z;
        if (insert && a == Pos{0, 0} && !e.text.empty() && e.text.back() == '\n') a = z = {1, 0};  // lines for the top of the file
        else if (mark(a.line) && !(insert && a.col == 0 && a.line)) {
            a = {a.line + 1, 0};
            if (z < a || !e.text.empty()) { z = a; e.text.clear(); }
        }
        int m = a.line;
        while (m <= z.line && !mark(m)) m++;
        if (m <= z.line) {
            bool line = !e.text.empty() && e.text.back() == '\n';
            if (insert) {
                a = z = eol(m - 1);
                if (line) e.text.pop_back();
                e.text = "\n" + e.text;
            } else {
                bool ends = z == Pos{m, 0};
                z = std::max(a, eol(m - 1));
                if (ends && line) e.text.pop_back();
                else if (!e.text.empty()) { z = a; e.text.clear(); }
                // A deleted last line takes the line break before it along.
                else if (e.text.empty() && a.col == 0 && a.line > 0 && !mark(a.line - 1) && before <= eol(a.line - 1)) a = eol(a.line - 1);
            }
        }
        if (a < before) a = before;
        if (z < a) z = a;
        before = z;
    }
}

void Document::ensureLexed(int line) {
    line = std::min(line, lineCount() - 1);
    for (; lexed_ <= line; lexed_++) states_[lexed_] = lex(lexed_, nullptr);
}
const std::vector<Token>& Document::tokens(int line) {
    if (view && line < (int)view->rows.size()) return view->rows[line].tokens;
    auto& slot = cache_[line % cache_.size()];
    if (slot.line == line && slot.rev == revision) return slot.tokens;
    ensureLexed(line - 1);
    slot.line = line;
    slot.rev = revision;
    slot.tokens.clear();
    lex(line, &slot.tokens);
    return slot.tokens;
}

int Document::bracketDepth(int line) {
    if (lines_.size() > 50000) return 0;
    ensureLexed(line - 1);
    std::vector<Token> t;
    for (int l = (int)depth_.size() - 1; l < line; l++) {
        t.clear();
        lex(l, &t);
        int d = notebook && Notebook::marker(lines_[l]) ? 0 : depth_[l];
        for (auto& x : t) if (x.kind == Tok::Bracket) d = strchr("([{", lines_[l][x.start]) ? d + 1 : std::max(0, d - 1);
        depth_.push_back(d);
    }
    return depth_[line];
}
void Document::setDiagnostics(const std::string& source, std::vector<Diagnostic> d) {
    for (auto& x : d) { x.range.start = clamp(x.range.start); x.range.end = std::max(clamp(x.range.end), x.range.start); }
    for (auto& s : diagnostics) if (s.first == source) { s.second = std::move(d); return; }
    diagnostics.emplace_back(source, std::move(d));
}
std::vector<const Diagnostic*> Document::allDiagnostics() const {
    std::vector<const Diagnostic*> out;
    for (auto& s : diagnostics) for (auto& d : s.second) out.push_back(&d);
    std::sort(out.begin(), out.end(), [](auto* a, auto* b) { return a->range.start != b->range.start ? a->range.start < b->range.start : a->severity < b->severity; });
    return out;
}
