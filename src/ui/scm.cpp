// Source control: the current changes in the sidebar, staging, discarding, committing, push and pull.
#include <algorithm>
#include <chrono>
#include <cmath>
#include "app.h"
#include "text.h"
#include "words.h"

static const float kTitle = 40, kGap = 12, kRow = 26;
static std::string baseName(const std::string& p) { return p.substr(p.rfind('/') + 1); }
static std::string plural(size_t n, const char* what) { return std::to_string(n) + " " + what + (n == 1 ? "" : "s"); }
static bool isFolder(const GitFile& g) { return !g.path.empty() && g.path.back() == '/'; }  // a repository of its own inside this one
static std::string pathList(const std::vector<GitFile>& files) {
    std::string r;
    for (auto& g : files) { r += g.path + '\0'; if (!g.from.empty()) r += g.from + '\0'; }
    return r;
}
static std::vector<std::string> lines(std::string s) {
    if (s.empty()) return {};
    if (startsWith(s, "\xEF\xBB\xBF")) s.erase(0, 3);
    auto r = ::split(s, '\n');
    for (auto& l : r) if (!l.empty() && l.back() == '\r') l.pop_back();
    return r;
}
// The line of git's output that says what went wrong.
static std::string reason(const std::string& out) {
    if (out.find("Please tell me who you are") != std::string::npos) return "git does not know your name yet. Set it in the terminal with git config --global user.name and user.email";
    std::string last;
    for (auto& raw : ::split(out, '\n')) {
        std::string l = trim(raw);
        for (auto* p : {"fatal: ", "error: "}) if (startsWith(l, p)) return l.substr(7);
        if (l.find("[rejected]") != std::string::npos) return "the remote has commits that are not here yet. Pull first";
        if (!l.empty()) last = l;
    }
    return last.empty() ? "git gave no reason" : last;
}

// ---------------------------------------------------------------- state

void App::clearScm(bool noRepo) {
    auto& s = scm_;
    s.repo = false; s.known = noRepo;
    s.now = {}; s.raw.clear(); s.top.clear(); s.rows.clear(); s.marks.clear();
    s.sel = 0;
    touch();
}
void App::refreshScm() {
    auto& s = scm_;
    std::string dir = config_.settings.gitEnabled ? gitFolder() : "";
    s.next = now_ + 3;
    if (dir.empty() || !isDir(dir)) return clearScm(true);
    if (s.running) { s.again = true; return; }
    s.running = true;
    s.again = false;
    auto began = std::chrono::steady_clock::now();
    auto end = [this, began] {
        // A repository that takes long to look through is looked at less often.
        double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
        scm_.running = false;
        scm_.next = now_ + std::clamp(took * 20, 3.0, 60.0);
        if (scm_.again) refreshScm();
    };
    git(dir, {"rev-parse", "--show-cdup", "--absolute-git-dir"}, [=, this](int st, std::string out) {
        if (st) { clearScm(true); return end(); }
        auto f = ::split(out, '\n');
        std::string top = dir;  // spelled like the paths in the tree, even behind a symbolic link
        for (size_t i = 0; i + 2 < f[0].size() && f[0].compare(i, 3, "../") == 0; i += 3) top = dirName(top);
        if (f.size() > 1 && !gitDirs_.count(f[1])) gitDirs_[f[1]] = "";
        git(dir, kGitFilters, [=, this](int, std::string filters) {
            git(top, {"status", "--porcelain=v1", "-b", "-z", "-uall", "--ignore-submodules=dirty"}, [=, this](int st, std::string out) {
                if (dir != gitFolder()) scm_.again = true;
                else if (st) clearScm(true);
                else takeScm(top, out);
                end();
            }, gitFilterOverrides(filters));
        });
    });
}
void App::takeScm(const std::string& top, const std::string& out) {
    auto& s = scm_;
    if (!s.repo || s.top != top || s.raw != out) {
        std::string path;
        bool staged = false;
        if (s.sel < (int)s.rows.size()) { path = s.rows[s.sel].file.path; staged = s.rows[s.sel].staged; }
        s.repo = s.known = true;
        s.top = top; s.raw = out;
        s.now = parseChanges(out);
        s.rows.clear();
        s.marks.clear();
        for (bool st : {true, false}) {
            auto& files = st ? s.now.staged : s.now.open;
            if (files.empty()) continue;
            s.rows.push_back({true, st, {}});
            for (auto& g : files) {
                s.rows.push_back({false, st, g});
                std::string p = top + "/" + g.path;
                s.marks[p] = g.state;
                for (p = dirName(p); p.size() > top.size(); p = dirName(p)) {
                    char& m = s.marks[p];
                    m = !m || m == g.state ? g.state : m == 'U' || g.state == 'U' ? 'U' : 'M';
                }
            }
        }
        for (int i = 0; i < (int)s.rows.size(); i++) if (!s.rows[i].title && s.rows[i].file.path == path && (s.rows[i].staged == staged || s.sel >= (int)s.rows.size())) s.sel = i;
        s.sel = std::clamp(s.sel, 0, std::max(0, (int)s.rows.size() - 1));
        touch();
    }
    // Pages that compare with the staged version follow what happened to it.
    for (auto& d : docs()) {
        if (!d->view || d->view->root != top) continue;
        std::string k = d->view->key;
        bool staged = startsWith(k, "index:");
        if (!staged && !startsWith(k, "open:")) continue;
        GitFile g{k.substr(k.find(':') + 1 + top.size() + 1), "", 'M'};
        for (auto& x : staged ? s.now.staged : s.now.open) if (x.path == g.path) g = x;
        sidePage(g, staged, false);
    }
}

