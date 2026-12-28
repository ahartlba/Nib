// Git: change marks, who changed a line, pages of changes, and the changes in the sidebar with staging, commits,
// branches and conflicts. It talks to the window only through nib_plugin.h, and runs on the plugins' thread, so
// neither comparing a long file nor a slow repository holds up typing. Reading git's output is in core/git.cpp.
#include <algorithm>
#include <chrono>
#include <cstring>
#include <ctime>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include "../core/git.h"
#include "../core/json.h"
#include "../core/notebook.h"
#include "../core/project.h"
#include "../core/system.h"
#include "../core/text.h"
#include "kit.h"

const char* gitCommand(int i);
namespace {
using namespace kit;
using Lines = std::vector<std::string>;
const Lines kPatch = {"--no-ext-diff", "--no-textconv", "--submodule=short", "-M", "-U3", "--src-prefix=a/", "--dst-prefix=b/"};
const char* const kDot = " \u00b7 ";

std::string existingDir(std::string p) { while (!sys::isRoot(p) && p != "." && !isDir(p)) p = dirName(p); return p; }
bool isFolder(const GitFile& g) { return !g.path.empty() && g.path.back() == '/'; }  // a repository of its own inside this one
Lines contentLines(std::string s, bool notebook = false) {
    if (notebook) return notebookLines(std::move(s));
    if (startsWith(s, "\xEF\xBB\xBF")) s.erase(0, 3);
    auto r = ::split(s, '\n');
    for (auto& l : r) if (!l.empty() && l.back() == '\r') l.pop_back();
    return r;
}
std::string pathList(const std::vector<GitFile>& files) {
    std::string r;
    for (auto& g : files) { r += g.path + '\0'; if (!g.from.empty()) r += g.from + '\0'; }
    return r;
}
// The line of git's output that says what went wrong.
std::string reason(const std::string& out) {
    if (out.find("Please tell me who you are") != std::string::npos) return "git does not know your name yet. Set it in the terminal with git config --global user.name and user.email";
    if (out.find("would be overwritten by") != std::string::npos) return "it would overwrite changes that are not committed. Commit or discard them first";
    std::string last;
    for (auto& raw : ::split(out, '\n')) {
        std::string l = trim(raw);
        for (auto* p : {"fatal: ", "error: "}) if (startsWith(l, p)) return l.substr(7);
        if (l.find("[rejected]") != std::string::npos) return "the remote has commits that are not here yet. Pull first";
        if (!l.empty()) last = l;
    }
    return last.empty() ? "git gave no reason" : last;
}
int dirState(const std::string& dir) {
    unsigned r = 0;
    for (auto* f : {"/HEAD", "/logs/HEAD", "/index", "/FETCH_HEAD", "/MERGE_HEAD"}) { std::string p = dir + f; r = r * 31 + (unsigned)nib_stamp(p.data(), (uint32_t)p.size()); }
    return (int)r;
}

// Fixed parts of the panel; files are numbered from 1000
enum { kStaged = 1, kOpen, kMessage, kCommit, kPull, kPush, kInit, kAbort, kNote, kFiles = 1000 };
// Buttons of a card
enum { kRevert = 1, kStagePart, kShowChanges, kShowCommit, kHistory, kCopyHash };
enum { kBars, kNotes, kConflicts };  // layers of marks

struct Doc {
    std::string path, dir, repo, gitDir, gitPath, key, blameKey;  // key names the committed version, as commit:path
    bool hasBase = false, notebook = false;
    Compared c;
    std::vector<char> marks;
    std::shared_ptr<Blame> blame;
    int first = 0, last = 0;
    bool conflicts = false;
    const Lang* cells() const { return notebook ? langById("python") : nullptr; }
};
struct Conflict { int start, base, middle, end; };  // lines with the signs; base is -1 if there is none

struct Git {
    std::map<NibDoc, Doc> docs;
    std::map<std::string, DiffView> pages;  // by key
    std::map<std::string, int> gitDirs;     // what they looked like last
    std::map<std::string, std::string> bodies;
    std::map<int, std::function<void(int, std::string)>> running, asked;
    int nextAsk = 1, active = 0, timer = 0;
    bool enabled = true, blameLine = true, blameHover = true, authors = false;
    std::string root, message;
    struct { int ticket = -1; NibDoc doc = 0; int line = 0, orig = 0; Commit commit; bool bar = false; } card;

    // The repository in the sidebar
    struct Row { bool title, staged; GitFile file; };
    bool known = false, repo = false, looking = false, again = false, merging = false;
    double next = 0;
    std::string top, gitDir, raw, busy;
    GitChanges now;
    std::map<int, Row> rows;
    std::map<std::string, int> ids;
    std::map<std::string, std::string> shown;  // what the pages of staged and unstaged changes compare

    // ------------------------------------------------------------ programs and questions

    void start(Lines args, const std::string& dir, const std::string& input, std::function<void(int, std::string)> done, int ms, bool errors) {
        std::string all;
        for (auto& a : args) all += a + '\0';
        int id = nib_run(dir.data(), (uint32_t)dir.size(), all.data(), (uint32_t)all.size(), input.data(), (uint32_t)input.size(), ms, errors ? NIB_RUN_ERRORS : 0);
        running[id] = std::move(done);
    }
    void git(const std::string& dir, Lines args, std::function<void(int, std::string)> done, const Lines& env = {}) { start(gitArgs(std::move(args), env), dir, "", std::move(done), 60000, false); }
    int waitFor(std::function<void(int, std::string)> f) { if (asked.size() > 50) asked.erase(asked.begin()); asked[nextAsk] = std::move(f); return nextAsk++; }
    void ask(const std::string& q, const std::string& detail, const std::string& yes, std::function<void()> f) {
        std::string b = yes + "\nCancel";
        nib_ask(waitFor([f](int which, std::string) { if (which == 0) f(); }), q.data(), (uint32_t)q.size(), detail.data(), (uint32_t)detail.size(), b.data(), (uint32_t)b.size());
    }
    struct Choice { std::string label, detail, tag; std::function<void()> f; };
    void choose(const std::string& title, std::vector<Choice> list, bool menu = false) {
        Block text;
        std::vector<NibItem> v;
        for (auto& x : list) v.push_back({text.add(x.label), text.add(x.detail), text.add(x.tag)});
        int id = waitFor([list](int which, std::string) { if (which >= 0 && which < (int)list.size() && list[which].f) list[which].f(); });
        if (menu) nib_menu(id, v.data(), (uint32_t)v.size(), text.s.data(), (uint32_t)text.s.size());
        else nib_pick(id, title.data(), (uint32_t)title.size(), v.data(), (uint32_t)v.size(), text.s.data(), (uint32_t)text.s.size());
    }
    void openFile(const std::string& p, int line = 0) { std::string s = p + (line > 0 ? ":" + std::to_string(line) : ""); nib_open(s.data(), (uint32_t)s.size()); }

    // ------------------------------------------------------------ files

