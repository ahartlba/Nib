// What plugins show: a panel in the sidebar, cards over the text, read-only pages, signs in the tree. They describe it
// as data, and all of the drawing and the keys are here.
#include <algorithm>
#include <cmath>
#include "app.h"
#include "text.h"
#include "words.h"

static const float kTitle = 40, kGap = 12, kRow = 26;

// ---------------------------------------------------------------- what they hand over

App::Panel* App::side() { for (auto& s : sides_) if (s->on && s->plugin == sideOn_) return s.get(); return nullptr; }
const App::Panel* App::side() const { return const_cast<App*>(this)->side(); }

void App::connectSides(PluginHost::Window& w) {
    w.panel = [this](const std::string& plugin, const std::string& title, std::vector<PluginPart> parts) {
        for (auto& s : sides_) {
            if (s->plugin != plugin) continue;
            const int was = s->sel < (int)s->rows.size() ? s->rows[s->sel].id : 0;
            s->shown = title;
            s->top.clear();
            s->rows.clear();
            s->signs.clear();
            s->field = 0;
            for (auto& p : parts) {
                bool list = p.kind == NIB_PART_HEADING || p.kind == NIB_PART_ITEM;
                if (p.kind == NIB_PART_FIELD) { if (s->field) continue; s->field = p.id; }
                if (p.kind == NIB_PART_SIGN) s->signs.push_back(std::move(p));
                else (list || !s->rows.empty() ? s->rows : s->top).push_back(std::move(p));
            }
            for (int i = 0; i < (int)s->rows.size(); i++) if (was && s->rows[i].id == was) s->sel = i;
            s->sel = std::clamp(s->sel, 0, std::max(0, (int)s->rows.size() - 1));
        }
        touch();
    };
    w.field = [this](const std::string& plugin, const std::string& text) { for (auto& s : sides_) if (s->plugin == plugin) { s->text->selectAll(); s->text->insertRaw(text); } touch(); };
    w.status = [this](const std::string& plugin, const std::string& text) { if (text.empty()) statuses_.erase(plugin); else statuses_[plugin] = text; touch(); };
    w.files = [this](const std::string& plugin, std::vector<PluginFile> files) { fileMarks_[plugin] = std::move(files); markFiles(); };
    w.context = [this](const std::string& name, bool on) { if (on) pluginContexts_.insert(name); else pluginContexts_.erase(name); };
    w.gone = [this](const std::string& plugin) {
        for (auto& s : sides_) if (s->plugin == plugin) { s->top.clear(); s->rows.clear(); s->signs.clear(); s->field = 0; s->shown.clear(); }
        statuses_.erase(plugin);
        fileMarks_.erase(plugin);
        std::erase_if(pluginContexts_, [&](auto& c) { return startsWith(c, plugin + "."); });
        hover_.cards.erase(plugin);
        if (caretOf_ == plugin) { caretOf_.clear(); pluginCaret_ = 0; }
        markFiles();
    };
    w.card = [this](const std::string& plugin, int ticket, std::vector<PluginPart> parts) {
        // One that was closed stays closed, even if there is more to say.
        if (ticket != hover_.seq || !editor() || (hover_.cards.count(plugin) && !hover_.open)) return;
        hover_.cards[plugin] = std::move(parts);
        hover_.open = true;
        touch();
    };
    w.page = [this](std::shared_ptr<Page> p, const std::string& title, const std::string& text, int at) { showPage(std::move(p), title, text, at); };
    connectGraphs(w);
    w.caret = [this](const std::string& plugin, int style) { caretOf_ = plugin; pluginCaret_ = style; touch(); };
    w.keyAgain = [this] { if (auto* h = keyReader()) if (auto* x = editor()) h->key("", false, *x->doc, x->main().anchor, x->main().head); };
    w.keyDone = [this] { nextKeys(); };
    w.trash = [this](const std::string& p) {
        if (platform_.trash(p)) closeTabsOf(p); else toast("Cannot move " + nameOf(p) + " to the " + words::kTrash, true);
        if (tree_.open) refreshTree();
    };
    w.reload = [this](Document* d) {
        std::string err;
        if (!d) { lastFileCheck_ = 0; if (tree_.open) refreshTree(); }
        else if (!d->path.empty() && !d->reload(err)) toast("Cannot reload " + d->name() + ": " + err, true);
        touch();
    };
    w.set = [this](const std::string& key, const Json& value) {
        std::string err;
        if (!config_.setValue(key, value, err)) toast("settings.json, " + err, true);
        reloadConfig();
    };
    w.copy = [this](const std::string& t) { platform_.setClipboard(t); };
    w.menu = [this](const std::vector<PluginItem>& items, std::function<void(int)> chosen) {
        std::vector<std::string> names;
        for (auto& i : items) names.push_back(i.label);
        auto life = alive();
        int n = platform_.menu(names);
        if (!life.expired() && n >= 0) chosen(n);
    };
    w.ask = [this](const std::string& question, const std::string& detail, const std::vector<std::string>& buttons, std::function<void(int)> chosen) {
        auto life = alive();
        asked_ = question + " " + detail;
        int n = platform_.confirm(question, detail, buttons);
        if (!life.expired()) chosen(n);
    };
    w.prompt = [this](const std::string& title, const std::string& text, std::function<void(std::string)> f) { prompt(title, text, f); };
}
// The sidebar of a plugin and the command that shows it
void App::addSide(const PluginInfo& info) {
    if (info.panel.title.empty()) return;
    auto s = std::make_unique<Panel>();
    s->plugin = info.name; s->title = info.panel.title; s->icon = info.panel.icon; s->command = info.panel.command;
    s->text = makeField();
    s->guest = !info.code.empty();
    auto show = [this, name = info.name](bool toggle) {
        auto s = std::find_if(sides_.begin(), sides_.end(), [&](auto& x) { return x->plugin == name; });
        if (s == sides_.end()) return;
        if (!(*s)->on) return toast((*s)->title + " is turned off. Turn it on with \u201cPlugins: Turn On or Off\u201d");
        if (toggle && tree_.open && sideOn_ == name && (focus_ == Focus::Side || focus_ == Focus::SideText)) { focus_ = Focus::Editor; return; }
        tree_.open = true;
        tree_.automatic = false;
        sideOn_ = name;
        focus_ = (*s)->field || (*s)->rows.empty() ? Focus::SideText : Focus::Side;
        tellSide(**s, 0, NIB_DO_SHOWN);
    };
    const bool named = info.panel.title.find(info.title) != std::string::npos;
    add(info.panel.command, named ? "Show " + info.panel.title : info.title + ": " + info.panel.title, [show] { show(true); });
    add(info.panel.command + ".show", "", [show] { show(false); });
    sides_.push_back(std::move(s));
}
void App::tellSide(Panel& s, int id, int what) {
    s.told = s.text->doc->text();
    eachHost([&](auto& h) { h.tell(s.plugin, NIB_PANEL, id, what, s.told); });
}
void App::tellFront() {
    auto* e = editor();
    eachHost([&](auto& h) {
        h.active(active_, tree_.open);
        h.front(e ? e->doc.get() : nullptr, e ? Range{e->main().lo(), e->main().hi()} : Range{});
    });
    for (auto& s : sides_) if (s->field && s->on && s->told != s->text->doc->text()) tellSide(*s, s->field, NIB_DO_TYPED);
}
// Colours by path. Folders get the colour of what is in them, if it is all the same.
void App::markFiles() {
    fileMark_.clear();
    for (auto& [plugin, files] : fileMarks_) for (auto& f : files) {
        fileMark_[f.path] = {f.colour, f.tag};
        for (std::string p = dirName(f.path); p.size() > root_.size() && !sys::isRoot(p); p = dirName(p)) {
            auto [m, fresh] = fileMark_.insert({p, {f.colour, ""}});
            if (!fresh) m->second.first = m->second.first == f.colour ? f.colour : m->second.first == NIB_ERROR || f.colour == NIB_ERROR ? NIB_ERROR : NIB_CHANGED;
        }
    }
    touch();
}
Color App::plugColour(int k) const {
    auto& t = theme();
    const Color all[] = {t.text, t.muted, t.faint, t.accent, t.error, t.warning, t.info, t.added, t.modified, t.deleted};
    return all[std::clamp(k, 0, NIB_COLOURS - 1)];
}

