#include "git.h"
#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <map>
#include "project.h"
#include "system.h"
#include "text.h"

std::vector<std::string> gitArgs(std::vector<std::string> args, const std::vector<std::string>& environment) {
    std::vector<std::string> r = {"GIT_NO_LAZY_FETCH=1", "GIT_OPTIONAL_LOCKS=0", "GIT_TERMINAL_PROMPT=0", "GIT_LITERAL_PATHSPECS=1"};
    r.insert(r.end(), environment.begin(), environment.end());
    for (auto* a : {"git", "-c", "core.fsmonitor=false", "-c", "core.hooksPath=/dev/null", "-c", "protocol.allow=never", "-c", "log.showSignature=false", "-c", "core.quotePath=false", "-c", "color.ui=false"}) r.push_back(a);
    r.insert(r.end(), args.begin(), args.end());
    return r;
}
const std::vector<std::string> kGitFilters = {"config", "--show-scope", "--null", "--get-regexp", "^filter\\."};
std::vector<std::string> gitFilterOverrides(const std::string& out) {
    auto f = ::split(out, '\0');
    std::vector<std::string> keys, r;
    for (size_t i = 0; i + 1 < f.size(); i += 2) {
        if (f[i] != "local" && f[i] != "worktree") continue;
        std::string k = f[i + 1].substr(0, f[i + 1].find('\n'));
        size_t dot = k.rfind('.');
        if (dot == std::string::npos || dot < 7) continue;
        k = k.substr(0, dot);
        if (std::find(keys.begin(), keys.end(), k) == keys.end()) keys.push_back(k);
    }
    int n = 0;
    // Given as variables, because -c cannot express names that contain "=".
    for (auto& k : keys) for (auto& [part, value] : {std::pair<const char*, const char*>{".clean", ""}, {".smudge", ""}, {".process", ""}, {".required", "false"}}) {
        std::string i = std::to_string(n++);
        r.push_back("GIT_CONFIG_KEY_" + i + "=" + k + part);
        r.push_back("GIT_CONFIG_VALUE_" + i + "=" + value);
    }
    if (n) r.push_back("GIT_CONFIG_COUNT=" + std::to_string(n));
    return r;
}

static bool isHash(const std::string& s) { return (s.size() == 40 || s.size() == 64) && s.find_first_not_of("0123456789abcdef") == std::string::npos; }

Blame parseBlame(const std::string& out) {
    Blame b;
    std::map<std::string, int> known;
    int cur = -1, orig = 0;
    for (size_t i = 0; i < out.size();) {
        size_t e = std::min(out.find('\n', i), out.size());
        std::string l = out.substr(i, std::min<size_t>(e - i, 2000));
        i = e + 1;
        if (!l.empty() && l[0] == '\t') { if (cur >= 0) { b.line.push_back(cur); b.orig.push_back(orig); } continue; }
        size_t sp = l.find(' ');
        std::string k = l.substr(0, sp), v = sp == std::string::npos ? "" : l.substr(sp + 1);
        if (isHash(k)) {
            auto [it, fresh] = known.emplace(k, (int)b.commits.size());
            if (fresh) { b.commits.push_back({}); b.commits.back().hash = k; }
            cur = it->second;
            orig = atoi(v.c_str());
        } else if (cur >= 0) {
            auto& c = b.commits[cur];
            if (k == "author") c.author = v;
            else if (k == "author-mail") c.mail = v.size() > 2 ? v.substr(1, v.size() - 2) : v;
            else if (k == "author-time") c.time = atoll(v.c_str());
            else if (k == "summary") c.subject = v;
            else if (k == "filename") c.path = v;
        }
    }
    return b;
}

