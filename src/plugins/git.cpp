// Git: change marks, who changed a line, pages of changes, and the changes in the sidebar with staging, commits,
// branches and conflicts. It talks to the window only through nib_plugin.h, and runs on the plugins' thread, so
// neither comparing a long file nor a slow repository holds up typing. Reading git's output is in core/git.cpp.
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include "../core/git.h"
#include "../core/remote.h"
#include "../core/graph.h"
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
    for (auto* f : {"/HEAD", "/logs/HEAD", "/index", "/FETCH_HEAD", "/MERGE_HEAD", "/CHERRY_PICK_HEAD", "/REVERT_HEAD", "/rebase-merge/msgnum", "/refs/stash", "/packed-refs"}) { std::string p = dir + f; r = r * 31 + (unsigned)nib_stamp(p.data(), (uint32_t)p.size()); }
    return (int)r;
}

// Fixed parts of the panel; files are numbered from 1000
enum { kStaged = 1, kOpen, kMessage, kCommit, kPull, kPush, kInit, kAbort, kNote, kSkip, kGraph, kFetch, kBranch, kStash, kPop, kAll, kFiles = 1000 };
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
    bool known = false, repo = false, looking = false, again = false;
    std::string doing;  // merge, rebase, cherry-pick or revert, while one waits for a person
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
            if (remote::is(d.dir)) for (auto* p : {&f[0], &f[1]}) if (!p->empty()) *p = remote::outer(remote::host(d.dir), *p);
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

    void markConflicts(NibDoc id, Doc& d) {
        auto all = findConflicts(d.c.now);
        if (all.empty() && !d.conflicts) return;
        d.conflicts = !all.empty();
        const std::string names = "Keep This Side\tKeep the Other Side\tKeep Both\tMerge Editor";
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
        if (which == 3) return openMerge(it->second.path);
        auto& l = it->second.c.now;
        for (auto& c : findConflicts(l)) {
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
        auto all = findConflicts(it->second.c.now);
        if (all.empty()) return toast("This file has no conflicts");
        int line = all[0].start;
        for (auto& c : all) if (c.start > caret.line) { line = c.start; break; }
        nib_select(caret.doc, {{line, 0}, {line, 0}});
    }

    // ------------------------------------------------------------ the repository

    void clear(bool noRepo) {
        if (repo || known != noRepo || !raw.empty()) {
            repo = false; doing.clear(); known = noRepo;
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
        const double rest = remote::is(dir) ? 5 : 20;  // most of the time there is the way, and not work
        auto end = [this, began, rest] {
            // A repository that takes long to look through is looked at less often.
            looking = false;
            next = seconds() + std::clamp((seconds() - began) * rest, 3.0, 60.0);
            if (again) refresh();
        };
        git(dir, {"rev-parse", "--show-cdup", "--absolute-git-dir"}, [=, this](int st, std::string out) {
            if (st) { clear(true); return end(); }
            auto f = ::split(out, '\n');
            std::string top = dir, own = f.size() > 1 ? remote::is(dir) ? remote::outer(remote::host(dir), f[1]) : f[1] : "";  // spelled like the paths in the tree, even behind a symbolic link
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
        const std::string busyWith = exists(gitDir + "/rebase-merge") || exists(gitDir + "/rebase-apply") ? "rebase" : exists(gitDir + "/MERGE_HEAD") ? "merge" : exists(gitDir + "/CHERRY_PICK_HEAD") ? "cherry-pick" : exists(gitDir + "/REVERT_HEAD") ? "revert" : "";
        if (!repo || top != where || raw != out || busyWith != doing) {
            repo = known = true;
            doing = busyWith;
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
        for (auto i = sided.begin(); i != sided.end();) {  // solved, or given up
            if (std::any_of(now.open.begin(), now.open.end(), [&](auto& g) { return g.state == 'U' && top + "/" + g.path == i->second.path; })) { ++i; continue; }
            nib_sides(i->first, "", 0, nullptr, 0, nullptr, 0, "", 0);
            i = sided.erase(i);
        }
        if (graph.open) loadGraph(false);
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
            p.add(NIB_PART_SIGN, kGraph, "graph");
            const bool merging = doing == "merge", other = !doing.empty() && !merging;
            std::string hint = merging ? "Message (optional)" : other ? "Each commit keeps its message" : std::string("Message") + (!sys::kMac ? " (Ctrl+Enter commits)" : " (\u2318\u21a9 commits)");
            auto& f = p.add(NIB_PART_FIELD, kMessage, "");
            f.detail = p.text.add(hint);
            size_t staged = now.staged.size(), open = now.open.size();
            unsigned off = busy.empty() ? 0 : NIB_PART_OFF;
            p.add(NIB_PART_BUTTON, kCommit, !busy.empty() ? busy + "\u2026" : other ? "Continue the " + title1(doing) : staged ? "Commit " + plural(staged, "Staged File") : open ? "Commit All (" + plural(open, "File") + ")" : merging ? "Commit the Merge" : "Nothing to Commit",
                  staged + open == 0 && doing.empty() ? NIB_PART_OFF : off | NIB_PART_STRONG | (!doing.empty() ? 0 : NIB_PART_WANTS_TEXT));
            if (other && doing != "revert") p.add(NIB_PART_BUTTON, kSkip, "Skip This Commit", off | NIB_PART_JOINED);
            if (!doing.empty()) p.add(NIB_PART_BUTTON, kAbort, other && doing != "revert" ? "Give Up\u2026" : "Give Up the " + title1(doing) + "\u2026", off);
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
        showPanel(p, title);
        if (graph.open) graphBar();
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
        if (id == kSkip) return resume(true);
        if (id == kGraph) return showGraph();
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
        if (r.file.state == 'U' && exists(abs)) return openMerge(abs);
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
        if (!r.title && r.file.state == 'U') {
            m.push_back({"Use This Side for the Whole File\u2026", "", "", [=, this] { takeSide(r.file, false); }});
            m.push_back({"Use the Other Side for the Whole File\u2026", "", "", [=, this] { takeSide(r.file, true); }});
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
        if (on) for (auto& g : files) if (g.state == 'U') if (auto t = readFile(top + "/" + g.path); t && !findConflicts(contentLines(*t)).empty()) open += (open.empty() ? "" : ", ") + baseName(g.path);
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
        const bool merging = doing == "merge";
        if (now.staged.empty() && now.open.empty() && doing.empty()) return toast("There is nothing to commit");
        for (auto& g : now.open) if (g.state == 'U') return toast(baseName(g.path) + " has a conflict. Solve it and stage the file first", true);
        if (!doing.empty() && !merging) return resume(false);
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
        askName(title, "", [this](std::string name) { write("Creating the branch", {"switch", "-c", name}, "", [=] { toast("On the new branch " + name); }, false); });
    }
    static std::string title1(const std::string& s) { return s == "merge" ? "Merge" : s == "rebase" ? "Rebase" : s == "revert" ? "Revert" : "Cherry-Pick"; }
    // For commands that stop where two sides changed the same lines
    std::function<bool(std::string)> stopped(const std::string& what) {
        return [=, this](std::string out) {
            if (what == "cherry-pick" && out.find("is now empty") != std::string::npos) {
                start(gitWriteArgs({"cherry-pick", "--skip"}, false), top, "", [this](int, std::string) { refresh(); }, 60000, true);
                toast("This branch already has these changes");
                return true;
            }
            if (out.find("CONFLICT") == std::string::npos && out.find("needs merge") == std::string::npos && !(what == "merge" && exists(gitDir + "/MERGE_HEAD"))) return false;
            nib_reload(0);
            command("workbench.view.scm.show");
            toast("The " + what + " has conflicts. Solve them in the files marked with !, stage these and " + (what == "merge" ? "commit" : what == "stash" ? "drop the stash" : "continue"), true);
            return true;
        };
    }
    static void command(const std::string& id) { kit::command(id); }
    bool free() {
        if (!repo) toast("This folder is not in a git repository");
        else if (!doing.empty()) toast("A " + doing + " is not finished yet. " + (doing == "merge" ? "Commit" : "Continue") + " it or give it up first");
        return repo && doing.empty();
    }
    // Commands that change the files on the disk
    void act(const std::string& label, Lines args, const std::string& say, const std::string& what = "") {
        auto go = [=, this] { write(label, args, "", [=] { nib_reload(0); toast(say); }, false, what.empty() ? nullptr : stopped(what)); };
        if (auto u = unsaved(); !u.empty()) return ask(u + " unsaved edits", "Save them first if they should not get into the way.", "Continue", go);
        go();
    }
    void merge(const std::string& name) { if (free()) act("Merging", {"merge", "--no-edit", name}, "Merged " + name, "merge"); }
    void mergeBranch() {
        if (!free()) return;
        pickOther("Merge into " + here(), [this](const Branch& b) { merge(b.name); });
    }
    void rebaseBranch() {
        if (!free()) return;
        pickOther("Put the commits of " + here() + " on top of", [this](const Branch& b) { rebase("", b.name); });
    }
    std::string here() const { return now.branch.empty() ? "the current commit" : now.branch; }
    void pickOther(const std::string& title, std::function<void(const Branch&)> f) {
        branches([=, this](std::vector<Branch> all) {
            std::vector<Choice> list;
            for (auto& b : all) if (!b.current) list.push_back({b.name, b.detail, b.remote ? "remote" : "", [=] { f(b); }});
            if (list.empty()) return toast("There is no other branch");
            choose(title, std::move(list));
        });
    }
    void count(Lines revisions, std::function<void(int)> f) {  // -1: git does not know
        revisions.insert(revisions.begin(), {"rev-list", "--count"});
        git(top, revisions, [f](int st, std::string out) { f(st ? -1 : atoi(out.c_str())); });
    }
    // branch "" is the current one. Commits that others may have get new numbers, so that is asked about.
    void rebase(const std::string& branch, const std::string& onto) {
        if (!free()) return;
        const std::string from = branch.empty() ? "HEAD" : branch, name = branch.empty() ? here() : branch;
        auto go = [=, this] {
            Lines args = {"rebase", onto};
            if (!branch.empty()) args.push_back(branch);
            act("Rebasing", args, name + " is on top of " + onto, "rebase");
        };
        count({onto + ".." + from}, [=, this](int all) {
            if (all < 0) return toast("git cannot compare " + name + " with " + onto, true);
            count({from, "--not", onto, "--remotes"}, [=, this](int own) {
                if (all <= own) return go();
                ask(plural(all - own, "commit") + " of " + name + (all - own == 1 ? " is" : " are") + " at the remote already. Rebase anyway?", "They are written anew and get new numbers. You then have to push with force, and everybody who works on this branch has to deal with it.", "Rebase", go);
            });
        });
    }
    void resume(bool skip) {
        if (doing.empty()) return toast("There is nothing to continue");
        if (doing == "merge") return commit();
        if (!skip) for (auto& g : now.open) if (g.state == 'U') return toast(baseName(g.path) + " has a conflict. Solve it and stage the file first", true);
        const std::string what = doing;
        auto go = [=, this] { write(skip ? "Skipping" : "Continuing", {what, skip ? "--skip" : "--continue"}, "", [=] { nib_reload(0); toast("The " + what + " is done"); }, false, stopped(what)); };
        if (skip) return ask("Skip this commit?", "Its changes are left out. What you solved for it is lost.", "Skip", go);
        go();
    }
    void abortMerge() {
        if (doing.empty()) return toast("There is no merge to give up");
        const std::string what = doing;
        ask("Give up the " + what + "?", "The files go back to how they were before it. What you solved so far is lost.", "Give Up the " + title1(what), [=, this] { write("Giving up the " + what, {what, "--abort"}, "", [=] { nib_reload(0); toast("The " + what + " was given up"); }, false); });
    }
    void askName(const std::string& title, const std::string& old, std::function<void(std::string)> f) {
        nib_prompt(waitFor([=](int, std::string name) {
            name = trim(name);
            std::replace(name.begin(), name.end(), ' ', '-');
            if (name.empty() || name == old) return;
            if (name[0] == '-') return toast("A name cannot begin with -");
            f(name);
        }), title.data(), (uint32_t)title.size(), old.data(), (uint32_t)old.size());
    }
    void deleteBranch() {
        branches([this](std::vector<Branch> all) {
            std::vector<Choice> list;
            for (auto& b : all) if (!b.current && !b.remote) list.push_back({b.name, b.detail, "", [=, this] { deleteBranch(b.name); }});
            if (list.empty()) return toast("There is no other branch here");
            choose("Delete a branch", std::move(list));
        });
    }
    void deleteBranch(const std::string& name) {
        count({"refs/heads/" + name, "--not", "HEAD", "--exclude=" + name, "--branches", "--remotes", "--tags"}, [=, this](int lost) {
            if (lost < 0) return toast("git cannot look at " + name, true);
            ask(lost ? "Delete the branch " + name + " and lose " + plural(lost, "commit") + "?" : "Delete the branch " + name + "?",
                lost ? (lost == 1 ? std::string("It is") : "They are") + " on no other branch and at no remote. Afterwards git only finds " + (lost == 1 ? "it" : "them") + " by number, and for some weeks." : "Only here, not at the remote. All of its commits are on other branches as well.",
                lost ? "Delete and Lose " + plural(lost, "Commit") : "Delete Branch", [=, this] { write("Deleting the branch", {"branch", "-D", name}, "", [=] { toast("Deleted " + name); }, false); });
        });
    }
    void reset(const std::string& hash, bool hard) {
        if (!free()) return;
        if (now.branch.empty()) return toast("Check out a branch first");
        count({"HEAD", "--not", hash, "--exclude=" + now.branch, "--branches", "--remotes", "--tags"}, [=, this](int lost) {
            size_t files = now.staged.size();
            for (auto& g : now.open) files += g.state != '?';
            std::string say = hard ? "The files become what they were at this commit." : "The files stay as they are. What came after this commit shows up as changes.";
            if (hard && files) say += " Your uncommitted changes in " + plural(files, "file") + " are lost and cannot be brought back.";
            if (lost > 0) say += " " + plural(lost, "commit") + (lost == 1 ? " is" : " are") + " on no other branch and at no remote. Afterwards git only finds " + (lost == 1 ? "it" : "them") + " by number, and for some weeks.";
            ask("Move " + now.branch + " to " + hash.substr(0, 8) + (hard ? " and discard the changes?" : "?"), say, hard ? "Discard and Move" : "Move the Branch", [=, this] {
                write("Resetting", {"reset", hard ? "--hard" : "--mixed", "-q", hash}, "", [=, this] { nib_reload(0); toast(now.branch + " is at " + hash.substr(0, 8)); }, false);
            });
        });
    }
    void stash() {
        if (!free()) return;
        if (now.staged.empty() && now.open.empty()) return toast("There are no changes to put away");
        act("Stashing", {"stash", "push", "-u", "-q"}, "Put the changes away");
    }
    // Stashes are counted from the newest one, so where it is now is looked up. hash "": the newest one
    void stashDo(const std::string& hash, const std::string& what) {
        if (!free()) return;
        git(top, {"stash", "list", "--format=%H"}, [=, this](int, std::string out) {
            auto all = ::split(trim(out), '\n');
            auto it = hash.empty() ? all.begin() : std::find(all.begin(), all.end(), hash);
            if (it == all.end() || it->empty()) return toast("There is no stash");
            const std::string name = "stash@{" + std::to_string(it - all.begin()) + "}";
            if (what == "drop") return ask("Delete this stash?", "The changes in it are lost.", "Delete Stash", [=, this] { write("Deleting the stash", {"stash", "drop", "-q", name}, "", [] { toast("Deleted the stash"); }, false); });
            act("Bringing back", {"stash", what, "-q", name}, "The changes are back", "stash");
        });
    }

    // ------------------------------------------------------------ the merge editor

    struct Sided {
        Merge m{Lines{}};
        std::string path, titles;
        Lines ours, theirs, base;
        int at = 0;
        bool shown = false, finish = false;
    };
    std::map<NibDoc, Sided> sided;
    std::string wantMerge;
    void openMerge(const std::string& path) {
        auto* d = byPath(path);
        if (isNotebook(path) || (d && !sided.count(idOf(*d)) && findConflicts(d->c.now).empty())) {
            openFile(path);
            if (auto t = d && !isNotebook(path) ? readFile(path) : std::nullopt; t && info(idOf(*d), NIB_INFO_UNSAVED) != "1" && !findConflicts(contentLines(*t)).empty()) {
                wantMerge = path;  // git has just written it, and the editor reads it again
                return nib_reload(idOf(*d));
            }
            return toast(isNotebook(path) ? "Solve the conflicts of a notebook in its text, or choose one side for the whole file" : baseName(path) + " has no conflicts");
        }
        wantMerge = d ? "" : path;
        openFile(path);
        if (d) startMerge(idOf(*d));
    }
    void startMerge(NibDoc id) {
        if (auto s = sided.find(id); s != sided.end()) { s->second.shown = true; return sendSides(id, s->second, true, s->second.at); }
        std::string path = docs[id].path;
        if (!repo || !startsWith(path, top + "/")) return toast(baseName(path) + " is not in the open repository");
        if (findConflicts(docs[id].c.now).empty()) return toast(baseName(path) + " has no conflicts in its text. Choose a side for the whole file from its menu in Source Control");
        const std::string rel = path.substr(top.size() + 1);
        auto texts = std::make_shared<Lines>();
        auto next = std::make_shared<std::function<void()>>();
        *next = [=, this, weak = std::weak_ptr(next)] {
            if (texts->size() < 3) return git(top, {"show", "--no-textconv", "--no-ext-diff", ":" + std::to_string(texts->size() + 1) + ":" + rel}, [=, keep = weak.lock()](int st, std::string out) { texts->push_back(st ? "" : out); (*keep)(); });
            auto d = docs.find(id);
            if (d == docs.end()) return;
            auto signs = findConflicts(d->second.c.now);
            if (signs.empty()) return;
            Sided s;
            s.m = Merge(d->second.c.now);
            s.path = path;
            if (!(*texts)[0].empty()) s.base = contentLines((*texts)[0]);
            s.ours = contentLines((*texts)[1]); s.theirs = contentLines((*texts)[2]);
            const std::string own = signs[0].ourName == "HEAD" && !now.branch.empty() ? now.branch : signs[0].ourName;
            s.titles = "This side: " + own + "\nThe other side: " + signs[0].theirName;
            s.shown = true;
            sided[id] = std::move(s);
            sendSides(id, sided[id], true, 0);
        };
        (*next)();
    }
    void sendSides(NibDoc id, const Sided& s, bool rows, int go = -1) {
        if (!s.shown) return;
        std::vector<NibSide> v;
        Block text;
        if (rows) for (auto& r : mergeRows(s.ours, s.theirs, s.base, docs[id].c.now, s.m)) v.push_back({r.left + 1, r.right + 1, r.part, (uint32_t)(r.leftNew | r.rightNew << 1), r.left < 0 ? NibText{} : text.add(s.ours[r.left]), r.right < 0 ? NibText{} : text.add(s.theirs[r.right])});
        std::vector<NibBlock> b;
        for (auto& p : s.m.parts) b.push_back({p.start, p.state | ((int)b.size() == go ? NIB_BLOCK_GO : 0)});
        nib_sides(id, s.titles.data(), (uint32_t)s.titles.size(), v.data(), (uint32_t)v.size(), b.data(), (uint32_t)b.size(), text.s.data(), (uint32_t)text.s.size());
    }
    void sidesEvent(NibDoc id, int what, int block) {
        auto i = sided.find(id);
        auto d = docs.find(id);
        if (i == sided.end() || d == docs.end()) return;
        auto& s = i->second;
        const int n = (int)s.m.parts.size();
        auto put = [&](int from, int to, bool all) {  // sides for these parts, as one step
            std::vector<NibEdit> edits;
            Block text;
            const Lines& l = d->second.c.now;
            for (int k = from; k < to; k++) {
                auto& p = s.m.parts[k];
                const Lines want = !all ? s.m.chosen(k, what == NIB_SIDES_RIGHT) : what == NIB_SIDES_ALL_RIGHT ? p.theirs : p.ours;
                std::string t;
                for (auto& x : want) t += x + "\n";
                NibRange r{{p.start, 0}, {p.end, 0}};
                if (p.end >= (int)l.size()) {  // up to the very end, where no line break follows
                    r.end = {(int)l.size() - 1, (int)l.back().size()};
                    if (p.start >= (int)l.size()) { r.start = r.end; t = "\n" + t; }
                    if (!t.empty() && !want.empty()) t.pop_back();
                }
                edits.push_back({r, text.add(t)});
            }
            nib_edit(id, nib_revision(id), edits.data(), (uint32_t)edits.size(), text.s.data(), (uint32_t)text.s.size());
        };
        if ((what == NIB_SIDES_LEFT || what == NIB_SIDES_RIGHT) && block >= 0 && block < n) { s.at = block; put(block, block + 1, false); }
        else if (what == NIB_SIDES_ALL_LEFT || what == NIB_SIDES_ALL_RIGHT) put(0, n, true);
        else if (what == NIB_SIDES_NEXT || what == NIB_SIDES_PREVIOUS) {
            const int step = what == NIB_SIDES_NEXT ? 1 : n - 1;
            int to = (s.at + step) % n;
            if (s.m.open()) while (!(s.m.parts[to].state & Merge::Open)) to = (to + step) % n;  // the solved ones only once all are
            s.at = to;
            sendSides(id, s, false, to);
        } else if (what == NIB_SIDES_DONE) {
            if (int open = s.m.open()) return toast(plural(open, "conflict") + (open == 1 ? " is" : " are") + " left");
            if (info(id, NIB_INFO_UNSAVED) != "1") return finished(s);
            s.finish = true;
            command("workbench.action.files.save");
        } else if (what == NIB_SIDES_CLOSED) { s.shown = false; nib_sides(id, "", 0, nullptr, 0, nullptr, 0, "", 0); }
    }
    void finished(Sided& s) {
        s.finish = false;
        const std::string path = s.path;
        std::vector<GitFile> file;
        size_t others = 0;
        for (auto& g : now.open) if (g.state == 'U') { if (top + "/" + g.path == path) file.push_back(g); else others++; }
        if (file.empty()) return toast(baseName(path) + " has no conflict any more");
        stage(file, true, [=, this] { toast(baseName(path) + " is solved. " + (others ? plural(others, "more file") + (others == 1 ? " has" : " have") + " conflicts" : doing == "merge" ? "Commit to finish the merge" : "Continue the " + doing + " in Source Control")); });
    }
    void takeSide(const GitFile& g, bool other) {
        ask(std::string("Use ") + (other ? "the other side" : "this side") + " for all of " + baseName(g.path) + "?", "What you solved in it so far is lost, and what the " + std::string(other ? "first" : "other") + " side changed is left out.", "Use It", [=, this] {
            auto done = [=, this] {
                if (auto* d = byPath(top + "/" + g.path); d && exists(d->path)) nib_reload(idOf(*d)); else nib_reload(0);
                toast(baseName(g.path) + " is solved");
            };
            write("Solving", {"checkout", other ? "--theirs" : "--ours", "--", g.path}, "", [=, this] { write("Staging", {"add", "--", g.path}, "", done); }, true, [=, this](std::string out) {
                if (out.find("does not have") == std::string::npos) return false;
                write("Solving", {"rm", "-q", "--", g.path}, "", done);  // that side deleted it
                return true;
            });
        });
    }

    // ------------------------------------------------------------ the graph

    struct Ref { int kind; std::string id, name, hash, upstream; int ahead = 0, behind = 0; bool here = false, gone = false; };
    struct {
        bool open = false, loading = false, again = false, show = false, more = false;
        int most = 3000, seq = 0;
        std::string known, chosen, head;  // known: what is shown was made from this
        std::vector<GraphCommit> commits;
        std::vector<Ref> refs;
        Lines files;  // of the chosen commit
        std::vector<Row> work;
    } graph;
    const Ref* ref(const std::string& id) const { for (auto& r : graph.refs) if (r.id == id) return &r; return nullptr; }
    const GraphCommit* commitOf(const std::string& hash) const { for (auto& c : graph.commits) if (c.hash == hash) return &c; return nullptr; }
    static std::pair<std::string, std::string> remoteOf(const std::string& name) { size_t i = name.find('/'); return {name.substr(0, i), i == std::string::npos ? "" : name.substr(i + 1)}; }
    void showGraph() {
        if (!repo) return toast("This folder is not in a git repository");
        graph.open = true;
        loadGraph(true);
    }
    void loadGraph(bool show) {
        graph.show |= show;
        if (graph.loading) { graph.again = true; return; }
        graph.loading = true;
        const std::string where = top;
        git(where, {"for-each-ref", "--format=%(refname)%1f%(refname:short)%1f%(objectname)%1f%(*objectname)%1f%(HEAD)%1f%(upstream:short)%1f%(upstream:track,nobracket)%1f%(symref)", "refs/heads", "refs/remotes", "refs/tags"}, [=, this](int, std::string refs) {
            git(where, {"stash", "list", "--format=%H%x1f%P%x1f%gs"}, [=, this](int st, std::string stashes) {
                if (st) stashes.clear();
                git(where, {"rev-parse", "--verify", "-q", "HEAD"}, [=, this](int st, std::string head) {
                    head = st ? "" : trim(head);
                    const std::string known = where + refs + stashes + head + std::to_string(graph.most) + "/" + std::to_string(now.staged.size() + now.open.size());
                    auto end = [this] { graph.loading = false; if (graph.again) { graph.again = false; loadGraph(false); } };
                    if (where != top) { graph.again = true; return end(); }
                    if (known == graph.known && !graph.show) return end();
                    const int most = graph.most;
                    Lines args = {"log", "--date-order", "-n", std::to_string(most + 1), kGraphFormat, "--branches", "--remotes", "--tags"};
                    if (!head.empty()) args.push_back("HEAD");
                    for (auto& l : ::split(stashes, '\n')) if (l.size() > 40) args.push_back(l.substr(0, l.find('\x1f')));
                    args.push_back("--");
                    git(where, args, [=, this](int st, std::string out) {
                        if (where != top) graph.again = true;
                        else if (st && !head.empty()) toast("git cannot list the commits", true);
                        else { graph.known = known; graph.head = head; readGraph(refs, stashes, parseGraph(out), most); }
                        end();
                    });
                });
            });
        });
    }
    void readGraph(const std::string& refs, const std::string& stashes, std::vector<GraphCommit> commits, int most) {
        graph.refs.clear();
        for (auto& l : ::split(refs, '\n')) {
            auto x = ::split(l, '\x1f');
            if (x.size() < 8 || !x[7].empty()) continue;
            Ref r;
            r.kind = startsWith(x[0], "refs/heads/") ? NIB_NAME_BRANCH : startsWith(x[0], "refs/remotes/") ? NIB_NAME_REMOTE : NIB_NAME_TAG;
            r.id = x[0]; r.name = x[0].substr(r.kind == NIB_NAME_BRANCH ? 11 : r.kind == NIB_NAME_REMOTE ? 13 : 10);
            r.hash = x[3].empty() ? x[2] : x[3]; r.here = x[4] == "*"; r.upstream = x[5];
            if (size_t i = x[6].find("ahead "); i != std::string::npos) r.ahead = atoi(x[6].c_str() + i + 6);
            if (size_t i = x[6].find("behind "); i != std::string::npos) r.behind = atoi(x[6].c_str() + i + 7);
            r.gone = x[6] == "gone";
            graph.refs.push_back(std::move(r));
        }
        // The current branch first, then branches, remotes and tags
        std::stable_sort(graph.refs.begin(), graph.refs.end(), [](auto& a, auto& b) { return a.here != b.here ? a.here : a.kind < b.kind; });
        graph.more = (int)commits.size() > most;
        if (graph.more) commits.resize(most);
        // git keeps a stash as a commit with one more for the index and one for new files. Those two would only confuse.
        std::set<std::string> hidden, stashed;
        std::map<std::string, std::string> said;
        for (auto& l : ::split(stashes, '\n')) {
            auto x = ::split(l, '\x1f');
            if (x.size() < 3) continue;
            stashed.insert(x[0]);
            said[x[0]] = x[2];
            auto p = ::split(x[1], ' ');
            for (size_t i = 1; i < p.size(); i++) hidden.insert(p[i]);
            graph.refs.push_back({NIB_NAME_STASH, "stash:" + x[0], "stash", x[0], ""});
        }
        std::erase_if(commits, [&](auto& c) { return hidden.count(c.hash) > 0; });
        for (auto& c : commits) if (stashed.count(c.hash)) { c.parents.resize(std::min<size_t>(1, c.parents.size())); c.subject = said[c.hash]; }
        if (size_t n = now.staged.size() + now.open.size()) {
            GraphCommit c;
            c.hash = "work"; c.subject = "Uncommitted changes in " + plural(n, "file");
            if (!graph.head.empty()) c.parents = {graph.head};
            commits.insert(commits.begin(), std::move(c));
        }
        graph.commits = std::move(commits);

        auto lanes = layLanes(graph.commits, graph.more);
        std::vector<NibPoint> points;
        std::vector<NibLine> lines;
        std::vector<NibName> names;
        Block text;
        std::map<std::string, std::vector<const Ref*>> at;
        for (auto& r : graph.refs) at[r.hash].push_back(&r);
        const long long t = time(nullptr);
        const std::string go = !graph.show || !graph.chosen.empty() || graph.commits.empty() ? "" : graph.commits[0].hash == "work" ? "work" : graph.head;  // where to begin
        for (int i = 0; i < (int)graph.commits.size(); i++) {
            auto& c = graph.commits[i];
            const bool work = c.hash == "work", here = c.hash == graph.head, stash = stashed.count(c.hash);
            points.push_back({text.add(c.hash), text.add(c.subject.empty() ? "(no message)" : c.subject), text.add(c.author), text.add(work ? "" : timeAgo(c.time, t)), text.add(work ? "" : c.hash + " " + c.mail), lanes.lane[i], (uint16_t)lanes.colour[i],
                (uint16_t)((work || stash ? NIB_POINT_HOLLOW : 0) | (c.parents.size() > 1 ? NIB_POINT_SMALL : 0) | (here ? NIB_POINT_HERE : 0) | (go == c.hash ? NIB_POINT_GO : 0))});
            if (auto f = at.find(c.hash); f != at.end()) for (auto* r : f->second)
                names.push_back({i, (uint16_t)r->kind, r->here, text.add(r->id), text.add(r->name + (r->ahead ? " \u2191" + std::to_string(r->ahead) : "") + (r->behind ? " \u2193" + std::to_string(r->behind) : ""))});
        }
        for (auto& l : lanes.lines) lines.push_back({l.row, l.from, l.to, l.colour});
        const std::string title = "Commit Graph";
        nib_graph(title.data(), (uint32_t)title.size(), points.data(), (uint32_t)points.size(), lines.data(), (uint32_t)lines.size(), names.data(), (uint32_t)names.size(), text.s.data(), (uint32_t)text.s.size(), (graph.show ? NIB_GRAPH_OPEN : 0) | (graph.more ? NIB_GRAPH_MORE : 0));
        graph.show = false;
        graphBar();
        if (graph.chosen == "work" || (!graph.chosen.empty() && !commitOf(graph.chosen))) about(graph.chosen);
    }
    static void sendParts(int where, const Parts& p) { nib_about(where, p.v.data(), (uint32_t)p.v.size(), p.text.s.data(), (uint32_t)p.text.s.size()); }
    void graphBar() {
        Parts p;
        unsigned off = busy.empty() ? 0 : NIB_PART_OFF;
        if (!busy.empty()) p.add(NIB_PART_NOTE, 0, busy + "\u2026", 0, NIB_ACCENT);
        else if (!doing.empty()) {
            p.add(NIB_PART_NOTE, 0, "A " + doing + " is not finished", 0, NIB_WARNING);
            p.add(NIB_PART_BUTTON, kCommit, doing == "merge" ? "Commit the Merge" : "Continue", NIB_PART_STRONG);
            p.add(NIB_PART_BUTTON, kAbort, "Give Up\u2026");
        }
        p.add(NIB_PART_BUTTON, kFetch, "Fetch", off);
        if (!doing.empty()) off = NIB_PART_OFF;  // first things first
        p.add(NIB_PART_BUTTON, kPull, "Pull" + (now.behind ? " \u2193" + std::to_string(now.behind) : ""), off | (now.behind ? NIB_PART_STRONG : 0));
        p.add(NIB_PART_BUTTON, kPush, "Push" + (now.ahead ? " \u2191" + std::to_string(now.ahead) : ""), off | (now.ahead ? NIB_PART_STRONG : 0));
        p.add(NIB_PART_BUTTON, kBranch, "New Branch", off);
        p.add(NIB_PART_BUTTON, kStash, "Stash", off | (now.staged.empty() && now.open.empty() ? NIB_PART_OFF : 0));
        const bool any = std::any_of(graph.refs.begin(), graph.refs.end(), [](auto& r) { return r.kind == NIB_NAME_STASH; });
        p.add(NIB_PART_BUTTON, kPop, "Bring Back", off | (any ? 0 : NIB_PART_OFF));
        sendParts(0, p);
    }
    // What stands beside the graph
    void about(const std::string& hash) {
        graph.chosen = hash;
        const int seq = ++graph.seq;
        if (hash == "work") {
            Parts p;
            graph.work.clear();
            p.add(NIB_PART_NOTE, 0, "Uncommitted changes", NIB_PART_STRONG);
            p.add(NIB_PART_BUTTON, kCommit, "Commit\u2026", NIB_PART_STRONG);
            for (bool st : {true, false}) {
                auto& files = st ? now.staged : now.open;
                if (files.empty()) continue;
                p.add(NIB_PART_HEADING, 0, st ? "Staged Changes" : "Changes");
                for (auto& g : files) {
                    auto& r = p.add(NIB_PART_ITEM, kFiles + (int)graph.work.size(), baseName(isFolder(g) ? g.path.substr(0, g.path.size() - 1) : g.path), NIB_PART_MENU | (g.state == 'D' ? NIB_PART_STRUCK : 0), colourOf(g.state));
                    r.detail = p.text.add(g.path.find('/') == std::string::npos || isFolder(g) ? "" : dirName(g.path));
                    r.tag = p.text.add(tagOf(g.state));
                    graph.work.push_back({false, st, g});
                }
            }
            return sendParts(1, p);
        }
        auto* c = commitOf(hash);
        if (!c) return sendParts(1, {});
        git(top, {"show", "--no-notes", "-m", "--first-parent", "--no-ext-diff", "--name-status", "-M", "-z", "--format=%B%x1e", hash, "--"}, [=, this, c = *c](int st, std::string out) {
            if (seq != graph.seq || st) return;
            const size_t cut = out.find('\x1e');
            std::string body = trim(out.substr(0, cut)), subject = body.substr(0, body.find('\n'));
            body = subject.size() < body.size() ? trim(body.substr(subject.size())) : "";
            Parts p;
            const std::string kind = c.parents.size() > 1 ? "Merge of " + c.parents[1].substr(0, 8) + kDot : "";
            p.add(NIB_PART_NOTE, 0, subject.empty() ? "(no message)" : subject, NIB_PART_STRONG);
            if (!body.empty()) p.add(NIB_PART_NOTE, 0, body, 0, NIB_MUTED);
            p.add(NIB_PART_NOTE, 0, c.author + kDot + timeAgo(c.time, time(nullptr)), 0, NIB_MUTED);
            p.add(NIB_PART_NOTE, 0, kind + timeText(c.time) + kDot + hash.substr(0, 10), 0, NIB_FAINT);
            p.add(NIB_PART_BUTTON, kAll, "Show All Changes");
            graph.files.clear();
            auto f = cut == std::string::npos ? Lines{} : ::split(out.substr(cut + 1), '\0');
            std::vector<std::pair<char, std::string>> files;
            for (size_t i = 0; i < f.size(); i++) {
                std::string s = trim(f[i]);
                if (s.empty() || i + 1 >= f.size()) continue;
                const bool two = s[0] == 'R' || s[0] == 'C';
                i += two ? 2 : 1;
                if (i < f.size()) files.push_back({s[0] == 'T' ? 'M' : s[0], f[i]});
            }
            if (files.empty()) p.add(NIB_PART_NOTE, 0, "No files changed", 0, NIB_MUTED);
            else {
                auto& h = p.add(NIB_PART_HEADING, 0, files.size() == 1 ? "File" : "Files");
                h.tag = p.text.add(std::to_string(files.size()));
            }
            for (auto& [s, path] : files) {
                auto& r = p.add(NIB_PART_ITEM, kFiles + (int)graph.files.size(), baseName(path), NIB_PART_MENU | (s == 'D' ? NIB_PART_STRUCK : 0), colourOf(s));
                r.detail = p.text.add(path.find('/') == std::string::npos ? "" : dirName(path));
                r.tag = p.text.add(std::string(1, s));
                graph.files.push_back(path);
                if (graph.files.size() >= 5000) break;
            }
            sendParts(1, p);
        });
    }
    void newBranch(const std::string& hash) {
        askName("Name of the new branch at " + hash.substr(0, 8), "", [=, this](std::string name) { change("Creating the branch", {"switch", "-c", name, hash}, "On the new branch " + name); });
    }
    void newTag(const std::string& hash) {
        askName("Name of the new tag at " + hash.substr(0, 8), "", [=, this](std::string name) { write("Creating the tag", {"tag", name, hash}, "", [=] { toast("Created the tag " + name); }, false); });
    }
    void checkOut(const Ref& r) {
        if (r.kind != NIB_NAME_STASH && !free()) return;
        if (r.here) return toast("You are on " + r.name + " already");
        if (r.kind == NIB_NAME_BRANCH) return change("Switching", {"switch", r.name}, "On branch " + r.name);
        if (r.kind == NIB_NAME_REMOTE) {
            const std::string own = remoteOf(r.name).second;
            if (ref("refs/heads/" + own)) return change("Switching", {"switch", own}, "On branch " + own);
            return change("Switching", {"switch", "--track", r.name}, "On branch " + own);
        }
        if (r.kind == NIB_NAME_TAG) detach(r.hash, r.name);
        else showCommit(top, r.hash, "", 0);
    }
    void detach(const std::string& hash, const std::string& name) {
        if (free()) change("Checking out", {"switch", "--detach", hash}, "At " + name + ", on no branch. Create one before you commit");
    }
    void pushTo(const std::string& branch, const std::string& to, bool track) {  // to: remote/branch
        auto [remote, name] = remoteOf(to);
        Lines args = {"push"};
        if (track) args.push_back("-u");
        args.insert(args.end(), {remote, "refs/heads/" + branch + ":refs/heads/" + name});
        write("Pushing", args, "", [=] { toast("Pushed " + branch); }, false);
    }
    std::string someRemote() const { for (auto& r : graph.refs) if (r.kind == NIB_NAME_REMOTE && startsWith(r.name, "origin/")) return "origin"; for (auto& r : graph.refs) if (r.kind == NIB_NAME_REMOTE) return remoteOf(r.name).first; return "origin"; }
    void nameMenu(const std::string& id) {
        auto* found = ref(id);
        if (!found) return;
        const Ref r = *found;
        std::vector<Choice> m;
        const std::string cur = here();
        auto add = [&](const std::string& label, std::function<void()> f) { m.push_back({label, "", "", std::move(f)}); };
        auto copy = [&] { add("Copy Name", [=] { nib_copy(r.name.data(), (uint32_t)r.name.size()); }); };
        if (r.kind == NIB_NAME_STASH) {
            add("Bring Back and Delete the Stash", [=, this] { stashDo(r.hash, "pop"); });
            add("Bring Back and Keep the Stash", [=, this] { stashDo(r.hash, "apply"); });
            add("Show Changes", [=, this] { showCommit(top, r.hash, "", 0); });
            m.push_back({});
            add("Delete Stash\u2026", [=, this] { stashDo(r.hash, "drop"); });
            return choose("", std::move(m), true);
        }
        if (!r.here) {
            add("Check Out " + r.name, [=, this] { checkOut(r); });
            m.push_back({});
            add("Merge into " + cur, [=, this] { merge(r.name); });
            add("Rebase " + cur + " onto " + r.name, [=, this] { rebase("", r.name); });
            m.push_back({});
        }
        if (r.kind == NIB_NAME_BRANCH) {
            const bool up = !r.upstream.empty() && !r.gone;
            if (r.here) add("Pull", [=, this] { pull(); });
            else if (up && r.behind && !r.ahead) add("Pull " + r.name, [=, this] { auto [remote, name] = remoteOf(r.upstream); write("Pulling", {"fetch", remote, "refs/heads/" + name + ":refs/heads/" + r.name}, "", [=] { toast(r.name + " is up to date with the remote"); }, false); });
            add("Push " + r.name, [=, this] { pushTo(r.name, up ? r.upstream : someRemote() + "/" + r.name, !up); });
            if (up && r.ahead && r.behind) add("Push with Force\u2026", [=, this] {
                ask("Replace " + r.upstream + " with your " + r.name + "?", plural(r.behind, "commit") + " there " + (r.behind == 1 ? "is" : "are") + " not in yours and will be gone from the remote. git refuses if somebody pushed since you last fetched.", "Push with Force", [=, this] {
                    auto [remote, name] = remoteOf(r.upstream);
                    write("Pushing", {"push", "--force-with-lease", remote, "refs/heads/" + r.name + ":refs/heads/" + name}, "", [=] { toast("Pushed " + r.name); }, false);
                });
            });
            m.push_back({});
            add("Rename\u2026", [=, this] { askName("New name for " + r.name, r.name, [=, this](std::string name) { write("Renaming", {"branch", "-m", r.name, name}, "", [=] { toast(r.name + " is now " + name); }, false); }); });
            if (!r.here) add("Delete " + r.name + "\u2026", [=, this] { deleteBranch(r.name); });
        } else if (r.kind == NIB_NAME_REMOTE) {
            add("Delete at the Remote\u2026", [=, this] {
                auto [remote, name] = remoteOf(r.name);
                ask("Delete " + name + " at " + remote + "?", "It is gone for everybody who uses this remote. Branches on this computer stay.", "Delete at the Remote", [=, this] { write("Deleting the branch", {"push", remote, "--delete", "refs/heads/" + name}, "", [=] { toast("Deleted " + r.name); }, false); });
            });
        } else {
            add("Push Tag to " + someRemote(), [=, this] { write("Pushing", {"push", someRemote(), "refs/tags/" + r.name}, "", [=] { toast("Pushed " + r.name); }, false); });
            add("Delete Tag\u2026", [=, this] { ask("Delete the tag " + r.name + "?", "Only here, not at the remote.", "Delete Tag", [=, this] { write("Deleting the tag", {"tag", "-d", r.name}, "", [=] { toast("Deleted " + r.name); }, false); }); });
        }
        m.push_back({});
        copy();
        choose("", std::move(m), true);
    }
    void commitMenu(const std::string& hash) {
        std::vector<Choice> m;
        auto add = [&](const std::string& label, std::function<void()> f) { m.push_back({label, "", "", std::move(f)}); };
        if (hash == "work") {
            add("Commit\u2026", [] { command("workbench.view.scm.show"); });
            add("Stash Changes", [this] { stash(); });
            add("Show All Changes", [this] { showAllChanges(); });
            return choose("", std::move(m), true);
        }
        auto* found = commitOf(hash);
        if (!found) return;
        const GraphCommit c = *found;
        for (auto& r : graph.refs) if (r.kind == NIB_NAME_STASH && r.hash == hash) return nameMenu(r.id);
        const std::string cur = here(), brief = hash.substr(0, 8);
        const Lines first = c.parents.size() > 1 ? Lines{"-m", "1"} : Lines{};  // of a merge: against the branch it went into
        auto with = [&](Lines a) { a.insert(a.end(), first.begin(), first.end()); a.push_back(hash); return a; };
        add("Show All Changes", [=, this] { showCommit(top, hash, "", 0); });
        m.push_back({});
        if (hash != graph.head) add("Check Out This Commit", [=, this] { detach(hash, brief); });
        add("Create Branch Here\u2026", [=, this] { newBranch(hash); });
        add("Create Tag Here\u2026", [=, this] { newTag(hash); });
        m.push_back({});
        if (hash != graph.head) {
            add("Merge into " + cur, [=, this] { merge(hash); });
            add("Rebase " + cur + " onto This", [=, this] { rebase("", hash); });
            add("Cherry-Pick onto " + cur, [=, this, a = with({"cherry-pick"})] { if (free()) act("Cherry-picking", a, "Copied " + brief + " onto " + here(), "cherry-pick"); });
        }
        add("Revert on " + cur, [=, this, a = with({"revert", "--no-edit"})] { if (free()) act("Reverting", a, "Reverted " + brief, "revert"); });
        if (!now.branch.empty() && hash != graph.head) {
            m.push_back({});
            add("Move " + cur + " Here, Keep the Changes\u2026", [=, this] { reset(hash, false); });
            add("Move " + cur + " Here, Discard the Changes\u2026", [=, this] { reset(hash, true); });
        }
        m.push_back({});
        add("Copy Commit Number", [=] { nib_copy(hash.data(), (uint32_t)hash.size()); });
        add("Copy Message", [=] { nib_copy(c.subject.data(), (uint32_t)c.subject.size()); });
        choose("", std::move(m), true);
    }
    void dropped(const std::string& from, const std::string& to) {
        auto *x = ref(from), *y = ref(to);
        if (!x || !y || !free()) return;
        const Ref a = *x, b = *y;
        if (a.kind == NIB_NAME_STASH || b.kind == NIB_NAME_STASH || b.kind == NIB_NAME_TAG) return toast("A " + std::string(a.kind == NIB_NAME_STASH ? "stash" : "branch") + " can only be dropped on a branch, and not on a tag or stash");
        std::vector<Choice> m;
        if (b.kind == NIB_NAME_BRANCH) m.push_back({"Merge " + a.name + " into " + b.name, "", "", [=, this] {
            if (b.here) return merge(a.name);
            auto go = [=, this] { write("Switching", {"switch", b.name}, "", [=, this] { nib_reload(0); act("Merging", {"merge", "--no-edit", a.name}, "Merged " + a.name + " into " + b.name, "merge"); }, false); };
            if (auto u = unsaved(); !u.empty()) return ask(u + " unsaved edits", "They stay in the editor, on top of the files of the other branch.", "Continue", go);
            go();
        }});
        if (a.kind == NIB_NAME_BRANCH) {
            m.push_back({"Rebase " + a.name + " onto " + b.name, "", "", [=, this] { rebase(a.here ? "" : a.name, b.name); }});
            if (b.kind == NIB_NAME_REMOTE) m.push_back({"Push " + a.name + " to " + b.name, "", "", [=, this] { pushTo(a.name, b.name, false); }});
        }
        if (m.empty()) return toast(a.name + " cannot be put onto " + b.name + ". Check it out first");
        choose("", std::move(m), true);
    }
    void graphEvent(int what, int part, const std::string& id) {
        if (what == NIB_GRAPH_CHOSEN) return about(id);
        if (what == NIB_GRAPH_CLOSED) { graph.open = false; graph.known.clear(); graph.chosen.clear(); graph.most = 3000; graph.seq++; return; }
        if (what == NIB_GRAPH_LOAD) { if (graph.more && graph.most < 400000) { graph.most *= 4; loadGraph(false); } return; }
        if (what == NIB_GRAPH_DO) { if (id == "work") showAllChanges(); else showCommit(top, id, "", 0); return; }
        if (what == NIB_GRAPH_MENU) return commitMenu(id);
        if (what == NIB_GRAPH_NAME_MENU) return nameMenu(id);
        if (what == NIB_GRAPH_NAME_DO) { if (auto* r = ref(id)) { const Ref copy = *r; checkOut(copy); } return; }
        if (what == NIB_GRAPH_DROP) { size_t i = id.find('\n'); if (i != std::string::npos) dropped(id.substr(0, i), id.substr(i + 1)); return; }
        // Buttons above and beside it, and the files of the chosen commit
        if (part >= kFiles) {
            const size_t i = part - kFiles;
            if (graph.chosen == "work") {
                if (i >= graph.work.size()) return;
                const Row r = graph.work[i];
                if (what == NIB_GRAPH_PART_MENU) menu(r, {r.file}); else openChanges(r);
                return;
            }
            if (i >= graph.files.size()) return;
            const std::string path = graph.files[i], abs = top + "/" + path, hash = graph.chosen;
            if (what != NIB_GRAPH_PART_MENU) return showCommit(top, hash, path, 0);
            std::vector<Choice> m = {{"Show Changes", "", "", [=, this] { showCommit(top, hash, path, 0); }}};
            if (exists(abs)) { m.push_back({"Open File", "", "", [=, this] { openFile(abs); }}); m.push_back({"File History\u2026", "", "", [=, this] { history(abs); }}); }
            return choose("", std::move(m), true);
        }
        if (what != NIB_GRAPH_PART) return;
        if (part == kAll) showCommit(top, graph.chosen, "", 0);
        else if (part == kCommit) { if (doing.empty()) command("workbench.view.scm.show"); else resume(false); }
        else if (part == kAbort) abortMerge();
        else if (part == kFetch) write("Fetching", {"fetch", "--all"}, "", [] { toast("Fetched"); }, false);
        else if (part == kPull) pull();
        else if (part == kPush) push();
        else if (part == kBranch) createBranch();
        else if (part == kStash) stash();
        else if (part == kPop) stashDo("", "pop");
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
        else if (id == "git.graph") showGraph();
        else if (id == "git.rebase") rebaseBranch();
        else if (id == "git.stash") stash();
        else if (id == "git.stashPop") stashDo("", "pop");
        else if (id == "git.openMergeEditor") { if (needsFile()) openMerge(path); }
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
                sided.clear();
                graph.known.clear();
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
                if (!path.empty() && path == wantMerge) { wantMerge.clear(); startMerge(e.doc); }
                break;
            }
            case NIB_DOC_CLOSE: docs.erase(e.doc); sided.erase(e.doc); break;
            case NIB_DOC_CHANGE: {
                if (it == docs.end()) break;
                auto& d = it->second;
                int at = e.range.start.line, n = e.range.end.line - at;
                Lines fresh = n > 0 ? ::split(filled([&](char* o, uint32_t r) { return nib_text(e.doc, at, n, o, r); }), '\n') : Lines{};
                if (at + e.a > (int)d.c.now.size()) break;
                auto m = sided.find(e.doc);
                if (m != sided.end()) m->second.m.changed(d.c.now, at, e.a, fresh);
                d.c.now.erase(d.c.now.begin() + at, d.c.now.begin() + at + e.a);
                d.c.now.insert(d.c.now.begin() + at, std::make_move_iterator(fresh.begin()), std::make_move_iterator(fresh.end()));
                if (m != sided.end()) { m->second.m.settle(d.c.now); sendSides(e.doc, m->second, false); }
                else if (!d.path.empty() && d.path == wantMerge && !findConflicts(d.c.now).empty()) { wantMerge.clear(); startMerge(e.doc); }
                if (d.hasBase) compare(e.doc, d);
                markConflicts(e.doc, d);
                break;
            }
            case NIB_DOC_SAVED:
                if (it != docs.end()) update(e.doc);
                if (auto m = sided.find(e.doc); m != sided.end() && m->second.finish) finished(m->second);
                break;
            case NIB_GRAPH: graphEvent(e.id, e.a, said()); break;
            case NIB_SIDES: sidesEvent(e.doc, e.id, e.a); break;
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
        "gitlens.toggleLineBlame", "merge-conflict.accept.current", "merge-conflict.accept.incoming", "merge-conflict.accept.both", "merge-conflict.next", "workbench.action.editor.nextChange", "workbench.action.editor.previousChange",
        "git.graph", "git.rebase", "git.stash", "git.stashPop", "git.openMergeEditor"};
    return i >= 0 && i < (int)std::size(all) ? all[i] : "";
}
extern "C" NIB_PLUGIN(git) {
    (void)text;
    if (e->kind == NIB_START) git = std::make_unique<Git>();
    if (git) git->event(*e);
    if (e->kind == NIB_STOP) git.reset();
    return 0;
}