    Doc* byPath(const std::string& p) { for (auto& [id, d] : docs) if (d.path == p) return &d; return nullptr; }
    NibDoc idOf(const Doc& d) { for (auto& [id, x] : docs) if (&x == &d) return id; return 0; }
    // The lines of a file as they are in the editor, or on the disk
    std::optional<Lines> linesOf(const std::string& path) {
        if (auto* d = byPath(path)) return d->c.now;
        if (!exists(path)) return Lines{};
        auto t = readFile(path);
        if (!t) return {};
        return contentLines(std::move(*t), isNotebook(path));
    }
    void compare(NibDoc id, Doc& d) {
        if (d.hasBase && d.c.now.size() < 100000) d.marks = diffMarks(d.c.base, d.c.now, &d.c.from);
        else { d.marks.clear(); d.c.from.clear(); }
        std::vector<NibMark> m;
        for (int i = 0; i < (int)d.marks.size(); i++) if (d.marks[i]) m.push_back({{{i, 0}, {i, 0}}, (uint16_t)(d.marks[i] == LineMark::DeletedAbove ? NIB_MARK_GONE : NIB_MARK_BAR), (uint16_t)(d.marks[i] == LineMark::Added ? NIB_ADDED : d.marks[i] == LineMark::Modified ? NIB_CHANGED : NIB_REMOVED), {0, 0}});
        nib_marks(id, nib_revision(id), kBars, 0, 1 << 30, m.data(), (uint32_t)m.size(), "", 0);
        notes(id, d);
        if (pages.count("work:" + d.path)) workPage(d.path, d.gitPath, d.repo, d.c.base, false, 0);
    }
    const Commit* commitAt(const Doc& d, int line, int* orig = nullptr) const {
        if (!d.blame || d.c.from.size() != d.c.now.size() || line < 0 || line >= (int)d.c.from.size()) return nullptr;
        int b = d.c.from[line];
        if (b < 0 || b >= (int)d.blame->line.size()) return nullptr;
        if (orig) *orig = d.blame->orig[b];
        return &d.blame->commits[d.blame->line[b]];
    }
    // Names after and beside the lines that are visible, and a few more
    void notes(NibDoc id, const Doc& d) {
        std::vector<NibMark> m;
        Block text;
        int from = std::max(0, d.first - 100), to = std::min(d.last + 100, (int)d.c.now.size());
        if (enabled && d.blame && (blameLine || authors)) for (int l = from; l < to; l++) {
            auto* c = commitAt(d, l);
            if (!c) continue;
            std::string when = timeAgo(c->time, time(nullptr));
            if (blameLine) m.push_back({{{l, 0}, {l, 0}}, NIB_MARK_NOTE, NIB_MUTED, text.add(c->author + ", " + when + kDot + c->subject)});
            if (authors) m.push_back({{{l, 0}, {l, 0}}, NIB_MARK_BESIDE, NIB_MUTED, text.add(c->author + "\t" + when + "\t" + c->hash)});
        }
        nib_marks(id, nib_revision(id), kNotes, 0, 1 << 30, m.data(), (uint32_t)m.size(), text.s.data(), (uint32_t)text.s.size());
    }
    void update(NibDoc id, bool status = true) {
        auto& d = docs[id];
        if (!enabled) { d.hasBase = false; d.blame.reset(); d.key.clear(); return compare(id, d); }
        if (d.path.empty() || !isDir(d.dir)) return;
        if (status) refresh();
        git(d.dir, {"rev-parse", "--show-toplevel", "--absolute-git-dir", "--show-prefix", "HEAD"}, [=, this, path = d.path](int st, std::string out) {
            auto it = docs.find(id);
            if (it == docs.end() || it->second.path != path) return;
            auto& d = it->second;
            auto f = ::split(out, '\n');
            f.resize(std::max<size_t>(f.size(), 4));
            d.repo = f[0]; d.gitDir = f[1]; d.gitPath = f[2] + baseName(path);
            if (!d.gitDir.empty() && !gitDirs.count(d.gitDir)) gitDirs[d.gitDir] = dirState(d.gitDir);
            std::string key = st ? "" : f[3] + ":" + d.gitPath;
            // The committed text only changes with the commit, so saving needs no new copy.
            if (key == d.key) return;
            d.key = key;
            d.blame.reset();
            if (key.empty()) { d.hasBase = false; return compare(id, d); }
            git(d.dir, {"show", "--no-textconv", "--no-ext-diff", key}, [=, this](int st, std::string text) {
                auto it = docs.find(id);
                if (it == docs.end() || it->second.key != key) return;
                auto& d = it->second;
                d.hasBase = st == 0;
                d.c.base = st ? Lines{} : contentLines(std::move(text), d.notebook);
                compare(id, d);
                wantBlame(id, d);
            });
        });
    }
    // Only for files that are on screen, because a long history takes a while to read.
    void wantBlame(NibDoc id, Doc& d) {
        if (!d.hasBase || d.blame || d.notebook || !d.last || d.key.empty() || d.blameKey == d.key || d.c.base.size() > 100000) return;
        d.blameKey = d.key;
        askBlame(id, d.key, false);
    }
    void askBlame(NibDoc id, const std::string& key, bool plain) {
        auto& d = docs[id];
        Lines args = {"blame", "--porcelain", "--no-textconv", key.substr(0, key.find(':')), "--", baseName(d.path)};
        if (plain) args.insert(args.begin(), {"-c", "blame.ignoreRevsFile="});
        git(d.dir, args, [=, this](int st, std::string out) {
            auto it = docs.find(id);
            if (it == docs.end() || it->second.key != key) return;
            if (st) { if (!plain) askBlame(id, key, true); return; }  // a missing ignoreRevsFile makes git give up
            it->second.blame = std::make_shared<Blame>(parseBlame(out));
            notes(id, it->second);
        });
    }
    // Commits made elsewhere, and what changed on the disk
    void watch() {
        for (auto& [dir, state] : gitDirs) {
            int now = dirState(dir);
            if (now == state) continue;
            state = now;
            next = 0;
            for (auto& [id, d] : docs) if (d.gitDir == dir) update(id, false);
        }
        if (next == 0 || ((active & 2) && seconds() > next)) refresh();
    }

    // ------------------------------------------------------------ cards

    void hover(const NibEvent& e) {
        auto it = docs.find(e.doc);
        if (it == docs.end() || !enabled || !it->second.hasBase || (!e.a && !blameHover)) return;
        auto& d = it->second;
        int line = e.range.start.line;
        card = {e.id, e.doc, line, 0, {}, e.a != 0};
        if (auto* c = commitAt(d, line, &card.orig)) {
            card.commit = *c;
            if (auto b = bodies.find(c->hash); b != bodies.end()) card.commit.body = b->second;
            else git(d.dir, {"show", "-s", "--no-notes", "--format=%B", c->hash, "--"}, [this, h = c->hash, ticket = e.id](int st, std::string out) {
                if (st) return;
                bodies[h] = trim(out);
                if (card.ticket == ticket && card.commit.hash == h) { card.commit.body = trim(out); drawCard(); }
            });
        } else if (line >= (int)d.marks.size() || !d.marks[line]) return;
        drawCard();
    }
    void drawCard() {
        auto it = docs.find(card.doc);
        if (it == docs.end()) return;
        auto& d = it->second;
        Parts p;
        if (card.commit.hash.empty()) {
            auto b = changeAt(d.c, card.line);
            if (!b.any()) return;
            p.add(NIB_PART_NOTE, 0, b.c == b.d ? "Added, not committed yet" : "Not committed yet. Before:", 0, NIB_MUTED);
            for (int i = b.c; i < b.d && i < b.c + 12; i++) p.add(NIB_PART_NOTE, 0, d.c.base[i].substr(0, 200), NIB_PART_CODE, NIB_REMOVED);
            if (b.d - b.c > 12) p.add(NIB_PART_NOTE, 0, "\u2026 " + std::to_string(b.d - b.c - 12) + " more lines", 0, NIB_MUTED);
            p.add(NIB_PART_BUTTON, kRevert, "Revert");
            if (!d.notebook) p.add(NIB_PART_BUTTON, kStagePart, "Stage");
            p.add(NIB_PART_BUTTON, kShowChanges, "Show changes");
        } else {
            auto& k = card.commit;
            p.add(NIB_PART_NOTE, 0, k.author + ", " + timeAgo(k.time, time(nullptr)) + "  (" + timeText(k.time) + ")", 0, NIB_ACCENT);
            std::string message = k.body.empty() ? k.subject : k.body;
            size_t cut = 0;
            for (int n = 0; n < 9 && cut != std::string::npos; n++) cut = message.find('\n', cut + 1);
            p.add(NIB_PART_NOTE, 0, cut == std::string::npos ? message : message.substr(0, cut) + "\n\u2026");
            p.add(NIB_PART_BUTTON, kShowCommit, "Commit " + k.hash.substr(0, 8));
            p.add(NIB_PART_BUTTON, kHistory, "File history");
            p.add(NIB_PART_BUTTON, kCopyHash, "Copy hash");
        }
        nib_card(card.ticket, p.v.data(), (uint32_t)p.v.size(), p.text.s.data(), (uint32_t)p.text.s.size());
    }
    void pressed(const NibEvent& e) {
        auto it = docs.find(e.doc);
        if (it == docs.end()) return;
        auto& d = it->second;
        int line = e.range.start.line;
        switch (e.id) {
            case kRevert: revert(e.doc, line); break;
            case kStagePart: stagePart(d.path, line, line); break;
            case kShowChanges: showChanges(d.path); break;
            case kShowCommit: showCommit(d.dir, card.commit.hash, card.commit.path, card.orig); break;
            case kHistory: history(d.path); break;
            case kCopyHash: nib_copy(card.commit.hash.data(), (uint32_t)card.commit.hash.size()); toast("Commit hash copied"); break;
        }
    }

    // ------------------------------------------------------------ pages