const char* const kGitLogFormat = "--format=%x1e%H%x1f%an%x1f%ae%x1f%at%x1f%s%x1f";
std::vector<Commit> parseLog(const std::string& out, const std::string& path) {
    std::vector<Commit> r;
    std::string at = path;  // follows renames back in time
    for (auto& rec : ::split(out, '\x1e')) {
        auto f = ::split(rec, '\x1f');
        if (f.size() < 6 || !isHash(f[0])) continue;
        Commit c;
        c.hash = f[0]; c.author = f[1]; c.mail = f[2]; c.time = atoll(f[3].c_str()); c.subject = f[4];
        std::string before;
        for (auto& l : ::split(f[5], '\n')) {
            auto t = ::split(l, '\t');
            if (t.size() < 2) continue;
            at = t.back();
            if (t.size() == 3 && t[0][0] == 'R') before = t[1];
        }
        c.path = at;
        if (!before.empty()) at = before;
        r.push_back(c);
    }
    return r;
}
std::vector<GitFile> parseStatus(const std::string& out) {
    std::vector<GitFile> r;
    auto f = ::split(out, '\0');
    for (size_t i = 0; i < f.size(); i++) {
        if (f[i].size() < 4) continue;
        char x = f[i][0], y = f[i][1];
        GitFile g{f[i].substr(3), "", 'M'};
        if (x == '?') g.state = '?';
        else if (x == 'U' || y == 'U' || (x == 'A' && y == 'A') || (x == 'D' && y == 'D')) g.state = 'U';
        else if (x == 'R' || x == 'C' || y == 'R' || y == 'C') { if (i + 1 < f.size()) g.from = f[++i]; g.state = x == 'C' || y == 'C' ? 'A' : 'R'; }
        else if (x == 'D' || y == 'D') g.state = 'D';
        else if (x == 'A' || y == 'A') g.state = 'A';
        r.push_back(g);
    }
    return r;
}

GitChanges parseChanges(const std::string& out) {
    GitChanges r;
    auto f = ::split(out, '\0');
    for (size_t i = 0; i < f.size(); i++) {
        if (f[i].size() < 4) continue;
        if (startsWith(f[i], "## ")) {
            std::string b = f[i].substr(3);
            if (startsWith(b, "No commits yet on ")) b = b.substr(18);
            if (startsWith(b, "HEAD (no branch)")) continue;
            size_t dots = b.find("..."), info = b.find(" [");
            r.branch = b.substr(0, std::min(dots, info));
            if (dots != std::string::npos) r.upstream = b.substr(dots + 3, info == std::string::npos ? info : info - dots - 3);
            if (info != std::string::npos) {
                if (size_t a = b.find("ahead ", info); a != std::string::npos) r.ahead = atoi(b.c_str() + a + 6);
                if (size_t a = b.find("behind ", info); a != std::string::npos) r.behind = atoi(b.c_str() + a + 7);
            }
            continue;
        }
        char x = f[i][0], y = f[i][1];
        GitFile g{f[i].substr(3), "", 'M'};
        if (x == 'R' || x == 'C' || y == 'R' || y == 'C') if (i + 1 < f.size()) g.from = f[++i];
        if (x == '?') { g.state = '?'; r.open.push_back(g); continue; }
        if (x == '!') continue;
        if (x == 'U' || y == 'U' || (x == 'A' && y == 'A') || (x == 'D' && y == 'D')) { g.state = 'U'; r.open.push_back(g); continue; }
        auto kind = [](char c) { return c == 'C' ? 'A' : c == 'T' ? 'M' : c; };
        if (x != ' ') { GitFile s = g; s.state = kind(x); s.staged = true; if (x != 'R') s.from.clear(); r.staged.push_back(s); }
        if (y != ' ') { GitFile s = g; s.state = kind(y); if (y != 'R') s.from.clear(); r.open.push_back(s); }
    }
    return r;
}
std::vector<std::string> gitWriteArgs(std::vector<std::string> args, bool literalPaths) {
    std::vector<std::string> r = {"GIT_TERMINAL_PROMPT=0", "GIT_EDITOR=true"};
    if (literalPaths) r.push_back("GIT_LITERAL_PATHSPECS=1");
    r.push_back("git");
    r.insert(r.end(), args.begin(), args.end());
    return r;
}

std::string timeAgo(long long then, long long now) {
    long long s = now - then;
    if (s < 60) return "just now";
    auto say = [](long long n, const char* unit) { return std::to_string(n) + " " + unit + (n == 1 ? " ago" : "s ago"); };
    if (s < 3600) return say(s / 60, "minute");
    if (s < 86400) return say(s / 3600, "hour");
    long long d = s / 86400;
    if (d < 14) return say(d, "day");
    if (d < 60) return say(d / 7, "week");
    if (d < 365) return say(d / 30, "month");
    return say(d / 365, "year");
}
std::string timeText(long long t) {
    time_t s = (time_t)t;
    struct tm tm {};
    if (!sys::localTime(s, tm)) return "";
    char buf[64];
    strftime(buf, sizeof buf, "%e %b %Y, %H:%M", &tm);
    return trim(buf);
}

