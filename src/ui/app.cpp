#include "app.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include "system.h"
#include "text.h"
#include "words.h"

static std::shared_ptr<Editor> makeField(const std::string& text = "") {
    auto d = std::make_shared<Document>();
    d->setText(text);
    auto e = std::make_shared<Editor>(d);
    e->opt.autoClose = e->opt.autoIndent = false;
    e->selectAll();
    return e;
}

App::App(Platform& p, std::string dir) : platform_(p), config_(std::move(dir)) {
    find_.query = makeField(); find_.with = makeField(); search_.query = makeField(); pal_.input = makeField(); scm_.message = makeField();
    registerCommands();
}
App::~App() {
    for (auto& s : servers_) s.second->shutdown();
}
const Theme& App::theme() const {
    auto& m = config_.settings.themeMode;
    return (m == "dark" || (m == "system" && platform_.dark())) ? config_.dark : config_.light;
}
void App::toast(const std::string& t, bool error) {
    toast_.text = t; toast_.error = error;
    toast_.until = now_ + (error ? 7 : 3.5);
    touch();
}
std::string App::relative(const std::string& p) const {
    if (!root_.empty() && startsWith(p, root_ + "/")) return p.substr(root_.size() + 1);
    if (auto h = sys::home(); !h.empty() && startsWith(p, h + "/")) return "~" + p.substr(h.size());
    return p;
}

// ---------------------------------------------------------------- startup

void App::start(const std::vector<std::string>& paths, bool restore) {
    inbox_ = std::make_unique<Inbox>(platform_.stateDir());
    config_.createDefaults();
    reloadConfig(true);
    Json s = Json::parse(readTextFile(platform_.stateDir() + "/session.json"));
    for (auto& f : s["folders"].a) if (isDir(f.str())) folders_.push_back(f.str());
    for (size_t i = 0; i < 3 && i < s["terminal"].a.size(); i++) term_.panels[i].size = std::clamp((float)s["terminal"].a[i].num(), 0.f, 5000.f);
    auto remember = [&] {
        for (auto& f : folders_) if (s["layouts"][f].isObject()) layouts_[f] = s["layouts"][f];
        if (auto root = s["root"].str(); !root.empty()) {  // the folder that was open last
            Json j = Json::object({});
            for (auto* k : {"panes", "active", "grid"}) j.set(k, s[k]);
            layouts_[root] = j;
        }
    };
    if (restore) remember();
    if (paths.empty() && restore) restoreSession(s);
    for (auto& p : paths) openPath(p);
    if (!restore) remember();  // a new window starts empty, but must not forget the others
    updateTitle();
}
void App::reloadConfig(bool first) {
    double live = config_.settings.fontSize;
    config_.load(root_);
    if (zoomPending_) config_.settings.fontSize = live;  // a zoom in progress is newer than the file
    for (auto* f : {&config_.settings.fontFamily, &config_.settings.uiFontFamily, &config_.settings.terminalFontFamily})
        if (!f->empty() && !platform_.familyExists(*f)) config_.problems.push_back("Font \"" + *f + "\" is not installed");
    for (auto& p : panes_) for (auto& t : p.tabs) applyOptions(*t);
    if (!first && !root_.empty()) { refreshTree(); reindex(); }
    if (!config_.problems.empty()) toast(config_.problems[0] + (config_.problems.size() > 1 ? "  (+" + std::to_string(config_.problems.size() - 1) + " more)" : ""), true);
    else if (!first && toast_.error) toast_.until = 0;
    for (auto& d : docs()) {
        if (!config_.settings.lintEnabled) d->diagnostics.clear();
        updateGit(d, true);
    }
    touch();
}
void App::applyOptions(Editor& e) {
    auto& s = config_.settings;
    auto l = s.forLang(e.doc->lang->id);
    e.opt.tabSize = l.tabSize ? l.tabSize : s.tabSize;
    e.opt.insertSpaces = l.insertSpaces < 0 ? s.insertSpaces : l.insertSpaces;
    if (s.detectIndentation && e.doc->guessedTabs) e.opt.insertSpaces = false;
    else if (s.detectIndentation && e.doc->guessedIndent) { e.opt.tabSize = e.doc->guessedIndent; e.opt.insertSpaces = true; }
    e.opt.autoClose = s.autoClose;
    e.opt.tabOut = s.tabOut;
    e.opt.autoIndent = s.autoIndent;
}
// The open files and how they are arranged.
Json App::layout() const {
    Json panes = Json::array();
    for (auto& p : panes_) {
        Json tabs = Json::array();
        int act = 0;
        for (int i = 0; i < (int)p.tabs.size(); i++) {
            auto& e = *p.tabs[i];
            if (e.term) {
                if (i == p.active) act = (int)tabs.a.size();
                int k = terminalIndex(e.term.get());
                tabs.a.push_back(Json::object({{"terminal", k < 0 ? "" : term_.tabs[k].id}}));
                continue;
            }
            if (e.doc->path.empty()) continue;
            if (i == p.active) act = (int)tabs.a.size();
            tabs.a.push_back(Json::object({{"path", e.doc->path}, {"line", e.main().head.line}, {"col", e.main().head.col}, {"picture", e.pic.on}}));
        }
        panes.a.push_back(Json::object({{"tabs", tabs}, {"active", act}}));
    }
    return Json::object({{"panes", panes}, {"active", activePane_}, {"grid", grid_.save()}});
}
Editor* App::reopen(const Json& tab) {
    if (tab.find("terminal")) {  // the same one if it still runs, or else a new one in its place
        int k = -1, a, b;
        for (int i = 0; i < (int)term_.tabs.size(); i++) if (auto& v = term_.tabs[i]; v.dock == Dock::Pane && v.id == tab["terminal"].str() && !findTab(v.t.get(), a, b)) k = i;
        if (k < 0) k = startTerminal(Dock::Pane);
        if (k < 0) return nullptr;
        toPane(k, activePane_, (int)pane().tabs.size());
        return pane().front();
    }
    Pos p{tab["line"].integer(), tab["col"].integer()};
    if (!fileExists(tab["path"].str())) return nullptr;
    auto* e = openFile(tab["path"].str(), Range{p, p});
    if (e) e->note.command = e->doc->notebook != nullptr;
    if (e && !e->doc->binary) e->pic.on = tab["picture"].boolean() && isSvg(e->doc->path);
    return e;
}
void App::applyLayout(const Json& j) {
    int n = (int)std::clamp<size_t>(j["panes"].a.size(), 1, 16);
    panes_.assign(n, {});
    if (!grid_.load(j["grid"], n)) grid_.row(n);
    for (int i = 0; i < n && i < (int)j["panes"].a.size(); i++) {
        auto& jp = j["panes"].a[i];
        activePane_ = i;
        for (auto& t : jp["tabs"].a) reopen(t);
        if (!pane().tabs.empty()) pane().active = std::clamp(jp["active"].integer(), 0, (int)pane().tabs.size() - 1);
    }
    // Files that are gone leave no empty panes behind.
    int active = j["active"].integer();
    for (int i = n; i-- > 0;) if (panes_[i].tabs.empty() && panes_.size() > 1) { removePane(i); active -= active >= i && active; }
    activePane_ = std::clamp(active, 0, (int)panes_.size() - 1);
    back_.clear();
    forward_.clear();
}
void App::saveSession() {
    saveZoom();
    Json j = layout();
    if (!root_.empty()) layouts_[root_] = j;
    Json folders = Json::array(), layouts = Json::object({});
    for (auto& f : folders_) { folders.a.push_back(f); if (auto it = layouts_.find(f); it != layouts_.end() && f != root_) layouts.set(f, it->second); }
    j.set("root", root_);
    j.set("folders", folders);
    j.set("layouts", layouts);
    j.set("terminal", Json::array({(double)term_.panels[0].size, (double)term_.panels[1].size, (double)term_.panels[2].size}));
    j.set("tree", tree_.open);
    j.set("scm", scm_.on);
    writeTextFile(platform_.stateDir() + "/session.json", j.dump(1));
}
void App::restoreSession(const Json& j) {
    if (isDir(j["root"].str())) openFolder(j["root"].str()); else applyLayout(j);
    tree_.open = j["tree"].boolean() && !root_.empty();
    scm_.on = j["scm"].boolean();
    focus_ = Focus::Editor;
}
void App::updateTitle() {
    auto* e = editor();
    std::string t = pane().front() ? tabName(*pane().front()) : "Nib";
    if (!root_.empty()) t += " \u2014 " + root_.substr(root_.rfind('/') + 1);
    platform_.windowTitle(t, e ? e->doc->path : "", e && e->doc->dirty());
}

// ---------------------------------------------------------------- documents and tabs