    void showPage(const std::string& key, const std::string& title, DiffView v, int at) {
        if (at < 0 && !pages.count(key)) return;
        std::vector<NibRow> rows;
        Block text;
        if (v.rows.empty()) { v.rows.push_back({}); v.rows[0].kind = 'M'; v.rows[0].text = "No changes"; }
        for (auto& r : v.rows) rows.push_back({(int32_t)(strchr(" TMFH+-", r.kind) - " TMFH+-"), r.oldNo, r.newNo, text.add(r.text), r.lang ? text.add(r.lang->id) : NibText{}});
        nib_page(key.data(), (uint32_t)key.size(), title.data(), (uint32_t)title.size(), rows.data(), (uint32_t)rows.size(), text.s.data(), (uint32_t)text.s.size(), at);
        pages[key] = std::move(v);
    }
    static bool changed(const DiffRow& r) { return r.kind == '+' || r.kind == '-'; }
    // The committed text against the file, following what is typed
    void workPage(const std::string& path, const std::string& rel, const std::string& top, const Lines& base, bool open, int line) {
        auto now = linesOf(path);
        if (!now) { if (open) toast("Cannot open " + baseName(path), true); return; }
        DiffView v;
        v.root = top;
        addChanges(v, rel, base, *now, isNotebook(path) ? langById("python") : nullptr);
        int at = -1;
        if (open) {  // starts at a change rather than at the file name
            at = v.rowFor(rel, line);
            for (int k = 0, n = (int)v.rows.size(), from = at; k < n; k++) {
                bool below = from + k < n && changed(v.rows[from + k]), above = from - k >= 0 && changed(v.rows[from - k]);
                if (below || above) { at = below ? from + k : from - k; break; }
            }
        }
        showPage("work:" + path, baseName(path) + " (changes)", std::move(v), at);
    }
    void showChanges(const std::string& path, const std::string& from = "") {
        if (path.empty() || isDir(path)) return showAllChanges();
        if (isPicture(path)) { if (exists(path)) openFile(path); else toast(baseName(path) + " no longer exists"); return; }
        std::string dir = existingDir(dirName(path)), rest = path.substr(dir.size() + 1);
        int line = caret.path == path ? caret.line + 1 : 1;
        git(dir, {"rev-parse", "--show-toplevel", "--show-prefix"}, [=, this](int st, std::string out) {
            if (st) return toast(baseName(path) + " is not in a git repository");
            auto f = ::split(out, '\n');
            std::string top = f[0], rel = (f.size() > 1 ? f[1] : "") + rest;
            git(dir, {"show", "--no-textconv", "--no-ext-diff", "HEAD:" + (from.empty() ? rel : from)}, [=, this](int st, std::string text) {
                if (st) return toast(baseName(path) + " is not in the last commit");
                workPage(path, rel, top, contentLines(std::move(text), isNotebook(path)), true, line);
            });
        });
    }
    void withRepo(const std::string& dir, std::function<void(std::string, Lines)> f) {
        git(dir, {"rev-parse", "--show-toplevel"}, [=, this](int st, std::string out) {
            if (st) return toast("This folder is not in a git repository");
            std::string top = ::split(out, '\n')[0];
            git(dir, kGitFilters, [=](int, std::string filters) { f(top, gitFilterOverrides(filters)); });
        });
    }
    std::string folder() {
        if (!root.empty()) return root;
        if (auto p = pages.find(info(0, NIB_INFO_PAGE)); p != pages.end()) return p->second.root;
        auto d = docs.find(nib_front());
        return d == docs.end() ? "" : d->second.dir;
    }
    void showAllChanges() {
        std::string dir = folder();
        if (dir.empty()) return toast("Open a folder first");
        withRepo(dir, [=, this](std::string top, Lines env) {
            Lines args = {"diff", "--ignore-submodules=dirty"};
            args.insert(args.end(), kPatch.begin(), kPatch.end());
            args.insert(args.end(), {"HEAD", "--"});
            git(top, args, [=, this](int st, std::string out) {
                if (st) return toast("There is no commit to compare with yet");
                if (out.empty()) return toast("No changes since the last commit");
                DiffView v;
                v.root = top;
                addPatch(v, out);
                showPage("all:" + top, "All changes", std::move(v), 0);
            }, env);
        });
    }
    void changedFiles() {
        std::string dir = folder();
        if (dir.empty()) return toast("Open a folder first");
        withRepo(dir, [=, this](std::string top, Lines env) {
            git(top, {"status", "--porcelain=v1", "-z", "-uall", "--ignore-submodules=dirty"}, [=, this](int st, std::string out) {
                if (st) return toast("git cannot list the changes here", true);
                auto files = parseStatus(out);
                if (files.empty()) return toast("No changes since the last commit");
                std::vector<Choice> list = {{"All changes", plural(files.size(), "file"), "", [this] { showAllChanges(); }}};
                for (auto& g : files) {
                    std::string abs = top + "/" + g.path, folder = g.path.find('/') == std::string::npos ? "" : dirName(g.path);
                    const char* what = g.state == '?' ? "new" : g.state == 'A' ? "added" : g.state == 'D' ? "deleted" : g.state == 'R' ? "renamed" : g.state == 'U' ? "conflict" : "modified";
                    bool fresh = g.state == '?' || (g.state == 'A' && g.from.empty()) || g.state == 'U';
                    list.push_back({baseName(g.path), folder, what, [=, this] { if (fresh && exists(abs)) openFile(abs); else showChanges(abs, g.from); }});
                }
                choose("Changes since the last commit", std::move(list));
            }, env);
        });
    }
    void showCommit(const std::string& dir, const std::string& hash, const std::string& path, int line) {
        Lines args = {"show", "--no-notes", "-m", "--first-parent"};
        args.insert(args.end(), kPatch.begin(), kPatch.end());
        args.insert(args.end(), {kGitShowFormat, hash, "--"});
        git(dir, {"rev-parse", "--show-toplevel"}, [=, this](int, std::string top) {
            git(dir, args, [=, this](int st, std::string out) {
                if (st) return toast("git cannot show commit " + hash.substr(0, 10), true);
                DiffView v;
                v.root = trim(top);
                addCommit(v, out, time(nullptr));
                int at = path.empty() ? 0 : v.rowFor(path, line);
                showPage("commit:" + hash, hash.substr(0, 8), std::move(v), at);
            });
        });
    }
    void history(const std::string& path) {
        bool file = !path.empty() && !isDir(path);
        std::string dir = file ? existingDir(dirName(path)) : folder();
        if (dir.empty()) return toast("Open a folder first");
        Lines args = {"log", "-n", "1000", "--no-notes", kGitLogFormat};
        if (file) args.insert(args.end(), {"--follow", "--name-status", "--", path.substr(dir.size() + 1)});
        git(dir, args, [=, this](int st, std::string out) {
            auto log = parseLog(out);
            if (st || log.empty()) return toast(file ? baseName(path) + " has no history in git" : "No commits here yet");
            std::vector<Choice> list;
            long long now = time(nullptr);
            for (auto& c : log) list.push_back({c.subject.empty() ? "(no message)" : c.subject, c.author + ", " + timeAgo(c.time, now) + kDot + c.hash.substr(0, 8), "", [=, this] { showCommit(dir, c.hash, c.path, 0); }});
            choose(file ? "History of " + baseName(path) : "Recent commits", std::move(list));
        });
    }
    void openRow(const std::string& key, int line) {
        auto p = pages.find(key);
        if (p == pages.end()) return;
        if (line < 0) { pages.erase(p); shown.erase(key); return; }
        auto& rows = p->second.rows;
        if (line >= (int)rows.size() || rows[line].path.empty()) return;
        std::string path = p->second.root + "/" + rows[line].path;
        if (!exists(path)) return toast(baseName(path) + " no longer exists");
        int no = rows[line].newNo;
        for (size_t i = line; !no && i < rows.size() && rows[i].path == rows[line].path; i++) no = rows[i].newNo;
        openFile(path, std::max(1, no));
    }

    // ------------------------------------------------------------ single changes