// ---------------------------------------------------------------- pages of changes

int DiffView::rowFor(const std::string& path, int newNo) const {
    int best = 0;
    bool in = false;
    for (size_t i = 0; i < rows.size(); i++) {
        auto& r = rows[i];
        if (r.kind == 'F') { in = path.empty() || r.path == path; if (in && !best) best = (int)i; }
        else if (in && r.newNo && r.newNo <= newNo) best = (int)i;
    }
    return best;
}
static std::string plainLine(std::string s) {
    if (!s.empty() && s.back() == '\r') s.pop_back();
    for (char& c : s) if (c == '\r' || c == '\n' || c == '\0') c = ' ';
    return s;
}
static DiffRow row(char kind, std::string text, int oldNo = 0, int newNo = 0) {
    DiffRow r;
    r.kind = kind; r.text = plainLine(std::move(text)); r.oldNo = oldNo; r.newNo = newNo;
    return r;
}
static std::string gap(int n) { return "\u22ef " + std::to_string(n) + (n == 1 ? " unchanged line" : " unchanged lines"); }
static std::string tally(int plus, int minus) { return "  +" + std::to_string(plus) + " \u2212" + std::to_string(minus); }

void addChanges(DiffView& v, const std::string& path, const std::vector<std::string>& base, const Document& now) {
    std::vector<int> from;
    diffMarks(base, now, &from);
    std::vector<DiffRow> all;
    int n = (int)base.size(), m = now.lineCount(), plus = 0, minus = 0, i = 0, j = 0;
    while (i < n || j < m) {
        if (i < n && j < m && from[j] == i) { all.push_back(row(' ', now.line(j), i + 1, j + 1)); i++; j++; continue; }
        int stop = n;
        for (int k = j; k < m; k++) if (from[k] >= 0) { stop = from[k]; break; }
        for (; i < stop; i++) { all.push_back(row('-', base[i], i + 1, 0)); minus++; }
        for (; j < m && from[j] < 0; j++) { all.push_back(row('+', now.line(j), 0, j + 1)); plus++; }
    }
    if (now.notebook) for (auto& r : all) if (Notebook::marker(r.text)) r.text = "# " + cellTitle(r.text);
    DiffRow head = row('F', path + tally(plus, minus));
    head.path = path;
    if (now.notebook) head.lang = now.lang;
    v.rows.push_back(head);
    if (!plus && !minus) { v.rows.push_back(row('M', "No changes since the last commit")); return; }
    const int around = 3;
    std::vector<char> keep(all.size(), 0);
    for (int k = 0, last = -1000; k < (int)all.size(); k++) { if (all[k].kind != ' ') last = k; if (k - last <= around) keep[k] = 1; }
    for (int k = (int)all.size() - 1, last = k + 1000; k >= 0; k--) { if (all[k].kind != ' ') last = k; if (last - k <= around) keep[k] = 1; }
    int hidden = 0;
    for (size_t k = 0; k < all.size(); k++) {
        if (!keep[k]) { hidden++; continue; }
        if (hidden) v.rows.push_back(row('H', gap(hidden)));
        hidden = 0;
        all[k].path = path;
        v.rows.push_back(std::move(all[k]));
    }
    if (hidden) v.rows.push_back(row('H', gap(hidden)));
}