std::vector<std::shared_ptr<Document>> App::docs() const {
    std::vector<std::shared_ptr<Document>> r;
    for (auto& p : panes_) for (auto& t : p.tabs) if (!t->term && std::find(r.begin(), r.end(), t->doc) == r.end()) r.push_back(t->doc);
    return r;
}
std::shared_ptr<Document> App::findDoc(const std::string& path) const {
    for (auto& d : docs()) if (d->path == path) return d;
    return nullptr;
}
void App::adopt(const std::shared_ptr<Document>& d) {
    if (infos_.count(d.get())) return;
    infos_[d.get()] = {};
    Document* raw = d.get();
    d->listeners.push_back([this, raw, a = alive()](const Change& c) { if (!a.expired()) docChanged(raw, c); });
    attach(d);
    updateGit(d, true);
}
void App::release(const std::shared_ptr<Document>& d) {
    for (auto& x : docs()) if (x == d) return;
    detach(*d);
    dropPicture(d.get());
    dropNote(d.get());
    infos_.erase(d.get());
}
Editor* App::show(std::shared_ptr<Document> d, bool activate) {
    auto& p = pane();
    for (int i = 0; i < (int)p.tabs.size(); i++)
        if (p.tabs[i]->doc == d) { if (activate) selectTab(activePane_, i); return p.tabs[i].get(); }
    // A pristine untitled tab gives way to the opened file.
    if (p.current() && p.current()->doc->path.empty() && !p.current()->doc->dirty() && p.current()->doc->text().empty() && !d->path.empty()) {
        auto old = p.tabs[p.active]->doc;
        p.tabs.erase(p.tabs.begin() + p.active);
        p.active--;
        release(old);
    }
    auto e = std::make_shared<Editor>(d);
    applyOptions(*e);
    e->pic.on = d->binary || (isSvg(d->path) && !d->text().empty());
    e->note.command = d->notebook != nullptr;
    if (!d->notice.empty()) toast(d->notice);
    d->notice.clear();
    int at = std::min(p.active + 1, (int)p.tabs.size());
    p.tabs.insert(p.tabs.begin() + at, e);
    adopt(d);
    if (activate || p.active < 0) selectTab(activePane_, at);
    return e.get();
}
Editor* App::openFile(const std::string& raw, std::optional<Range> at, bool activate) {
    std::string path = absolutePath(raw), err;
    auto d = findDoc(path);
    if (!d) {
        if (!fileExists(path)) {
            d = std::make_shared<Document>();
            d->path = path;
            if (isNotebook(path)) d->makeNotebook(); else d->setText("");
        } else d = isPicture(path) ? Document::picture(path) : Document::open(path, err);
        if (!d) { toast("Cannot open " + relative(path) + ": " + err, true); return nullptr; }
    }
    if (activate && editor()) pushPlace();
    Editor* e = show(d, activate);
    if (at && !(*at == Range{}) && !d->binary) e->pic.on = false;  // a place in the text was asked for
    if (at) { e->select({d->clamp(at->start), d->clamp(at->end)}); revealCaret(*e, true); }
    recent_.erase(std::remove(recent_.begin(), recent_.end(), path), recent_.end());
    recent_.insert(recent_.begin(), path);
    if (recent_.size() > 50) recent_.pop_back();
    touch();
    return e;
}
// Tabs belong to their folder: the ones of the last folder are put away, the ones this folder had come back.
void App::openFolder(const std::string& raw) {
    std::string path = absolutePath(raw);
    if (path == root_) { scm_.on = false; tree_.open = true; refreshTree(); return; }
    if (!root_.empty()) {
        for (auto& d : docs()) if (!confirmClose(*d)) return;
        layouts_[root_] = layout();
    }
    // Files opened without a folder stay, as nothing would bring them back.
    auto open = docs();
    bool keep = root_.empty() && std::any_of(open.begin(), open.end(), [](auto& d) { return !d->path.empty() || d->dirty(); });
    if (root_.empty()) for (auto& p : panes_) for (auto& t : p.tabs) keep |= t->term != nullptr;
    if (!keep) {
        panes_.assign(1, {});
        grid_.row(1);
        activePane_ = 0;
        for (auto& d : open) release(d);
        dnd_ = {};
        resize_ = divider_ = 0;
        back_.clear();
        forward_.clear();
        recent_.clear();
        find_.rev = -1;
    }
    closeSuggest();
    hover_.open = false;
    scm_.on = false;
    root_ = path;
    folders_.erase(std::remove(folders_.begin(), folders_.end(), path), folders_.end());
    folders_.insert(folders_.begin(), path);
    if (folders_.size() > 12) folders_.pop_back();
    tree_.expanded.clear();
    tree_.sel = 0; tree_.scroll = 0;
    files_.clear();
    reloadConfig();
    refreshTree();
    reindex();
    // Servers are started per project root, so move open files over.
    for (auto& d : docs()) { detach(*d); attach(d); }
    if (auto it = layouts_.find(path); it != layouts_.end()) {
        Json j = it->second;
        if (!keep) applyLayout(j);
        else {
            auto front = pane().front();
            for (auto& p : j["panes"].a) for (auto& t : p["tabs"].a) if (t.find("terminal") || !findDoc(t["path"].str())) reopen(t);
            for (int i = 0; i < (int)pane().tabs.size(); i++) if (pane().tabs[i].get() == front) pane().active = i;
        }
    }
    // Panels show up when called. A folder on its own is the exception: there would be nothing to look at.
    if (!tree_.open || tree_.automatic) tree_.open = tree_.automatic = !pane().front();
    search_.hits.clear();
    search_.stale = true;  // repeated once the files here are known
    focus_ = Focus::Editor;
    updateTitle();
    touch();
}
Editor* App::openPath(const std::string& p) {
    Editor* e = nullptr;
    if (isDir(p)) openFolder(p);
    else {
        if (tree_.automatic) tree_.open = tree_.automatic = false;
        // Accept file:line:col like most command line tools print it.
        std::string path = p;
        std::vector<int> nums;
        while (!fileExists(path)) {
            size_t c = path.rfind(':');
            if (c == std::string::npos || c + 1 >= path.size() || path.find_first_not_of("0123456789", c + 1) != std::string::npos) break;
            nums.insert(nums.begin(), atoi(path.c_str() + c + 1));
            path.resize(c);
        }
        if (nums.empty() || !fileExists(path)) e = openFile(p);
        else { Pos at{std::max(nums[0] - 1, 0), nums.size() > 1 ? std::max(nums[1] - 1, 0) : 0}; e = openFile(path, Range{at, at}); }
    }
    focus_ = Focus::Editor;
    touch();
    return e;
}
void App::newFile(const std::string& lang) {
    auto d = std::make_shared<Document>();
    d->untitled = "untitled-" + std::to_string(++untitled_);
    if (auto* l = langById(lang)) d->lang = l;
    show(d);
    focus_ = Focus::Editor;
}
bool App::save(Editor& e, bool as) {
    auto d = e.doc;
    if (d->view) { toast("This page only shows changes"); return false; }
    if (d->binary) { if (as) toast("Pictures cannot be saved under another name. Duplicate the file in the tree instead"); return !as; }
    bool fresh = as || d->path.empty();
    std::string old = d->path;
    if (fresh) {
        std::string dir = !d->path.empty() ? dirName(d->path) : root_;
        std::string p = platform_.saveDialog(dir, d->name());
        if (p.empty()) return false;
        if (d->notebook && !isNotebook(p)) p += ".ipynb";
        if (auto other = findDoc(p); other && other != d) { toast(d->name() + " cannot replace a file that is open in another tab", true); return false; }
        detach(*d);
        d->path = p;
    } else if (fileExists(d->path) && d->changedOnDisk() && platform_.confirm(d->name() + " changed on disk", "Another program changed this file after you opened it. Overwrite those changes?", {"Overwrite", "Cancel"}) != 0) return false;
    if (config_.settings.trimTrailing) e.trimTrailing();
    if (config_.settings.finalNewline && !d->notebook && !d->line(d->lineCount() - 1).empty()) e.applyEdits({{{d->end(), d->end()}, "\n"}});
    std::string err;
    if (!d->save(err)) {
        toast("Cannot save " + d->name() + ": " + err, true);
        if (fresh) { d->path = old; attach(d); }
        return false;
    }
    infos_[d.get()].conflict = false;
    if (fresh) {
        d->detectLang();
        applyOptions(e);
        d->path = absolutePath(d->path);
        attach(d);
        reindex();
        refreshTree();
    }
    flush(*d);
    for (auto& c : infos_[d.get()].clients) c->saveDoc(d->path);
    updateGit(d, true);
    if (startsWith(d->path, config_.dir()) || endsWith(d->path, "/.nib/settings.json")) reloadConfig();
    updateTitle();
    touch();
    return true;
}
bool App::confirmClose(Document& d) {
    if (!d.dirty()) return true;
    int r = platform_.confirm("Save changes to " + d.name() + "?", "Your changes are lost if you don't save them.", {"Save", "Cancel", "Don't Save"});
    if (r == 1) return false;
    if (r == 2) return true;
    for (auto& p : panes_) for (auto& t : p.tabs) if (t->doc.get() == &d) return save(*t);
    return true;
}
void App::closeTab(int pi, int ti, bool ask) {
    if (pi >= (int)panes_.size() || ti < 0 || ti >= (int)panes_[pi].tabs.size()) return;
    auto e = panes_[pi].tabs[ti];
    if (e->term) return closeTerminal(terminalIndex(e->term.get()));
    int views = 0;
    for (auto& p : panes_) for (auto& t : p.tabs) views += t->doc == e->doc;
    if (ask && views == 1 && !confirmClose(*e->doc)) return;
    if (!e->doc->path.empty()) closed_.push_back({e->doc->path, e->main().head});
    takeTab(pi, ti);
    release(e->doc);
    closeSuggest();
    hover_.open = false;
    updateTitle();
    touch();
}
void App::selectTab(int pi, int ti) {
    if (config_.settings.autoSave == "onFocusChange" && editor() && !editor()->doc->path.empty() && editor()->doc->dirty()) save(*editor());
    activePane_ = pi;
    panes_[pi].active = ti;
    if (focus_ != Focus::Palette) focus_ = Focus::Editor;
    closeSuggest();
    hover_.open = false;
    find_.rev = -1;
    updateTitle();
    touch();
}
std::shared_ptr<Editor> App::copyOf(const Editor& e) const {
    auto c = std::make_shared<Editor>(e.doc);
    c->opt = e.opt;
    c->pic = e.pic;
    c->note.command = e.note.command;
    c->cursors = {e.main()};
    c->scrollY = c->targetY = e.scrollY;
    return c;
}
void App::split(Side side) {
    if (pane().terminal()) return paneTerminal(side);
    std::shared_ptr<Editor> c;
    if (auto* e = editor()) c = copyOf(*e);
    int i = addPane(activePane_, side);
    if (i < 0) return;
    if (c) { panes_[i].tabs = {c}; panes_[i].active = 0; }
    activePane_ = i;
    focus_ = Focus::Editor;
    touch();
}
int App::addPane(int at, Side side) {
    int i = panes_.size() >= 16 ? -1 : grid_.splitWithin(at, side, {work_.x, work_.y, work_.w, work_.h}, 140, 100);
    if (i < 0) { toast("There is no room for another pane"); return -1; }
    panes_.insert(panes_.begin() + i, Pane{});
    if (activePane_ >= i) activePane_++;
    placePanes();
    return i;
}
void App::removePane(int i) {
    grid_.remove(i);
    panes_.erase(panes_.begin() + i);
    if (activePane_ >= i && activePane_ > 0) activePane_--;
    placePanes();
}
void App::takeTab(int pi, int ti) {
    auto& p = panes_[pi];
    p.tabs.erase(p.tabs.begin() + ti);
    if (p.active > ti || p.active >= (int)p.tabs.size()) p.active--;
    if (p.active < 0 && !p.tabs.empty()) p.active = 0;
    if (p.tabs.empty() && panes_.size() > 1) removePane(pi);
}
App::Drop App::dropAt(float x, float y) const {
    Drop r;
    for (int i = 0; i < (int)panes_.size(); i++) {
        auto& p = panes_[i];
        if (!p.box.has(x, y)) continue;
        r.pane = i;
        Box b = p.box.inset(5);
        r.mark = b;
        if (p.tabs.empty()) return r;
        if (y < p.code.y) {
            // Between the tabs
            r.tab = 0;
            for (auto& t : p.tabBoxes) if (x > t.x + t.w / 2) r.tab++;
            r.tab = std::min(r.tab, (int)p.tabs.size());
            if (p.tabBoxes.empty()) return r;
            float at = r.tab < (int)p.tabBoxes.size() ? p.tabBoxes[r.tab].x : p.tabBoxes.back().right();
            r.mark = {at - 1, p.box.y + 8, 2, p.code.y - p.box.y - 16};
            return r;
        }
        float fx = (x - p.code.x) / p.code.w, fy = (y - p.code.y) / p.code.h, near = std::min({fx, 1 - fx, fy, 1 - fy});
        if (near > 0.3f) return r;
        if (near == fx) { r.side = Side::Left; r.mark.w /= 2; }
        else if (near == 1 - fx) { r.side = Side::Right; r.mark.w /= 2; r.mark.x += r.mark.w; }
        else if (near == fy) { r.side = Side::Up; r.mark.h /= 2; }
        else { r.side = Side::Down; r.mark.h /= 2; r.mark.y += r.mark.h; }
        return r;
    }
    return r;
}
// Puts a tab or files where they were dropped. A tab moves unless copy is set.
void App::drop(const Drop& t, const std::shared_ptr<Editor>& tab, const std::vector<std::string>& paths, bool copy) {
    if (t.pane < 0 || t.pane >= (int)panes_.size()) return;
    auto find = [&](int& pi, int& ti) {
        for (pi = 0; pi < (int)panes_.size(); pi++) for (ti = 0; ti < (int)panes_[pi].tabs.size(); ti++) if (panes_[pi].tabs[ti] == tab) return true;
        return false;
    };
    int from = 0, at = 0, to = t.pane;
    if (tab && tab->term) copy = false;  // there is only one of it
    if (tab ? !find(from, at) : paths.empty()) return;
    bool fresh = t.side != Side::Center;
    if (fresh) {
        // The only tab of a pane leaves a copy behind, because an empty pane helps nobody.
        if (tab && from == to && panes_[from].tabs.size() == 1) { if (tab->term) return; copy = true; }
        if ((to = addPane(to, t.side)) < 0) return;
        if (tab) find(from, at);
    }
    if (tab) {
        auto& p = panes_[to];
        int slot = t.tab < 0 ? (int)p.tabs.size() : std::min(t.tab, (int)p.tabs.size());
        if (from == to) {
            if (t.tab < 0) return;
            if (slot > at) slot--;
            p.tabs.erase(p.tabs.begin() + at);
            p.tabs.insert(p.tabs.begin() + slot, tab);
            return selectTab(to, slot);
        }
        int same = -1;
        for (int i = 0; i < (int)p.tabs.size(); i++) if (p.tabs[i]->doc == tab->doc) same = i;
        if (same < 0) p.tabs.insert(p.tabs.begin() + (same = slot), copy ? copyOf(*tab) : tab);
        selectTab(to, same);
        if (!copy) takeTab(from, at);
    } else {
        activePane_ = to;
        for (auto& f : paths) openFile(f);
        if (fresh && panes_[to].tabs.empty()) removePane(to);
    }
    focus_ = Focus::Editor;
    if (auto* e = editor()) revealCaret(*e);
    updateTitle();
    touch();
}
void App::focusSide(Side side) {
    Box a = pane().box;
    float x = a.x + a.w / 2, y = a.y + a.h / 2, best = 1e9f;
    int found = -1;
    bool across = side == Side::Left || side == Side::Right;
    for (int i = 0; i < (int)panes_.size(); i++) {
        Box b = panes_[i].box;
        float away = side == Side::Left ? a.x - b.right() : side == Side::Right ? b.x - a.right() : side == Side::Up ? a.y - b.bottom() : b.y - a.bottom();
        if (i == activePane_ || away < -1) continue;
        // The closest one, and among equals the one that lines up best.
        float off = across ? std::max({0.f, b.y - y, y - b.bottom()}) : std::max({0.f, b.x - x, x - b.right()});
        if (float d = away + off * 4; d < best) { best = d; found = i; }
    }
    if (found < 0) return;
    activePane_ = found;
    focus_ = Focus::Editor;
    closeSuggest();
    hover_.open = false;
    find_.rev = -1;
    updateTitle();
}
void App::moveTab(int dir) {
    auto& p = pane();
    if (p.active < 0) return;
    int to = activePane_ + dir;
    Drop d;
    d.pane = std::clamp(to, 0, (int)panes_.size() - 1);
    if (to != d.pane) { if (p.tabs.size() < 2) return; d.side = dir > 0 ? Side::Right : Side::Left; }
    drop(d, p.tabs[p.active], {}, false);
}
void App::openBeside(const std::string& path) {
    if (path.empty() || isDir(path)) return;
    Drop d;
    d.pane = activePane_;
    // Reuses the pane to the right when there is one.
    for (int i = 0; i < (int)panes_.size(); i++) if (std::fabs(panes_[i].box.x - pane().box.right()) < 1 && panes_[i].box.y < pane().box.bottom() && panes_[i].box.bottom() > pane().box.y) { d.pane = i; break; }
    if (d.pane == activePane_ && !pane().tabs.empty()) d.side = Side::Right;
    drop(d, nullptr, {path}, false);
}

// ---------------------------------------------------------------- dragging tabs and files

void App::grab(const Mouse& m, const std::string& label, std::shared_ptr<Editor> tab, const std::string& path, std::function<void()> click) {
    dnd_ = {};
    dnd_.x = m.x; dnd_.y = m.y;
    dnd_.label = label; dnd_.tab = tab; dnd_.path = path; dnd_.click = std::move(click);
    drag_ = Drag::Item;
}
bool App::dragOver(const Mouse& m) {
    mouse_ = m;
    if (!dnd_.on) dnd_ = {};
    dnd_.on = dnd_.outside = true;
    touch();
    return true;
}
void App::dragExit() { dnd_ = {}; touch(); }
void App::dropFiles(const std::vector<std::string>& paths, const Mouse& m) {
    dnd_ = {};
    if (std::string dir = treeFolderAt(m.x, m.y); !dir.empty()) {
        std::vector<std::string> from;
        for (auto& p : paths) if (std::string f = absolutePath(p); dirName(f) != dir) from.push_back(f);
        // Later, because the other program waits for this to return, and there may be a question.
        platform_.after(0, [this, from, dir, a = alive()] {
            if (a.expired()) return;
            std::vector<std::string> take;
            for (auto& f : from) {
                int n = !isDir(f) ? 0 : platform_.confirm("Copy the folder " + nameOf(f) + " into " + nameOf(dir) + "?", "Or open it instead of the current one.", {"Copy", "Cancel", "Open Folder"});
                if (n == 2) return openFolder(f);
                if (n == 0) take.push_back(f);
            }
            transfer(take, dir, Transfer::Copy, false);
        });
        return touch();
    }
    std::vector<std::string> files;
    for (auto& p : paths) if (isDir(p)) openFolder(p); else files.push_back(absolutePath(p));
    auto t = dropAt(m.x, m.y);
    if (t.pane < 0) t.pane = activePane_;
    drop(t, nullptr, files, false);
    touch();
}
void App::reindex() {
    if (root_.empty() || indexing_) return;
    indexing_ = true;
    std::string root = root_;
    indexFiles(root_, config_.settings.exclude, [this, root, a = alive()](auto f) {
        if (a.expired()) return;
        indexing_ = false;
        if (root != root_) return reindex();
        files_ = std::move(f);
        if (search_.stale) startSearch();
        if (pal_.open && pal_.mode == PMode::Files) refreshPalette();
        touch();
    });
}

// ---------------------------------------------------------------- places