// ---------------------------------------------------------------- pages and cards

std::shared_ptr<Document> App::findView(const std::string& key) const {
    for (auto& d : docs()) if (d->view && d->view->key == key) return d;
    return nullptr;
}
void App::showPage(std::shared_ptr<Page> v, const std::string& title, const std::string& text, int at) {
    auto d = findView(v->key);
    if (v->markdown) {
        if (!d && !(v->show & NIB_SHOW_OPEN)) return;
        const bool fresh = !d;
        if (fresh) d = std::make_shared<Document>();
        auto old = d->view;
        if (!(v->show & NIB_SHOW_KEEP)) { d->view = nullptr; d->setText(text); d->untitled = title; d->view = v; } else if (old) d->view->show = v->show; else d->view = v;
        if (v->show & NIB_SHOW_OPEN && (fresh || !(v->show & NIB_SHOW_BESIDE))) {
            Editor* from = editor();
            if (v->show & NIB_SHOW_BESIDE) {  // in the pane to the right, or in a new one
                int to = -1;
                for (int i = 0; i < (int)panes_.size(); i++) if (!panes_[i].terminal() && std::fabs(panes_[i].box.x - pane().box.right()) < 1 && panes_[i].box.y < pane().box.bottom() && panes_[i].box.bottom() > pane().box.y) { to = i; break; }
                if (to < 0) to = addPane(activePane_, Side::Right);
                if (to >= 0) activePane_ = to;
            }
            show(d);
            if (v->show & NIB_SHOW_BESIDE && from) for (int i = 0; i < (int)panes_.size(); i++) if (panes_[i].current() == from && i != activePane_) { selectTab(i, panes_[i].active); break; }
        }
        for (auto& p : panes_) for (auto& t : p.tabs) if (t->doc == d) {
            t->note.page = t->note.command = true;
            if (v->show & NIB_SHOW_GO) t->note.reveal = 1 + std::max(at, 0);
            t->normalize();
        }
        return touch();
    }
    if (!d && at < 0) return;
    if (!v->rows.empty()) {
        if (!d) d = std::make_shared<Document>();
        d->view = nullptr;
        d->setText(text);
        d->untitled = title;
        v->rows.resize(d->lineCount());
        d->view = v;
        for (auto& p : panes_) for (auto& t : p.tabs) if (t->doc == d) t->normalize();
        touch();
    }
    if (at < 0 || !d) return;
    if (editor()) pushPlace();
    Editor* e = show(d);
    e->setCursor({at, 0});
    revealCaret(*e, true);
    focus_ = Focus::Editor;
    touch();
}
void App::openFromView(int line) {
    auto* e = editor();
    if (e && e->doc->view && e->doc->view->opened) e->doc->view->opened(line);
}
void App::resetHover() {
    hover_.seq++;
    hover_.open = false;
    hover_.diags.clear();
    hover_.text.clear();
    hover_.preview.clear();
    hover_.shot = {};
    hover_.cards.clear();
    hover_.x = -1;
}

