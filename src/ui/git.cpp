// Git: change marks, who changed a line, and read-only pages for changes and commits.
#include <ctime>
#include "app.h"
#include "system.h"
#include "text.h"

static const std::vector<std::string> kPatch = {"--no-ext-diff", "--no-textconv", "--submodule=short", "-M", "-U3", "--src-prefix=a/", "--dst-prefix=b/"};
static std::string baseName(const std::string& p) { return p.substr(p.rfind('/') + 1); }
static std::string existingDir(std::string p) { while (!sys::isRoot(p) && p != "." && !isDir(p)) p = dirName(p); return p; }
static std::vector<std::string> contentLines(std::string s) {
    if (startsWith(s, "\xEF\xBB\xBF")) s.erase(0, 3);
    auto r = ::split(s, '\n');
    for (auto& l : r) if (!l.empty() && l.back() == '\r') l.pop_back();
    return r;
}
static std::string gitDirState(const std::string& dir) {
    std::string r;
    for (auto* f : {"/HEAD", "/logs/HEAD", "/index", "/FETCH_HEAD"}) {
        if (auto x = sys::fileInfo(dir + f)) r += std::to_string(x->modified) + "/" + std::to_string(x->size) + " ";
    }
    return r;
}

void App::git(const std::string& dir, std::vector<std::string> args, std::function<void(int, std::string)> done, const std::vector<std::string>& env) {
    runAsync(gitArgs(std::move(args), env), dir, "", [done, a = alive()](int st, std::string out) { if (!a.expired()) done(st, std::move(out)); }, 60000);
}

void App::markChanges(Document& d) {
    if (d.hasBase && d.lineCount() < 100000) d.gitMarks = diffMarks(d.base, d, &d.baseLine);
    else { d.gitMarks.clear(); d.baseLine.clear(); }
    refreshChanges(d);
    touch();
}
void App::updateGit(const std::shared_ptr<Document>& d, bool fetch) {
    if (d->view) return;
    if (!config_.settings.gitEnabled) { d->hasBase = false; d->blame.reset(); infos_[d.get()].gitKey.clear(); markChanges(*d); branch_.clear(); return; }
    if (!fetch || d->path.empty()) return;
    std::weak_ptr<Document> w = d;
    std::string dir = dirName(d->path), name = baseName(d->path);
    if (!isDir(dir)) return;
    auto rest = [this, dir] {
        git(root_.empty() ? dir : root_, {"symbolic-ref", "--short", "HEAD"}, [this](int st, std::string out) { branch_ = st == 0 ? trim(out) : ""; touch(); });
        refreshScm();
    };
    if (d->binary) return rest();
    git(dir, {"rev-parse", "--show-toplevel", "--absolute-git-dir", "--show-prefix", "HEAD"}, [=, this](int st, std::string out) {
        auto d = w.lock();
        if (!d || !infos_.count(d.get())) return;
        auto f = ::split(out, '\n');
        auto& in = infos_[d.get()];
        f.resize(std::max<size_t>(f.size(), 4));
        in.repo = f[0]; in.gitDir = f[1]; in.gitPath = f[2] + name;
        if (!in.gitDir.empty() && !gitDirs_.count(in.gitDir)) gitDirs_[in.gitDir] = gitDirState(in.gitDir);
        std::string key = st ? "" : f[3] + ":" + in.gitPath;
        // The committed text only changes with the commit, so saving needs no new copy.
        if (!key.empty() && key == in.gitKey) return markChanges(*d);
        in.gitKey = key;
        d->blame.reset();
        if (key.empty()) { d->hasBase = false; return markChanges(*d); }
        git(dir, {"show", "--no-textconv", "--no-ext-diff", key}, [=, this](int st, std::string text) {
            auto d = w.lock();
            if (!d || !infos_.count(d.get()) || infos_[d.get()].gitKey != key) return;
            d->hasBase = st == 0;
            d->base = st ? std::vector<std::string>{} : d->notebook ? notebookLines(std::move(text)) : contentLines(std::move(text));
            markChanges(*d);
        });
    });
    rest();
}
void App::watchGit() {
    for (auto& [dir, state] : gitDirs_) {
        std::string now = gitDirState(dir);
        if (now == state) continue;
        state = now;
        scm_.next = 0;
        for (auto& d : docs()) if (infos_[d.get()].gitDir == dir) updateGit(d, true);
    }
}
// Only for files that are on screen, because a long history takes a while to read.
void App::wantBlame(Document& d) {
    auto& in = infos_[&d];
    if (!d.hasBase || d.blame || d.notebook || in.gitKey.empty() || in.blameKey == in.gitKey || d.base.size() > 100000) return;
    in.blameKey = in.gitKey;
    askBlame(&d, in.gitKey, false);
}
void App::askBlame(Document* d, const std::string& key, bool plain) {
    std::vector<std::string> args = {"blame", "--porcelain", "--no-textconv", key.substr(0, key.find(':')), "--", baseName(d->path)};
    if (plain) args.insert(args.begin(), {"-c", "blame.ignoreRevsFile="});
    git(dirName(d->path), args, [=, this](int st, std::string out) {
        if (!infos_.count(d) || infos_[d].gitKey != key) return;
        if (st) { if (!plain) askBlame(d, key, true); return; }  // a missing ignoreRevsFile makes git give up
        d->blame = std::make_shared<Blame>(parseBlame(out));
        touch();
    });
}
const Commit* App::commitAt(const Document& d, int line, int* orig) const {
    if (!d.blame || (int)d.baseLine.size() != d.lineCount() || line < 0 || line >= d.lineCount()) return nullptr;
    int b = d.baseLine[line];
    if (b < 0 || b >= (int)d.blame->line.size()) return nullptr;
    if (orig) *orig = d.blame->orig[b];
    return &d.blame->commits[d.blame->line[b]];
}
std::string App::blameNote(const Document& d, int line) const {
    auto* c = commitAt(d, line);
    return c ? c->author + ", " + timeAgo(c->time, time(nullptr)) + " \u00b7 " + c->subject : "";
}