void App::pushPlace() {
    auto* e = editor();
    if (!e) return;
    Place p{e->doc->path, e->doc, e->main().head};
    if (!back_.empty() && back_.back().doc.lock() == e->doc && back_.back().pos.line == p.pos.line) return;
    back_.push_back(p);
    if (back_.size() > 100) back_.erase(back_.begin());
    forward_.clear();
}
void App::jumpTo(Pos p) {
    auto* e = editor();
    if (!e) return;
    pushPlace();
    e->setCursor(p);
    revealCaret(*e, true);
    focus_ = Focus::Editor;
}
void App::navigate(int dir) {
    auto &from = dir < 0 ? back_ : forward_, &to = dir < 0 ? forward_ : back_;
    if (from.empty()) return;
    Place p = from.back();
    from.pop_back();
    auto keepFrom = from, keepTo = to;
    if (auto* e = editor()) keepTo.push_back({e->doc->path, e->doc, e->main().head});
    if (auto d = p.doc.lock(); d && infos_.count(d.get())) { show(d); editor()->setCursor(p.pos); revealCaret(*editor(), true); }
    else if (!p.path.empty()) openFile(p.path, Range{p.pos, p.pos});
    from = keepFrom; to = keepTo;
}
void App::revealCaret(Editor& e, bool center) {
    float view = 0, wide = 0;
    for (auto& p : panes_) for (auto& t : p.tabs) if (t.get() == &e) { view = p.code.h; wide = (e.doc->notebook ? p.cellEnd + 14 : p.code.right()) - p.textX; }
    if (center) e.note.command = false;  // a place in the text was asked for
    if (e.doc->notebook) {  // how far down it is, is known once the cells are laid out
        double x = visualColumn(e.doc->line(e.main().head.line), e.main().head.col, e.opt.tabSize) * (double)cell_, room = (wide > 0 ? wide : width_ - 120) - 24;
        if (x < e.targetX) e.targetX = std::max(0.0, x - 8 * cell_);
        else if (x > e.targetX + room - 5 * cell_) e.targetX = x - room + 12 * cell_;
        e.note.reveal = center ? 2 : std::max(e.note.reveal, 1);
        return;
    }
    if (view <= 0) view = height_ - 90;
    if (wide <= 0) wide = width_ - 120;
    Pos h = e.main().head;
    double y = h.line * (double)lineH_, margin = std::min(3 * lineH_, view / 4);
    double from = e.targetY;
    if (center && (y < from + margin || y + lineH_ > from + view - margin)) e.targetY = y - view * 0.4;
    else if (y - margin < from) e.targetY = y - margin;
    else if (y + lineH_ + margin > from + view) e.targetY = y + lineH_ + margin - view;
    double x = visualColumn(e.doc->line(h.line), h.col, e.opt.tabSize) * (double)cell_;
    if (x < e.targetX) e.targetX = std::max(0.0, x - 8 * cell_);
    else if (x > e.targetX + wide - 5 * cell_) e.targetX = x - wide + 12 * cell_;
    e.targetX = std::max(0.0, e.targetX);
    e.targetY = std::clamp(e.targetY, 0.0, std::max(0.0, (e.doc->lineCount() - 1) * (double)lineH_));
}
// Changes the size live and writes settings.json once the fingers rest.
void App::zoomGesture(double factor, double points) {
    if (int p = pictureAt(mouse_.x, mouse_.y); p >= 0) return zoomPicture(p, factor * std::pow(1.1, points), mouse_.x, mouse_.y);
    double now = config_.settings.fontSize;
    if (std::fabs(zoomSize_ - now) > 0.5) zoomSize_ = now;  // a new gesture, or the size was changed elsewhere
    zoomSize_ = std::clamp(zoomSize_ * factor + points, 6.0, 72.0);
    double size = std::round(zoomSize_ * 2) / 2;
    if (size == now) return;
    config_.settings.fontSize = size;
    zoomPending_ = zoomAnchored_ = true;
    closeSuggest();
    hover_.open = false;
    int gen = ++zoomGen_;
    platform_.after(400, [this, gen, a = alive()] { if (!a.expired() && gen == zoomGen_) saveZoom(); });
    touch();
}
void App::saveZoom() {
    if (!zoomPending_) return;
    zoomPending_ = false;
    std::string err;
    if (!config_.setValue("editor.fontSize", config_.settings.fontSize, err)) toast("The text size was not saved. settings.json, " + err, true);
}
void App::zoom(double d) {
    if (auto* e = editor(); e && e->pic.on) {
        auto& b = pane().code;
        if (d) zoomPicture(activePane_, d > 0 ? 1.25 : 0.8, b.x + b.w / 2, b.y + b.h / 2);
        else e->pic.zoom = e->pic.x = e->pic.y = 0;
        return touch();
    }
    zoomPending_ = false;
    double size = d == 0 ? 13 : std::clamp(config_.settings.fontSize + d, 6.0, 72.0);
    std::string err;
    if (!config_.setValue("editor.fontSize", size, err)) return toast("settings.json, " + err, true);
    reloadConfig();
}

// ---------------------------------------------------------------- palette

void App::openPalette(PMode m, const std::string& text) {
    pal_.open = true;
    pal_.mode = m;
    pal_.input = makeField(text);
    if (m != PMode::Prompt) pal_.input->setCursor(pal_.input->doc->end());
    pal_.sel = 0;
    pal_.scroll = 0;
    pal_.done = nullptr;
    pal_.title.clear();
    pal_.themeBefore.clear();
    pal_.loading = pal_.enter = pal_.secret = false;
    if (m != PMode::Places) pal_.all.clear();
    if (m == PMode::Files) reindex();
    if (m == PMode::Themes) pal_.themeBefore = isDark() ? config_.dark.name : config_.light.name;
    focus_ = Focus::Palette;
    closeSuggest();
    hover_.open = false;
    refreshPalette();
    if (m == PMode::Symbols) symbols();
}
void App::prompt(const std::string& title, const std::string& value, std::function<void(const std::string&)> done) {
    openPalette(PMode::Prompt, value);
    pal_.title = title;
    pal_.done = std::move(done);
    pal_.input->selectAll();
}
void App::closePalette(bool cancelled) {
    if (cancelled && !pal_.themeBefore.empty())
        for (auto& t : config_.themes) if (t.name == pal_.themeBefore) (t.dark ? config_.dark : config_.light) = t;
    pal_.open = false;
    if (focus_ == Focus::Palette) focus_ = Focus::Editor;
    touch();
}
void App::fillPalette(const std::string& text) {
    pal_.input = makeField(text);
    pal_.input->setCursor(pal_.input->doc->end());
    refreshPalette();
    touch();
}
void App::refreshPalette() {
    std::string q = pal_.input->doc->text();
    pal_.shown.clear();
    // One box for everything, switched by prefix as in VS Code.
    if (pal_.mode == PMode::Files || pal_.mode == PMode::Commands || pal_.mode == PMode::Slash || pal_.mode == PMode::Line || pal_.mode == PMode::Symbols) {
        if (startsWith(q, ">") && startsWith(trim(q.substr(1)), "/")) q.erase(0, q.find('/'));  // typed into the list of commands
        PMode m = startsWith(q, "/") ? PMode::Slash : startsWith(q, ">") ? PMode::Commands : startsWith(q, ":") ? PMode::Line : startsWith(q, "@") ? PMode::Symbols : PMode::Files;
        if (m == PMode::Symbols && pal_.mode != m && pal_.all.empty()) { pal_.mode = m; symbols(); return; }
        if (m != pal_.mode) pal_.all.clear();
        pal_.mode = m;
        if (m == PMode::Slash) q.erase(0, std::min(q.find_first_not_of(' ', 1), q.size()));  // a space at the end asks for flags
        else if (m != PMode::Files) q = trim(q.substr(1));
    }
    auto rank = [&](std::vector<PItem>& items, bool detailToo) {
        for (auto& it : items) {
            PItem x = it;
            if (!fuzzyMatch(q, x.label, x.score, &x.hits)) {
                if (!detailToo || !fuzzyMatch(q, x.detail, x.score)) continue;
                x.hits.clear();
                x.score -= 60;
            }
            pal_.shown.push_back(std::move(x));
        }
        if (!q.empty()) std::stable_sort(pal_.shown.begin(), pal_.shown.end(), [](auto& a, auto& b) { return a.score > b.score; });
    };
    switch (pal_.mode) {
        case PMode::Files: {
            size_t colon = q.find(':');
            std::string where = colon == std::string::npos ? "" : q.substr(colon + 1);
            if (colon != std::string::npos) q = q.substr(0, colon);
            std::vector<PItem> v;
            std::set<std::string> seen;
            auto file = [&](const std::string& path, bool isRecent) {
                if (!seen.insert(path).second) return;
                std::string rel = relative(path);
                PItem x;
                int s = 0;
                if (!fuzzyMatch(q, rel, s, &x.hits)) return;
                size_t slash = rel.rfind('/');
                int cut = slash == std::string::npos ? 0 : (int)slash + 1;
                x.label = rel.substr(cut);
                x.detail = slash == std::string::npos ? "" : rel.substr(0, slash);
                std::vector<int> h;
                for (int i : x.hits) if (i >= cut) h.push_back(i - cut);
                x.hits = h;
                x.score = s + (isRecent ? 12 : 0);
                x.run = [this, path, where] {
                    Editor* e = openFile(path);
                    if (e && !where.empty()) { e->setCursor({atoi(where.c_str()) - 1, 0}); revealCaret(*e, true); }
                };
                v.push_back(std::move(x));
            };
            Document* cur = editor() ? editor()->doc.get() : nullptr;
            for (auto& r : recent_) if (!cur || r != cur->path) file(r, true);
            for (auto& f : files_) { if (q.empty() && v.size() > 200) break; file(root_ + "/" + f, false); }
            if (!q.empty()) std::stable_sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.score > b.score; });
            if (v.size() > 300) v.resize(300);
            pal_.shown = std::move(v);
            break;
        }
        case PMode::Commands:
            if (pal_.all.empty()) {
                for (auto& [n, lines] : config_.settings.commands)
                    if (slashFor(n)) pal_.all.push_back({"/" + n, "", keyFor("/" + n), {}, [this, n = n] { runSlash(n, ""); }, nullptr});
                for (auto& [id, c] : commands_) if (!c.title.empty()) pal_.all.push_back({c.title, "", keyFor(id), {}, [this, id = id] { run(id); }, nullptr});
            }
            if (q.empty()) std::sort(pal_.all.begin(), pal_.all.end(), [](auto& a, auto& b) { return a.label < b.label; });
            rank(pal_.all, false);
            break;
        case PMode::Slash: listSlash(q); break;
        case PMode::Line:
            if (auto* e = editor()) {
                int l = atoi(q.c_str()), col = q.find(':') == std::string::npos ? 1 : atoi(q.c_str() + q.find(':') + 1), n = e->doc->lineCount();
                auto go = [this, l, col, n] { Editor* x = editor(); if (x && l) jumpTo({std::clamp(l < 0 ? n + l : l - 1, 0, n - 1), std::max(0, col - 1)}); };
                pal_.shown.push_back({l ? "Go to line " + std::to_string(std::clamp(l < 0 ? n + l + 1 : l, 1, n)) : "Type a line number from 1 to " + std::to_string(n), "", "", {}, go, nullptr});
            }
            break;
        case PMode::Themes:
            if (pal_.all.empty())
                for (auto& t : config_.themes) {
                    auto use = [this, t] { (t.dark ? config_.dark : config_.light) = t; config_.settings.themeMode = t.dark ? "dark" : "light"; touch(); };
                    pal_.all.push_back({t.name, t.dark ? "dark" : "light", "", {}, [this, t] {
                        std::string err;
                        if (!config_.setValue(t.dark ? "theme.dark" : "theme.light", t.name, err) || !config_.setValue("theme.mode", t.dark == platform_.dark() ? "system" : t.dark ? "dark" : "light", err)) toast("settings.json, " + err, true);
                        reloadConfig();
                    }, use});
                }
            rank(pal_.all, true);
            break;
        case PMode::Language:
            if (pal_.all.empty())
                for (auto& l : allLangs())
                    pal_.all.push_back({l.name, "", "", {}, [this, &l] {
                        if (auto* e = editor()) { auto d = e->doc; detach(*d); d->lang = &l; d->relex(); d->diagnostics.clear();
                            applyOptions(*e); attach(d); }
                    }, nullptr});
            rank(pal_.all, false);
            break;
        case PMode::Symbols:
        case PMode::Places: rank(pal_.all, true); break;
        case PMode::Prompt: break;
    }
    pal_.sel = 0;
    pal_.scroll = 0;
    if (pal_.mode == PMode::Themes && q.empty())
        for (size_t i = 0; i < pal_.shown.size(); i++) if (pal_.shown[i].label == pal_.themeBefore) pal_.sel = (int)i;
    touch();
}

// ---------------------------------------------------------------- find and search

void App::openFind(bool replace) {
    auto* e = editor();
    if (!e || e->pic.on) return;
    bool sel = e->main().hasSelection() && e->main().lo().line == e->main().hi().line;
    if (sel && focus_ == Focus::Editor) find_.query = makeField(e->doc->slice(e->main().range()));
    find_.open = true;
    find_.replace = replace;
    find_.query->selectAll();
    focus_ = replace && focus_ == Focus::Find ? Focus::Replace : Focus::Find;
    find_.rev = -1;
    updateFind(false);
}
void App::updateFind(bool jump) {
    auto* e = editor();
    if (!e || !find_.open || e->pic.on) return;
    std::string q = find_.query->doc->text();
    std::string key = q + (find_.opt.matchCase ? "c" : "-") + (find_.opt.wholeWord ? "w" : "-") + (find_.opt.regex ? "r" : "-");
    if (find_.rev != e->doc->revision || find_.doc != e->doc.get() || find_.key != key) {
        Finder f(q, find_.opt);
        find_.regexError = !f.error.empty();
        find_.hits = e->findAll(f);
        find_.rev = e->doc->revision;
        find_.doc = e->doc.get();
        find_.key = key;
    }
    if (jump && !q.empty()) { e->find(Finder(q, find_.opt), true, true); revealCaret(*e, true); }
    touch();
}
void App::startSearch() {
    int gen = ++search_.gen;
    search_.stale = indexing_ && files_.empty();  // typed before the files are known: repeated then
    if (search_.job) search_.job->cancel = true;
    std::string q = search_.query->doc->text();
    search_.sel = 0; search_.scroll = 0;
    search_.title.clear();
    if (q.empty() || root_.empty()) { search_.hits.clear(); search_.running = false; return touch(); }
    if (std::string err = Finder(q, search_.opt).error; !err.empty()) { search_.hits.clear(); search_.running = false; search_.title = err; return touch(); }
    search_.running = true;
    platform_.after(140, [this, gen, q, a = alive()] {
        if (a.expired() || gen != search_.gen) return;
        search_.hits.clear();
        search_.job = searchFiles(root_, files_, q, search_.opt, [this, gen, a](std::vector<SearchHit> h, bool done) {
            if (a.expired() || gen != search_.gen) return;
            search_.hits.insert(search_.hits.end(), h.begin(), h.end());
            std::sort(search_.hits.begin(), search_.hits.end(), [](auto& x, auto& y) { return x.path != y.path ? x.path < y.path : x.line != y.line ? x.line < y.line : x.start < y.start; });
            if (done) search_.running = false;
            touch();
        });
    });
}

// ---------------------------------------------------------------- terminal and tree