    void revert(NibDoc id, int line) {
        auto it = docs.find(id);
        if (it == docs.end()) return;
        auto& d = it->second;
        auto b = changeAt(d.c, line);
        if (!b.any()) return toast("This line has no uncommitted change");
        auto e = revertEdit(d.c, b);
        NibEdit x{{{e.range.start.line, e.range.start.col}, {e.range.end.line, e.range.end.col}}, {0, (uint32_t)e.text.size()}};
        nib_edit(id, nib_revision(id), &x, 1, e.text.data(), (uint32_t)e.text.size());
    }
    void nextChange(int dir) {
        std::string key = info(0, NIB_INFO_PAGE);
        std::vector<char> m;
        if (auto p = pages.find(key); p != pages.end()) for (auto& r : p->second.rows) m.push_back(changed(r));
        else if (auto d = docs.find(caret.doc); d != docs.end()) { key.clear(); m = d->second.marks; }
        int n = (int)m.size();
        for (int k = 1; k <= n; k++) {
            int i = ((caret.line + dir * k) % n + n) % n;
            if (!m[i] || (i && m[i - 1] == m[i])) continue;
            if (key.empty()) nib_select(caret.doc, {{i, 0}, {i, 0}});
            else nib_page(key.data(), (uint32_t)key.size(), "", 0, nullptr, 0, "", 0, i);
            return;
        }
        toast("No uncommitted changes in this file");
    }
    // Puts parts of a file into the index, or takes them out again. Works on the index alone, so the file stays as it is.
    static std::string mixed(const std::string& index, const Lines& other, bool stage, const std::function<bool(const ChangeBlock&)>& wanted, int& taken) {
        // stage: base is the index and now the file. Otherwise base is the last commit and now the index.
        Lines raw = ::split(index, '\n');
        bool cr = !raw.empty() && !raw[0].empty() && raw[0].back() == '\r';
        Compared c;
        (stage ? c.base : c.now) = contentLines(index);
        (stage ? c.now : c.base) = other;
        diffMarks(c.base, c.now, &c.from);
        std::vector<ChangeBlock> blocks;
        for (int l = 0; l <= (int)c.now.size(); l++) {
            auto b = changeAt(c, std::min(l, (int)c.now.size() - 1));
            if (b.any() && (blocks.empty() || blocks.back().a != b.a || blocks.back().b != b.b || blocks.back().c != b.c)) blocks.push_back(b);
            if (b.b > l) l = b.b - 1;
        }
        for (size_t i = blocks.size(); i--;) {
            auto& b = blocks[i];
            if (!wanted(b)) continue;
            taken++;
            int from = stage ? b.c : b.a, to = stage ? b.d : b.b;
            Lines put(other.begin() + (stage ? b.a : b.c), other.begin() + (stage ? b.b : b.d));
            if (cr) for (size_t k = 0; k < put.size(); k++) put[k] += "\r";
            raw.erase(raw.begin() + from, raw.begin() + to);
            raw.insert(raw.begin() + from, put.begin(), put.end());
        }
        std::string r;
        for (size_t i = 0; i < raw.size(); i++) r += (i ? "\n" : "") + raw[i];
        return r;
    }
    void writeIndex(const std::string& top, const std::string& rel, const std::string& text, const std::string& say) {
        start(gitWriteArgs({"ls-files", "-s", "--", rel}, true), top, "", [=, this](int st, std::string out) {
            std::string mode = st || out.size() < 6 ? "100644" : out.substr(0, 6);
            start(gitWriteArgs({"hash-object", "-w", "--stdin"}, true), top, text, [=, this](int st, std::string hash) {
                if (st) return toast("Staging failed: " + reason(hash), true);
                write("Staging", {"update-index", "--add", "--cacheinfo", mode + "," + trim(hash) + "," + rel}, "", [=] { toast(say); });
            }, 60000, false);
        }, 60000, false);
    }
    void stagePart(const std::string& path, int a, int b) {  // lines of the file, or rows of a page in front
        std::string key = info(0, NIB_INFO_PAGE);
        auto p = pages.find(key);
        if (p != pages.end()) {
            if (startsWith(key, "index:")) return toast("This is staged already");
            if (!startsWith(key, "open:") && !startsWith(key, "work:")) return toast("Stage parts of a file in the file itself or in the page with its changes");
        }
        std::string file = p == pages.end() ? path : key.substr(key.find(':') + 1);
        auto wanted = touching(p == pages.end() ? nullptr : &p->second, a, b, true);
        if (file.empty()) return toast("Open a file first");
        if (isNotebook(file)) return toast("A notebook can only be staged as a whole");
        withFile(file, [=, this](std::string top, std::string rel) {
            git(top, {"show", "--no-textconv", "--no-ext-diff", ":0:" + rel}, [=, this](int st, std::string index) {
                if (st) return toast(baseName(file) + " is new. Stage the whole file");
                auto now = linesOf(file);
                if (!now) return toast("Cannot open " + baseName(file), true);
                int n = 0;
                std::string text = mixed(index, *now, true, wanted, n);
                if (!n) return toast("There is no change here to stage");
                writeIndex(top, rel, text, n == 1 ? "Staged this part" : "Staged " + std::to_string(n) + " parts");
            });
        });
    }
    void unstagePart(int a, int b) {
        std::string key = info(0, NIB_INFO_PAGE);
        auto p = pages.find(key);
        if (p == pages.end() || !startsWith(key, "index:")) return toast("Open the staged changes of the file first: choose it under Staged Changes");
        std::string file = key.substr(6);
        auto wanted = touching(&p->second, a, b, false);
        withFile(file, [=, this](std::string top, std::string rel) {
            git(top, {"show", "--no-textconv", "--no-ext-diff", ":0:" + rel}, [=, this](int st, std::string index) {
                if (st) return toast(baseName(file) + " is not staged");
                git(top, {"show", "--no-textconv", "--no-ext-diff", "HEAD:" + rel}, [=, this](int st, std::string head) {
                    if (st) return toast(baseName(file) + " is new. Unstage the whole file");
                    int n = 0;
                    std::string text = mixed(index, contentLines(head), false, wanted, n);
                    if (!n) return toast("There is no staged change here");
                    writeIndex(top, rel, text, "Unstaged this part");
                });
            });
        });
    }
    // Which changes the chosen lines touch. On a page, by the numbers beside its rows; the old side of both kinds of pages is the base.
    std::function<bool(const ChangeBlock&)> touching(const DiffView* page, int a, int b, bool) {
        std::set<int> olds, news;
        if (page) for (int r = std::max(a, 0); r <= b && r < (int)page->rows.size(); r++) { auto& x = page->rows[r]; if (x.kind == '-') olds.insert(x.oldNo - 1); if (x.kind == '+') news.insert(x.newNo - 1); }
        const bool rows = page != nullptr;
        return [=](const ChangeBlock& k) {
            if (!rows) return k.a == k.b ? a <= k.a && k.a <= b : k.a <= b && a < k.b;
            auto any = [](const std::set<int>& s, int from, int to) { auto i = s.lower_bound(from); return i != s.end() && *i < to; };
            return any(news, k.a, k.b) || any(olds, k.c, k.d);
        };
    }
    void withFile(const std::string& path, std::function<void(std::string top, std::string rel)> f) {
        std::string dir = existingDir(dirName(path)), rest = path.substr(dir.size() + 1);
        git(dir, {"rev-parse", "--show-toplevel", "--show-prefix"}, [=](int st, std::string out) {
            if (st) return toast(baseName(path) + " is not in a git repository");
            auto l = ::split(out, '\n');
            f(l[0], (l.size() > 1 ? l[1] : "") + rest);
        });
    }

    // ------------------------------------------------------------ conflicts