// ---------------------------------------------------------------- pages

// Staged: the last commit against the staged version. Otherwise the staged version against the file.
void App::sidePage(const GitFile& g, bool staged, bool activate) {
    std::string top = scm_.top, abs = top + "/" + g.path, key = (staged ? "index:" : "open:") + abs, index = ":0:" + g.path;
    auto read = [this, top](const std::string& what, std::function<void(std::string)> f) {
        if (what.empty()) return f("");
        git(top, {"show", "--no-textconv", "--no-ext-diff", what}, [f](int st, std::string out) { f(st ? "" : out); });
    };
    read(staged ? (g.state == 'A' ? "" : "HEAD:" + (g.from.empty() ? g.path : g.from)) : index, [=, this](std::string old) {
        read(staged && g.state != 'D' ? index : "", [=, this](std::string now) {
            std::string err;
            std::shared_ptr<Document> d;
            if (!staged) { d = findDoc(abs); if (!d && fileExists(abs)) d = Document::open(abs, err); }
            if (!err.empty()) { if (activate) toast("Cannot open " + baseName(abs) + ": " + err, true); return; }
            if (!d) { d = Document::fromText(abs, now); }
            std::string both = std::to_string(std::hash<std::string>{}(old)) + "/" + std::to_string(std::hash<std::string>{}(d->text()));
            if (!activate && scm_.shown[key] == both) return;
            scm_.shown[key] = both;
            auto v = std::make_shared<DiffView>();
            v->key = key; v->root = top;
            addChanges(*v, g.path, d->notebook ? notebookLines(old) : lines(old), *d);
            int at = 0;
            while (at < (int)v->rows.size() && v->rows[at].kind != '+' && v->rows[at].kind != '-') at++;
            if (at == (int)v->rows.size()) at = 0;
            showView(v, baseName(abs) + (staged ? " (staged)" : " (not staged)"), "", 0, activate);
            if (activate) if (auto* e = editor()) { e->setCursor({at, 0}); revealCaret(*e, true); }
        });
    });
}
void App::openScm(int i) {
    if (i < 0 || i >= (int)scm_.rows.size() || scm_.rows[i].title) return;
    auto r = scm_.rows[i];
    std::string abs = scm_.top + "/" + r.file.path;
    if (isFolder(r.file) || isDir(abs)) return toast(baseName(trim(r.file.path)) + " is a repository of its own. Open it as a folder to see its changes");
    if (isPicture(abs)) return showChanges(abs);  // there are no lines to compare
    if (r.staged) return sidePage(r.file, true, true);
    if (r.file.state == '?' || r.file.state == 'U' || r.file.state == 'A') { if (fileExists(abs)) openFile(abs); else toast(baseName(abs) + " no longer exists"); return; }
    for (auto& g : scm_.now.staged) if (g.path == r.file.path) return sidePage(r.file, false, true);
    showChanges(abs, r.file.from);  // follows the typing
}