int App::startTerminal(Dock dock) {
    std::string cwd = !root_.empty() ? root_ : editor() && !editor()->doc->path.empty() ? dirName(editor()->doc->path) : !sys::home().empty() ? sys::home() : "/", err;
    Box grid = dock == Dock::Pane ? pane().code.inset(10) : panel(Dock::Bottom).grid;
    int cols = std::max(20, int(grid.w / term_.cell)), rows = std::max(4, int(grid.h / term_.line));
    if (grid.w <= 0) { cols = 100; rows = 16; }
    auto t = Terminal::start(config_.settings.shell, cwd, cols, rows, err, {"NIB_WINDOW=" + (inbox_ ? inbox_->folder() : "")}, platform_.commands());
    if (!t) { toast(err, true); return -1; }
    t->onUpdate = [this] { touch(); };
    t->onExit = [this, raw = t.get(), a = alive()] {
        platform_.after(0, [this, raw, a] { if (!a.expired()) closeTerminal(terminalIndex(raw)); });
    };
    // The id finds it again when its folder comes back, and must not fit one of an earlier run.
    static int count = 0;
    static const auto run = std::chrono::system_clock::now().time_since_epoch().count();
    term_.tabs.push_back({t, dock});
    term_.tabs.back().id = std::to_string(run) + "-" + std::to_string(++count);
    return (int)term_.tabs.size() - 1;
}
bool App::newTerminal() {
    int i = startTerminal(Dock::Bottom);
    if (i < 0) return false;
    term_.active = i;
    term_.open = true;
    focus_ = Focus::Terminal;
    touch();
    return true;
}
void App::paneTerminal(Side side) {
    int to = activePane_;
    bool fresh = side != Side::Center;
    if (fresh && (to = addPane(to, side)) < 0) return;
    int i = startTerminal(Dock::Pane);
    if (i < 0) { if (fresh) removePane(to); return; }
    toPane(i, to, panes_[to].active + 1);
}
void App::toPane(int i, int pi, int slot) {
    auto& v = term_.tabs[i];
    v.dock = Dock::Pane;
    v.sel.reset();
    auto e = std::make_shared<Editor>(std::make_shared<Document>());
    e->term = v.t;
    auto& tabs = panes_[pi].tabs;
    slot = std::clamp(slot, 0, (int)tabs.size());
    tabs.insert(tabs.begin() + slot, e);
    if (!docked()) term_.open = false;
    selectTab(pi, slot);
}
void App::dropTerminal(const Drop& to, int i, bool all) {
    if (to.pane < 0 || to.pane >= (int)panes_.size() || i < 0 || i >= (int)term_.tabs.size()) return;
    int pi = to.pane, tab = 0;
    if (to.side != Side::Center && (pi = addPane(pi, to.side)) < 0) return;
    Dock from = term_.tabs[i].dock;
    auto* front = term_.tabs[i].t.get();
    int slot = to.tab < 0 ? (int)panes_[pi].tabs.size() : to.tab;
    for (int k = 0; k < (int)term_.tabs.size(); k++) if (k == i || (all && term_.tabs[k].dock == from)) toPane(k, pi, slot++);
    if (findTab(front, pi, tab)) selectTab(pi, tab);
}
int App::terminalIndex(const Terminal* t) const {
    for (int i = 0; i < (int)term_.tabs.size(); i++) if (term_.tabs[i].t.get() == t) return i;
    return -1;
}
bool App::findTab(const Terminal* t, int& pi, int& ti) const {
    for (pi = 0; pi < (int)panes_.size(); pi++) for (ti = 0; ti < (int)panes_[pi].tabs.size(); ti++) if (panes_[pi].tabs[ti]->term.get() == t) return true;
    return false;
}
int App::docked() const { return (int)std::count_if(term_.tabs.begin(), term_.tabs.end(), [](auto& v) { return v.dock != Dock::Pane; }); }
App::TermView* App::term() {
    if (term_.active < 0 || term_.active >= (int)term_.tabs.size()) return nullptr;
    auto& v = term_.tabs[term_.active];
    int a, b;
    return v.dock != Dock::Pane || findTab(v.t.get(), a, b) ? &v : nullptr;
}
void App::settleFocus() {
    if (focus_ == Focus::Terminal) {
        auto* v = term();
        if (!v) focus_ = Focus::Editor;
        else if (int pi, ti; v->dock == Dock::Pane && findTab(v->t.get(), pi, ti) && (pi != activePane_ || ti != panes_[pi].active)) selectTab(pi, ti);
    }
    if (auto* t = pane().terminal(); t && focus_ == Focus::Editor) { focus_ = Focus::Terminal; term_.active = terminalIndex(t); }
}
std::string App::tabName(const Editor& e) const { return !e.term ? e.doc->name() : e.term->screen.title.empty() ? e.term->name : e.term->screen.title; }
void App::closeTerminal(int i) {
    if (i < 0 || i >= (int)term_.tabs.size()) return;
    Dock dock = term_.tabs[i].dock;
    const bool front = term_.active == i;
    int pi, ti;
    if (dock == Dock::Pane && findTab(term_.tabs[i].t.get(), pi, ti)) takeTab(pi, ti);
    auto gone = term_.tabs[i].t;  // ends after the list is in order again
    term_.tabs.erase(term_.tabs.begin() + i);
    if (front) {  // go on with a neighbour in the same place, or else in another panel
        int next = -1;
        for (Dock want : {dock, Dock::None})
            for (int k = 0; next < 0 && dock != Dock::Pane && k < (int)term_.tabs.size(); k++)
                if (term_.tabs[k].dock == want || (want == Dock::None && term_.tabs[k].dock != Dock::Pane)) {
                    next = k;
                    for (int m = k + 1; m < i && m < (int)term_.tabs.size(); m++) if (term_.tabs[m].dock == term_.tabs[k].dock) next = m;
                }
        term_.active = std::max(0, next);
        if (next < 0 && focus_ == Focus::Terminal) focus_ = Focus::Editor;
    } else if (term_.active > i) term_.active--;
    if (!docked()) term_.open = false;
    updateTitle();
    touch();
}
int App::frontTerminal(Dock d) const {
    int any = -1;
    for (int i = 0; i < (int)term_.tabs.size(); i++) if (term_.tabs[i].dock == d) {
        if (i == term_.active) return i;
        if (any < 0 || term_.tabs[i].t.get() == term_.panels[(int)d].front) any = i;
    }
    return any;
}
void App::moveTerminal(int i, Dock to, bool all) {
    if (i < 0 || i >= (int)term_.tabs.size() || to == Dock::None || to == Dock::Pane) return;
    Dock from = term_.tabs[i].dock;
    if (from == to) return;
    int pi, ti;
    if (from == Dock::Pane) {
        all = false;
        if (findTab(term_.tabs[i].t.get(), pi, ti)) takeTab(pi, ti);
    }
    for (int k = 0; k < (int)term_.tabs.size(); k++) if (k == i || (all && term_.tabs[k].dock == from)) term_.tabs[k].dock = to;
    term_.active = i;
    term_.open = true;
    focus_ = Focus::Terminal;
    updateTitle();
    touch();
}
// Shows and hides the panels. Terminals in panes stay where they are.
void App::toggleTerminal() {
    if (term_.open) {
        term_.open = false;
        if (auto* v = term(); focus_ == Focus::Terminal && (!v || v->dock != Dock::Pane)) focus_ = Focus::Editor;
    } else {
        problems_.open = false;
        if (!docked()) { newTerminal(); return; }
        if (auto* v = term(); !v || v->dock == Dock::Pane) for (int i = 0; i < (int)term_.tabs.size(); i++) if (term_.tabs[i].dock != Dock::Pane) term_.active = i;
        term_.open = true;
        focus_ = Focus::Terminal;
    }
    touch();
}
void App::tabMenu(int pi, int ti) {
    if (pi >= (int)panes_.size()) return;
    if (ti >= 0 && ti < (int)panes_[pi].tabs.size()) selectTab(pi, ti); else { activePane_ = pi; focus_ = Focus::Editor; updateTitle(); }
    bool file = pane().current() && !pane().current()->doc->path.empty();
    std::vector<std::pair<std::string, std::string>> items = {{"New File", "workbench.action.files.newUntitledFile"}, {"New Terminal", "workbench.action.createTerminalEditor"}};
    auto more = [&](std::initializer_list<std::pair<std::string, std::string>> l) { items.push_back({"", ""}); items.insert(items.end(), l); };
    more({{"Split Right", "workbench.action.splitEditor"}, {"Split Down", "workbench.action.splitEditorDown"}});
    if (ti >= 0 && file) more({{"Copy Path", "copyFilePath"}, {words::kReveal, "revealFileInOS"}});
    if (ti >= 0) more({{"Close", "workbench.action.closeActiveEditor"}});
    if (ti >= 0 && pane().tabs.size() > 1) items.push_back({"Close Others", "workbench.action.closeOtherEditors"});
    std::vector<std::string> titles;
    for (auto& i : items) titles.push_back(i.first);
    touch();
    auto life = alive();
    int n = platform_.menu(titles);
    if (life.expired() || n < 0 || n >= (int)items.size()) return;
    run(items[n].second);
}
void App::refreshTree() {
    scm_.next = 0;
    const std::string at = tree_.sel < (int)tree_.rows.size() ? tree_.rows[tree_.sel].path : "";
    tree_.rows.clear();
    if (root_.empty()) return;
    std::function<void(const std::string&, int)> walk = [&](const std::string& dir, int depth) {
        for (auto& f : listDir(dir)) {
            if (excluded(f.name, config_.settings.exclude)) continue;
            std::string p = dir + "/" + f.name;
            bool open = f.dir && tree_.expanded.count(p);
            tree_.rows.push_back({p, f.name, depth, f.dir, open});
            if (open && depth < 40) walk(p, depth + 1);
        }
    };
    walk(root_, 0);
    std::set<std::string> picked;  // only what can be seen
    for (size_t i = 0; i < tree_.rows.size(); i++) {
        if (tree_.rows[i].path == at) tree_.sel = (int)i;
        if (tree_.picked.count(tree_.rows[i].path)) picked.insert(tree_.rows[i].path);
    }
    tree_.picked = std::move(picked);
    tree_.sel = std::clamp(tree_.sel, 0, std::max(0, (int)tree_.rows.size() - 1));
    touch();
}
std::string App::fileTarget() const {
    if (!tree_.target.empty()) return tree_.target;
    if (focus_ == Focus::Tree && tree_.sel < (int)tree_.rows.size()) return tree_.rows[tree_.sel].path;
    auto& p = panes_[activePane_];
    return p.current() ? p.current()->doc->path : "";
}
std::vector<std::string> App::fileTargets() const {
    const bool some = tree_.target.empty() ? focus_ == Focus::Tree && !tree_.picked.empty() : tree_.picked.count(tree_.target) > 0;
    std::vector<std::string> out;
    if (!some) { if (auto p = fileTarget(); !p.empty() && p != root_) out.push_back(p); return out; }
    for (auto& r : tree_.rows) if (tree_.picked.count(r.path) && (out.empty() || !startsWith(r.path, out.back() + "/"))) out.push_back(r.path);
    return out;
}
// Open files and folders follow a rename.
void App::moved(const std::string& from, const std::string& to) {
    for (auto& d : docs())
        if (d->path == from || startsWith(d->path, from + "/")) { detach(*d); d->path = to + d->path.substr(from.size()); d->detectLang(); attach(d); }
    std::set<std::string> open;
    for (auto& e : tree_.expanded) open.insert(e == from || startsWith(e, from + "/") ? to + e.substr(from.size()) : e);
    tree_.expanded = std::move(open);
}
void App::fileMenu(const std::string& path) {
    focus_ = Focus::Tree;
    bool root = path == root_;
    for (size_t i = 0; i < tree_.rows.size(); i++) if (tree_.rows[i].path == path) tree_.sel = (int)i;
    if (!tree_.picked.count(path)) { tree_.picked.clear(); tree_.anchor = path; }
    const bool one = tree_.picked.size() < 2;
    touch();
    std::vector<std::pair<std::string, std::string>> items = {{"New File\u2026", "explorer.newFile"}, {"New Folder\u2026", "explorer.newFolder"}, {"", ""}};
    if (!root && one) items.push_back({"Rename\u2026", "renameFile"});
    if (!root) for (auto& x : {std::pair<std::string, std::string>{"Duplicate", "explorer.duplicate"}, {"Cut", "filesExplorer.cut"}, {"Copy", "filesExplorer.copy"}, {words::kMoveToTrash, "deleteFile"}, {"", ""}}) items.push_back(x);
    if (!fileClip_.paths.empty()) items.insert(items.end() - (root ? 1 : 2), {"Paste", "filesExplorer.paste"});
    for (auto& x : {std::pair<std::string, std::string>{"Copy Path", "copyFilePath"}, {"Copy Relative Path", "copyRelativeFilePath"}, {words::kReveal, "revealFileInOS"}}) if ((!root || x.first != "Copy Relative Path") && (one || x.first != words::kReveal)) items.push_back(x);
    if (one && !branch_.empty() && !dirExists(path)) for (auto& x : {std::pair<std::string, std::string>{"", ""}, {"Show Changes", "git.openChange"}, {"File History\u2026", "gitlens.showQuickFileHistory"}}) items.push_back(x);
    if (one && !dirExists(path)) items.insert(items.begin(), {{"Open to the Side", "explorer.openToSide"}, {"Open in Default Program", "openInDefaultProgram"}, {"", ""}});
    if (!one) items.insert(items.begin(), {{"Open in Default Program", "openInDefaultProgram"}, {"", ""}});
    std::vector<std::string> titles;
    for (auto& i : items) titles.push_back(i.first);
    auto life = alive();
    int n = platform_.menu(titles);
    if (life.expired() || n < 0 || n >= (int)items.size()) return;
    tree_.target = path;
    run(items[n].second);
    tree_.target.clear();
}
void App::selectInTree(const std::string& path) {
    tree_.picked.clear();
    tree_.anchor = path;
    for (size_t i = 0; i < tree_.rows.size(); i++) if (tree_.rows[i].path == path) { tree_.sel = (int)i; follow_ = true; }
}
void App::pickRange(int to) {
    if (to < 0 || to >= (int)tree_.rows.size()) return;
    int from = tree_.sel;
    for (size_t i = 0; i < tree_.rows.size(); i++) if (tree_.rows[i].path == tree_.anchor) from = (int)i;
    tree_.anchor = tree_.rows[from].path;
    tree_.picked.clear();
    for (int i = std::min(from, to); i <= std::max(from, to); i++) tree_.picked.insert(tree_.rows[i].path);
    tree_.sel = to;
    touch();
}
void App::clickTree(const std::string& path, const Mouse& m, bool had) {
    int k = 0;
    while (k < (int)tree_.rows.size() && tree_.rows[k].path != path) k++;
    if (k == (int)tree_.rows.size()) return;
    if (m.shift) return pickRange(k);
    if (m.cmd) {
        auto& p = tree_.picked;
        if (p.empty() && had && tree_.sel < (int)tree_.rows.size()) p.insert(tree_.rows[tree_.sel].path);
        if (!p.erase(path)) { p.insert(path); tree_.sel = k; }
        else for (int i = 0; i < (int)tree_.rows.size(); i++) if (p.count(tree_.rows[i].path)) tree_.sel = i;
        tree_.anchor = path;
        return touch();
    }
    tree_.picked.clear();
    const bool dir = tree_.rows[k].dir;
    activateTree(k);
    // The keys stay with the tree until a second click
    if (!dir && m.clicks < 2 && tree_.open) focus_ = Focus::Tree;
}
// "a copy.txt" gives "a copy 2.txt", not "a copy copy.txt".
static std::string freeName(const std::string& dir, std::string name, bool folder) {
    std::string ext, to;
    if (size_t dot = name.rfind('.'); dot != std::string::npos && dot && !folder) { ext = name.substr(dot); name.resize(dot); }
    if (size_t c = name.rfind(" copy"); c != std::string::npos && c && name.find_first_not_of(" 0123456789", c + 5) == std::string::npos) name.resize(c);
    for (int i = 1; to.empty() || fileExists(to); i++) to = dir + "/" + name + " copy" + (i > 1 ? " " + std::to_string(i) : "") + ext;
    return to;
}
std::string App::treeFolderAt(float x, float y) const {
    if (root_.empty() || !tree_.open || scm_.on || !tree_.card.has(x, y)) return "";
    int i = (int)std::floor((y - tree_.area.y + tree_.scroll) / 26);
    if (!tree_.area.has(x, y) || i >= (int)tree_.rows.size()) return root_;
    auto& r = tree_.rows[i];
    return r.dir ? r.path : dirName(r.path);
}
bool App::canTransfer(const std::string& from, const std::string& dir, Transfer how) const {
    return !dir.empty() && dir != from && !startsWith(dir, from + "/") && (how != Transfer::Move || dirName(from) != dir);
}
bool App::canTransfer(const std::vector<std::string>& from, const std::string& dir, Transfer how) const {
    return std::any_of(from.begin(), from.end(), [&](auto& f) { return canTransfer(f, dir, how); });
}
void App::transfer(const std::vector<std::string>& all, const std::string& dir, Transfer how, bool ask) {
    const bool move = how == Transfer::Move;
    std::vector<std::string> done;
    if (int n = (int)std::count_if(all.begin(), all.end(), [&](auto& f) { return canTransfer(f, dir, how); }); move && ask && n > 1) {
        if (platform_.confirm("Move " + std::to_string(n) + " items to " + nameOf(dir) + "?", "", {"Move", "Cancel"}) != 0) return;
        ask = false;
    }
    for (auto& from : all) {
        std::string name = nameOf(from), to = dir + "/" + name, err;
        if (!canTransfer(from, dir, how)) {
            if (!move || dirName(from) != dir) toast(name + " cannot go into itself", true);
            continue;
        }
        if (!fileExists(from)) { toast(from + " was not found", true); continue; }
        if (!move && fileExists(to) && (to == from || how == Transfer::Paste)) to = freeName(dir, name, isDir(from));
        else if (fileExists(to)) {
            // The one that is there may hold the other: a/b/a dragged to where a is
            if (startsWith(from, to + "/")) { toast(name + " is inside of the one it would replace", true); continue; }
            if (std::find(done.begin(), done.end(), to) != done.end()) { toast("Two of them are called " + name + "; one stayed where it was", true); continue; }
            bool unsaved = false;
            for (auto& d : docs()) unsaved |= d->dirty() && (d->path == to || startsWith(d->path, to + "/"));
            if (unsaved) { toast(name + " in " + nameOf(dir) + " has unsaved changes", true); continue; }
            if (platform_.confirm("Replace " + name + " in " + nameOf(dir) + "?", "There is already one with this name. It goes to the " + words::kTrash + ".", {"Replace", "Cancel"}) != 0) continue;
            if (!platform_.trash(to)) { toast("Cannot move the old " + name + " to the " + words::kTrash, true); continue; }
            closeTabsOf(to);
        } else if (move && ask && platform_.confirm("Move " + name + " to " + nameOf(dir) + "?", "", {"Move", "Cancel"}) != 0) continue;
        if (!(move ? sys::move(from, to, err) : sys::duplicate(from, to, err))) { toast("Cannot " + std::string(move ? "move " : "copy ") + name + ": " + err, true); continue; }
        if (move) moved(from, to);
        done.push_back(to);
    }
    if (dir != root_ && !done.empty()) tree_.expanded.insert(dir);
    refreshTree();
    if (done.empty()) return;
    selectInTree(done.back());
    if (done.size() > 1) tree_.picked.insert(done.begin(), done.end());
    focus_ = Focus::Tree;
    reindex();
    updateTitle();
}
void App::closeTabsOf(const std::string& p) {  // unless they hold unsaved edits
    for (int i = 0; i < (int)panes_.size(); i++)
        for (int t = (int)panes_[i].tabs.size() - 1; t >= 0; t--) {
            auto& d = *panes_[i].tabs[t]->doc;
            if (!d.dirty() && (d.path == p || startsWith(d.path, p + "/"))) { size_t before = panes_.size(); closeTab(i, t, false); if (panes_.size() < before) { i--; break; } }
        }
}
void App::activateTree(int i) {
    if (i < 0 || i >= (int)tree_.rows.size()) return;
    tree_.sel = i;
    auto r = tree_.rows[i];
    if (r.dir) {
        if (!tree_.expanded.erase(r.path)) tree_.expanded.insert(r.path);
        refreshTree();
    } else openFile(r.path);
}

