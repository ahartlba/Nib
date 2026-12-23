#include "document.h"
#include "git.h"
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <cstring>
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
void Document::detectLang() { lang = langForFile(path, lines_[0]); lexed_ = 0; depth_ = {0}; revision++; }

static bool statOf(const std::string& p, long long& mtime, long long& size) {
    struct stat st;
    if (stat(p.c_str(), &st)) return false;
    mtime = st.st_mtimespec.tv_sec * 1000000000LL + st.st_mtimespec.tv_nsec;
    size = st.st_size;
    return true;
}
void Document::stamp() { if (!statOf(path, mtime_, size_)) mtime_ = size_ = 0; }
bool Document::changedOnDisk() const {
    long long m, s;
    if (path.empty() || !statOf(path, m, s)) return false;
    return m != mtime_ || s != size_;
}

static bool readFile(const std::string& path, std::string& out, std::string& error) {
    struct stat st;
    int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK);
    if (fd < 0 || fstat(fd, &st)) { error = strerror(errno); if (fd >= 0) close(fd); return false; }
    if (!S_ISREG(st.st_mode)) { close(fd); error = "not a regular file"; return false; }
    if (st.st_size > 1LL << 30) { close(fd); error = "larger than 1 GB"; return false; }
    out.resize(st.st_size);
    size_t n = 0;
    while (n < out.size()) {
        ssize_t k = read(fd, out.data() + n, out.size() - n);
        if (k < 0 && errno == EINTR) continue;
        if (k < 0) { error = strerror(errno); close(fd); return false; }
        if (!k) break;
        n += k;
    }
    out.resize(n);
    close(fd);
    if (memchr(out.data(), 0, std::min<size_t>(n, 65536))) { error = "looks like a binary file"; return false; }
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
    auto d = std::make_shared<Document>();
    d->path = path;
    d->stamp();
    d->setText(t);
    return d;
}
bool Document::reload(std::string& error) {
    if (binary) { stamp(); revision++; return true; }
    std::string t;
    if (!readFile(path, t, error)) return false;
    stamp();
    Document fresh;
    fresh.parse(t);
    crlf = fresh.crlf; bom_ = fresh.bom_;
    // Replace only the changed middle, as an undoable edit.
    int a = 0, b0 = lineCount(), b1 = fresh.lineCount();
    while (a < b0 && a < b1 && lines_[a] == fresh.lines_[a]) a++;
    if (a == b0 && a == b1) { savedAt_ = (long)undo_.size(); forcedDirty_ = false; return true; }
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
    apply({{r, ins}});
    endGroup({});
    breakUndo();
    savedAt_ = (long)undo_.size();
    forcedDirty_ = false;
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
bool Document::save(std::string& error) {
    if (binary) { error = "pictures cannot be edited"; return false; }
    std::string out = bom_ ? "\xEF\xBB\xBF" : "";
    for (size_t i = 0; i < lines_.size(); i++) {
        if (i) out += crlf ? "\r\n" : "\n";
        out += lines_[i];
    }
    char real[PATH_MAX];
    std::string target = realpath(path.c_str(), real) ? real : path;
    struct stat st;
    bool existed = !stat(target.c_str(), &st);
    mode_t mode = existed ? st.st_mode & 07777 : 0644;
    if (existed && access(target.c_str(), W_OK)) { error = strerror(errno); return false; }
    auto writeAll = [&](int fd) {
        for (size_t n = 0; n < out.size();) {
            ssize_t k = write(fd, out.data() + n, out.size() - n);
            if (k < 0 && errno == EINTR) continue;
            if (k <= 0) return false;
            n += k;
        }
        return true;
    };
    // Write next to the target and rename, so a crash never leaves half a file.
    // Hard links and unwritable folders fall back to writing in place.
    std::string tmp = target + ".nib-XXXXXX";
    int fd = existed && st.st_nlink > 1 ? -1 : mkstemp(tmp.data());
    if (fd >= 0) {
        fchmod(fd, mode);
        bool ok = writeAll(fd) && !fsync(fd);
        int e = errno;
        ok = !close(fd) && ok;
        if (!ok || rename(tmp.c_str(), target.c_str())) { error = strerror(ok ? errno : e); unlink(tmp.c_str()); return false; }
    } else {
        fd = ::open(target.c_str(), O_WRONLY | O_CREAT | O_TRUNC, mode);
        if (fd < 0) { error = strerror(errno); return false; }
        bool ok = writeAll(fd);
        if (!ok) error = strerror(errno);
        if (close(fd) || !ok) return false;
    }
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
    if (!gitMarks.empty() && newN != oldN && at <= (int)gitMarks.size()) {
        if (newN > oldN) gitMarks.insert(gitMarks.begin() + at, newN - oldN, Added);
        else gitMarks.erase(gitMarks.begin() + at, gitMarks.begin() + std::min<int>(at + oldN - newN, (int)gitMarks.size()));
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

void Document::ensureLexed(int line) {
    line = std::min(line, lineCount() - 1);
    for (; lexed_ <= line; lexed_++) states_[lexed_] = lexLine(*lang, lines_[lexed_], lexed_ ? states_[lexed_ - 1] : 0, nullptr);
}
const std::vector<Token>& Document::tokens(int line) {
    if (view && line < (int)view->rows.size()) return view->rows[line].tokens;
    auto& slot = cache_[line % cache_.size()];
    if (slot.line == line && slot.rev == revision) return slot.tokens;
    ensureLexed(line - 1);
    slot.line = line;
    slot.rev = revision;
    slot.tokens.clear();
    lexLine(*lang, lines_[line], line ? states_[line - 1] : 0, &slot.tokens);
    return slot.tokens;
}

int Document::bracketDepth(int line) {
    if (lines_.size() > 50000) return 0;
    ensureLexed(line - 1);
    std::vector<Token> t;
    for (int l = (int)depth_.size() - 1; l < line; l++) {
        t.clear();
        lexLine(*lang, lines_[l], l ? states_[l - 1] : 0, &t);
        int d = depth_[l];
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