// ---------------------------------------------------------------- changing the repository

void App::gitWrite(const std::string& label, std::vector<std::string> args, const std::string& input, std::function<void()> then, bool literal) {
    if (!scm_.busy.empty()) return toast("git is still busy: " + scm_.busy);
    std::string dir = scm_.repo ? scm_.top : gitFolder();
    if (dir.empty()) return toast("Open a folder first");
    scm_.busy = label;
    touch();
    runAsync(gitWriteArgs(std::move(args), literal), dir, input, [=, this, a = alive()](int st, std::string out) {
        if (a.expired()) return;
        scm_.busy.clear();
        if (st == -2) toast(label + " took too long and was stopped", true);
        else if (st) toast(label + " failed: " + reason(out), true);
        else if (then) then();
        for (auto& d : docs()) updateGit(d, true);
        refreshScm();
        touch();
    }, 600000, true);
}
std::vector<GitFile> App::scmFiles(int i) const {  // one file, or all under a heading
    if (i < 0 || i >= (int)scm_.rows.size()) return {};
    auto& r = scm_.rows[i];
    if (!r.title) return {r.file};
    return r.staged ? scm_.now.staged : scm_.now.open;
}
void App::stage(std::vector<GitFile> files, bool on, std::function<void()> then) {
    files.erase(std::remove_if(files.begin(), files.end(), isFolder), files.end());
    if (files.empty()) return toast("A folder with its own repository cannot be staged here");
    if (on) for (auto& g : files) {
        if (g.state != 'U') continue;
        std::string t = "\n" + readTextFile(scm_.top + "/" + g.path);
        if (t.find("\n<<<<<<< ") != std::string::npos && platform_.confirm(baseName(g.path) + " still has conflict markers. Stage it anyway?", "Staging tells git that the conflict is solved.", {"Stage Anyway", "Cancel"}) != 0) return;
    }
    if (on) gitWrite("Staging", {"add", "-A", "--pathspec-from-file=-", "--pathspec-file-nul"}, pathList(files), then);
    else gitWrite("Unstaging", {"reset", "-q", "--pathspec-from-file=-", "--pathspec-file-nul"}, pathList(files), then);
}
void App::discard(const std::vector<GitFile>& files) {
    std::vector<GitFile> back, fresh;
    for (auto& g : files) {
        if (isFolder(g) || isDir(scm_.top + "/" + g.path)) continue;
        if (g.state == '?') fresh.push_back(g);
        else if (g.state == 'M' || g.state == 'D') back.push_back(g);
    }
    size_t n = back.size() + fresh.size();
    if (!n) return toast(files.size() == 1 && files[0].state == 'U' ? "Solve the conflict in the file, then stage it" : "Nothing here can be discarded");
    std::string what = n == 1 ? baseName((back.empty() ? fresh : back)[0].path) : plural(n, "file"), detail;
    if (!back.empty()) detail = (back.size() == 1 ? "The file goes" : std::to_string(back.size()) + " files go") + std::string(" back to the staged version, or to the last commit. This cannot be undone.");
    if (!fresh.empty()) detail += (detail.empty() ? "" : " ") + (back.empty() && fresh.size() == 1 ? "The file is" : plural(fresh.size(), "new file") + (fresh.size() == 1 ? " is" : " are")) + " not in git yet and will be moved to the " + words::kTrash + ".";
    if (platform_.confirm(back.empty() ? "Move " + what + " to the " + words::kTrash + "?" : "Discard the changes in " + what + "?", detail, {back.empty() ? words::kMoveToTrash : "Discard Changes", "Cancel"}) != 0) return;
    auto rest = [=, this] {
        for (auto& g : fresh) {
            std::string p = scm_.top + "/" + g.path;
            if (platform_.trash(p)) closeTabsOf(p); else toast("Cannot move " + baseName(p) + " to the " + words::kTrash, true);
        }
        if (tree_.open) refreshTree();
    };
    if (back.empty()) { rest(); return refreshScm(); }
    gitWrite("Discarding", {"checkout", "-q", "--pathspec-from-file=-", "--pathspec-file-nul"}, pathList(back), [=, this] {
        for (auto& g : back) if (auto d = findDoc(scm_.top + "/" + g.path)) {
            std::string err;
            if (!d->reload(err)) toast("Cannot reload " + d->name() + ": " + err, true);
        }
        rest();
    });
}
void App::commit() {
    auto& s = scm_;
    if (!s.repo) return toast("This folder is not in a git repository");
    std::string message = trim(s.message->doc->text());
    if (s.now.staged.empty() && s.now.open.empty()) return toast("There is nothing to commit");
    for (auto& g : s.now.open) if (g.state == 'U') return toast(baseName(g.path) + " has a conflict. Solve it and stage the file first", true);
    if (message.empty()) { tree_.open = s.on = true; focus_ = Focus::ScmText; return toast("Write a message for the commit first"); }
    auto run = [=, this] {
        gitWrite("Committing", {"commit", "-F", "-"}, message + "\n", [=, this] {
            scm_.message->selectAll();
            scm_.message->insertRaw("");
            toast("Committed \u201c" + message + "\u201d");
        }, false);
    };
    if (!s.now.staged.empty()) return run();
    std::vector<std::string> unsaved;
    for (auto& d : docs()) if (d->dirty() && startsWith(d->path, s.top + "/")) unsaved.push_back(d->name());
    if (!unsaved.empty() && platform_.confirm((unsaved.size() == 1 ? unsaved[0] + " has" : plural(unsaved.size(), "file") + " have") + " unsaved edits", "They would not be part of this commit.", {"Commit Anyway", "Cancel"}) != 0) return;
    stage(s.now.open, true, run);
}
void App::push() {
    auto& g = scm_.now;
    if (g.branch.empty()) return toast("There is no branch to push");
    if (!g.upstream.empty()) return gitWrite("Pushing", {"push"}, "", [this] { toast("Pushed"); }, false);
    gitWrite("Pushing", {"push", "-u", "origin", g.branch}, "", [this] { toast("Pushed"); }, false);
}
void App::pull() {
    gitWrite("Pulling", {"pull", "--ff-only"}, "", [this] { lastFileCheck_ = 0; if (tree_.open) refreshTree(); toast("Up to date with the remote"); }, false);
}