// ---------------------------------------------------------------- window events

void App::setActive(bool on) {
    active_ = on;
    if (on && inbox_) inbox_->used();
    if (on) { lastFileCheck_ = 0; if (tree_.open) refreshTree(); for (auto& d : docs()) updateGit(d, true); refreshScm(); }
    else if (config_.settings.autoSave == "onFocusChange")
        for (auto& p : panes_) for (auto& t : p.tabs) if (!t->doc->path.empty() && t->doc->dirty()) save(*t);
    touch();
}
bool App::prepareQuit() {
    for (auto& d : docs()) if (!confirmClose(*d)) return false;
    saveSession();
    return true;
}
// What the nib command asks for
void App::readInbox() {
    if (!inbox_) return;
    for (size_t i = 0; i < waiting_.size(); i++) {
        auto& w = waiting_[i];
        if (std::any_of(w.paths.begin(), w.paths.end(), [&](auto& p) { return findDoc(p) != nullptr; })) continue;
        inbox_->done(w.name);
        // Back to the terminal the command was typed in
        if (w.terminal && term_.open && focus_ == Focus::Editor && term()) { focus_ = Focus::Terminal; touch(); }
        waiting_.erase(waiting_.begin() + i--);
    }
    for (auto& [name, q] : inbox_->take()) {
        const bool terminal = !q.front && focus_ == Focus::Terminal;
        if (q.front) platform_.comeForward();
        std::vector<std::string> paths;
        for (auto& p : q.paths) if (auto* e = openPath(p)) paths.push_back(e->doc->path);
        if (q.wait) waiting_.push_back({name, paths, terminal});
    }
}
void App::tick(double now) {
    if (!now_ && toast_.until > 0) toast_.until += now;  // a message from before the clock was known
    now_ = now;
    bool on = !config_.settings.cursorBlink || fmod(now - blinkFrom_, 1.06) < 0.53;
    if (on != blinkOn_ && active_) { blinkOn_ = on; touch(); }
    if (toast_.until && now > toast_.until) { toast_.until = 0; touch(); }
    readInbox();
    if (!active_ || now - lastFileCheck_ < 1.5) return;
    lastFileCheck_ = now;
    if (config_.filesChanged()) reloadConfig();
    watchGit();
    trimPictures();
    trimNotes(false);
    if (scm_.next == 0 || (tree_.open && now > scm_.next)) refreshScm();
    // A new virtual environment or another pinned version restarts the Python servers.
    for (auto& d : docs()) {
        if (d->lang->id != "python" || d->path.empty()) continue;
        std::string r = pythonRoot(d->path, root_), k = r + pythonEnv(r).signature();
        if (infos_[d.get()].pythonKey != k) { detach(*d); attach(d); }
    }
    for (auto& d : docs()) {
        if (!d->changedOnDisk()) continue;
        auto& in = infos_[d.get()];
        if (d->dirty()) {
            if (!in.conflict) toast(d->name() + " changed on disk. Saving will ask before overwriting.", true);
            in.conflict = true;
            continue;
        }
        std::string err;
        if (!d->reload(err)) toast("Cannot reload " + d->name() + ": " + err, true);
        updateGit(d, true);
        touch();
    }
}

// ---------------------------------------------------------------- keyboard

Editor* App::field() const {
    switch (focus_) {
        case Focus::Palette: return pal_.input.get();
        case Focus::Find: return find_.query.get();
        case Focus::Replace: return find_.with.get();
        case Focus::Search: return search_.query.get();
        case Focus::ScmText: return scm_.message.get();
        default: return nullptr;
    }
}
Editor* App::target() const {
    if (auto* f = field()) return f;
    auto* e = focus_ == Focus::Editor ? editor() : nullptr;
    return e && !e->pic.on ? e : nullptr;
}
std::set<std::string> App::contexts() const {
    std::set<std::string> c;
    auto on = [&](const char* n, bool v) { if (v) c.insert(n); };
    bool note = focus_ == Focus::Editor && editor() && editor()->doc->notebook, command = note && editor()->note.command;
    bool text = focus_ == Focus::Editor && editor() && !editor()->pic.on && !command;
    on("notebookEditorFocused", note);
    on("notebookCommandMode", command);
    on("editorTextFocus", text);
    on("svgIsOpen", editor() && !editor()->doc->binary && isSvg(editor()->doc->path));
    on("editorIsOpen", editor());
    on("inputFocus", field() || text);
    on("findInputFocus", focus_ == Focus::Find);
    on("replaceInputFocus", focus_ == Focus::Replace);
    on("findWidgetVisible", find_.open);
    on("inQuickOpen", pal_.open);
    on("terminalFocus", focus_ == Focus::Terminal);
    on("filesExplorerFocus", focus_ == Focus::Tree);
    on("suggestWidgetVisible", sug_.open && !sug_.shown.empty());
    auto* e = editor();
    bool plain = !e || (e->cursors.size() == 1 && !e->main().hasSelection());
    on("notebookOutputSelected", !partText().empty());
    on("editorHasSelection", e && e->main().hasSelection());
    on("editorHasMultipleSelections", e && e->cursors.size() > 1);
    on("overlayVisible", focus_ != Focus::Terminal && (focus_ != Focus::Editor || hover_.open || (plain && (find_.open || search_.open || problems_.open))));
    auto* shell = term();
    on("terminalTextSelected", shell && shell->sel && shell->sel->first != shell->sel->second);
    if (e) c.insert("editorLangId=" + e->doc->lang->id);
    return c;
}
std::string App::keyFor(const std::string& cmd) const {
    for (size_t i = config_.bindings.size(); i-- > 0;) {
        auto& b = config_.bindings[i];
        if (b.command != cmd) continue;
        // Prefer the first default over later alternatives such as F1.
        size_t k = i;
        while (k > 0 && config_.bindings[k - 1].command == cmd) k--;
        auto& f = config_.bindings[k];
        return f.chords.size() > 1 ? f.chords[0] + " " + f.chords[1] : f.chords[0];
    }
    return "";
}
static bool isFieldCommand(const std::string& c) {
    static const std::set<std::string> ok = {"undo", "redo", "deleteLeft", "deleteRight", "deleteWordLeft", "deleteWordRight", "deleteAllLeft", "deleteAllRight",
        "editor.action.clipboardCutAction", "editor.action.clipboardCopyAction", "editor.action.clipboardPasteAction", "editor.action.selectAll"};
    return ok.count(c) || (startsWith(c, "cursor") && c != "cursorUndo");
}
bool App::runBinding(const std::string& chord) {
    auto ctx = contexts();
    if (!pending_.empty()) {
        std::string first = pending_;
        for (size_t i = config_.bindings.size(); i-- > 0;) {
            auto& b = config_.bindings[i];
            if (b.chords.size() == 2 && b.chords[0] == first && b.chords[1] == chord && evalWhen(b.when, ctx)) { pending_.clear(); std::string c = b.command; run(c); return true; }
        }
        return false;
    }
    for (size_t i = config_.bindings.size(); i-- > 0;) {
        auto& b = config_.bindings[i];
        if (b.chords[0] != chord || !evalWhen(b.when, ctx)) continue;
        if (b.chords.size() == 2) { pending_ = chord; touch(); return true; }
        std::string c = b.command;
        run(c);
        return true;
    }
    if (field()) {  // text fields share the editor's own editing keys
        ctx.insert("editorTextFocus");
        for (size_t i = config_.bindings.size(); i-- > 0;) {
            auto& b = config_.bindings[i];
            if (b.chords.size() == 1 && b.chords[0] == chord && isFieldCommand(b.command) && evalWhen(b.when, ctx)) { std::string c = b.command; run(c); return true; }
        }
    }
    return false;
}
bool App::listKey(const std::string& k) {
    if ((focus_ == Focus::Scm || focus_ == Focus::ScmText) && scmKey(k)) return true;
    int* sel = nullptr;
    int n = 0;
    if (focus_ == Focus::Palette) { sel = &pal_.sel; n = (int)pal_.shown.size(); }
    else if (focus_ == Focus::Search) { sel = &search_.sel; n = (int)search_.hits.size(); }
    else if (focus_ == Focus::Tree) { sel = &tree_.sel; n = (int)tree_.rows.size(); }
    else if (focus_ == Focus::Scm) { sel = &scm_.sel; n = (int)scm_.rows.size(); }
    else if (focus_ == Focus::Problems) { sel = &problems_.sel; for (auto& d : docs()) n += (int)d->allDiagnostics().size(); }
    if (!sel) return false;
    int step = k == "down" || (!sys::kWindows && k == "ctrl+n") ? 1 : k == "up" || (!sys::kWindows && k == "ctrl+p") ? -1 : k == "pagedown" ? 10 : k == "pageup" ? -10 : 0;
    if (step) {
        if (n) *sel = std::abs(step) == 1 ? (*sel + step + n) % n : std::clamp(*sel + step, 0, n - 1);
        if (focus_ == Focus::Tree && n) { tree_.picked.clear(); tree_.anchor = tree_.rows[*sel].path; }
        if (focus_ == Focus::Palette && *sel < (int)pal_.shown.size() && pal_.shown[*sel].preview) pal_.shown[*sel].preview();
        follow_ = true;
        touch();
        return true;
    }
    if (focus_ == Focus::Tree && *sel < n) {
        auto r = tree_.rows[*sel];
        if (k == "left" || k == "right") { tree_.picked.clear(); tree_.anchor.clear(); }
        if (k == "right") { if (r.dir && !r.open) activateTree(*sel); else if (r.dir && *sel + 1 < n) ++*sel; touch(); return true; }
        if (k == "left") {
            if (r.dir && r.open) activateTree(*sel);
            else for (int i = *sel; i >= 0; i--) if (tree_.rows[i].depth < r.depth) { *sel = i; break; }
            follow_ = true; touch(); return true;
        }
        if (k == "space") { activateTree(*sel); if (!r.dir) focus_ = Focus::Tree; return true; }
        if (k == "enter") { activateTree(*sel); return true; }
    }
    if (k == "tab" && focus_ == Focus::Palette && pal_.mode == PMode::Slash) {  // completes the name or the flag
        std::string to = *sel < n ? pal_.shown[*sel].fill : "";
        for (auto& x : pal_.shown) if (to.empty()) to = x.fill;
        if (!to.empty()) fillPalette(to);
        return true;
    }
    if (k != "enter") return false;
    if (focus_ == Focus::Palette) {
        if (pal_.mode == PMode::Prompt) { auto f = pal_.done; std::string v = pal_.input->doc->text(); closePalette(false); if (f) f(v); return true; }
        if (*sel >= n) { pal_.enter = pal_.loading; return true; }
        if (!pal_.shown[*sel].run && !pal_.shown[*sel].fill.empty()) { fillPalette(std::string(pal_.shown[*sel].fill)); return true; }
        auto f = pal_.shown[*sel].run;
        pal_.themeBefore.clear();
        closePalette(false);
        if (f) f();
        return true;
    }
    if (focus_ == Focus::Search && *sel < n) {
        auto h = search_.hits[*sel];
        search_.open = false;
        focus_ = Focus::Editor;
        openFile(root_ + "/" + h.path, Range{{h.line, h.start}, {h.line, h.end}});
        return true;
    }
    if (focus_ == Focus::Problems) {
        int i = 0;
        for (auto& d : docs()) for (auto* g : d->allDiagnostics()) if (i++ == *sel) { pushPlace(); auto* e = show(d); e->setCursor(g->range.start); revealCaret(*e, true); return true; }
    }
    return true;
}
bool App::terminalKey(const std::string& k) {
    if (!term()) return false;
    auto& v = *term();
    std::string base = k, pre;
    bool shift = false, alt = false, ctrl = false;
    for (bool more = true; more;) {
        more = false;
        if (startsWith(base, "ctrl+") && base.size() > 5) { ctrl = more = true; base = base.substr(5); }
        if (startsWith(base, "shift+") && base.size() > 6) { shift = more = true; base = base.substr(6); }
        if (startsWith(base, "alt+") && base.size() > 4) { alt = more = true; base = base.substr(4); }
    }
    if (startsWith(base, "cmd+")) {
        if (base == "cmd+left") pre = "\x01"; else if (base == "cmd+right") pre = "\x05"; else if (base == "cmd+backspace") pre = "\x15"; else return false;
    }
    int mod = 1 + shift + 2 * alt + 4 * ctrl;
    std::string m = mod > 1 ? ";" + std::to_string(mod) : "";
    static const std::map<std::string, char> arrows = {{"up", 'A'}, {"down", 'B'}, {"right", 'C'}, {"left", 'D'}, {"home", 'H'}, {"end", 'F'}};
    static const std::map<std::string, std::string> tilde = {{"delete", "3"}, {"pageup", "5"}, {"pagedown", "6"}, {"f5", "15"}, {"f6", "17"}, {"f7", "18"}, {"f8", "19"}, {"f9", "20"}, {"f10", "21"}, {"f11", "23"}, {"f12", "24"}};
    if (pre.empty()) {
        if (auto a = arrows.find(base); a != arrows.end()) {
            if (alt && !shift && !ctrl && (base == "left" || base == "right")) pre = base == "left" ? "\x1b" "b" : "\x1b" "f";
            else pre = m.empty() ? std::string(v.t->screen.appCursor ? "\x1bO" : "\x1b[") + a->second : "\x1b[1" + m + a->second;
        } else if (auto t = tilde.find(base); t != tilde.end()) pre = "\x1b[" + t->second + m + "~";
        else if (base == "f1" || base == "f2" || base == "f3" || base == "f4") pre = std::string("\x1bO") + char('P' + base[1] - '1');
        else if (base == "enter") pre = alt ? "\x1b\r" : "\r";
        else if (base == "tab") pre = shift ? "\x1b[Z" : "\t";
        else if (base == "escape") pre = "\x1b";
        else if (base == "backspace") pre = alt ? "\x1b\x7f" : ctrl ? "\x08" : "\x7f";
        else if (ctrl && base == "space") pre = std::string(1, '\0');
        else if (ctrl && base.size() == 1 && base[0] >= 'a' && base[0] <= 'z') pre = std::string(1, char(base[0] - 'a' + 1));
        else if (ctrl && base.size() == 1 && base[0] >= '[' && base[0] <= '_') pre = std::string(1, char(base[0] - 64));
        else return false;
    }
    v.scroll = 0;
    v.sel.reset();
    v.t->write(pre);
    touch();
    return true;
}
// On Windows Ctrl belongs to the shell and to shortcuts alike. Like VS Code, the ones for getting around win.
static bool skipsShell(const std::string& c) {
    static const std::set<std::string> ours = {"ctrl+p", "ctrl+b", "ctrl+j", "ctrl+c", "ctrl+v", "ctrl+insert", "shift+insert", "ctrl+pageup", "ctrl+pagedown", "ctrl+,", "ctrl+=", "ctrl+-", "ctrl+0", "f1", "f10", "f11", "alt+f4"};
    return ours.count(c) || startsWith(c, "ctrl+shift+") || (c.size() == 6 && startsWith(c, "ctrl+") && isdigit((unsigned char)c[5]));
}
bool App::press(const std::vector<std::string>& cands) {
    blinkFrom_ = now_; blinkOn_ = true;
    if (!marked_.empty()) return false;
    if (dnd_.on && cands[0] == "escape") { dnd_ = {}; drag_ = Drag::None; touch(); return true; }
    bool wasPending = !pending_.empty();
    if (wasPending) {
        for (auto& c : cands) if (runBinding(c)) return true;
        toast(pending_ + " " + cands[0] + " is not a shortcut");
        pending_.clear();
        return true;
    }
    if (focus_ == Focus::Terminal) {
        // The shell gets everything except Cmd shortcuts and the terminal toggle.
        for (auto& c : cands)
            if (c.find("cmd+") != std::string::npos || (sys::kWindows && skipsShell(c)) || c == "ctrl+`" || c == "ctrl+shift+`" || c == "ctrl+tab" || c == "ctrl+shift+tab") if (runBinding(c)) return true;
        for (auto& c : cands) if (terminalKey(c)) return true;
        return false;
    }
    // In the tree every key can be given another meaning, Enter for example.
    if (focus_ == Focus::Tree) for (auto& c : cands) if (runBinding(c)) return true;
    if (focus_ != Focus::Editor && listKey(cands[0])) return true;
    for (auto& c : cands) if (runBinding(c)) return true;
    if (focus_ != Focus::Editor && cands[0] == "tab") {
        if (focus_ == Focus::Find && find_.replace) focus_ = Focus::Replace;
        else if (focus_ == Focus::Replace) focus_ = Focus::Find;
        touch();
        return true;
    }
    return false;
}
void App::insertText(const std::string& raw) {
    settleFocus();
    marked_.clear();
    blinkFrom_ = now_; blinkOn_ = true;
    if (raw.empty()) return;
    if (auto* v = term(); v && focus_ == Focus::Terminal) {
        v->scroll = 0;
        v->sel.reset();
        return v->t->write(raw);
    }
    auto* e = target();
    if (!e || (!field() && e->note.command)) return;  // keys that mean nothing to whole cells
    if (field()) { e->type(raw); return afterCommand(false); }
    if (e->doc->view) { guarded(*e, [&](Editor& x) { x.type(raw); }); return touch(); }
    e->type(raw);
    revealCaret(*e);
    hover_.open = false;
    // Offer completions while a word is being typed.
    unsigned char c = raw.back();
    bool lisp = e->doc->lang->family == Lang::Lisp;
    bool word = isWordByte(c) || (raw.size() == 1 && (lisp ? strchr("-*+", c) != nullptr : suggestByte(*e->doc, c)));
    if (sug_.open) filterSuggestions();
    if (sug_.open && sug_.incomplete && word) askSuggestions(0);
    if (config_.settings.quickSuggestions && e->doc->lang->family != Lang::Plain && raw.size() <= 4) {
        if (word && !isdigit(c) && !sug_.open) suggest(false);
        else if (!word) { closeSuggest(); sug_.incomplete = false; suggest(false, raw); }
    }
    updateTitle();
    touch();
}
void App::afterCommand(bool reveal) {
    if (field()) {
        // Pasted line breaks become spaces.
        if (field()->doc->lineCount() > 1) { std::string t = field()->doc->text(); std::replace(t.begin(), t.end(), '\n', ' '); Editor* f = field(); f->selectAll(); f->insertRaw(t); }
        if (focus_ == Focus::Palette) refreshPalette();
        else if (focus_ == Focus::Find) updateFind(true);
        else if (focus_ == Focus::Search) startSearch();
    } else if (auto* e = editor()) {
        if (reveal) revealCaret(*e);
        if (sug_.open) filterSuggestions();
        hover_.open = false;
        updateTitle();
    }
    touch();
}
void App::run(const std::string& id) {
    if (startsWith(id, "/")) {  // a shortcut can carry arguments, as in "/run --fast"
        size_t space = id.find(' ');
        runSlash(id.substr(1, space == std::string::npos ? space : space - 1), space == std::string::npos ? "" : trim(id.substr(space)));
        return touch();
    }
    auto it = commands_.find(id);
    if (it == commands_.end()) return toast("Unknown command: " + id, true);
    auto fn = it->second.fn;
    settleFocus();
    fn();
    settleFocus();
    touch();
}
void App::withEditor(const std::function<void(Editor&)>& f) { if (auto* e = editor(); e && !e->pic.on) { guarded(*e, f); afterCommand(true); } }
void App::guarded(Editor& e, const std::function<void(Editor&)>& f) {
    if (!e.doc->view) return f(e);
    auto d = e.doc;
    auto was = e.cursors;
    int main = e.primary;
    d->refused = false;
    f(e);
    if (!d->refused) return;
    e.cursors = was; e.primary = main;
    toast("This page only shows changes. Enter opens the file.");
}