// ---------------------------------------------------------------- the panel

bool App::sideKey(const std::string& k) {
    auto* s = side();
    if (!s) return false;
    if (k == words::kCommitKey) { tellSide(*s, 0, NIB_DO_SUBMIT); return true; }
    if (focus_ == Focus::SideText) {
        if (k == "enter") for (auto& p : s->top) if (p.kind == NIB_PART_FIELD && p.flags & NIB_PART_ENTER) { tellSide(*s, s->field, NIB_DO_SUBMIT); return true; }
        if (k != "enter" && k != "tab" && k != "down") return false;
        if (!s->rows.empty()) focus_ = Focus::Side;
        touch();
        return true;
    }
    if (s->field && (k == "tab" || (k == "up" && s->sel == 0))) { focus_ = Focus::SideText; touch(); return true; }
    if (s->sel >= (int)s->rows.size()) return false;
    auto& r = s->rows[s->sel];
    const int first = r.flags & NIB_PART_ADD ? NIB_DO_ADD : r.flags & NIB_PART_REMOVE ? NIB_DO_REMOVE : r.flags & NIB_PART_RUN ? NIB_DO_RUN : NIB_DO_OPEN;
    if (k == "space") { tellSide(*s, r.id, first); return true; }
    if (k == "enter") { tellSide(*s, r.id, NIB_DO_OPEN); return true; }
    if (k == words::kDeleteKey && r.flags & (NIB_PART_UNDO | NIB_PART_REMOVE)) { if (r.flags & NIB_PART_UNDO) tellSide(*s, r.id, NIB_DO_UNDO); return true; }
    return false;
}
void App::sideIcon(Canvas& c, const std::string& icon, Box b, Color col) {
    float x = std::round(b.x + b.w / 2), y = std::round(b.y + b.h / 2);
    if (icon == "files") for (int i = -1; i <= 1; i++) c.line(x - 5, y + i * 4, x + 5 - (i == 1 ? 3 : 0), y + i * 4, col);
    else if (icon == "tests") {  // a check in a ring
        c.frame({x - 5.5f, y - 5.5f, 11, 11}, col, 5.5f);
        c.line(x - 2.5f, y, x - 0.5f, y + 2, col); c.line(x - 0.5f, y + 2, x + 2.5f, y - 2, col);
    } else if (icon == "debug") {
        c.line(x - 3.5f, y - 5, x - 3.5f, y + 5, col); c.line(x - 3.5f, y - 5, x + 4.5f, y, col); c.line(x + 4.5f, y, x - 3.5f, y + 5, col);
    } else if (icon == "graph") {
        c.line(x - 4, y - 5, x - 4, y + 5, col);
        c.line(x - 4, y - 2, x + 1, y + 1, col); c.line(x + 1, y + 1, x + 1, y + 5, col);
        for (auto [dx, dy] : {std::pair<float, float>{-4, -5}, {-4, 4}, {1, 2}}) c.rect({x + dx - 2, y + dy - 2, 4, 4}, col, 2);
        for (int i : {-4, 3}) c.line(x + 4, y + i, x + 6.5f, y + i, col);
    } else if (icon == "branch") {
        c.line(x - 3.5f, y - 3, x - 3.5f, y + 3, col);
        c.line(x + 3.5f, y - 2, x + 3.5f, y - 0.5f, col);
        c.line(x + 3.5f, y - 0.5f, x - 3.5f, y + 2, col);
        for (auto [dx, dy] : {std::pair<float, float>{-3.5f, -5}, {3.5f, -4}, {-3.5f, 5}}) c.rect({x + dx - 2, y + dy - 2, 4, 4}, col, 2);
    } else c.frame({x - 4.5f, y - 4.5f, 9, 9}, col, 2.5f);
}
// The signs that lead to the files and to the panels, from right to left. Returns where they begin.
float App::sideIcons(Canvas& c, float right, float y, bool files) {
    auto& t = theme();
    auto sign = [&](const std::string& icon, const std::string& command, bool marked) {
        Box b{right - 22, y, 22, 22};
        bool over = hot(b, [this, command](const Mouse&) { run(command); });
        if (over) c.rect(b, t.currentLine, 6);
        sideIcon(c, icon, b, over ? t.text : marked ? t.modified : t.muted);
        right -= 26;
    };
    if (files) sign("files", "workbench.view.explorer", false);
    for (size_t i = sides_.size(); i--;) if (auto& s = *sides_[i]; s.on && s.plugin != (files ? sideOn_ : "")) {
        auto m = fileMarks_.find(s.plugin);
        sign(s.icon, s.command, m != fileMarks_.end() && !m->second.empty());
    }
    return right;
}
// The rows of a panel. find: where it is by the time of a click
void App::drawList(Canvas& c, Box area, Panel& s, bool keys, std::function<Panel*()> find, std::function<void(int id, int what)> tell) {
    auto& t = theme();
    const Box b{area.x - 1, area.y, area.w + 2, area.h};
    auto m = c.metrics(fontUi_), sm = c.metrics(fontSmall_);
    auto base = [](Box r, auto& f) { return r.y + (r.h + f.ascent - f.descent) / 2; };
    if (keys && focus_ == Focus::Side && follow_) {
        float at = s.sel * kRow;
        if (at < s.scroll) s.scroll = at; else if (at + kRow + 8 > s.scroll + area.h) s.scroll = at + kRow + 8 - area.h;
    }
    s.scroll = std::clamp(s.scroll, 0.f, std::max(0.f, s.rows.size() * kRow + 8 - area.h));
    if (keys) hot(area, [this](const Mouse&) { focus_ = Focus::Side; }, false);
    c.pushClip(area);
    for (int i = std::max(0, int(s.scroll / kRow)); i < (int)s.rows.size(); i++) {
        float y = area.y + i * kRow - s.scroll;
        if (y > area.bottom()) break;
        auto& r = s.rows[i];
        const bool heading = r.kind == NIB_PART_HEADING, plain = r.kind == NIB_PART_NOTE;
        Box row{b.x + 7, y, b.w - 14, kRow};
        auto clip = [&](Box q) { float a = std::max(q.y, area.y); return Box{q.x, a, q.w, std::max(0.f, std::min(q.bottom(), area.bottom()) - a)}; };
        if (r.kind == NIB_PART_BUTTON) {
            Box q{b.x + 13, y + 1, b.w - 26, kRow - 3};
            const bool off = r.flags & NIB_PART_OFF, strong = r.flags & NIB_PART_STRONG;
            const bool on = !off && hot(clip(q), [tell, id = r.id](const Mouse&) { tell(id, NIB_DO_OPEN); });
            c.rect(q, strong ? t.accent.alpha(on ? 0.28f : 0.18f) : on ? t.selection : t.currentLine, 7);
            std::string l = fit(c, fontSmall_, r.text, q.w - 12);
            c.text(fontSmall_, q.x + (q.w - c.measure(fontSmall_, l)) / 2, base(q, sm), l, strong ? t.accent : off ? t.muted : t.text);
            continue;
        }
        bool over = hot(clip(row), [this, i, r, keys, find, tell](const Mouse& m) {
            auto* s = find();
            if (!s || i >= (int)s->rows.size()) return;
            if (keys) focus_ = Focus::Side;
            s->sel = i;
            if (r.kind != NIB_PART_ITEM) return;
            // Opens on release, because the press may start a drag.
            grab(m, r.text, nullptr, fileExists(r.file) ? r.file : "", [tell, id = r.id] { tell(id, NIB_DO_OPEN); });
        }, !heading && !plain);
        if (r.flags & NIB_PART_MENU) hots_.back().menu = [this, i, id = r.id, keys, find, tell] {
            auto* s = find();
            if (!s || i >= (int)s->rows.size() || s->rows[i].id != id) return;
            s->sel = i;
            if (keys) focus_ = Focus::Side;
            touch();
            tell(id, NIB_DO_MENU);
        };
        bool sel = keys && focus_ == Focus::Side && i == s.sel;
        if (sel) c.rect(row, t.selection, 7); else if (over && !heading && !plain) c.rect(row, t.currentLine, 7);
        float right = row.right() - 8, by = base(row, m);
        Color col = plugColour(r.colour);
        if (!r.tag.empty()) {
            float tw = c.measure(fontSmall_, r.tag);
            c.text(fontSmall_, right - tw, by, r.tag, heading ? t.muted : col);
            right -= std::max(tw, 10.f) + 6;
        }
        if (over || sel) {
            auto icon = [&](int what, auto draw) {
                Box q{right - 20, y + 3, 20, 20};
                bool on = hot(clip(q), [tell, what, id = r.id](const Mouse&) { tell(id, what); });
                if (on) c.rect(q, t.border, 5);
                draw(q.x + 10, q.y + 10, on ? t.text : t.muted);
                right -= 22;
            };
            if (r.flags & NIB_PART_ADD) icon(NIB_DO_ADD, [&](float cx, float cy, Color k) { c.line(cx - 4, cy, cx + 4, cy, k); c.line(cx, cy - 4, cx, cy + 4, k); });
            if (r.flags & NIB_PART_REMOVE) icon(NIB_DO_REMOVE, [&](float cx, float cy, Color k) { c.line(cx - 4, cy, cx + 4, cy, k); });
            if (r.flags & NIB_PART_RUN) icon(NIB_DO_RUN, [&](float cx, float cy, Color k) { c.line(cx - 3, cy - 4, cx - 3, cy + 4, k); c.line(cx - 3, cy - 4, cx + 4, cy, k); c.line(cx + 4, cy, cx - 3, cy + 4, k); });
            if (r.flags & NIB_PART_UNDO) icon(NIB_DO_UNDO, [&](float cx, float cy, Color k) {  // an arrow back
                c.line(cx - 4, cy - 1.5f, cx + 2, cy - 1.5f, k); c.line(cx + 2, cy - 1.5f, cx + 4, cy + 0.5f, k); c.line(cx + 4, cy + 0.5f, cx + 4, cy + 2, k); c.line(cx + 4, cy + 2, cx + 2, cy + 4, k); c.line(cx + 2, cy + 4, cx - 2, cy + 4, k);
                c.line(cx - 4, cy - 1.5f, cx - 1.5f, cy - 4, k); c.line(cx - 4, cy - 1.5f, cx - 1.5f, cy + 1, k);
            });
        }
        const float deep = (r.flags / NIB_PART_INDENT & 15) * 14.f;
        if (heading) { c.text(r.colour == NIB_FAINT ? fontUi_ : fontSmall_, b.x + 16 + deep, by, fit(c, fontSmall_, r.text, right - b.x - 16 - deep), r.colour == NIB_FAINT ? t.faint : t.muted); continue; }
        const int font = r.flags & NIB_PART_CODE ? fontCode_[0] : plain && r.flags & NIB_PART_STRONG ? fontUiBold_ : fontUi_;
        float nx = b.x + 18 + deep, room = right - nx - 4;
        std::string shown = fit(c, font, r.text, room);
        const bool struck = r.flags & NIB_PART_STRUCK;
        float nw = c.text(font, nx, by, shown, struck ? t.muted : plain || r.tag.empty() ? col : t.text);
        if (struck) c.line(nx, y + kRow / 2 + 1, nx + nw, y + kRow / 2 + 1, t.muted, 0.75f);
        if (!r.detail.empty() && room - nw > 40) c.text(fontSmall_, nx + nw + 8, by, fit(c, fontSmall_, r.detail, room - nw - 8), t.faint);
    }
    c.popClip();
}
void App::drawSide(Canvas& c) {
    auto& t = theme();
    auto* now = side();
    if (!now) return;
    auto& s = *now;
    float w = std::min(250.f, width_ * 0.35f);
    Box b{kGap - (1 - tree_.anim) * (w + 30), kTitle, w, height_ - kTitle - kGap};
    // How high the parts at the top are, before the list gets what is left
    float head = 38;
    for (size_t i = 0; i < s.top.size(); i++) {
        auto& p = s.top[i];
        if (i && s.top[i - 1].flags & NIB_PART_JOINED) continue;
        head += p.kind == NIB_PART_FIELD ? 38 : p.kind == NIB_PART_BUTTON ? 34 : 28;
    }
    if (s.top.size() && !s.rows.empty()) head += 4;
    float content = s.rows.size() * kRow + 8, maxS = std::max(0.f, content - (b.h - head - 6));
    card(c, b, 12, [this, maxS](float, float dy) { if (auto* s = side()) s->scroll = std::clamp(s->scroll + dy, 0.f, maxS); });
    auto sm = c.metrics(fontSmall_);
    auto base = [](Box r, auto& f) { return r.y + (r.h + f.ascent - f.descent) / 2; };

    float x = b.x + 16, right = sideIcons(c, b.right() - 12, b.y + 9, true);
    for (auto& p : s.signs) {
        Box q{right - 22, b.y + 9, 22, 22};
        bool over = hot(q, [this, id = p.id](const Mouse&) { if (auto* s = side()) tellSide(*s, id, NIB_DO_OPEN); });
        if (over) c.rect(q, t.currentLine, 6);
        sideIcon(c, p.text, q, over ? t.text : t.muted);
        right -= 26;
    }
    sideIcon(c, s.icon, {x - 2, b.y + 9, 14, 22}, t.muted);
    x += 20;
    std::string title = fit(c, fontUiBold_, s.shown.empty() ? s.title : s.shown, right - 4 - x);
    bool named = hot({x - 4, b.y + 8, c.measure(fontUiBold_, title) + 8, 24}, [this](const Mouse&) { if (auto* s = side()) tellSide(*s, 0, NIB_DO_OPEN); });
    c.text(fontUiBold_, x, b.y + 24, title, named ? t.accent : t.text);

    auto button = [&](Box r, const PluginPart& p) {
        const bool off = p.flags & NIB_PART_OFF, strong = !off && p.flags & NIB_PART_STRONG && (!(p.flags & NIB_PART_WANTS_TEXT) || !trim(s.text->doc->text()).empty());
        bool over = !off && hot(r, [this, id = p.id](const Mouse&) { if (auto* s = side()) tellSide(*s, id, NIB_DO_OPEN); });
        c.rect(r, strong ? t.accent.alpha(over ? 0.28f : 0.18f) : over ? t.selection : t.currentLine, 8);
        std::string l = fit(c, fontSmall_, p.text, r.w - 12);
        c.text(fontSmall_, r.x + (r.w - c.measure(fontSmall_, l)) / 2, base(r, sm), l, strong ? t.accent : off ? t.muted : t.text);
    };
    float y = b.y + 38;
    const float left = b.x + 12, wide = w - 24;
    for (size_t i = 0; i < s.top.size(); i++) {
        auto& p = s.top[i];
        if (p.kind == NIB_PART_FIELD) {
            Box f{left, y, wide, 32};
            c.rect(f, t.background, 8);
            c.frame(f, focus_ == Focus::SideText ? t.accent.alpha(0.7f) : t.border, 8);
            drawField(c, *s.text, {f.x + 10, f.y + 4, f.w - 20, f.h - 8}, p.detail, focus_ == Focus::SideText, Focus::SideText);
            y += 38;
        } else if (p.kind == NIB_PART_BUTTON) {
            size_t n = 1;
            while (i + n < s.top.size() && s.top[i + n - 1].flags & NIB_PART_JOINED && s.top[i + n].kind == NIB_PART_BUTTON) n++;
            float each = (wide - 6 * (n - 1)) / n;
            for (size_t k = 0; k < n; k++) button({left + k * (each + 6), y, each, 28}, s.top[i + k]);
            i += n - 1;
            y += 34;
        } else {
            c.text(fontUi_, b.x + 16, y + 20, fit(c, fontUi_, p.text, w - 32), plugColour(p.colour));
            y += 28;
        }
    }

    Box area{b.x + 1, b.y + head, b.w - 2, std::max(0.f, b.h - head - 6)};
    drawList(c, area, s, true, [this] { return side(); }, [this](int id, int what) { if (auto* s = side()) tellSide(*s, id, what); });
    layer_--;
}