    static std::vector<Conflict> conflicts(const Lines& l) {
        std::vector<Conflict> r;
        Conflict c{-1, -1, -1, -1};
        for (int i = 0; i < (int)l.size(); i++) {
            if (l[i].size() < 7 || !strchr("<|=>", l[i][0])) continue;
            if (startsWith(l[i], "<<<<<<< ")) c = {i, -1, -1, -1};
            else if (c.start < 0) continue;
            else if (startsWith(l[i], "|||||||") && c.middle < 0) c.base = i;
            else if (l[i] == "=======" && c.middle < 0) c.middle = i;
            else if (startsWith(l[i], ">>>>>>> ") && c.middle >= 0) { c.end = i; r.push_back(c); c = {-1, -1, -1, -1}; }
        }
        return r;
    }
    void markConflicts(NibDoc id, Doc& d) {
        auto all = conflicts(d.c.now);
        if (all.empty() && !d.conflicts) return;
        d.conflicts = !all.empty();
        const std::string names = "Keep This Side\tKeep the Other Side\tKeep Both";
        std::vector<NibMark> m;
        for (auto& c : all) {
            m.push_back({{{c.start, 0}, {c.start, 0}}, NIB_MARK_BUTTONS, NIB_ACCENT, {0, (uint32_t)names.size()}});
            for (int l = c.start; l <= c.end; l++) if (l != c.middle && !(c.base >= 0 && l >= c.base && l < c.middle)) m.push_back({{{l, 0}, {l, 0}}, NIB_MARK_LINE, (uint16_t)(l < c.middle ? NIB_ADDED : NIB_NOTE), {0, 0}});
        }
        nib_marks(id, nib_revision(id), kConflicts, 0, 1 << 30, m.data(), (uint32_t)m.size(), names.data(), (uint32_t)names.size());
    }
    void solve(NibDoc id, int line, int which) {
        auto it = docs.find(id);
        if (it == docs.end()) return;
        auto& l = it->second.c.now;
        for (auto& c : conflicts(l)) {
            if (line < c.start || line > c.end) continue;
            std::string text;
            auto put = [&](int a, int b) { for (int i = a; i < b; i++) text += l[i] + "\n"; };
            if (which != 1) put(c.start + 1, c.base >= 0 ? c.base : c.middle);
            if (which != 0) put(c.middle + 1, c.end);
            NibRange r = {{c.start, 0}, {c.end + 1, 0}};
            if (c.end + 1 >= (int)l.size()) { r.end = {c.end, (int)l[c.end].size()}; if (!text.empty()) text.pop_back(); }
            NibEdit e{r, {0, (uint32_t)text.size()}};
            nib_edit(id, nib_revision(id), &e, 1, text.data(), (uint32_t)text.size());
            return;
        }
        toast("The caret is not in a conflict");
    }
    void nextConflict() {
        auto it = docs.find(caret.doc);
        if (it == docs.end()) return;
        auto all = conflicts(it->second.c.now);
        if (all.empty()) return toast("This file has no conflicts");
        int line = all[0].start;
        for (auto& c : all) if (c.start > caret.line) { line = c.start; break; }
        nib_select(caret.doc, {{line, 0}, {line, 0}});
    }

    // ------------------------------------------------------------ the repository

    void clear(bool noRepo) {
        if (repo || known != noRepo || !raw.empty()) {
            repo = merging = false; known = noRepo;
            now = {}; raw.clear(); top.clear(); gitDir.clear();
            nib_files(nullptr, 0, "", 0);
            nib_status("", 0);
            nib_context("git.repository", 14, 0);
        }
        panel();
    }
    void refresh() {
        std::string dir = enabled ? folder() : "";
        next = seconds() + 3;
        if (dir.empty() || !isDir(dir)) return clear(true);
        if (looking) { again = true; return; }
        looking = true;
        again = false;
        double began = seconds();
        auto end = [this, began] {
            // A repository that takes long to look through is looked at less often.
            looking = false;
            next = seconds() + std::clamp((seconds() - began) * 20, 3.0, 60.0);
            if (again) refresh();
        };
        git(dir, {"rev-parse", "--show-cdup", "--absolute-git-dir"}, [=, this](int st, std::string out) {
            if (st) { clear(true); return end(); }
            auto f = ::split(out, '\n');
            std::string top = dir, own = f.size() > 1 ? f[1] : "";  // spelled like the paths in the tree, even behind a symbolic link
            for (size_t i = 0; i + 2 < f[0].size() && f[0].compare(i, 3, "../") == 0; i += 3) top = dirName(top);
            if (!own.empty() && !gitDirs.count(own)) gitDirs[own] = dirState(own);
            git(dir, kGitFilters, [=, this](int, std::string filters) {
                git(top, {"status", "--porcelain=v1", "-b", "-z", "-uall", "--ignore-submodules=dirty"}, [=, this](int st, std::string out) {
                    if (dir != folder()) again = true;
                    else if (st) clear(true);
                    else { gitDir = own; take(top, out); }
                    end();
                }, gitFilterOverrides(filters));
            });
        });
    }
    static int colourOf(char s) { return s == '?' || s == 'A' ? NIB_ADDED : s == 'D' ? NIB_REMOVED : s == 'U' ? NIB_ERROR : NIB_CHANGED; }
    static std::string tagOf(char s) { return s == '?' ? "U" : s == 'U' ? "!" : std::string(1, s); }
    void take(const std::string& where, const std::string& out) {
        bool merge = exists(gitDir + "/MERGE_HEAD");
        if (!repo || top != where || raw != out || merge != merging) {
            repo = known = true;
            merging = merge;
            top = where; raw = out;
            now = parseChanges(out);
            Block text;
            std::vector<NibFile> files;
            for (auto* list : {&now.staged, &now.open}) for (auto& g : *list) {
                NibFile f{text.add(top + "/" + g.path), (uint16_t)colourOf(g.state), 0, {}};
                memcpy(f.tag, tagOf(g.state).data(), 1);
                files.push_back(f);
            }
            nib_files(files.data(), (uint32_t)files.size(), text.s.data(), (uint32_t)text.s.size());
            std::string word = (now.branch.empty() ? "No branch" : now.branch) + (files.empty() ? "" : "*");
            nib_status(word.data(), (uint32_t)word.size());
            nib_context("git.repository", 14, 1);
            panel();
        }
        // Pages that compare with the staged version follow what happened to it.
        Lines keys;
        for (auto& [k, v] : pages) if (v.root == top && (startsWith(k, "index:") || startsWith(k, "open:"))) keys.push_back(k);
        for (auto& k : keys) {
            bool staged = startsWith(k, "index:");
            GitFile g{k.substr(k.find(':') + 1 + top.size() + 1), "", 'M'};
            for (auto& x : staged ? now.staged : now.open) if (x.path == g.path) g = x;
            sidePage(g, staged, false);
        }
    }
    // Staged: the last commit against the staged version. Otherwise the staged version against the file.
    void sidePage(const GitFile& g, bool staged, bool open) {
        std::string where = top, abs = top + "/" + g.path, key = (staged ? "index:" : "open:") + abs, index = ":0:" + g.path;
        auto read = [this, where](const std::string& what, std::function<void(std::string)> f) {
            if (what.empty()) return f("");
            git(where, {"show", "--no-textconv", "--no-ext-diff", what}, [f](int st, std::string out) { f(st ? "" : out); });
        };
        read(staged ? (g.state == 'A' ? "" : "HEAD:" + (g.from.empty() ? g.path : g.from)) : index, [=, this](std::string old) {
            read(staged && g.state != 'D' ? index : "", [=, this](std::string text) {
                auto none = [](Lines l) { return l.size() == 1 && l[0].empty() ? Lines{} : l; };
                const bool note = isNotebook(abs);
                std::optional<Lines> side = staged ? contentLines(text, note) : linesOf(abs);
                if (!side) { if (open) toast("Cannot open " + baseName(abs), true); return; }
                std::string all;
                for (auto& l : *side) all += l + "\n";
                std::string both = std::to_string(std::hash<std::string>{}(old)) + "/" + std::to_string(std::hash<std::string>{}(all));
                if (!open && shown[key] == both) return;
                if (!open && !pages.count(key)) return;
                shown[key] = both;
                DiffView v;
                v.root = where;
                addChanges(v, g.path, old.empty() ? Lines{} : none(contentLines(old, note)), staged && text.empty() ? Lines{} : *side, note ? langById("python") : nullptr);
                int at = 0;
                while (at < (int)v.rows.size() && !changed(v.rows[at])) at++;
                if (at == (int)v.rows.size()) at = 0;
                showPage(key, baseName(abs) + (staged ? " (staged)" : " (not staged)"), std::move(v), open ? at : -1);
            });
        });
    }

    // ------------------------------------------------------------ the panel