// ---------------------------------------------------------------- commands

void App::registerCommands() {
    // Cursor movement works in both editors and text fields.
    auto mv = [&](const std::string& id, Editor::Unit u, int dir) {
        for (bool sel : {false, true})
            add(id + (sel ? "Select" : ""), "", [=, this] {
                auto* e = target();
                if (!e) return;
                int n = u == Editor::Page ? std::max(1, int(pane().code.h / lineH_) - 2) : 1;
                int rev = e->doc->revision;
                e->move(u, dir, sel, n);
                if (field()) { if (rev != e->doc->revision) afterCommand(false); touch(); }
                else afterCommand(true);
            });
    };
    mv("cursorLeft", Editor::Char, -1); mv("cursorRight", Editor::Char, 1); mv("cursorUp", Editor::Line, -1); mv("cursorDown", Editor::Line, 1);
    mv("cursorWordLeft", Editor::Word, -1); mv("cursorWordRight", Editor::Word, 1); mv("cursorWordPartLeft", Editor::WordPart, -1); mv("cursorWordPartRight", Editor::WordPart, 1);
    mv("cursorHome", Editor::LineEdge, -1); mv("cursorEnd", Editor::LineEdge, 1); mv("cursorTop", Editor::Doc, -1); mv("cursorBottom", Editor::Doc, 1);
    mv("cursorPageUp", Editor::Page, -1); mv("cursorPageDown", Editor::Page, 1);
    auto edit = [&](const std::string& id, const std::string& title, std::function<void(Editor&)> f) {
        add(id, title, [this, f] { if (auto* e = target()) { guarded(*e, f); afterCommand(true); } });
    };
    auto code = [&](const std::string& id, const std::string& title, std::function<void(Editor&)> f) { add(id, title, [this, f] { withEditor(f); }); };
    edit("undo", "Undo", [](Editor& e) { e.undo(); });
    edit("redo", "Redo", [](Editor& e) { e.redo(); });
    edit("editor.action.selectAll", "Select All", [](Editor& e) { e.selectAll(); });
    edit("deleteLeft", "", [](Editor& e) { e.backspace(Editor::Char); });
    edit("deleteRight", "", [](Editor& e) { e.del(Editor::Char); });
    edit("deleteWordLeft", "", [](Editor& e) { e.backspace(Editor::Word); });
    edit("deleteWordRight", "", [](Editor& e) { e.del(Editor::Word); });
    edit("deleteAllLeft", "", [](Editor& e) { e.backspace(Editor::LineEdge); });
    edit("deleteAllRight", "", [](Editor& e) { e.del(Editor::LineEdge); });
    static std::string lineClip;  // last text copied without a selection, pasted as whole lines
    edit("editor.action.clipboardCopyAction", "Copy", [this](Editor& e) { bool l; std::string t = e.copyText(l); if (l && field()) return; lineClip = l ? t : ""; platform_.setClipboard(t); });
    edit("editor.action.clipboardCutAction", "Cut", [this](Editor& e) { bool l; std::string t = e.copyText(l); if (l && field()) return; lineClip = l ? t : ""; platform_.setClipboard(t); e.cut(); });
    edit("editor.action.clipboardPasteAction", "Paste", [this](Editor& e) { std::string t = platform_.clipboard(); e.paste(t, !t.empty() && t == lineClip && !field()); });
    add("lineBreakInsert", "", [this] { if (auto* e = editor(); e && e->doc->view) openFromView(e->main().head.line); else withEditor([](Editor& e) { e.newline(); }); });
    code("tab", "", [](Editor& e) { e.tab(); });
    code("outdent", "", [](Editor& e) { e.indentLines(-1); });
    code("editor.action.indentLines", "Indent Line", [](Editor& e) { e.indentLines(1); });
    code("editor.action.outdentLines", "Outdent Line", [](Editor& e) { e.indentLines(-1); });
    code("editor.action.insertLineAfter", "Insert Line Below", [](Editor& e) { e.insertLine(false); });
    code("editor.action.insertLineBefore", "Insert Line Above", [](Editor& e) { e.insertLine(true); });
    code("editor.action.deleteLines", "Delete Line", [](Editor& e) { e.deleteLines(); });
    code("editor.action.joinLines", "Join Lines", [](Editor& e) { e.joinLines(); });
    code("editor.action.moveLinesUpAction", "Move Line Up", [](Editor& e) { e.moveLines(-1); });
    code("editor.action.moveLinesDownAction", "Move Line Down", [](Editor& e) { e.moveLines(1); });
    code("editor.action.copyLinesUpAction", "Copy Line Up", [](Editor& e) { e.copyLines(-1); });
    code("editor.action.copyLinesDownAction", "Copy Line Down", [](Editor& e) { e.copyLines(1); });
    code("editor.action.commentLine", "Toggle Line Comment", [](Editor& e) { e.toggleComment(); });
    code("editor.action.addCommentLine", "Add Line Comment", [](Editor& e) { e.toggleComment(true); });
    code("editor.action.removeCommentLine", "Remove Line Comment", [](Editor& e) { e.toggleComment(false); });
    code("editor.action.blockComment", "Toggle Block Comment", [](Editor& e) { e.toggleBlockComment(); });
    code("editor.action.trimTrailingWhitespace", "Trim Trailing Whitespace", [](Editor& e) { e.trimTrailing(); });
    code("editor.action.sortLinesAscending", "Sort Lines Ascending", [](Editor& e) { e.sortLines(false); });
    code("editor.action.sortLinesDescending", "Sort Lines Descending", [](Editor& e) { e.sortLines(true); });
    code("editor.action.transformToUppercase", "Transform to Uppercase", [](Editor& e) { e.transformCase(1); });
    code("editor.action.transformToLowercase", "Transform to Lowercase", [](Editor& e) { e.transformCase(0); });
    code("editor.action.transformToTitlecase", "Transform to Title Case", [](Editor& e) { e.transformCase(2); });
    code("editor.action.addSelectionToNextFindMatch", "Add Selection to Next Match", [](Editor& e) { e.addNextMatch(); });
    code("editor.action.selectHighlights", "Select All Occurrences", [](Editor& e) { e.selectAllMatches(); });
    code("editor.action.changeAll", "Change All Occurrences", [](Editor& e) { e.selectAllMatches(); });
    code("expandLineSelection", "Expand Line Selection", [](Editor& e) { e.selectLine(); });
    code("cursorUndo", "Cursor Undo", [](Editor& e) { e.cursorUndo(); });
    code("editor.action.insertCursorAbove", "Add Cursor Above", [](Editor& e) { e.addCursorVertical(-1); });
    code("editor.action.insertCursorBelow", "Add Cursor Below", [](Editor& e) { e.addCursorVertical(1); });
    code("editor.action.insertCursorAtEndOfEachLineSelected", "Add Cursors to Line Ends", [](Editor& e) { e.cursorsAtLineEnds(); });
    code("editor.action.smartSelect.expand", "Expand Selection", [](Editor& e) { e.expandSelection(); });
    code("editor.action.smartSelect.shrink", "Shrink Selection", [](Editor& e) { e.shrinkSelection(); });
    code("editor.action.jumpToBracket", "Go to Bracket", [](Editor& e) { e.jumpBracket(); });
    code("cancelSelection", "", [](Editor& e) { e.singleCursor(); });
    auto scrollBy = [&](const char* id, float lines, bool page) { add(id, "", [=, this] { if (auto* e = editor()) e->targetY = std::clamp(e->targetY + lines * lineH_ * (page ? pane().code.h / lineH_ : 1), 0.0, mostScroll(*e, pane().code.h)); }); };
    scrollBy("scrollLineUp", -1, false); scrollBy("scrollLineDown", 1, false); scrollBy("scrollPageUp", -1, true); scrollBy("scrollPageDown", 1, true);

    // Files
    add("workbench.action.files.newUntitledFile", "New File", [this] { newFile(); });
    add("workbench.action.files.openFileFolder", sys::kWindows ? "Open File\u2026" : "Open File or Folder\u2026", [this] { for (auto& p : platform_.openDialog(false)) openPath(p); });
    if (sys::kWindows) add("workbench.action.files.openFolder", "Open Folder\u2026", [this] { for (auto& p : platform_.openDialog(true)) openPath(p); });  // there one dialog cannot offer both
    add("workbench.action.openRecent", "Open Recent Folder\u2026", [this] {
        pal_.all.clear();
        for (auto& f : folders_) pal_.all.push_back({f.substr(f.rfind('/') + 1), relative(dirName(f)), "", {}, [this, f] { openFolder(f); }, nullptr});
        openPalette(PMode::Places);
        pal_.title = "Open recent folder";
    });
    add("workbench.action.files.save", "Save", [this] {
        auto* e = editor();
        if (!e) return;
        auto l = config_.settings.forLang(e->doc->lang->id);
        bool fmt = l.formatOnSave < 0 ? config_.settings.formatOnSave : l.formatOnSave;
        std::weak_ptr<Document> d = e->doc;
        if (fmt && !e->doc->path.empty()) format(*e, [this, d] { if (auto s = d.lock()) for (auto& p : panes_) for (auto& t : p.tabs) if (t->doc == s) { save(*t); return; } });
        else save(*e);
    });
    add("workbench.action.files.saveAs", "Save As\u2026", [this] { if (auto* e = editor()) save(*e, true); });
    add("workbench.action.files.saveAll", "Save All", [this] { for (auto& d : docs()) if (d->dirty()) for (auto& p : panes_) { bool did = false; for (auto& t : p.tabs) if (t->doc == d) { save(*t); did = true; break; } if (did) break; } });
    add("workbench.action.closeActiveEditor", "Close Tab", [this] { if (pane().front()) closeTab(activePane_, pane().active); else if (panes_.size() > 1) removePane(activePane_); });
    add("workbench.action.closeAllEditors", "Close All Tabs", [this] { while (pane().front()) { size_t n = 0, m = 0; for (auto& p : panes_) n += p.tabs.size(); closeTab(activePane_, pane().active); for (auto& p : panes_) m += p.tabs.size(); if (m == n) break; } });
    add("workbench.action.closeOtherEditors", "Close Other Tabs in This Pane", [this] {
        auto* keep = pane().front();
        for (int i = (int)pane().tabs.size() - 1; i >= 0; i--) if (pane().tabs[i].get() != keep) closeTab(activePane_, i);
    });
    add("workbench.action.reopenClosedEditor", "Reopen Closed Tab", [this] { if (closed_.empty()) return; auto c = closed_.back(); closed_.pop_back(); if (fileExists(c.first)) openFile(c.first, Range{c.second, c.second}); });
    auto copyPaths = [this](bool relative) {
        auto all = fileTargets();
        if (all.empty()) if (auto p = fileTarget(); !p.empty()) all.push_back(p);
        std::string out;
        for (auto& p : all) out += (out.empty() ? "" : "\n") + (relative && startsWith(p, root_ + "/") ? p.substr(root_.size() + 1) : p);
        if (out.empty()) return;
        platform_.setClipboard(out);
        toast(all.size() > 1 ? std::to_string(all.size()) + " paths copied" : "Path copied");
    };
    add("copyFilePath", "Copy Path", [copyPaths] { copyPaths(false); });
    add("copyRelativeFilePath", "Copy Relative Path", [copyPaths] { copyPaths(true); });
    add("revealFileInOS", words::kReveal, [this] { if (auto p = fileTarget(); !p.empty()) platform_.reveal(p); });
    add("openInDefaultProgram", "Open in Default Program", [this] {
        std::vector<std::string> files;
        for (auto& p : fileTargets()) if (!isDir(p)) files.push_back(p);
        if (files.empty()) return toast("Choose a file first");
        if (files.size() > 5 && platform_.confirm("Open " + std::to_string(files.size()) + " files in their default programs?", "", {"Open", "Cancel"}) != 0) return;
        opened_.clear();
        for (auto& p : files) {
            if (!platform_.openOutside(p)) { toast("No program could open " + nameOf(p), true); continue; }
            opened_ += (opened_.empty() ? "" : "\n") + p;
            if (auto d = findDoc(p); d && d->dirty()) toast(nameOf(p) + " has unsaved changes, which the other program does not see");
        }
    });
    auto treeDir = [this] {
        std::string p = !tree_.target.empty() || focus_ == Focus::Tree ? fileTarget() : root_;
        return p.empty() || p == root_ ? root_ : dirExists(p) ? p : dirName(p);
    };
    add("explorer.newFile", "New File in Folder\u2026", [this, treeDir] {
        if (root_.empty()) return newFile();
        std::string dir = treeDir(), rel = dir == root_ ? "" : dir.substr(root_.size() + 1) + "/";
        prompt("New file, relative to the project", rel, [this](const std::string& v) {
            std::string name = sys::typed(trim(v));
            if (name.empty() || name.back() == '/') return;
            std::string p = sys::isAbsolute(name) ? name : root_ + "/" + name;
            if (fileExists(p)) return void(openFile(p));
            sys::makeFolders(dirName(p));
            if (!writeTextFile(p, "")) return toast("Cannot create " + name, true);
            openFile(p);
            refreshTree(); reindex();
        });
        pal_.input->setCursor(pal_.input->doc->end());
    });
    add("explorer.newFolder", "New Folder\u2026", [this, treeDir] {
        if (root_.empty()) return toast("Open a folder first");
        std::string dir = treeDir();
        prompt("New folder in " + dir.substr(dir.rfind('/') + 1), "", [this, dir](const std::string& v) {
            std::string name = sys::typed(trim(v)), p = dir + "/" + name;
            if (name.empty() || sys::isAbsolute(name)) return;
            if (fileExists(p)) return toast(name + " already exists", true);
            sys::makeFolders(dirName(p));
            if (std::string err; !sys::makeFolder(p, err)) return toast("Cannot create " + name + ": " + err, true);
            tree_.expanded.insert(dir);
            refreshTree();
        });
    });
    add("explorer.duplicate", "Duplicate File", [this] {
        std::vector<std::string> made;
        for (auto& from : fileTargets()) {
            std::string to = freeName(dirName(from), nameOf(from), dirExists(from));
            if (std::string err; sys::duplicate(from, to, err)) made.push_back(to); else toast("Cannot duplicate " + nameOf(from) + ": " + err, true);
        }
        if (made.empty()) return;
        refreshTree(); reindex();
        selectInTree(made.back());
        if (made.size() > 1) tree_.picked.insert(made.begin(), made.end());
    });
    add("filesExplorer.copy", "Copy File", [this] { if (auto p = fileTargets(); !p.empty()) { fileClip_ = {p, false}; touch(); } });
    add("filesExplorer.cut", "Cut File", [this] { if (auto p = fileTargets(); !p.empty()) { fileClip_ = {p, true}; touch(); } });
    add("filesExplorer.paste", "Paste File", [this, treeDir] {
        if (fileClip_.paths.empty()) return toast("Copy or cut a file in the tree first");
        if (root_.empty()) return;
        auto clip = fileClip_;
        if (clip.cut) fileClip_ = {};
        std::string dir = treeDir();
        if (std::find(clip.paths.begin(), clip.paths.end(), dir) != clip.paths.end()) dir = dirName(dir);  // still selected after it was copied
        transfer(clip.paths, dir, clip.cut ? Transfer::Move : Transfer::Paste, false);
    });
    add("filesExplorer.open", "Open Selected File", [this] { if (focus_ == Focus::Tree) activateTree(tree_.sel); });
    add("renameFile", "Rename File\u2026", [this] {
        std::string from = fileTarget();
        if (from.empty() || from == root_) return;
        const bool inTree = focus_ == Focus::Tree;
        prompt("Rename " + nameOf(from), nameOf(from), [this, from, inTree](const std::string& v) {
            if (inTree) focus_ = Focus::Tree;
            std::string name = sys::typed(trim(v)), to = dirName(from) + "/" + name;
            if (name.empty() || name.find('/') != std::string::npos || to == from) return;
            if (fileExists(to) && lower(to) != lower(from)) return toast(name + " already exists", true);
            if (std::string err; !sys::move(from, to, err)) return toast("Cannot rename: " + err, true);
            moved(from, to);
            refreshTree(); reindex(); updateTitle();
            selectInTree(to);
        });
        // The ending mostly stays
        if (size_t dot = nameOf(from).rfind('.'); dot != std::string::npos && dot && !dirExists(from)) pal_.input->select({{0, 0}, {0, (int)dot}});
    });
    add("deleteFile", "Move File to " + words::kTrash, [this] {
        auto all = fileTargets();
        const bool one = all.size() == 1;
        if (all.empty() || platform_.confirm("Move " + (one ? nameOf(all[0]) : std::to_string(all.size()) + " items") + " to the " + words::kTrash + "?", "You can restore " + std::string(one ? "it" : "them") + " from the " + words::kTrash + ".", {words::kMoveToTrash, "Cancel"}) != 0) return;
        for (auto& p : all) if (platform_.trash(p)) closeTabsOf(p); else toast("Cannot move " + nameOf(p) + " to the " + words::kTrash, true);
        refreshTree(); reindex();
    });
    add("list.selectAll", "", [this] { if (focus_ == Focus::Tree) for (auto& r : tree_.rows) tree_.picked.insert(r.path); touch(); });
    for (int by : {-1, 1}) add(by < 0 ? "list.expandSelectionUp" : "list.expandSelectionDown", "", [this, by] { if (focus_ == Focus::Tree) { pickRange(tree_.sel + by); follow_ = true; } });

    // Workbench
    add("workbench.action.showCommands", "Show All Commands", [this] { openPalette(PMode::Commands, ">"); });
    add("workbench.action.quickOpen", "Go to File\u2026", [this] { if (pal_.open && pal_.mode == PMode::Files) { if (!pal_.shown.empty()) pal_.sel = (pal_.sel + 1) % (int)pal_.shown.size(); } else openPalette(PMode::Files); });
    add("workbench.action.gotoLine", "Go to Line\u2026", [this] { if (editor()) openPalette(PMode::Line, ":"); });
    add("workbench.action.gotoSymbol", "Go to Symbol\u2026", [this] { if (editor()) openPalette(PMode::Symbols, "@"); });
    add("workbench.action.selectTheme", "Colour Theme\u2026", [this] { openPalette(PMode::Themes); });
    add("workbench.action.editor.changeLanguageMode", "Change Language\u2026", [this] { if (editor()) openPalette(PMode::Language); });
    add("workbench.action.openSettings", "Open Settings (JSON)", [this] { openFile(config_.settingsPath()); });
    add("workbench.action.openGlobalKeybindings", "Open Keyboard Shortcuts (JSON)", [this] { openFile(config_.keysPath()); });
    add("workbench.action.installCommandLine", "Install the nib Command for Terminals", [this] {
        std::string message;
        bool ok = sys::addCommand(platform_.commands() + "/nib" + (sys::kWindows ? ".exe" : ""), message);
        toast(message, !ok);
    });
    add("workbench.action.newWindow", "New Window", [this] { platform_.newWindow(); });
    add("workbench.action.closeWindow", "Close Window", [this] { platform_.quit(); });
    if (sys::kWindows) add("workbench.action.showMenu", "Show Menu", [this] { if (std::string c = platform_.mainMenu(); !c.empty()) run(c); });
    add("workbench.action.quit", "Quit Nib", [this] { platform_.quit(); });
    add("workbench.action.toggleFullScreen", "Toggle Full Screen", [this] { platform_.fullScreen(); });
    add("workbench.action.zoomIn", "Larger Text", [this] { zoom(1); });
    add("workbench.action.zoomOut", "Smaller Text", [this] { zoom(-1); });
    add("workbench.action.zoomReset", "Reset Text Size", [this] { zoom(0); });
    auto cycle = [this](int d) { int n = (int)pane().tabs.size(); if (n > 1) selectTab(activePane_, (pane().active + d + n) % n); };
    add("workbench.action.nextEditor", "Next Tab", [cycle] { cycle(1); });
    add("workbench.action.previousEditor", "Previous Tab", [cycle] { cycle(-1); });
    for (int i = 1; i <= 9; i++) add("workbench.action.openEditorAtIndex" + std::to_string(i), "", [this, i] { if (i <= (int)pane().tabs.size()) selectTab(activePane_, i - 1); });
    add("workbench.action.splitEditor", "Split Editor", [this] { split(); });
    add("workbench.action.splitEditorDown", "Split Editor Down", [this] { split(Side::Down); });
    add("workbench.action.splitEditorLeft", "Split Editor Left", [this] { split(Side::Left); });
    add("workbench.action.splitEditorUp", "Split Editor Up", [this] { split(Side::Up); });
    add("workbench.action.evenEditorWidths", "Make Panes Equal", [this] { grid_.even(); });
    add("workbench.action.moveEditorToNextGroup", "Move Tab to Next Pane", [this] { moveTab(1); });
    add("workbench.action.moveEditorToPreviousGroup", "Move Tab to Previous Pane", [this] { moveTab(-1); });
    add("workbench.action.focusLeftGroup", "Focus Pane to the Left", [this] { focusSide(Side::Left); });
    add("workbench.action.focusRightGroup", "Focus Pane to the Right", [this] { focusSide(Side::Right); });
    add("workbench.action.focusAboveGroup", "Focus Pane Above", [this] { focusSide(Side::Up); });
    add("workbench.action.focusBelowGroup", "Focus Pane Below", [this] { focusSide(Side::Down); });
    add("explorer.openToSide", "Open File to the Side", [this] { openBeside(fileTarget()); });
    auto group = [this](int i) { if (i >= 0 && i < (int)panes_.size()) { activePane_ = i; focus_ = Focus::Editor; closeSuggest(); find_.rev = -1; updateTitle(); } else if (i == (int)panes_.size()) split(); };
    for (int i = 1; i <= 8; i++) add("workbench.action.focusGroup" + std::to_string(i), "", [group, i] { group(i - 1); });
    add("workbench.action.focusNextGroup", "Focus Next Pane", [this, group] { if (activePane_ + 1 < (int)panes_.size()) group(activePane_ + 1); });
    add("workbench.action.focusPreviousGroup", "Focus Previous Pane", [this, group] { group(activePane_ - 1); });
    add("workbench.action.navigateBack", "Go Back", [this] { navigate(-1); });
    add("workbench.action.navigateForward", "Go Forward", [this] { navigate(1); });

    // Panels
    add("workbench.action.toggleSidebarVisibility", "Toggle File Tree", [this] {
        if (root_.empty() && !scm_.on) return run(words::kOpenFolder);
        tree_.open = !tree_.open;
        if (tree_.open) refreshTree(); else if (focus_ == Focus::Tree || focus_ == Focus::Scm || focus_ == Focus::ScmText) focus_ = Focus::Editor;
    });
    add("workbench.view.explorer", "Focus File Tree", [this] {
        if (root_.empty()) return run(words::kOpenFolder);
        if (focus_ == Focus::Tree) { focus_ = Focus::Editor; return; }
        tree_.open = true;
        scm_.on = false;
        // Unfold down to the active file.
        if (auto* e = editor(); e && startsWith(e->doc->path, root_ + "/")) for (std::string d = dirName(e->doc->path); d.size() > root_.size(); d = dirName(d)) tree_.expanded.insert(d);
        refreshTree();
        if (auto* e = editor()) for (size_t i = 0; i < tree_.rows.size(); i++) if (tree_.rows[i].path == e->doc->path) { tree_.sel = (int)i; tree_.picked.clear(); }
        focus_ = Focus::Tree;
        follow_ = true;
    });
    add("workbench.action.findInFiles", "Search in Files", [this] {
        if (root_.empty()) return toast("Open a folder to search in files");
        if (auto* e = editor(); e && focus_ == Focus::Editor && e->main().hasSelection() && e->main().lo().line == e->main().hi().line) { search_.query = makeField(e->doc->slice(e->main().range())); startSearch(); }
        search_.query->selectAll();
        search_.open = true;
        focus_ = Focus::Search;
        reindex();
    });
    add("workbench.actions.view.problems", "Show Problems", [this] {
        if (problems_.open && focus_ == Focus::Problems) { problems_.open = false; focus_ = Focus::Editor; return; }
        problems_.open = true; term_.open = false; focus_ = Focus::Problems;
    });
    add("workbench.action.terminal.toggleTerminal", "Toggle Terminal", [this] { toggleTerminal(); });
    add("workbench.action.terminal.new", "New Terminal", [this] { problems_.open = false; newTerminal(); });
    add("workbench.action.createTerminalEditor", "New Terminal in This Pane", [this] { paneTerminal(Side::Center); });
    add("workbench.action.createTerminalEditorSide", "New Terminal to the Side", [this] { paneTerminal(Side::Right); });
    add("workbench.action.terminal.moveToEditor", "Move Terminal into This Pane", [this] {
        if (!docked()) return paneTerminal(Side::Center);
        if (auto* v = term(); !v || v->dock == Dock::Pane) for (int i = 0; i < (int)term_.tabs.size(); i++) if (term_.tabs[i].dock != Dock::Pane) term_.active = i;
        toPane(term_.active, activePane_, pane().active + 1);
    });
    for (auto& [id, title, to] : {std::tuple<const char*, const char*, Dock>{"workbench.action.positionPanelBottom", "Move Terminal to the Bottom", Dock::Bottom}, {"workbench.action.positionPanelLeft", "Move Terminal to the Left", Dock::Left}, {"workbench.action.positionPanelRight", "Move Terminal to the Right", Dock::Right}})
        add(id, title, [this, to = to] { if (term() || newTerminal()) moveTerminal(term_.active, to, true); });
    add("workbench.action.terminal.kill", "Close Terminal", [this] { if (term()) closeTerminal(term_.active); });
    auto nextTerminal = [this, cycle](int d) {
        auto* v = term();
        if (!v) return;
        if (v->dock == Dock::Pane) return cycle(d);  // its neighbours are the tabs beside it
        int n = (int)term_.tabs.size();
        do term_.active = (term_.active + d + n) % n; while (term_.tabs[term_.active].dock == Dock::Pane);
    };
    add("workbench.action.terminal.focusNext", "", [nextTerminal] { nextTerminal(1); });
    add("workbench.action.terminal.focusPrevious", "", [nextTerminal] { nextTerminal(-1); });
    add("workbench.action.terminal.clear", "Clear Terminal", [this] { if (auto* t = term()) { t->t->screen.clearAll(); t->scroll = 0; t->sel.reset(); } });
    add("workbench.action.terminal.copySelection", "", [this] {
        if (!term() || !term()->sel) return;
        auto& v = *term();
        auto [a, b] = *v.sel;
        if (b < a) std::swap(a, b);
        std::string out;
        for (int l = a.line; l <= b.line && l < v.t->screen.lineTotal(); l++) {
            auto& r = v.t->screen.lineAt(l);
            std::string s;
            for (int x = l == a.line ? a.col : 0; x < (l == b.line ? std::min(b.col, (int)r.size()) : (int)r.size()); x++) if (r[x].width) s += r[x].ch.empty() ? " " : r[x].ch;
            while (!s.empty() && s.back() == ' ') s.pop_back();
            out += (l == a.line ? "" : "\n") + s;
        }
        if (!out.empty()) platform_.setClipboard(out);
        if (sys::kWindows) v.sel.reset();  // so that Ctrl+C interrupts again
    });
    add("workbench.action.terminal.paste", "", [this] {
        if (!term()) return;
        auto& v = *term();
        std::string t = platform_.clipboard();
        // Remove escape bytes, so pasted text cannot fake the end of a bracketed paste.
        std::erase(t, '\x1b');
        std::replace(t.begin(), t.end(), '\n', '\r');
        if (v.t->screen.bracketedPaste) t = "\x1b[200~" + t + "\x1b[201~";
        v.scroll = 0;
        v.t->write(t);
    });
    add("closeOverlay", "", [this] {
        if (pal_.open) closePalette(true);
        else if (focus_ == Focus::Tree && (!tree_.picked.empty() || fileClip_.cut)) { tree_.picked.clear(); if (fileClip_.cut) fileClip_ = {}; }
        else if (hover_.open) hover_.open = false;
        else if (focus_ == Focus::Search || (search_.open && focus_ == Focus::Editor)) { search_.open = false; focus_ = Focus::Editor; }
        else if (find_.open && (focus_ == Focus::Find || focus_ == Focus::Replace || focus_ == Focus::Editor)) { find_.open = false; focus_ = Focus::Editor; }
        else if (problems_.open) { problems_.open = false; focus_ = Focus::Editor; }
        else focus_ = Focus::Editor;
    });

    // Find
    add("actions.find", "Find", [this] { openFind(false); });
    add("editor.action.startFindReplaceAction", "Replace", [this] { find_.replace = true; openFind(true); });
    add("editor.action.findWithSelection", "", [this] { if (auto* e = editor()) { Range r = e->main().hasSelection() ? e->main().range() : e->wordAt(e->main().head); find_.query = makeField(e->doc->slice(r)); find_.rev = -1; updateFind(false); } });
    auto step = [this](bool fwd) {
        auto* e = editor();
        if (!e || find_.query->doc->text().empty()) return;
        if (e->find(Finder(find_.query->doc->text(), find_.opt), fwd)) revealCaret(*e, true);
    };
    add("editor.action.nextMatchFindAction", "Find Next", [step] { step(true); });
    add("editor.action.previousMatchFindAction", "Find Previous", [step] { step(false); });
    add("editor.action.replaceOne", "", [this] { if (auto* e = editor(); e && !e->doc->view) { e->replaceOne(Finder(find_.query->doc->text(), find_.opt), find_.with->doc->text(), find_.opt.regex); revealCaret(*e, true); updateFind(false); } });
    add("editor.action.replaceAll", "", [this] { if (auto* e = editor(); e && !e->doc->view) { int n = e->replaceAll(Finder(find_.query->doc->text(), find_.opt), find_.with->doc->text(), find_.opt.regex); toast(n == 1 ? "Replaced 1 match" : "Replaced " + std::to_string(n) + " matches"); updateFind(false); } });
    add("editor.action.selectAllMatches", "", [this] { if (auto* e = editor(); e && !find_.hits.empty()) { std::vector<Cursor> c; for (auto& h : find_.hits) c.push_back({h.start, h.end, -1}); e->singleCursor(); e->cursors = c; e->primary = 0; focus_ = Focus::Editor; } });
    auto flag = [this](bool FindOptions::*f) { if (focus_ == Focus::Search) { search_.opt.*f = !(search_.opt.*f); startSearch(); } else { find_.opt.*f = !(find_.opt.*f); updateFind(false); } };
    add("toggleFindCaseSensitive", "", [flag] { flag(&FindOptions::matchCase); });
    add("toggleFindWholeWord", "", [flag] { flag(&FindOptions::wholeWord); });
    add("toggleFindRegex", "", [flag] { flag(&FindOptions::regex); });

    // Language features
    add("editor.action.triggerSuggest", "Trigger Suggest", [this] { suggest(true); });
    add("acceptSelectedSuggestion", "", [this] { acceptSuggestion(); });
    auto pick = [this](int d) { int n = (int)sug_.shown.size(); if (n) { sug_.sel = std::abs(d) == 1 ? (sug_.sel + d + n) % n : std::clamp(sug_.sel + d, 0, n - 1); follow_ = true; } };
    add("selectNextSuggestion", "", [pick] { pick(1); }); add("selectPrevSuggestion", "", [pick] { pick(-1); });
    add("selectNextPageSuggestion", "", [pick] { pick(8); }); add("selectPrevPageSuggestion", "", [pick] { pick(-8); });
    add("hideSuggestWidget", "", [this] { closeSuggest(); });
    add("editor.action.revealDefinition", "Go to Definition", [this] { if (auto* e = editor()) definition(e->main().head); });
    add("editor.action.goToReferences", "Find All References", [this] { references(); });
    add("editor.action.showHover", "Show Hover", [this] { if (auto* e = editor()) requestHover(e->main().head, true); });
    add("editor.action.rename", "Rename Symbol", [this] { rename(); });
    add("editor.action.formatDocument", "Format Document", [this] { if (auto* e = editor()) format(*e, nullptr); });
    add("editor.action.marker.nextInFiles", "Next Problem", [this] { nextProblem(1); });
    add("editor.action.marker.prevInFiles", "Previous Problem", [this] { nextProblem(-1); });
    registerGit();
    registerPictures();
    registerNotebooks();
}