// Fills the lower part of the hover card. Returns false when git knows nothing about the line.
bool App::hoverGit(Document& d, int line) {
    auto& g = hover_.git;
    g = {};
    if (d.view || !d.hasBase) return false;
    if (auto* c = commitAt(d, line, &g.orig)) {
        g.on = true;
        g.commit = *c;
        if (auto i = bodies_.find(c->hash); i != bodies_.end()) g.commit.body = i->second;
        else git(dirName(d.path), {"show", "-s", "--no-notes", "--format=%B", c->hash, "--"}, [this, h = c->hash](int st, std::string out) {
            if (st) return;
            bodies_[h] = trim(out);
            if (hover_.git.on && hover_.git.commit.hash == h) { hover_.git.commit.body = trim(out); touch(); }
        });
    } else if ((int)d.baseLine.size() == d.lineCount() && line < d.lineCount() && line < (int)d.gitMarks.size() && d.gitMarks[line]) {
        auto b = changeAt(d, line);
        g.on = g.local = b.any();
        for (int i = b.c; i < b.d; i++) g.old.push_back(d.base[i]);
    }
    if (g.on) { hover_.open = true; touch(); }
    return g.on;
}
void App::resetHover() {
    hover_.seq++;
    hover_.open = false;
    hover_.diags.clear();
    hover_.text.clear();
    hover_.preview.clear();
    hover_.shot = {};
    hover_.git = {};
    hover_.x = -1;
}

// ---------------------------------------------------------------- pages