    void panel() {
        Parts p;
        rows.clear();
        std::string title = !repo ? "Source Control" : now.branch.empty() ? "No branch" : now.branch;
        if (!repo) {
            if (known) {
                p.add(NIB_PART_NOTE, 0, enabled ? "No git repository here" : "git.enabled is off", 0, NIB_MUTED);
                if (enabled && !folder().empty()) p.add(NIB_PART_BUTTON, kInit, busy.empty() ? "Initialize Repository" : busy + "\u2026", busy.empty() ? NIB_PART_STRONG : NIB_PART_OFF);
            }
        } else {
            std::string hint = merging ? "Message (optional)" : std::string("Message") + (!sys::kMac ? " (Ctrl+Enter commits)" : " (\u2318\u21a9 commits)");
            auto& f = p.add(NIB_PART_FIELD, kMessage, "");
            f.detail = p.text.add(hint);
            size_t staged = now.staged.size(), open = now.open.size();
            unsigned off = busy.empty() ? 0 : NIB_PART_OFF;
            p.add(NIB_PART_BUTTON, kCommit, !busy.empty() ? busy + "\u2026" : staged ? "Commit " + plural(staged, "Staged File") : open ? "Commit All (" + plural(open, "File") + ")" : merging ? "Commit the Merge" : "Nothing to Commit",
                  staged + open == 0 && !merging ? NIB_PART_OFF : off | NIB_PART_STRONG | (merging ? 0 : NIB_PART_WANTS_TEXT));
            if (merging) p.add(NIB_PART_BUTTON, kAbort, "Give Up the Merge\u2026", off);
            if (now.behind) p.add(NIB_PART_BUTTON, kPull, "Pull \u2193" + std::to_string(now.behind), off | (now.ahead ? NIB_PART_JOINED : 0));
            if (now.ahead) p.add(NIB_PART_BUTTON, kPush, "Push \u2191" + std::to_string(now.ahead), off);
            for (bool st : {true, false}) {
                auto& files = st ? now.staged : now.open;
                if (files.empty()) continue;
                const unsigned can = NIB_PART_MENU | (st ? NIB_PART_REMOVE : NIB_PART_ADD | NIB_PART_UNDO);
                rows[st ? kStaged : kOpen] = {true, st, {}};
                auto& h = p.add(NIB_PART_HEADING, st ? kStaged : kOpen, st ? "Staged Changes" : "Changes", can);
                h.tag = p.text.add(std::to_string(files.size()));
                for (auto& g : files) {
                    auto [id, fresh] = ids.insert({(st ? "s" : "o") + g.path, kFiles + (int)ids.size()});
                    rows[id->second] = {false, st, g};
                    std::string path = isFolder(g) ? g.path.substr(0, g.path.size() - 1) : g.path, dir = path.find('/') == std::string::npos || isFolder(g) ? "" : dirName(path);
                    auto& r = p.add(NIB_PART_ITEM, id->second, baseName(path), can | (g.state == 'D' ? NIB_PART_STRUCK : 0), colourOf(g.state));
                    r.detail = p.text.add(dir);
                    r.tag = p.text.add(tagOf(g.state));
                    if (g.state != 'D') r.file = p.text.add(top + "/" + g.path);
                }
            }
            if (!staged && !open) p.add(NIB_PART_HEADING, kNote, "No changes", 0, NIB_FAINT);
        }
        nib_panel(title.data(), (uint32_t)title.size(), p.v.data(), (uint32_t)p.v.size(), p.text.s.data(), (uint32_t)p.text.s.size());
    }
    std::vector<GitFile> filesOf(const Row& r) const { return !r.title ? std::vector<GitFile>{r.file} : r.staged ? now.staged : now.open; }
    void panelEvent(int id, int what) {
        if (what == NIB_DO_SHOWN) return refresh();
        if (what == NIB_DO_TYPED) return;
        if (what == NIB_DO_SUBMIT || id == kCommit) return commit();
        if (id == 0 && what == NIB_DO_OPEN) return switchBranch();  // the title
        if (id == kPull) return pull();
        if (id == kPush) return push();
        if (id == kInit) return init();
        if (id == kAbort) return abortMerge();
        auto it = rows.find(id);
        if (it == rows.end()) return;
        Row r = it->second;
        auto files = filesOf(r);
        if (what == NIB_DO_ADD) stage(files, true);
        else if (what == NIB_DO_REMOVE) stage(files, false);
        else if (what == NIB_DO_UNDO) discard(files);
        else if (what == NIB_DO_MENU) menu(r, files);
        else if (r.title) stage(files, !r.staged);
        else openChanges(r);
    }
    void openChanges(const Row& r) {
        std::string abs = top + "/" + r.file.path;
        if (isFolder(r.file) || isDir(abs)) return toast(baseName(r.file.path.substr(0, r.file.path.size() - isFolder(r.file))) + " is a repository of its own. Open it as a folder to see its changes");
        if (isPicture(abs)) return showChanges(abs);  // there are no lines to compare
        if (r.staged) return sidePage(r.file, true, true);
        if (r.file.state == '?' || r.file.state == 'U' || r.file.state == 'A') { if (exists(abs)) openFile(abs); else toast(baseName(abs) + " no longer exists"); return; }
        for (auto& g : now.staged) if (g.path == r.file.path) return sidePage(r.file, false, true);
        showChanges(abs, r.file.from);  // follows the typing
    }
    void menu(const Row& r, const std::vector<GitFile>& files) {
        std::string abs = top + "/" + r.file.path;
        std::vector<Choice> m;
        if (!r.title) {
            if (r.file.state != '?') m.push_back({"Show Changes", "", "", [=, this] { openChanges(r); }});
            if (exists(abs)) m.push_back({"Open File", "", "", [=, this] { openFile(abs); }});
            m.push_back({});
        }
        if (r.staged) m.push_back({r.title ? "Unstage All" : "Unstage", "", "", [=, this] { stage(files, false); }});
        else {
            m.push_back({r.title ? "Stage All" : "Stage", "", "", [=, this] { stage(files, true); }});
            m.push_back({r.title ? "Discard All Changes\u2026" : r.file.state == '?' ? std::string(sys::kWindows ? "Move to Recycle Bin\u2026" : "Move to Trash\u2026") : "Discard Changes\u2026", "", "", [=, this] { discard(files); }});
        }
        if (!r.title && r.file.state != '?') { m.push_back({}); m.push_back({"File History\u2026", "", "", [=, this] { history(abs); }}); }
        choose("", std::move(m), true);
    }

    // ------------------------------------------------------------ changing the repository

    void write(const std::string& label, Lines args, const std::string& input, std::function<void()> then, bool literal = true, std::function<bool(std::string)> failed = nullptr) {
        if (!busy.empty()) return toast("git is still busy: " + busy);
        std::string dir = repo ? top : folder();
        if (dir.empty()) return toast("Open a folder first");
        busy = label;
        panel();
        start(gitWriteArgs(std::move(args), literal), dir, input, [=, this](int st, std::string out) {
            busy.clear();
            if (st == -2) toast(label + " took too long and was stopped", true);
            else if (st && !(failed && failed(out))) toast(label + " failed: " + reason(out), true);
            else if (!st && then) then();
            for (auto& [id, d] : docs) update(id, false);
            refresh();
            panel();
        }, 600000, true);
    }
    void stage(std::vector<GitFile> files, bool on, std::function<void()> then = nullptr) {
        files.erase(std::remove_if(files.begin(), files.end(), isFolder), files.end());
        if (files.empty()) return toast("A folder with its own repository cannot be staged here");
        auto go = [=, this] {
            if (on) write("Staging", {"add", "-A", "--pathspec-from-file=-", "--pathspec-file-nul"}, pathList(files), then);
            else write("Unstaging", {"reset", "-q", "--pathspec-from-file=-", "--pathspec-file-nul"}, pathList(files), then);
        };
        std::string open;
        if (on) for (auto& g : files) if (g.state == 'U') if (auto t = readFile(top + "/" + g.path); t && !conflicts(contentLines(*t)).empty()) open += (open.empty() ? "" : ", ") + baseName(g.path);
        if (open.empty()) return go();
        ask(open + " still " + (open.find(',') == std::string::npos ? "has" : "have") + " conflict markers. Stage anyway?", "Staging tells git that the conflict is solved.", "Stage Anyway", go);
    }
    void discard(const std::vector<GitFile>& files) {
        std::vector<GitFile> back, fresh;
        for (auto& g : files) {
            if (isFolder(g) || isDir(top + "/" + g.path)) continue;
            if (g.state == '?') fresh.push_back(g);
            else if (g.state == 'M' || g.state == 'D') back.push_back(g);
        }
        size_t n = back.size() + fresh.size();
        if (!n) return toast(files.size() == 1 && files[0].state == 'U' ? "Solve the conflict in the file, then stage it" : "Nothing here can be discarded");
        const std::string bin = sys::kWindows ? "Recycle Bin" : "Trash";
        std::string what = n == 1 ? baseName((back.empty() ? fresh : back)[0].path) : plural(n, "file"), detail;
        if (!back.empty()) detail = (back.size() == 1 ? "The file goes" : std::to_string(back.size()) + " files go") + std::string(" back to the staged version, or to the last commit. This cannot be undone.");
        if (!fresh.empty()) detail += (detail.empty() ? "" : " ") + (back.empty() && fresh.size() == 1 ? "The file is" : plural(fresh.size(), "new file") + (fresh.size() == 1 ? " is" : " are")) + " not in git yet and will be moved to the " + bin + ".";
        ask(back.empty() ? "Move " + what + " to the " + bin + "?" : "Discard the changes in " + what + "?", detail, back.empty() ? "Move to " + bin : "Discard Changes", [=, this, where = top] {
            auto rest = [=] { for (auto& g : fresh) { std::string p = where + "/" + g.path; nib_trash(p.data(), (uint32_t)p.size()); } };
            if (back.empty()) { rest(); next = 0; return; }
            write("Discarding", {"checkout", "-q", "--pathspec-from-file=-", "--pathspec-file-nul"}, pathList(back), [=, this] {
                for (auto& g : back) if (auto* d = byPath(where + "/" + g.path)) nib_reload(idOf(*d));
                rest();
            });
        });
    }
    std::string unsaved() {
        std::string first;
        int n = 0;
        for (auto& [id, d] : docs) if (startsWith(d.path, top + "/") && info(id, NIB_INFO_UNSAVED) == "1") { if (!n++) first = baseName(d.path); }
        return !n ? "" : n == 1 ? first + " has" : plural(n, "file") + " have";
    }
    void commit() {
        if (!repo) return toast("This folder is not in a git repository");
        std::string text = trim(message);
        if (now.staged.empty() && now.open.empty() && !merging) return toast("There is nothing to commit");
        for (auto& g : now.open) if (g.state == 'U') return toast(baseName(g.path) + " has a conflict. Solve it and stage the file first", true);
        if (text.empty() && !merging) { nib_command("workbench.view.scm.show", 23); return toast("Write a message for the commit first"); }
        auto run = [=, this] {
            Lines args = {"commit", "-F", "-"};
            if (text.empty()) args = {"commit", "--no-edit"};
            write("Committing", args, text.empty() ? "" : text + "\n", [=] {
                nib_field("", 0);
                toast(text.empty() ? "Committed the merge" : "Committed \u201c" + text + "\u201d");
            }, false);
        };
        if (!now.staged.empty() || now.open.empty()) return run();
        auto all = [=, this] { stage(now.open, true, run); };
        if (auto u = unsaved(); !u.empty()) return ask(u + " unsaved edits", "They would not be part of this commit.", "Commit Anyway", all);
        all();
    }
    void push() {
        if (now.branch.empty()) return toast("There is no branch to push");
        if (!now.upstream.empty()) return write("Pushing", {"push"}, "", [] { toast("Pushed"); }, false);
        write("Pushing", {"push", "-u", "origin", now.branch}, "", [] { toast("Pushed"); }, false);
    }
    void pull() { write("Pulling", {"pull", "--ff-only"}, "", [] { nib_reload(0); toast("Up to date with the remote"); }, false); }
    void init() {
        if (repo) return toast("This folder already is in a git repository");
        write("Creating the repository", {"init", "-q"}, "", nullptr, false);
    }