// Names with special characters arrive in C quotes.
static std::string unquote(std::string s) {
    if (!s.empty() && s.back() == '\t') s.pop_back();
    if (s.size() < 2 || s[0] != '"') return s;
    std::string r;
    for (size_t i = 1; i + 1 < s.size(); i++) {
        if (s[i] != '\\') { r += s[i]; continue; }
        char c = s[++i];
        if (c >= '0' && c <= '7') { int n = 0; for (int k = 0; k < 3 && i < s.size() && s[i] >= '0' && s[i] <= '7'; k++) n = n * 8 + s[i++] - '0'; i--; r += (char)n; }
        else r += c == 'n' ? '\n' : c == 't' ? '\t' : c;
    }
    return r;
}
void addPatch(DiffView& v, const std::string& patch) {
    int file = -1, oldNo = 0, newNo = 0, oldLeft = 0, newLeft = 0, seen = 0, plus = 0, minus = 0;
    std::string a, b, note;
    auto close = [&] {
        if (file < 0) return;
        auto& f = v.rows[file];
        f.path = !b.empty() ? b : a;
        f.text = plainLine((!a.empty() && !b.empty() && a != b ? a + " \u2192 " + b : f.path) + (note.empty() ? "" : "  " + note) + (plus || minus ? tally(plus, minus) : ""));
        for (size_t i = file + 1; i < v.rows.size(); i++) v.rows[i].path = f.path;
        file = -1;
    };
    for (size_t i = 0; i < patch.size();) {
        size_t e = std::min(patch.find('\n', i), patch.size());
        std::string l = patch.substr(i, e - i);
        i = e + 1;
        if (v.rows.size() > 60000) { close(); v.rows.push_back(row('M', "\u2026 the rest is too long to show")); return; }
        if (oldLeft > 0 || newLeft > 0) {
            char k = l.empty() ? ' ' : l[0];
            std::string t = l.empty() ? "" : l.substr(1);
            if (k == '+') { v.rows.push_back(row('+', t, 0, newNo++)); newLeft--; plus++; }
            else if (k == '-') { v.rows.push_back(row('-', t, oldNo++, 0)); oldLeft--; minus++; }
            else if (k == ' ') { v.rows.push_back(row(' ', t, oldNo++, newNo++)); oldLeft--; newLeft--; }
            seen = newNo - 1;
            continue;
        }
        if (startsWith(l, "diff --git ") || startsWith(l, "diff --cc ")) {
            close();
            if (!v.rows.empty()) v.rows.push_back(row('M', ""));
            file = (int)v.rows.size();
            v.rows.push_back(row('F', ""));
            // Without quotes both halves are the same length, unless the file was renamed; then lines below say so.
            a = b = note = "";
            std::string rest = l.substr(l.find(' ', 7) + 1);
            if (rest[0] != '"' && rest.size() > 5) b = rest.substr(rest.size() / 2 + 3);
            else if (size_t q = rest.rfind(" \""); q != std::string::npos) b = unquote(rest.substr(q + 1)).substr(2);
            a = b;
            seen = plus = minus = 0;
        } else if (file < 0) continue;
        else if (startsWith(l, "rename from ") || startsWith(l, "copy from ")) a = unquote(l.substr(l.find("from ") + 5));
        else if (startsWith(l, "rename to ") || startsWith(l, "copy to ")) b = unquote(l.substr(l.find("to ") + 3));
        else if (startsWith(l, "new file")) note = "new";
        else if (startsWith(l, "deleted file")) note = "deleted";
        else if (startsWith(l, "Binary files ")) v.rows.push_back(row('M', "Binary file"));
        else if (startsWith(l, "@@ -")) {
            const char* p = l.c_str() + 4;
            char* q;
            oldNo = (int)strtol(p, &q, 10); oldLeft = *q == ',' ? (int)strtol(q + 1, &q, 10) : 1;
            while (*q == ' ' || *q == '+') q++;
            newNo = (int)strtol(q, &q, 10); newLeft = *q == ',' ? (int)strtol(q + 1, &q, 10) : 1;
            std::string where = trim(std::string(q)).substr(0, 200);
            if (startsWith(where, "@@")) where = trim(where.substr(2));
            // For an empty side the number names the line before it.
            int skipped = newNo - 1 - seen + (newLeft ? 0 : 1);
            if (skipped > 0) v.rows.push_back(row('H', gap(skipped) + (where.empty() ? "" : "   " + where)));
            if (!newLeft) newNo++;
            if (!oldLeft) oldNo++;
        }
    }
    close();
}
const char* const kGitShowFormat = "--format=%H%x1f%an%x1f%ae%x1f%at%x1f%B%x1e";
void addCommit(DiffView& v, const std::string& out, long long now) {
    size_t e = out.find('\x1e');
    auto f = ::split(out.substr(0, e), '\x1f');
    if (e == std::string::npos || f.size() < 5) return;
    auto message = ::split(trim(f[4]), '\n');
    for (size_t i = 0; i < message.size() && i < 500; i++) v.rows.push_back(row(i ? 'M' : 'T', message[i]));
    v.rows.push_back(row('M', ""));
    v.rows.push_back(row('M', f[1] + " <" + f[2] + ">"));
    v.rows.push_back(row('M', timeText(atoll(f[3].c_str())) + " (" + timeAgo(atoll(f[3].c_str()), now) + ")   " + f[0].substr(0, 10)));
    addPatch(v, out.substr(e + 1));
}