// ---------------------------------------------------------------- input

bool App::scmKey(const std::string& k) {
    auto& s = scm_;
    if (k == words::kCommitKey) { commit(); return true; }
    if (focus_ == Focus::ScmText) {
        if (k != "enter" && k != "tab" && k != "down") return false;
        if (!s.rows.empty()) focus_ = Focus::Scm;
        touch();
        return true;
    }
    if (k == "tab" || (k == "up" && s.sel == 0)) { focus_ = Focus::ScmText; touch(); return true; }
    if (s.sel >= (int)s.rows.size()) return false;
    auto& r = s.rows[s.sel];
    if (k == "space" || (k == "enter" && r.title)) { stage(scmFiles(s.sel), !r.staged); return true; }
    if (k == "enter") { openScm(s.sel); return true; }
    if (k == words::kDeleteKey && !r.staged) { discard(scmFiles(s.sel)); return true; }
    return false;
}
void App::scmMenu(int i) {
    if (i >= (int)scm_.rows.size()) return;
    scm_.sel = i;
    focus_ = Focus::Scm;
    touch();
    auto r = scm_.rows[i];
    auto files = scmFiles(i);
    std::string abs = scm_.top + "/" + r.file.path;
    std::vector<std::pair<std::string, std::function<void()>>> items;
    auto add = [&](const std::string& name, std::function<void()> f) { items.push_back({name, std::move(f)}); };
    if (!r.title) {
        if (r.file.state != '?') add("Show Changes", [=, this] { openScm(i); });
        if (fileExists(abs)) add("Open File", [=, this] { openFile(abs); });
        add("", nullptr);
    }
    if (r.staged) add(r.title ? "Unstage All" : "Unstage", [=, this] { stage(files, false); });
    else {
        add(r.title ? "Stage All" : "Stage", [=, this] { stage(files, true); });
        add(r.title ? std::string("Discard All Changes\u2026") : r.file.state == '?' ? words::kMoveToTrash + "\u2026" : std::string("Discard Changes\u2026"), [=, this] { discard(files); });
    }
    if (!r.title) {
        add("", nullptr);
        if (r.file.state != '?') add("File History\u2026", [=, this] { history(abs); });
        if (fileExists(abs)) add(words::kReveal, [=, this] { platform_.reveal(abs); });
    }
    std::vector<std::string> names;
    for (auto& x : items) names.push_back(x.first);
    auto life = alive();
    int n = platform_.menu(names);
    if (life.expired() || n < 0 || n >= (int)items.size() || !items[n].second) return;
    items[n].second();
    touch();
}