    // ------------------------------------------------------------ branches

    struct Branch { std::string name, detail; bool remote, current; };
    void branches(std::function<void(std::vector<Branch>)> f) {
        if (!repo) return toast("This folder is not in a git repository");
        git(top, {"for-each-ref", "--sort=-committerdate", "--format=%(refname)%1f%(refname:short)%1f%(committerdate:unix)%1f%(HEAD)%1f%(symref)%1f%(contents:subject)", "refs/heads", "refs/remotes"}, [f](int st, std::string out) {
            if (st) return toast("git cannot list the branches", true);
            std::vector<Branch> all;
            std::set<std::string> local;
            for (auto& l : ::split(out, '\n')) {
                auto x = ::split(l, '\x1f');
                if (x.size() < 6 || !x[4].empty()) continue;
                bool remote = startsWith(x[0], "refs/remotes/");
                if (!remote) local.insert(x[1]);
                all.push_back({x[1], timeAgo(atoll(x[2].c_str()), time(nullptr)) + kDot + x[5], remote, x[3] == "*"});
            }
            std::erase_if(all, [&](auto& b) { return b.remote && local.count(b.name.substr(b.name.find('/') + 1)); });
            std::stable_partition(all.begin(), all.end(), [](auto& b) { return !b.remote; });
            f(std::move(all));
        });
    }
    void change(const std::string& label, Lines args, const std::string& say) {  // goes to other files
        auto go = [=, this] { write(label, args, "", [=] { nib_reload(0); toast(say); }, false); };
        if (auto u = unsaved(); !u.empty()) return ask(u + " unsaved edits", "They stay in the editor, on top of the files of the other branch.", "Continue", go);
        go();
    }
    void switchBranch() {
        branches([this](std::vector<Branch> all) {
            std::vector<Choice> list;
            for (auto& b : all) if (!b.current) list.push_back({b.name, b.detail, b.remote ? "remote" : "", [=, this] {
                if (b.remote) change("Switching", {"switch", "--track", b.name}, "On branch " + b.name.substr(b.name.find('/') + 1));
                else change("Switching", {"switch", b.name}, "On branch " + b.name);
            }});
            list.push_back({"Create a New Branch\u2026", "from " + (now.branch.empty() ? "here" : now.branch), "", [this] { createBranch(); }});
            choose("Switch to a branch", std::move(list));
        });
    }
    void createBranch() {
        if (!repo) return toast("This folder is not in a git repository");
        const std::string title = "Name of the new branch, from " + (now.branch.empty() ? "here" : now.branch);
        nib_prompt(waitFor([this](int, std::string name) {
            name = trim(name);
            std::replace(name.begin(), name.end(), ' ', '-');
            if (name.empty()) return;
            if (name[0] == '-') return toast("A branch cannot begin with -");
            write("Creating the branch", {"switch", "-c", name}, "", [=] { toast("On the new branch " + name); }, false);
        }), title.data(), (uint32_t)title.size(), "", 0);
    }
    void mergeBranch() {
        if (merging) return toast("A merge is not finished yet. Commit it or give it up first");
        branches([this](std::vector<Branch> all) {
            std::vector<Choice> list;
            for (auto& b : all) if (!b.current) list.push_back({b.name, b.detail, b.remote ? "remote" : "", [=, this] {
                auto go = [=, this] {
                    write("Merging", {"merge", "--no-edit", b.name}, "", [=] { nib_reload(0); toast("Merged " + b.name); }, false, [=, this](std::string out) {
                        if (out.find("CONFLICT") == std::string::npos && !exists(gitDir + "/MERGE_HEAD")) return false;
                        nib_reload(0);
                        nib_command("workbench.view.scm.show", 23);
                        toast("The merge has conflicts. Solve them in the files marked with !, stage these and commit", true);
                        return true;
                    });
                };
                if (auto u = unsaved(); !u.empty()) return ask(u + " unsaved edits", "Save them first if they should not get into the way of the merge.", "Merge Anyway", go);
                go();
            }});
            if (list.empty()) return toast("There is no other branch");
            choose("Merge into " + (now.branch.empty() ? "the current commit" : now.branch), std::move(list));
        });
    }
    void deleteBranch() {
        branches([this](std::vector<Branch> all) {
            std::vector<Choice> list;
            for (auto& b : all) if (!b.current && !b.remote) list.push_back({b.name, b.detail, "", [=, this] {
                // -d refuses while there are commits that would be lost.
                ask("Delete the branch " + b.name + "?", "Only here, not at the remote. git refuses if it has commits that are nowhere else.", "Delete Branch", [=, this] { write("Deleting the branch", {"branch", "-d", b.name}, "", [=] { toast("Deleted " + b.name); }, false); });
            }});
            if (list.empty()) return toast("There is no other branch here");
            choose("Delete a branch", std::move(list));
        });
    }
    void abortMerge() {
        if (!merging) return toast("There is no merge to give up");
        ask("Give up the merge?", "The files go back to how they were before it. What you solved so far is lost.", "Give Up the Merge", [this] { write("Giving up the merge", {"merge", "--abort"}, "", [] { nib_reload(0); toast("The merge was given up"); }, false); });
    }

    // ------------------------------------------------------------ events