std::string finishView(DiffView& v) {
    if (v.rows.empty()) v.rows.push_back(row('M', "No changes"));
    const Lang* lang = plainLang();
    int before = 0, after = 0;
    for (size_t i = 0; i < v.rows.size(); i++) {
        auto& r = v.rows[i];
        int n = (int)r.text.size();
        r.tokens.clear();
        if (r.kind == 'F') lang = r.lang ? r.lang : langForFile(r.path, "");
        if (r.kind == 'F' || r.kind == 'H') before = after = 0;
        if (r.kind == 'M' || r.kind == 'H') { if (n) r.tokens.push_back({0, n, Tok::Comment}); }
        else if (r.kind == 'F') r.tokens.push_back({0, n, Tok::Function});
        else if (r.kind == '-') before = lexLine(*lang, r.text, before, &r.tokens);
        else if (r.kind == '+') after = lexLine(*lang, r.text, after, &r.tokens);
        else if (r.kind == ' ') { before = lexLine(*lang, r.text, before, nullptr); after = lexLine(*lang, r.text, after, &r.tokens); }
        // Removed lines followed by as many added ones are compared pair by pair.
        if (r.kind != '-' || (i && v.rows[i - 1].kind == '-')) continue;
        size_t a = i, b = i;
        while (b < v.rows.size() && v.rows[b].kind == '-') b++;
        size_t c = b;
        while (c < v.rows.size() && v.rows[c].kind == '+') c++;
        if (b - a != c - b) continue;
        for (size_t k = 0; k < b - a; k++) {
            auto &x = v.rows[a + k], &y = v.rows[b + k];
            const std::string &s = x.text, &t = y.text;
            size_t most = std::min(s.size(), t.size()), p = 0, q = 0;
            while (p < most && s[p] == t[p]) p++;
            while (p && p < s.size() && ((unsigned char)s[p] & 0xC0) == 0x80) p--;
            while (q < most - p && s[s.size() - 1 - q] == t[t.size() - 1 - q]) q++;
            while (q && ((unsigned char)s[s.size() - q] & 0xC0) == 0x80) q--;
            if ((p + q) * 3 < std::max(s.size(), t.size())) continue;  // too different to be worth pointing at
            x.from = y.from = (int)p; x.to = (int)(s.size() - q); y.to = (int)(t.size() - q);
        }
    }
    std::string text;
    for (size_t i = 0; i < v.rows.size(); i++) { if (i) text += '\n'; text += v.rows[i].text; }
    return text;
}

// ---------------------------------------------------------------- single changes

ChangeBlock changeAt(const Document& d, int line) {
    ChangeBlock r;
    int n = d.lineCount(), m = (int)d.base.size();
    if (!d.hasBase || (int)d.baseLine.size() != n || line < 0 || line >= n) return r;
    auto between = [&](int a, int b) { return ChangeBlock{a, b, a ? d.baseLine[a - 1] + 1 : 0, b < n ? d.baseLine[b] : m}; };
    int a = line, b = line;
    if (d.baseLine[line] >= 0) {
        // Lines removed above this one, unless they belong to an edited block there.
        if (!line || d.baseLine[line - 1] >= 0) r = between(line, line);
        return r.any() || line + 1 < n ? r : between(n, n);
    }
    while (a > 0 && d.baseLine[a - 1] < 0) a--;
    while (b < n && d.baseLine[b] < 0) b++;
    return between(a, b);
}
Edit revertEdit(const Document& d, const ChangeBlock& k) {
    std::string t;
    int n = d.lineCount();
    if (k.b < n) {
        for (int i = k.c; i < k.d; i++) t += d.base[i] + "\n";
        return {{{k.a, 0}, {k.b, 0}}, t};
    }
    for (int i = k.c; i < k.d; i++) t += (i > k.c || k.a ? "\n" : "") + d.base[i];
    Pos from = k.a ? Pos{k.a - 1, (int)d.line(k.a - 1).size()} : Pos{0, 0};
    return {{from, d.end()}, t};
}