// ---------------------------------------------------------------- drawing

Color App::stateColor(char s) const {
    auto& t = theme();
    return s == '?' || s == 'A' ? t.added : s == 'D' ? t.deleted : s == 'U' ? t.error : t.modified;
}
void App::branchIcon(Canvas& c, Box b, Color col) {
    float x = std::round(b.x + b.w / 2), y = std::round(b.y + b.h / 2);
    c.line(x - 3.5f, y - 3, x - 3.5f, y + 3, col);
    c.line(x + 3.5f, y - 2, x + 3.5f, y - 0.5f, col);
    c.line(x + 3.5f, y - 0.5f, x - 3.5f, y + 2, col);
    for (auto [dx, dy] : {std::pair<float, float>{-3.5f, -5}, {3.5f, -4}, {-3.5f, 5}}) c.rect({x + dx - 2, y + dy - 2, 4, 4}, col, 2);
}
void App::drawScm(Canvas& c) {
    auto& t = theme();
    auto& s = scm_;
    float w = std::min(250.f, width_ * 0.35f);
    Box b{kGap - (1 - tree_.anim) * (w + 30), kTitle, w, height_ - kTitle - kGap};
    bool sync = s.repo && (s.now.ahead || s.now.behind);
    float head = 38 + (s.repo ? 76 : 0) + (sync ? 34 : 0), content = s.rows.size() * kRow + 8, maxS = std::max(0.f, content - (b.h - head - 6));
    card(c, b, 12, [this, maxS](float, float dy) { scm_.scroll = std::clamp(scm_.scroll + dy, 0.f, maxS); });
    auto m = c.metrics(fontUi_), sm = c.metrics(fontSmall_);
    auto base = [](Box r, auto& f) { return r.y + (r.h + f.ascent - f.descent) / 2; };

    std::string title = !s.repo ? "Source Control" : s.now.branch.empty() ? "No branch" : s.now.branch;
    float x = b.x + 16;
    if (s.repo) { branchIcon(c, {x - 2, b.y + 9, 14, 22}, t.muted); x += 20; }
    c.text(fontUiBold_, x, b.y + 24, fit(c, fontUiBold_, title, b.right() - 44 - x), t.text);
    Box files{b.right() - 34, b.y + 9, 22, 22};
    bool fo = hot(files, [this](const Mouse&) { run("workbench.view.explorer"); });
    if (fo) c.rect(files, t.currentLine, 6);
    for (int i = -1; i <= 1; i++) c.line(files.x + 6, files.y + 11 + i * 4, files.right() - 6 - (i == 1 ? 3 : 0), files.y + 11 + i * 4, fo ? t.text : t.muted);

    auto button = [&](Box r, const std::string& label, bool strong, std::function<void()> f) {
        bool over = f && hot(r, [f](const Mouse&) { f(); });
        c.rect(r, strong ? t.accent.alpha(over ? 0.28f : 0.18f) : over ? t.selection : t.currentLine, 8);
        std::string l = fit(c, fontSmall_, label, r.w - 12);
        c.text(fontSmall_, r.x + (r.w - c.measure(fontSmall_, l)) / 2, base(r, sm), l, strong ? t.accent : f ? t.text : t.muted);
    };
    if (!s.repo) {
        if (s.known) {
            c.text(fontUi_, b.x + 16, b.y + 62, fit(c, fontUi_, config_.settings.gitEnabled ? "No git repository here" : "git.enabled is off", w - 32), t.muted);
            if (config_.settings.gitEnabled && !gitFolder().empty()) button({b.x + 12, b.y + 78, w - 24, 28}, s.busy.empty() ? "Initialize Repository" : s.busy + "\u2026", s.busy.empty(), s.busy.empty() ? [this] { run("git.init"); } : std::function<void()>());
        }
        layer_--;
        return;
    }
    Box field{b.x + 12, b.y + 38, w - 24, 32};
    c.rect(field, t.background, 8);
    c.frame(field, focus_ == Focus::ScmText ? t.accent.alpha(0.7f) : t.border, 8);
    drawField(c, *s.message, {field.x + 10, field.y + 4, field.w - 20, field.h - 8}, words::kCommitHint, focus_ == Focus::ScmText, Focus::ScmText);
    size_t staged = s.now.staged.size(), open = s.now.open.size();
    bool ready = s.busy.empty() && staged + open > 0;
    button({field.x, field.bottom() + 6, field.w, 28}, !s.busy.empty() ? s.busy + "\u2026" : staged ? "Commit " + plural(staged, "Staged File") : open ? "Commit All (" + plural(open, "File") + ")" : "Nothing to Commit",
           ready && !trim(s.message->doc->text()).empty(), ready ? [this] { commit(); } : std::function<void()>());
    if (sync) {
        float y = field.bottom() + 40, half = s.now.ahead && s.now.behind ? (field.w - 6) / 2 : field.w;
        std::function<void()> none;
        if (s.now.behind) button({field.x, y, half, 28}, "Pull \u2193" + std::to_string(s.now.behind), false, s.busy.empty() ? [this] { pull(); } : none);
        if (s.now.ahead) button({field.right() - half, y, half, 28}, "Push \u2191" + std::to_string(s.now.ahead), false, s.busy.empty() ? [this] { push(); } : none);
    }

    Box area{b.x + 1, b.y + head, b.w - 2, std::max(0.f, b.h - head - 6)};
    if (focus_ == Focus::Scm && follow_) {
        float y = s.sel * kRow;
        if (y < s.scroll) s.scroll = y; else if (y + kRow + 8 > s.scroll + area.h) s.scroll = y + kRow + 8 - area.h;
    }
    s.scroll = std::clamp(s.scroll, 0.f, maxS);
    hot(area, [this](const Mouse&) { focus_ = Focus::Scm; }, false);
    c.pushClip(area);
    if (s.rows.empty()) c.text(fontUi_, b.x + 16, area.y + 22, "No changes", t.faint);
    for (int i = std::max(0, int(s.scroll / kRow)); i < (int)s.rows.size(); i++) {
        float y = area.y + i * kRow - s.scroll;
        if (y > area.bottom()) break;
        auto& r = s.rows[i];
        Box row{b.x + 7, y, b.w - 14, kRow};
        auto clip = [&](Box q) { float a = std::max(q.y, area.y); return Box{q.x, a, q.w, std::max(0.f, std::min(q.bottom(), area.bottom()) - a)}; };
        std::string name = r.title ? "" : baseName(isFolder(r.file) ? r.file.path.substr(0, r.file.path.size() - 1) : r.file.path);
        bool over = hot(clip(row), [this, i, name](const Mouse& m) {
            focus_ = Focus::Scm;
            scm_.sel = i;
            auto r = scm_.rows[i];
            if (r.title) return;
            std::string abs = scm_.top + "/" + r.file.path;
            // Opens on release, because the press may start a drag.
            grab(m, name, nullptr, fileExists(abs) ? abs : "", [this, r] {
                for (int k = 0; k < (int)scm_.rows.size(); k++) if (!scm_.rows[k].title && scm_.rows[k].staged == r.staged && scm_.rows[k].file.path == r.file.path) return openScm(k);
            });
        }, !r.title);
        hots_.back().menu = [this, i] { scmMenu(i); };
        bool sel = focus_ == Focus::Scm && i == s.sel;
        if (sel) c.rect(row, t.selection, 7); else if (over && !r.title) c.rect(row, t.currentLine, 7);
        float right = row.right() - 8, by = base(row, m);
        std::string tag = r.title ? std::to_string(r.staged ? staged : open) : r.file.state == '?' ? "U" : r.file.state == 'U' ? "!" : std::string(1, r.file.state);
        float tw = c.measure(fontSmall_, tag);
        c.text(fontSmall_, right - tw, by, tag, r.title ? t.muted : stateColor(r.file.state));
        right -= std::max(tw, 10.f) + 6;
        if (over || sel) {
            auto icon = [&](auto draw, std::function<void()> f) {
                Box q{right - 20, y + 3, 20, 20};
                bool on = hot(clip(q), [f](const Mouse&) { f(); });
                if (on) c.rect(q, t.border, 5);
                draw(q.x + 10, q.y + 10, on ? t.text : t.muted);
                right -= 22;
            };
            icon([&](float cx, float cy, Color k) { c.line(cx - 4, cy, cx + 4, cy, k); if (!r.staged) c.line(cx, cy - 4, cx, cy + 4, k); }, [this, i] { stage(scmFiles(i), !scm_.rows[i].staged); });
            if (!r.staged) icon([&](float cx, float cy, Color k) {  // an arrow back
                c.line(cx - 4, cy - 1.5f, cx + 2, cy - 1.5f, k); c.line(cx + 2, cy - 1.5f, cx + 4, cy + 0.5f, k); c.line(cx + 4, cy + 0.5f, cx + 4, cy + 2, k); c.line(cx + 4, cy + 2, cx + 2, cy + 4, k); c.line(cx + 2, cy + 4, cx - 2, cy + 4, k);
                c.line(cx - 4, cy - 1.5f, cx - 1.5f, cy - 4, k); c.line(cx - 4, cy - 1.5f, cx - 1.5f, cy + 1, k);
            }, [this, i] { discard(scmFiles(i)); });
        }
        if (r.title) { c.text(fontSmall_, b.x + 16, by, fit(c, fontSmall_, r.staged ? "Staged Changes" : "Changes", right - b.x - 16), t.muted); continue; }
        float nx = b.x + 18, room = right - nx - 4;
        std::string shown = fit(c, fontUi_, name, room);
        float nw = c.text(fontUi_, nx, by, shown, r.file.state == 'D' ? t.muted : t.text);
        if (r.file.state == 'D') c.line(nx, y + kRow / 2 + 1, nx + nw, y + kRow / 2 + 1, t.muted, 0.75f);
        std::string folder = r.file.path.find('/') == std::string::npos || isFolder(r.file) ? "" : dirName(r.file.path);
        if (!folder.empty() && room - nw > 40) c.text(fontSmall_, nx + nw + 8, by, fit(c, fontSmall_, folder, room - nw - 8), t.faint);
    }
    c.popClip();
    layer_--;
}