std::string App::debugState() const {
    Json j = Json::object();
    static const char* names[] = {"editor", "terminal", "palette", "find", "replace", "search", "tree", "problems", "scm", "scmtext"};
    j.set("focus", names[(int)focus_]);
    {
        auto list = [](const std::vector<GitFile>& v) { std::string s; for (auto& g : v) s += (s.empty() ? "" : ", ") + std::string(1, g.state) + " " + g.path; return s; };
        j.set("staged", list(scm_.now.staged)); j.set("open", list(scm_.now.open)); j.set("message", scm_.message->doc->text());
        j.set("sync", std::to_string(scm_.now.ahead) + "/" + std::to_string(scm_.now.behind) + " " + scm_.now.upstream); j.set("sidebar", !tree_.open ? "" : scm_.on ? "changes" : "files");
        j.set("top", editor() ? 1 + (int)std::lround(editor()->targetY / std::max(1.f, lineH_)) : 0); j.set("treeTop", std::to_string((int)tree_.scroll));
        auto rel = [&](const std::string& p) { return startsWith(p, root_ + "/") ? p.substr(root_.size() + 1) : p; };
        j.set("treeSel", tree_.sel < (int)tree_.rows.size() ? rel(tree_.rows[tree_.sel].path) : ""); j.set("dropInto", dnd_.on ? rel(dnd_.into) : "");
        std::string picks;
        for (auto& p : tree_.picked) picks += (picks.empty() ? "" : ", ") + rel(p);
        j.set("treePicks", picks); j.set("scmSel", scm_.sel);
    }
    j.set("panes", (int)panes_.size());
    j.set("opened", opened_);
    { std::vector<std::string> n; for (auto& p : panes_) { std::string t; for (int i = 0; i < (int)p.tabs.size(); i++) t += (i ? "," : "") + std::string(i == p.active ? "*" : "") + (p.tabs[i]->term ? "terminal" : p.tabs[i]->doc->name()); n.push_back(t); } j.set("grid", grid_.describe(n)); }
    if (auto* e = editor()) {
        j.set("file", e->doc->name()); j.set("textLeft", (int)std::round(panes_[activePane_].textX)); j.set("text", e->doc->text()); j.set("dirty", e->doc->dirty());
        j.set("line", e->main().head.line + 1); j.set("col", e->main().head.col + 1); j.set("cursors", (int)e->cursors.size());
        Json d = Json::array();
        for (auto* g : e->doc->allDiagnostics()) d.a.push_back(std::to_string(g->range.start.line + 1) + " " + g->source + ": " + g->message);
        j.set("problems", d);
        std::string m;
        for (char c : e->doc->gitMarks) m += "-AMD"[(int)c];
        j.set("git", m);
        j.set("note", blameNote(*e->doc, e->main().head.line));
        std::string v;
        if (e->doc->view) for (auto& r : e->doc->view->rows) v += r.kind;
        j.set("view", v);
        if (e->pic.on) { auto i = pictures_.find(e->doc.get()); j.set("picture", i == pictures_.end() ? "" : !i->second.image ? "none: " + i->second.error : pictureNote(*e->doc) + (i->second.opaque ? "" : i->second.pale ? ", pale" : ", clear") + (i->second.error.empty() ? "" : ": " + i->second.error)); j.set("pictureZoom", (int)std::lround(e->pic.shown * 100)); }
        std::string g;
        if (hover_.open && hover_.git.on) { g = hover_.git.local ? "not committed" : hover_.git.commit.author + ": " + hover_.git.commit.body; for (auto& l : hover_.git.old) g += "|" + l; }
        j.set("card", g);
        if (e->doc->notebook) {
            j.set("cells", notebookState(*e));
            j.set("cell", cellIndex(*e) + 1);
            j.set("mode", e->note.command ? "cells" : "text");
            j.set("kernel", kernelState(*e->doc));
        }
    }
    Json s = Json::array(), p = Json::array();
    if (sug_.open) for (int i : sug_.shown) if (s.a.size() < 12) s.a.push_back(sug_.all[i].label);
    if (pal_.open) for (auto& x : pal_.shown) if (p.a.size() < 30) p.a.push_back(x.label);
    j.set("selected", partText());
    { int shown = 0, failed = 0, busy = 0; for (auto& [k, f] : formulas_) (!f.done ? busy : f.at.page && f.at.error.empty() ? shown : failed)++; j.set("formulas", std::to_string(shown) + " shown, " + std::to_string(failed) + " failed, " + std::to_string(busy) + " busy"); }
    j.set("suggest", s); j.set("palette", p); j.set("prompt", pal_.open ? pal_.title : ""); j.set("tabs", (int)panes_[activePane_].tabs.size());
    j.set("hits", (int)search_.hits.size()); j.set("find", (int)find_.hits.size()); j.set("hover", hover_.open ? hover_.text : "");
    { std::string v; if (auto i = previews_.find(hover_.preview); hover_.open && i != previews_.end()) v = i->second.busy ? "busy" : (i->second.image ? "shown " + std::to_string((int)i->second.w) + "x" + std::to_string((int)i->second.h) : "none") + (i->second.error.empty() ? "" : ": " + i->second.error); j.set("preview", v); } j.set("toast", toast_.until ? toast_.text : ""); j.set("branch", branch_); if (editor()) if (auto it = infos_.find(editor()->doc.get()); it != infos_.end()) j.set("python", it->second.python); if (tree_.open) { Json r = Json::array({}); for (auto& x : tree_.rows) r.a.push_back(x.path.substr(root_.size() + 1)); j.set("tree", r); } j.set("clip", platform_.clipboard()); j.set("fontSize", config_.settings.fontSize); j.set("theme", (isDark() ? config_.dark : config_.light).name);
    if (!term_.tabs.empty()) {
        auto& sc = term_.tabs[term_.active].t->screen;
        std::string t;
        for (auto& r : sc.grid) { std::string l; for (auto& c : r) l += c.ch.empty() ? " " : c.ch; while (!l.empty() && l.back() == ' ') l.pop_back(); if (!l.empty()) t += l + "\n"; }
        j.set("terminal", t);
        std::string where;
        for (Dock d : {Dock::Bottom, Dock::Left, Dock::Right}) {
            int n = 0;
            for (auto& v : term_.tabs) n += v.dock == d;
            if (n) where += (where.empty() ? "" : ", ") + std::to_string(n) + (d == Dock::Bottom ? " bottom " : d == Dock::Left ? " left " : " right ") + std::to_string((int)panelSize(d));
        }
        int n = 0, hidden = 0, a, b;
        for (auto& v : term_.tabs) if (v.dock == Dock::Pane) (findTab(v.t.get(), a, b) ? n : hidden)++;
        if (n) where += (where.empty() ? "" : ", ") + std::to_string(n) + " in panes";
        if (hidden) where += (where.empty() ? "" : ", ") + std::to_string(hidden) + " put away";
        j.set("terminals", where);
    }
    return j.dump(1);
}