    struct { NibDoc doc = 0; std::string path; int line = 0; } caret;
    void command(const std::string& id, const NibEvent& e, const std::string& about) {
        std::string page = info(0, NIB_INFO_PAGE), path = about;
        const int line = e.range.start.line, last = std::max(line, e.range.end.byte || e.range.end.line == line ? e.range.end.line : e.range.end.line - 1);
        caret = {e.doc, e.doc ? info(e.doc, NIB_INFO_PATH) : "", line};
        if (auto p = pages.find(page); path.empty() && p != pages.end() && line < (int)p->second.rows.size() && !p->second.rows[line].path.empty()) path = p->second.root + "/" + p->second.rows[line].path;
        auto file = [&](bool staged) {
            std::vector<GitFile> r;
            for (auto& g : staged ? now.staged : now.open) if (top + "/" + g.path == path) r.push_back(g);
            if (r.empty()) toast(staged ? "This file has nothing staged" : "This file has no changes to stage or discard");
            return r;
        };
        auto needsFile = [&] { if (path.empty()) toast("Open a file first"); return !path.empty(); };
        if (id == "git.commit") commit();
        else if (id == "git.stageAll") { if (now.open.empty()) toast("There is nothing to stage"); else stage(now.open, true); }
        else if (id == "git.unstageAll") { if (now.staged.empty()) toast("Nothing is staged"); else stage(now.staged, false); }
        else if (id == "git.stage") { if (auto f = file(false); !f.empty()) stage(f, true); }
        else if (id == "git.unstage") { if (auto f = file(true); !f.empty()) stage(f, false); }
        else if (id == "git.stageSelectedRanges") stagePart(caret.path, line, last);
        else if (id == "git.unstageSelectedRanges") unstagePart(line, last);
        else if (id == "git.clean") { if (auto f = file(false); !f.empty()) discard(f); }
        else if (id == "git.checkout") switchBranch();
        else if (id == "git.branch") createBranch();
        else if (id == "git.merge") mergeBranch();
        else if (id == "git.deleteBranch") deleteBranch();
        else if (id == "git.mergeAbort") abortMerge();
        else if (id == "git.push") push();
        else if (id == "git.pull") pull();
        else if (id == "git.fetch") write("Fetching", {"fetch"}, "", [] { toast("Fetched"); }, false);
        else if (id == "git.init") init();
        else if (id == "git.changedFiles") changedFiles();
        else if (id == "git.openChange") { if (needsFile()) showChanges(path); }
        else if (id == "git.openAllChanges") showAllChanges();
        else if (id == "gitlens.showQuickFileHistory") { if (needsFile()) history(path); }
        else if (id == "gitlens.showQuickRepoHistory") history("");
        else if (id == "gitlens.showQuickCommitDetails") {
            auto d = docs.find(e.doc);
            if (d == docs.end()) return;
            int orig = 0;
            if (auto* c = commitAt(d->second, line, &orig)) showCommit(d->second.dir, c->hash, c->path, orig);
            else if (line < (int)d->second.marks.size() && d->second.marks[line]) showChanges(d->second.path);
            else toast("git has no commit for this line");
        }
        else if (id == "git.revertSelectedRanges") revert(e.doc, line);
        else if (id == "gitlens.toggleFileBlame") { authors = !authors; for (auto& [i, d] : docs) { wantBlame(i, d); notes(i, d); } }
        else if (id == "gitlens.toggleLineBlame") nib_set("git.blameLine", 13, blameLine ? "false" : "true", blameLine ? 5 : 4);
        else if (id == "merge-conflict.accept.current") solve(e.doc, line, 0);
        else if (id == "merge-conflict.accept.incoming") solve(e.doc, line, 1);
        else if (id == "merge-conflict.accept.both") solve(e.doc, line, 2);
        else if (id == "merge-conflict.next") nextConflict();
        else if (id == "workbench.action.editor.nextChange") nextChange(1);
        else if (id == "workbench.action.editor.previousChange") nextChange(-1);
    }
    void settings() {
        bool was = enabled;
        enabled = setting("git.enabled"); blameLine = setting("git.blameLine"); blameHover = setting("git.blameHover");
        for (auto& [id, d] : docs) { if (was != enabled) update(id, false); else notes(id, d); }
        if (was != enabled) { next = 0; refresh(); }
    }
    void event(const NibEvent& e) {
        auto it = docs.find(e.doc);
        switch (e.kind) {
            case NIB_START:
                root = info(0, NIB_INFO_FOLDER);
                enabled = setting("git.enabled"); blameLine = setting("git.blameLine"); blameHover = setting("git.blameHover");
                panel();
                refresh();
                timer = nib_timer(1500);
                break;
            case NIB_SETTINGS: settings(); break;
            case NIB_FOLDER:
                root = info(0, NIB_INFO_FOLDER);
                ids.clear();
                clear(false);
                refresh();
                break;
            case NIB_DOC_OPEN: {
                auto& d = docs[e.doc];
                std::string path = info(e.doc, NIB_INFO_PATH);
                if (d.path != path) { int a = d.first, b = d.last; d = {}; d.first = a; d.last = b; }
                d.path = path; d.dir = dirName(path); d.notebook = isNotebook(path);
                d.c.now = contentLines(filled([&](char* o, uint32_t n) { return nib_text(e.doc, 0, nib_lines(e.doc), o, n); }));
                if (d.hasBase) compare(e.doc, d);
                markConflicts(e.doc, d);
                update(e.doc);
                break;
            }
            case NIB_DOC_CLOSE: docs.erase(e.doc); break;
            case NIB_DOC_CHANGE: {
                if (it == docs.end()) break;
                auto& d = it->second;
                int at = e.range.start.line, n = e.range.end.line - at;
                Lines fresh = n > 0 ? ::split(filled([&](char* o, uint32_t r) { return nib_text(e.doc, at, n, o, r); }), '\n') : Lines{};
                if (at + e.a > (int)d.c.now.size()) break;
                d.c.now.erase(d.c.now.begin() + at, d.c.now.begin() + at + e.a);
                d.c.now.insert(d.c.now.begin() + at, std::make_move_iterator(fresh.begin()), std::make_move_iterator(fresh.end()));
                if (d.hasBase) compare(e.doc, d);
                markConflicts(e.doc, d);
                break;
            }
            case NIB_DOC_SAVED: if (it != docs.end()) update(e.doc); break;
            case NIB_VIEW:
                if (it == docs.end()) break;
                it->second.first = e.range.start.line; it->second.last = e.range.end.line;
                wantBlame(e.doc, it->second);
                notes(e.doc, it->second);
                break;
            case NIB_TIMER:
                if (e.id != timer) break;
                if (active & 1 || next == 0) watch();
                timer = nib_timer(1500);
                break;
            case NIB_ACTIVE: {
                bool front = (e.a & 1) && !(active & 1), side = (e.a & 2) && !(active & 2);
                active = e.a;
                if (front) for (auto& [id, d] : docs) update(id, false);
                if (front || side) refresh();
                break;
            }
            case NIB_HOVER: hover(e); break;
            case NIB_CARD: pressed(e); break;
            case NIB_PANEL: message = said(); panelEvent(e.id, e.a); break;
            case NIB_PAGE: openRow(said(), e.a); break;
            case NIB_TOUCH:
                if (it == docs.end()) break;
                if (e.id == NIB_MARK_BUTTONS) solve(e.doc, e.range.start.line, e.a);
                else if (int orig = 0; auto* c = commitAt(it->second, e.range.start.line, &orig)) showCommit(it->second.dir, c->hash, c->path, orig);
                break;
            case NIB_COMMAND: command(gitCommand(e.id), e, said()); break;
            case NIB_RAN: case NIB_PICK: {
                auto& all = e.kind == NIB_RAN ? running : asked;
                auto f = all.find(e.id);
                if (f == all.end()) break;
                auto fn = std::move(f->second);
                all.erase(f);
                fn(e.a, said());
                break;
            }
        }
    }
};
std::unique_ptr<Git> git;
}

// In the order of plugin.json, which a test compares
const char* gitCommand(int i) {
    static const char* const all[] = {"git.commit", "git.stageAll", "git.unstageAll", "git.stage", "git.unstage", "git.stageSelectedRanges", "git.unstageSelectedRanges", "git.clean", "git.checkout", "git.branch", "git.merge", "git.deleteBranch", "git.mergeAbort",
        "git.push", "git.pull", "git.fetch", "git.init", "git.changedFiles", "git.openChange", "git.openAllChanges", "gitlens.showQuickFileHistory", "gitlens.showQuickRepoHistory", "gitlens.showQuickCommitDetails", "git.revertSelectedRanges", "gitlens.toggleFileBlame",
        "gitlens.toggleLineBlame", "merge-conflict.accept.current", "merge-conflict.accept.incoming", "merge-conflict.accept.both", "merge-conflict.next", "workbench.action.editor.nextChange", "workbench.action.editor.previousChange"};
    return i >= 0 && i < (int)std::size(all) ? all[i] : "";
}
extern "C" NIB_PLUGIN(git) {
    (void)text;
    if (e->kind == NIB_START) git = std::make_unique<Git>();
    if (git) git->event(*e);
    if (e->kind == NIB_STOP) git.reset();
    return 0;
}