// ---------------------------------------------------------------- commands

void App::registerScm() {
    add("workbench.view.scm", "Git: Source Control", [this] {
        if (tree_.open && scm_.on && (focus_ == Focus::Scm || focus_ == Focus::ScmText)) { focus_ = Focus::Editor; return; }
        tree_.open = scm_.on = true;
        tree_.automatic = false;
        focus_ = Focus::ScmText;
        refreshScm();
    });
    add("git.commit", "Git: Commit", [this] { commit(); });
    add("git.stageAll", "Git: Stage All Changes", [this] { if (scm_.now.open.empty()) toast("There is nothing to stage"); else stage(scm_.now.open, true); });
    add("git.unstageAll", "Git: Unstage All Changes", [this] { if (scm_.now.staged.empty()) toast("Nothing is staged"); else stage(scm_.now.staged, false); });
    // What the open file has, as a whole.
    auto file = [this](bool staged) {
        std::string p = gitTarget();
        std::vector<GitFile> r;
        for (auto& g : staged ? scm_.now.staged : scm_.now.open) if (scm_.top + "/" + g.path == p) r.push_back(g);
        if (r.empty()) toast(staged ? "This file has nothing staged" : "This file has no changes to stage or discard");
        return r;
    };
    add("git.stage", "Git: Stage This File", [this, file] { if (auto f = file(false); !f.empty()) stage(f, true); });
    add("git.unstage", "Git: Unstage This File", [this, file] { if (auto f = file(true); !f.empty()) stage(f, false); });
    add("git.clean", "Git: Discard Changes in This File\u2026", [this, file] { if (auto f = file(false); !f.empty()) discard(f); });
    add("git.push", "Git: Push", [this] { push(); });
    add("git.pull", "Git: Pull", [this] { pull(); });
    add("git.fetch", "Git: Fetch", [this] { gitWrite("Fetching", {"fetch"}, "", [this] { toast("Fetched"); }, false); });
    add("git.init", "Git: Initialize Repository", [this] {
        if (scm_.repo) return toast("This folder already is in a git repository");
        gitWrite("Creating the repository", {"init", "-q"}, "", nullptr, false);
    });
}