std::shared_ptr<Document> App::findView(const std::string& key) const {
    for (auto& d : docs()) if (d->view && d->view->key == key) return d;
    return nullptr;
}
void App::showView(std::shared_ptr<DiffView> v, const std::string& title, const std::string& path, int line, bool activate) {
    auto d = findView(v->key);
    if (!d && !activate) return;
    if (!d) d = std::make_shared<Document>();
    std::string text = finishView(*v);
    d->view = nullptr;
    d->setText(text);
    d->untitled = title;
    v->rows.resize(d->lineCount());
    d->view = v;
    d->gitMarks.assign(v->rows.size(), Document::None);
    for (size_t i = 0; i < v->rows.size(); i++) if (v->rows[i].kind == '+' || v->rows[i].kind == '-') d->gitMarks[i] = v->rows[i].kind == '+' ? Document::Added : Document::DeletedAbove;
    for (auto& p : panes_) for (auto& t : p.tabs) if (t->doc == d) t->normalize();
    touch();
    if (!activate) return;
    if (editor()) pushPlace();
    Editor* e = show(d);
    e->setCursor({path.empty() ? 0 : v->rowFor(path, line), 0});
    revealCaret(*e, true);
    focus_ = Focus::Editor;
}
void App::refreshChanges(Document& d) {
    auto it = infos_.find(&d);
    if (it == infos_.end() || d.path.empty() || !findView("work:" + d.path)) return;
    auto v = std::make_shared<DiffView>();
    v->key = "work:" + d.path; v->root = it->second.repo;
    addChanges(*v, it->second.gitPath, d.base, d);
    showView(v, d.name() + " (changes)", "", 0, false);
}
void App::showChanges(const std::string& path, const std::string& from) {
    if (path.empty() || isDir(path)) return showAllChanges();
    if (isPicture(path)) { if (fileExists(path)) openFile(path); else toast(baseName(path) + " no longer exists"); return; }
    std::string dir = existingDir(dirName(path)), rest = path.substr(dir.size() + 1);
    int line = editor() && editor()->doc->path == path ? editor()->main().head.line + 1 : 1;
    git(dir, {"rev-parse", "--show-toplevel", "--show-prefix"}, [=, this](int st, std::string out) {
        if (st) return toast(baseName(path) + " is not in a git repository");
        auto f = ::split(out, '\n');
        std::string top = f[0], rel = (f.size() > 1 ? f[1] : "") + rest;
        git(dir, {"show", "--no-textconv", "--no-ext-diff", "HEAD:" + (from.empty() ? rel : from)}, [=, this](int st, std::string text) {
            if (st) return toast(baseName(path) + " is not in the last commit");
            std::string err;
            auto d = findDoc(path);
            if (!d && fileExists(path)) d = Document::open(path, err);
            if (!err.empty()) return toast("Cannot open " + baseName(path) + ": " + err, true);
            if (!d) d = std::make_shared<Document>();
            auto v = std::make_shared<DiffView>();
            v->key = "work:" + path; v->root = top;
            addChanges(*v, rel, d->notebook ? notebookLines(std::move(text)) : contentLines(std::move(text)), *d);
            // Start at a change rather than at the file name.
            int at = v->rowFor(rel, line), n = (int)v->rows.size();
            for (int k = 0; k < n; k++) {
                bool below = at + k < n && strchr("+-", v->rows[at + k].kind), above = at - k >= 0 && strchr("+-", v->rows[at - k].kind);
                if (below || above) { at += below ? k : -k; break; }
            }
            showView(v, baseName(path) + " (changes)", "", 0, true);
            if (auto* e = editor()) { e->setCursor({at, 0}); revealCaret(*e, true); }
        });
    });
}
void App::withRepo(const std::string& dir, std::function<void(std::string, std::vector<std::string>)> f) {
    git(dir, {"rev-parse", "--show-toplevel"}, [=, this](int st, std::string out) {
        if (st) return toast("This folder is not in a git repository");
        std::string top = ::split(out, '\n')[0];
        git(dir, kGitFilters, [=](int, std::string filters) { f(top, gitFilterOverrides(filters)); });
    });
}
std::string App::gitFolder() const {
    if (!root_.empty()) return root_;
    auto* e = editor();
    if (e && e->doc->view) return e->doc->view->root;
    return e && !e->doc->path.empty() ? dirName(e->doc->path) : "";
}
std::string App::gitTarget() const {
    if (auto* e = editor(); e && e->doc->view && tree_.target.empty() && focus_ != Focus::Tree) {
        auto& r = e->doc->view->rows[e->main().head.line];
        return r.path.empty() ? "" : e->doc->view->root + "/" + r.path;
    }
    return fileTarget();
}
void App::showAllChanges() {
    std::string dir = gitFolder();
    if (dir.empty()) return toast("Open a folder first");
    withRepo(dir, [=, this](std::string top, std::vector<std::string> env) {
        std::vector<std::string> args = {"diff", "--ignore-submodules=dirty"};
        args.insert(args.end(), kPatch.begin(), kPatch.end());
        args.insert(args.end(), {"HEAD", "--"});
        git(top, args, [=, this](int st, std::string out) {
            if (st) return toast("There is no commit to compare with yet");
            if (out.empty()) return toast("No changes since the last commit");
            auto v = std::make_shared<DiffView>();
            v->key = "all:" + top; v->root = top;
            addPatch(*v, out);
            showView(v, "All changes", "", 0, true);
        }, env);
    });
}
void App::changedFiles() {
    std::string dir = gitFolder();
    if (dir.empty()) return toast("Open a folder first");
    withRepo(dir, [=, this](std::string top, std::vector<std::string> env) {
        git(top, {"status", "--porcelain=v1", "-z", "-uall", "--ignore-submodules=dirty"}, [=, this](int st, std::string out) {
            if (st) return toast("git cannot list the changes here", true);
            auto files = parseStatus(out);
            if (files.empty()) return toast("No changes since the last commit");
            pal_.all.clear();
            pal_.all.push_back({"All changes", std::to_string(files.size()) + (files.size() == 1 ? " file" : " files"), "", {}, [this] { showAllChanges(); }, nullptr});
            for (auto& g : files) {
                std::string abs = top + "/" + g.path, folder = g.path.find('/') == std::string::npos ? "" : dirName(g.path);
                const char* what = g.state == '?' ? "new" : g.state == 'A' ? "added" : g.state == 'D' ? "deleted" : g.state == 'R' ? "renamed" : g.state == 'U' ? "conflict" : "modified";
                bool fresh = g.state == '?' || (g.state == 'A' && g.from.empty()) || g.state == 'U';
                pal_.all.push_back({baseName(g.path), folder, what, {}, [=, this] { if (fresh && fileExists(abs)) openFile(abs); else showChanges(abs, g.from); }, nullptr});
            }
            openPalette(PMode::Places);
            pal_.title = "Changes since the last commit";
        }, env);
    });
}
void App::showCommit(const std::string& dir, const std::string& hash, const std::string& path, int line) {
    std::vector<std::string> args = {"show", "--no-notes", "-m", "--first-parent"};
    args.insert(args.end(), kPatch.begin(), kPatch.end());
    args.insert(args.end(), {kGitShowFormat, hash, "--"});
    git(dir, {"rev-parse", "--show-toplevel"}, [=, this](int, std::string top) {
        git(dir, args, [=, this](int st, std::string out) {
            if (st) return toast("git cannot show commit " + hash.substr(0, 10), true);
            auto v = std::make_shared<DiffView>();
            v->key = "commit:" + hash; v->root = trim(top);
            addCommit(*v, out, time(nullptr));
            showView(v, hash.substr(0, 8), path, line, true);
        });
    });
}
void App::history(const std::string& path) {
    bool file = !path.empty() && !isDir(path);
    std::string dir = file ? existingDir(dirName(path)) : gitFolder();
    if (dir.empty()) return toast("Open a folder first");
    std::vector<std::string> args = {"log", "-n", "1000", "--no-notes", kGitLogFormat};
    if (file) args.insert(args.end(), {"--follow", "--name-status", "--", path.substr(dir.size() + 1)});
    git(dir, args, [=, this](int st, std::string out) {
        auto log = parseLog(out);
        if (st || log.empty()) return toast(file ? baseName(path) + " has no history in git" : "No commits here yet");
        pal_.all.clear();
        long long now = time(nullptr);
        for (auto& c : log) pal_.all.push_back({c.subject.empty() ? "(no message)" : c.subject, c.author + ", " + timeAgo(c.time, now) + " \u00b7 " + c.hash.substr(0, 8), "", {}, [=, this] { showCommit(dir, c.hash, c.path, 0); }, nullptr});
        openPalette(PMode::Places);
        pal_.title = file ? "History of " + baseName(path) : "Recent commits";
    });
}
void App::openFromView(int line) {
    auto* e = editor();
    if (!e || !e->doc->view) return;
    auto v = e->doc->view;
    if (line >= (int)v->rows.size() || v->rows[line].path.empty()) return;
    std::string path = v->root + "/" + v->rows[line].path;
    if (!fileExists(path)) return toast(baseName(path) + " no longer exists");
    int no = v->rows[line].newNo;
    for (size_t i = line; !no && i < v->rows.size() && v->rows[i].path == v->rows[line].path; i++) no = v->rows[i].newNo;
    Pos at{std::max(0, no - 1), 0};
    openFile(path, Range{at, at});
}
void App::revertChange() {
    auto* e = editor();
    if (!e || e->doc->view) return;
    markChanges(*e->doc);
    auto b = changeAt(*e->doc, e->main().head.line);
    if (!b.any()) return toast("This line has no uncommitted change");
    e->doc->structural = true;  // whole lines, so cells come and go whole as well
    e->doc->beginGroup(e->cursors);
    e->applyEdits({revertEdit(*e->doc, b)});
    if (e->doc->notebook) repairCells(*e->doc);
    e->doc->endGroup(e->cursors);
    e->doc->structural = false;
    if (e->doc->notebook) e->normalize();
    markChanges(*e->doc);
    afterCommand(true);
}
void App::nextChange(int dir) {
    auto* e = editor();
    if (!e) return;
    auto& m = e->doc->gitMarks;
    int n = (int)m.size(), at = e->main().head.line;
    auto start = [&](int i) { return m[i] && (i == 0 || (e->doc->view ? !m[i - 1] : m[i - 1] != m[i])); };
    for (int k = 1; k <= n; k++) {
        int i = ((at + dir * k) % n + n) % n;
        if (start(i)) return jumpTo({i, 0});
    }
    toast("No uncommitted changes in this file");
}
void App::registerGit() {
    registerScm();
    add("git.changedFiles", "Git: Go to Changed File\u2026", [this] { changedFiles(); });
    add("git.openChange", "Git: Show Changes in This File", [this] {
        if (auto p = gitTarget(); !p.empty()) showChanges(p); else toast("Open a file first");
    });
    add("git.openAllChanges", "Git: Show All Changes", [this] { showAllChanges(); });
    add("gitlens.showQuickFileHistory", "Git: File History\u2026", [this] { if (auto p = gitTarget(); !p.empty()) history(p); else toast("Open a file first"); });
    add("gitlens.showQuickRepoHistory", "Git: Recent Commits\u2026", [this] { history(""); });
    add("gitlens.showQuickCommitDetails", "Git: Show Commit of This Line", [this] {
        auto* e = editor();
        if (!e || e->doc->view) return;
        int orig = 0, line = e->main().head.line;
        if (auto* c = commitAt(*e->doc, line, &orig)) showCommit(dirName(e->doc->path), c->hash, c->path, orig);
        else if (line < (int)e->doc->gitMarks.size() && e->doc->gitMarks[line]) showChanges(e->doc->path);
        else toast("git has no commit for this line");
    });
    add("git.revertSelectedRanges", "Git: Revert Change at Caret", [this] { revertChange(); });
    add("gitlens.toggleFileBlame", "Git: Toggle Authors Beside the Text", [this] { authors_ = !authors_; });
    add("gitlens.toggleLineBlame", "Git: Toggle Note After the Line", [this] {
        std::string err;
        if (!config_.setValue("git.blameLine", !config_.settings.gitBlameLine, err)) toast("settings.json, " + err, true);
        reloadConfig();
    });
    add("workbench.action.editor.nextChange", "Next Git Change", [this] { nextChange(1); });
    add("workbench.action.editor.previousChange", "Previous Git Change", [this] { nextChange(-1); });
}
