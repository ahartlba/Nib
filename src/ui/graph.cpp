// Pages with points on lanes, such as the commits of a repository, and the two sides of a merge above a file. Plugins
// say what is there, see nib_graph and nib_sides. The drawing and the mouse are here.
#include <algorithm>
#include <cmath>
#include "app.h"
#include "text.h"

static const float kTitle = 40, kGap = 12, kRow = 26, kBar = 34, kHead = 30, kLane = 14;

// ---------------------------------------------------------------- what plugins hand over

void App::connectGraphs(PluginHost::Window& w) {
    w.graph = [this](std::shared_ptr<Page> v, const std::string& title, const std::string& text, bool open, int go) {
        auto d = findView(v->key);
        if (!d && !open) return;
        auto& g = *v->graph;
        std::map<Editor*, std::string> chosen;
        const bool fresh = !d;
        if (fresh) d = std::make_shared<Document>();
        else if (d->view && d->view->graph) {
            auto& old = *d->view->graph;
            g.bar = std::move(old.bar); g.about = std::move(old.about); g.aboutRev = old.aboutRev; g.told = old.told;
            for (auto& p : panes_) for (auto& t : p.tabs) if (t->doc == d && t->main().head.line < (int)old.points.size()) chosen[t.get()] = old.points[t->main().head.line].id;
        }
        d->view = nullptr;
        d->setText(text);
        d->untitled = title;
        d->view = v;
        if (open) {
            if (editor() && editor()->doc != d) pushPlace();
            show(d);
            focus_ = Focus::Editor;
        }
        std::map<std::string, int> rows;
        for (int i = 0; i < (int)g.points.size(); i++) rows[g.points[i].id] = i;
        for (auto& p : panes_) for (auto& t : p.tabs) if (t->doc == d) {
            auto was = chosen.find(t.get());
            auto it = was == chosen.end() ? rows.end() : rows.find(was->second);
            if (go >= 0) { t->setCursor({go, 0}); revealCaret(*t, true); }
            else t->setCursor({it != rows.end() ? it->second : 0, 0});
            t->normalize();
        }
        touch();
    };
    w.about = [this](const std::string& plugin, int where, std::vector<PluginPart> parts) {
        auto d = findView(plugin + ":graph");
        if (!d || !d->view->graph) return;
        auto& g = *d->view->graph;
        if (where) { g.about = std::move(parts); g.aboutRev++; } else g.bar = std::move(parts);
        touch();
    };
    w.sides = [this](Document& d, std::shared_ptr<Sides> v) {
        touch();
        if (!v) { d.sides = nullptr; return; }
        if (v->rows.empty()) {  // the same text
            if (!d.sides || d.sides->blocks.size() != v->blocks.size()) return;
            for (size_t i = 0; i < v->blocks.size(); i++) { v->blocks[i].row = d.sides->blocks[i].row; v->blocks[i].count = d.sides->blocks[i].count; }
            d.sides->blocks = std::move(v->blocks);
            v = d.sides;
        } else {
            v->colour(*d.lang);
            if (d.sides) { v->scroll = d.sides->scroll; v->target = d.sides->target; v->at = d.sides->at; }
            d.sides = v;
        }
        for (size_t i = 0; i < v->blocks.size(); i++) if (v->blocks[i].flags & NIB_BLOCK_GO) goToBlock(d, (int)i);
    };
}
void App::goToBlock(Document& d, int i) {
    auto& v = *d.sides;
    v.at = i;
    v.target = std::max(0.0, (v.blocks[i].row - 2) * (double)lineH_);
    for (auto& p : panes_) for (auto& t : p.tabs) if (t->doc.get() == &d) { t->setCursor(d.clamp({v.blocks[i].line, 0})); revealCaret(*t, true); }
}
// Leaves room for what stands around the rows of a graph, or above the file that a merge results in.
void App::placeExtra(Pane& p) {
    p.extra = {};
    auto* e = p.current();
    if (!e) return;
    if (e->doc->view && e->doc->view->graph) {
        auto& g = *e->doc->view->graph;
        p.code.y += kBar; p.code.h = std::max(0.f, p.code.h - kBar);
        if (g.about.empty()) return;
        if (p.code.w >= 720) {
            float w = std::clamp(p.code.w * 0.3f, 240.f, 380.f);
            p.extra = {p.code.right() - w - kGap, p.code.y, w, std::max(0.f, p.code.h - kGap)};
            p.code.w -= w + 2 * kGap;
        } else if (p.code.h > 300) {
            float h = std::clamp(p.code.h * 0.4f, 130.f, 280.f);
            p.extra = {p.code.x + kGap, p.code.bottom() - h - kGap, p.code.w - 2 * kGap, h};
            p.code.h -= h + 2 * kGap;
        }
    } else if (e->doc->sides && !e->drawn()) {
        float h = std::max(0.f, std::min(std::max(p.code.h * 0.55f, 150.f), p.code.h - 90));
        p.extra = {p.code.x, p.code.y, p.code.w, h};
        p.code.y += h; p.code.h -= h;
    }
}
std::vector<std::string> App::breakLines(Canvas& c, int font, const std::string& text, float w) {
    std::vector<std::string> out;
    for (auto& para : ::split(text, '\n')) {
        std::string rest = para;
        do {
            size_t n = rest.size();
            if (c.measure(font, rest) > w) {
                size_t good = 0;
                for (size_t i = 0; i < rest.size(); i = nextGrapheme(rest, i)) {
                    if (i && c.measure(font, rest.substr(0, i)) > w) break;
                    if (rest[i] == ' ') good = i;
                    n = i;
                }
                if (good) n = good;
                n = std::max(n, nextGrapheme(rest, 0));
            }
            out.push_back(rest.substr(0, n));
            rest = n < rest.size() ? rest.substr(rest[n] == ' ' ? n + 1 : n) : "";
        } while (!rest.empty() && out.size() < 400);
    }
    return out;
}

// ---------------------------------------------------------------- the graph

// Eight colours of the theme that can be told apart
std::vector<Color> App::laneColours() const {
    auto& t = theme();
    std::vector<Color> all = {t.accent, t.info, t.added}, more = {t.warning, t.deleted, t.modified, t.error};
    for (Tok k : {Tok::Keyword, Tok::Type, Tok::Number, Tok::Constant, Tok::String, Tok::Function, Tok::Preproc, Tok::Key}) more.push_back(t.syntax[(size_t)k]);
    for (int i : {5, 6, 4, 3, 2, 1}) more.push_back(t.ansi[i]);
    for (float far : {0.35f, 0.2f, 0.f}) for (auto& c : more) {
        if (all.size() >= 8) return all;
        if (std::all_of(all.begin(), all.end(), [&](auto& o) { return std::hypot(c.r - o.r, c.g - o.g, c.b - o.b) > far; })) all.push_back(c);
    }
    return all;
}
void App::drawGraph(Canvas& c, int pi) {
    auto& p = panes_[pi];
    auto& t = theme();
    auto& e = *p.current();
    auto page = e.doc->view;
    auto& g = *page->graph;
    const std::weak_ptr<Graph> weak = page->graph;
    const int n = (int)g.points.size();
    auto tell = [weak](int what, int a, const std::string& said) { if (auto x = weak.lock()) x->tell(what, a, said); };
    auto take = [this, pi] {
        if (pi >= (int)panes_.size() || !panes_[pi].current()) return false;
        if (activePane_ != pi) { activePane_ = pi; find_.rev = -1; updateTitle(); }
        focus_ = Focus::Editor;
        return true;
    };
    auto m = c.metrics(fontUi_), sm = c.metrics(fontSmall_);
    const auto colours = laneColours();
    auto laneColour = [&](int k) { return colours[(unsigned)k % colours.size()]; };

    // The buttons at the top
    float x = p.box.x + 14, by = p.box.y + kTitle + 3;
    for (auto& b : g.bar) {
        const float w = c.measure(fontSmall_, b.text) + 20;
        if (x + w > p.box.right() - 12) break;
        const bool button = b.kind == NIB_PART_BUTTON, off = b.flags & NIB_PART_OFF;
        Box r{x, by, w, 24};
        const bool over = button && !off && hot(r, [take, tell, id = b.id](const Mouse&) { if (take()) tell(NIB_GRAPH_PART, id, ""); });
        if (over) c.rect(r, t.currentLine, 6);
        c.text(fontSmall_, x + 10, by + (24 + sm.ascent - sm.descent) / 2, b.text, off ? t.faint : b.flags & NIB_PART_STRONG ? t.accent : button ? over ? t.text : t.muted : plugColour(b.colour));
        x += w + 2;
    }

    const double most = std::max(0.0, n * (double)lineH_ + 8 - p.code.h);
    glide(e, most);
    const double sy = std::round(e.scrollY * c.scale) / c.scale;
    const int first = std::clamp((int)(sy / lineH_), 0, std::max(0, n - 1)), last = std::min(n - 1, (int)((sy + p.code.h) / lineH_));
    const int now = std::min(e.main().head.line, n - 1);
    if (n && g.points[now].id != g.told) { g.told = g.points[now].id; g.tell(NIB_GRAPH_CHOSEN, 0, g.told); }
    if (g.more && (int)g.asked != n && (last > n - 300 || (find_.open && find_.doc == e.doc.get() && !find_.query->doc->text().empty()))) { g.asked = n; g.tell(NIB_GRAPH_LOAD, 0, ""); }

    auto rowAt = [this, pi, weak](float y) {
        auto x = weak.lock();
        if (!x || pi >= (int)panes_.size() || !panes_[pi].current()) return -1;
        int r = (int)std::floor((y - panes_[pi].code.y + panes_[pi].current()->scrollY) / lineH_);
        return r < (int)x->points.size() ? r : -1;
    };
    auto choose = [this, pi, take](int row) { if (!take() || row < 0) return false; panes_[pi].current()->setCursor({row, 0}); touch(); return true; };
    c.pushClip(p.code);
    const bool over = hot(p.code, [=](const Mouse& k) {
        int r = rowAt(k.y);
        if (!choose(r)) return;
        if (auto x = weak.lock(); x && k.clicks == 2) x->tell(NIB_GRAPH_DO, 0, x->points[r].id);
    }, false);
    hots_.back().menu = [=, this] {
        int r = rowAt(mouse_.y);
        if (!choose(r)) return;
        if (auto x = weak.lock()) x->tell(NIB_GRAPH_MENU, 0, x->points[r].id);
    };
    const int hovered = over && !dnd_.on ? rowAt(mouse_.y) : -1;
    auto rowY = [&](int r) { return p.code.y + (float)(r * (double)lineH_ - sy); };
    const float left = p.box.x + 22, right = p.code.right() - 14, room = std::max(60.f, right - left);
    const float graph = std::min(g.lanes * kLane, std::max(4 * kLane, room * 0.3f)), textX = left + graph + 4;
    for (int r = first; r <= last; r++) {
        Box b{p.box.x + 8, rowY(r), p.code.right() - p.box.x - 14, lineH_};
        if (r == now) c.rect(b, pi == activePane_ && focus_ == Focus::Editor ? t.selection : t.currentLine, 6);
        else if (r == hovered) c.rect(b, t.currentLine, 6);
    }
    if (find_.open && find_.doc == e.doc.get()) {
        auto it = std::lower_bound(find_.hits.begin(), find_.hits.end(), first, [](const Range& r, int l) { return r.end.line < l; });
        for (int at = -1; it != find_.hits.end() && it->start.line <= last; ++it) if (it->start.line != at) { at = it->start.line; c.rect({textX - 4, rowY(at) + 1, right - textX + 8, lineH_ - 2}, t.match, 5); }
    }
    c.pushClip({p.box.x + 8, p.code.y, left + graph - p.box.x - 8, p.code.h});
    auto laneX = [&](int l) { return left + l * kLane; };
    if (n) for (int i = g.lineAt[std::max(0, first - 1)]; i < g.lineAt[last + 1]; i++) {
        auto& l = g.lines[i];
        const float x0 = laneX(l.from), x1 = laneX(l.to), y0 = rowY(l.row) + lineH_ / 2, y1 = y0 + lineH_;
        const Color col = laneColour(l.colour);
        if (l.from == l.to) { c.line(x0, y0, x0, y1, col, 1.6f); continue; }
        // A bend: slow at both ends
        float ax = x0, ay = y0;
        for (int k = 1; k <= 8; k++) {
            const float f = k / 8.f, s = f * f * (3 - 2 * f), bx = x0 + (x1 - x0) * s, by = y0 + (y1 - y0) * f;
            c.line(ax, ay, bx, by, col, 1.6f);
            ax = bx; ay = by;
        }
    }
    for (int r = first; r <= last; r++) {
        auto& q = g.points[r];
        const float cx = laneX(q.lane), cy = rowY(r) + lineH_ / 2, s = q.flags & NIB_POINT_SMALL ? 3 : 4.5f;
        const Color col = laneColour(q.colour);
        if (q.flags & NIB_POINT_HERE) c.rect({cx - s - 3, cy - s - 3, 2 * s + 6, 2 * s + 6}, col.alpha(0.35f), s + 3);
        c.rect({cx - s, cy - s, 2 * s, 2 * s}, q.flags & NIB_POINT_HOLLOW ? t.background : col, s);
        if (q.flags & NIB_POINT_HOLLOW) c.frame({cx - s, cy - s, 2 * s, 2 * s}, col, s, 1.5f);
    }
    c.popClip();

    const float tagW = room > 420 ? 96 : 0, detailW = room > 620 ? 130 : 0;
    for (int r = first; r <= last; r++) {
        auto& q = g.points[r];
        const float y = rowY(r), base = y + (lineH_ + m.ascent - m.descent) / 2, sbase = y + (lineH_ + sm.ascent - sm.descent) / 2;
        float x = textX, end = right - tagW - detailW - (tagW ? 12 : 0);
        if (tagW) { std::string s = fit(c, fontSmall_, q.tag, tagW); c.text(fontSmall_, right - c.measure(fontSmall_, s), sbase, s, t.faint); }
        if (detailW) c.text(fontSmall_, right - tagW - detailW, sbase, fit(c, fontSmall_, q.detail, detailW - 14), t.muted);
        const float far = x + (end - x) * 0.6f;
        for (int i = g.nameAt[r]; i < g.nameAt[r + 1]; i++) {
            auto& name = g.names[i];
            const int left = g.nameAt[r + 1] - i;
            if (i > g.nameAt[r] && x + 50 > far) { c.text(fontSmall_, x + 2, sbase, "+" + std::to_string(left), t.muted); x += c.measure(fontSmall_, "+" + std::to_string(left)) + 10; break; }
            const Color col = laneColour(q.colour);
            const bool stash = name.kind == NIB_NAME_STASH, tag = name.kind == NIB_NAME_TAG, remote = name.kind == NIB_NAME_REMOTE;
            const float icon = name.here || tag || remote || stash ? 14 : 0;
            std::string s = fit(c, fontSmall_, name.text, std::clamp(far - x - 20 - icon, 40.f, 220.f));
            Box b{x, y + 2, c.measure(fontSmall_, s) + 14 + icon, lineH_ - 4};
            const Box seen{b.x, std::max(b.y, p.code.y), b.w, std::max(0.f, std::min(b.bottom(), p.code.bottom()) - std::max(b.y, p.code.y))};
            const bool on = hot(seen, [=, this, id = name.id, label = name.text](const Mouse& k) {
                if (!choose(r)) return;
                grab(k, label, nullptr, "", [weak, id, n = k.clicks] { if (auto x = weak.lock(); x && n == 2) x->tell(NIB_GRAPH_NAME_DO, 0, id); });
                dnd_.name = id;
            });
            hots_.back().menu = [=, id = name.id] { if (choose(r)) if (auto x = weak.lock()) x->tell(NIB_GRAPH_NAME_MENU, 0, id); };
            nameBoxes_.push_back({seen, name.id, name.text, page->graph});
            const bool aim = dnd_.on && !dnd_.name.empty() && dnd_.name != name.id && seen.has(mouse_.x, mouse_.y);
            if (tag || stash) c.frame(b, aim ? t.accent : t.muted.alpha(0.6f), 6); else c.rect(b, col.alpha(name.here ? 0.38f : remote ? 0.10f : 0.2f), 6);
            if (aim) { c.rect(b, t.accent.alpha(0.3f), 6); c.frame(b, t.accent, 6); } else if (on) c.frame(b, col, 6);
            const float ix = b.x + 11, iy = b.y + b.h / 2;
            const Color ink = tag || stash ? t.muted : t.text;
            if (name.here) { c.line(ix - 4, iy, ix - 1, iy + 3, ink); c.line(ix - 1, iy + 3, ix + 4, iy - 3, ink); }
            else if (tag) { c.line(ix - 4, iy, ix, iy - 4, ink, 1); c.line(ix, iy - 4, ix + 4, iy - 4, ink, 1); c.line(ix + 4, iy - 4, ix + 4, iy, ink, 1); c.line(ix + 4, iy, ix, iy + 4, ink, 1); c.line(ix, iy + 4, ix - 4, iy, ink, 1); }
            else if (stash) { c.frame({ix - 4, iy - 3.5f, 8, 7}, ink, 1.5f); c.line(ix - 4, iy - 0.5f, ix + 4, iy - 0.5f, ink, 1); }
            else if (remote) { c.line(ix - 3, iy + 3, ix + 3, iy + 3, t.muted, 1); c.line(ix, iy + 1, ix, iy - 4, t.muted, 1); c.line(ix, iy - 4, ix - 2.5f, iy - 1.5f, t.muted, 1); c.line(ix, iy - 4, ix + 2.5f, iy - 1.5f, t.muted, 1); }
            c.text(fontSmall_, b.x + 7 + icon, sbase, s, name.here ? t.text : remote || tag || stash ? t.muted : t.text);
            x += b.w + 5;
        }
        if (g.nameAt[r] != g.nameAt[r + 1]) x += 3;
        const bool quiet = q.flags & NIB_POINT_SMALL;
        if (end - x > 20) c.text(q.flags & NIB_POINT_HERE ? fontUiBold_ : fontUi_, x, base, fit(c, q.flags & NIB_POINT_HERE ? fontUiBold_ : fontUi_, q.text, end - x), quiet ? t.muted : t.text);
    }
    c.popClip();
    if (!n) c.text(fontUi_, left, p.code.y + 24, "Nothing here yet", t.muted);
    if (most > 1) {  // where in all of it
        const float h = std::max(24.f, p.code.h * p.code.h / (float)(most + p.code.h)), y = p.code.y + (float)(e.scrollY / most) * (p.code.h - h);
        c.rect({p.code.right() - 5, y, 3, h}, t.border, 1.5f);
    }

    // What is said about the chosen one
    if (p.extra.w <= 0) return;
    auto& v = graphs_[page->key];
    const float wide = p.extra.w - 34;
    if (v.rev != g.aboutRev || v.wide != wide || v.font != fontUi_) {
        if (v.told != g.told) { v.side.scroll = 0; v.side.sel = -1; }
        v.rev = g.aboutRev; v.wide = wide; v.font = fontUi_; v.told = g.told;
        v.side.rows.clear();
        for (auto& q : g.about) {
            if (q.kind != NIB_PART_NOTE) { v.side.rows.push_back(q); continue; }
            for (auto& l : breakLines(c, q.flags & NIB_PART_STRONG ? fontUiBold_ : q.flags & NIB_PART_CODE ? fontCode_[0] : fontUi_, q.text, wide)) { v.side.rows.push_back(q); v.side.rows.back().text = l; }
        }
    }
    c.rect(p.extra, t.panel, 10);
    c.frame(p.extra, t.border, 10);
    auto find = [this, key = page->key]() -> Panel* { auto i = graphs_.find(key); return i == graphs_.end() ? nullptr : &i->second.side; };
    Box area{p.extra.x + 1, p.extra.y + 8, p.extra.w - 2, std::max(0.f, p.extra.h - 16)};
    const float maxS = std::max(0.f, v.side.rows.size() * kRow - area.h);
    hots_.push_back({p.extra, layer_, nullptr, [find, maxS](float, float dy) { if (auto* s = find()) s->scroll = std::clamp(s->scroll + dy, 0.f, maxS); }, false});
    drawList(c, area, v.side, false, find, [tell, take](int id, int what) { if (take()) tell(what == NIB_DO_MENU ? NIB_GRAPH_PART_MENU : NIB_GRAPH_PART, id, ""); });
}
// A name was dropped at the mouse. False if there is none to take it.
const App::NameBox* App::nameAt(float x, float y) const {
    for (auto& b : nameBoxes_) if (b.box.has(x, y) && b.id != dnd_.name) return &b;
    return nullptr;
}

// ---------------------------------------------------------------- the sides of a merge

void App::drawSides(Canvas& c, int pi) {
    auto& p = panes_[pi];
    auto& t = theme();
    auto& s = config_.settings;
    auto& e = *p.current();
    auto& v = *e.doc->sides;
    const Box all = p.extra;
    if (all.h < 80) return;
    const std::weak_ptr<Sides> weak = e.doc->sides;
    auto tell = [this, pi, weak](int what, int block) {
        auto x = weak.lock();
        if (!x || pi >= (int)panes_.size()) return;
        if (activePane_ != pi) { activePane_ = pi; find_.rev = -1; updateTitle(); }
        focus_ = Focus::Editor;
        if (block >= 0) x->at = block;
        x->tell(what, block);
    };
    auto sm = c.metrics(fontSmall_), cm = c.metrics(fontCode_[0]);
    auto button = [&](float right, float y, const std::string& label, bool strong, int what) {
        const float w = c.measure(fontSmall_, label) + 18;
        Box b{right - w, y, w, 22};
        const bool over = hot(b, [tell, what](const Mouse&) { tell(what, -1); });
        if (over || strong) c.rect(b, strong ? t.accent.alpha(over ? 0.3f : 0.18f) : t.currentLine, 6);
        c.text(fontSmall_, b.x + 9, b.y + (22 + sm.ascent - sm.descent) / 2, label, strong ? t.accent : over ? t.text : t.muted);
        return b.x - 4;
    };
    const float half = std::floor((all.w - 3 * kGap) / 2), xs[] = {all.x + kGap, all.x + 2 * kGap + half};
    for (int k = 0; k < 2; k++) {
        const float end = button(xs[k] + half, all.y + 4, "Take All", false, k ? NIB_SIDES_ALL_RIGHT : NIB_SIDES_ALL_LEFT);
        c.rect({xs[k] + 2, all.y + 11, 8, 8}, k ? t.info : t.added, 4);
        c.text(fontSmall_, xs[k] + 16, all.y + 4 + (22 + sm.ascent - sm.descent) / 2, fit(c, fontSmall_, k ? v.rightTitle : v.leftTitle, end - xs[k] - 20), t.text);
    }
    const Box view{all.x, all.y + kHead, all.w, std::max(0.f, all.h - 2 * kHead)};
    int digits = 2;
    size_t longest = 0;
    for (auto& r : v.rows) { digits = std::max(digits, (int)std::to_string(std::max(r.left, r.right)).size()); longest = std::max({longest, r.leftText.size(), r.rightText.size()}); }
    const float gutter = digits * cell_ + 18;
    const double maxY = std::max(0.0, v.rows.size() * (double)lineH_ + 8 - view.h), maxX = std::max(0.0, (longest + 4) * (double)cell_ - (half - gutter));
    hots_.push_back({view, layer_, nullptr, [weak, maxY, maxX](float dx, float dy) {
        if (auto x = weak.lock()) { x->target = std::clamp(x->target + dy, 0.0, maxY); x->x = std::clamp(x->x + dx, 0.0, maxX); }
    }, false});
    v.target = std::clamp(v.target, 0.0, maxY);
    if (!s.smoothScrolling || platform_.reduceMotion() || std::fabs(v.target - v.scroll) < 0.3) v.scroll = v.target;
    else { v.scroll += (v.target - v.scroll) * (1 - std::exp(-24.0 * dt_)); moving_ = true; }
    const double sy = std::round(v.scroll * c.scale) / c.scale;
    const int first = std::max(0, (int)(sy / lineH_)), last = std::min((int)v.rows.size() - 1, (int)((sy + view.h) / lineH_));
    auto rowY = [&](int r) { return view.y + (float)(r * (double)lineH_ - sy); };
    for (int k = 0; k < 2; k++) {
        const Color own = k ? t.info : t.added;
        const Box side{xs[k], view.y, half, view.h};
        c.rect(side, t.panel.alpha(0.5f), 8);
        c.pushClip(side);
        for (int i = first; i <= last; i++) {
            auto& r = v.rows[i];
            const float y = rowY(i);
            const int no = k ? r.right : r.left;
            if (r.block < 0) { if (r.fresh & (k ? 2 : 1)) c.rect({side.x, y, half, lineH_}, own.alpha(0.10f)); }
            else {
                const unsigned f = v.blocks[r.block].flags;
                const bool taken = f & (k ? NIB_BLOCK_RIGHT : NIB_BLOCK_LEFT);
                c.rect({side.x, y, half, lineH_}, (f & NIB_BLOCK_OPEN ? t.warning : own).alpha(taken ? 0.26f : f & NIB_BLOCK_OPEN ? 0.14f : 0.05f));
            }
            if (!no) continue;
            const float base = y + std::round((lineH_ + cm.ascent - cm.descent) / 2);
            const std::string n = std::to_string(no);
            if (s.lineNumbers != "off") c.grid(fontCode_[0], side.x + 8 + (digits - (int)n.size()) * cell_, base, cell_, n, t.faint);
            c.pushClip({side.x + gutter - 2, side.y, half - gutter, side.h});
            // Cut into pieces of one colour, tabs widened
            const std::string& str = k ? r.rightText : r.leftText;
            int col = 0;
            auto draw = [&](size_t a, size_t z, Tok kind) {
                std::string piece;
                int from = col;
                for (size_t b = a; b < z && col < 2000;) {
                    if (str[b] == '\t') { int w = e.opt.tabSize - col % e.opt.tabSize; piece.append(w, ' '); col += w; b++; continue; }
                    size_t g = std::min(nextGrapheme(str, b), z);
                    piece.append(str, b, g - b); col += graphemeCells(str, b, g); b = g;
                }
                c.grid(codeFont(kind), side.x + gutter + from * cell_ - (float)v.x, base, cell_, piece, t.syntax[(size_t)kind]);
            };
            size_t at = 0;
            for (auto& q : k ? r.rightTokens : r.leftTokens) {
                size_t b = std::min<size_t>(q.start, str.size()), z = std::min<size_t>(q.start + q.len, str.size());
                if (b > at) draw(at, b, Tok::Text);
                if (z > std::max(at, b)) draw(std::max(at, b), z, q.kind);
                at = std::max(at, z);
            }
            if (at < str.size()) draw(at, str.size(), Tok::Text);
            c.popClip();
        }
        for (int i = 0; i < (int)v.blocks.size(); i++) {
            auto& b = v.blocks[i];
            if (b.row > last || b.row + b.count <= first) continue;
            const Box r{side.x + 1, rowY(b.row), half - 2, b.count * lineH_};
            const bool taken = b.flags & (k ? NIB_BLOCK_RIGHT : NIB_BLOCK_LEFT);
            const Box seen{r.x, std::max(r.y, view.y), r.w, std::max(0.f, std::min(r.bottom(), view.bottom()) - std::max(r.y, view.y))};
            hot(seen, [this, pi, i, weak](const Mouse&) {
                auto x = weak.lock();
                if (!x || pi >= (int)panes_.size() || !panes_[pi].current() || i >= (int)x->blocks.size()) return;
                auto* e = panes_[pi].current();
                x->at = i;
                activePane_ = pi;
                focus_ = Focus::Editor;
                e->setCursor(e->doc->clamp({x->blocks[i].line, 0}));
                revealCaret(*e, true);
                touch();
            }, false);
            c.frame(r, i == v.at ? (b.flags & NIB_BLOCK_OPEN ? t.warning : t.accent) : t.border, 5, i == v.at ? 1.5f : 1);
            // The switch that takes this side
            const bool both = (b.flags & (NIB_BLOCK_LEFT | NIB_BLOCK_RIGHT)) == (NIB_BLOCK_LEFT | NIB_BLOCK_RIGHT), second = both && (k == 1) != ((b.flags & NIB_BLOCK_SWAPPED) != 0);
            const std::string label = !taken ? "Take" : second ? "Taken, second" : both ? "Taken, first" : "Taken";
            const float w = c.measure(fontSmall_, label) + 34;
            const Box q{r.right() - w - 3, r.y + 2, w, lineH_ - 4};
            const Box qs{q.x, std::max(q.y, view.y), q.w, std::max(0.f, std::min(q.bottom(), view.bottom()) - std::max(q.y, view.y))};
            const bool over = hot(qs, [tell, i, k](const Mouse&) { tell(k ? NIB_SIDES_RIGHT : NIB_SIDES_LEFT, i); });
            c.rect(q, t.panel, 6);
            c.rect(q, own.alpha(taken ? 0.35f : over ? 0.25f : 0.1f), 6);
            const Box tick{q.x + 7, q.y + q.h / 2 - 5.5f, 11, 11};
            c.frame(tick, taken ? t.text : t.muted, 3);
            if (taken) { c.line(tick.x + 2.5f, tick.y + 5.5f, tick.x + 4.8f, tick.y + 8, t.text); c.line(tick.x + 4.8f, tick.y + 8, tick.x + 8.5f, tick.y + 3, t.text); }
            c.text(fontSmall_, q.x + 25, q.y + (q.h + sm.ascent - sm.descent) / 2, label, over || taken ? t.text : t.muted);
        }
        c.popClip();
    }
    // Between the sides and the result
    const float fy = all.bottom() - kHead + 4;
    const int open = v.open();
    float right = button(all.right() - kGap, fy, "Close", false, NIB_SIDES_CLOSED);
    right = button(right, fy, "Finish", !open, NIB_SIDES_DONE);
    right = button(right, fy, "Next", false, NIB_SIDES_NEXT);
    right = button(right, fy, "Previous", false, NIB_SIDES_PREVIOUS);
    std::string say = "Result" + std::string("  \u00b7  ") + (open ? std::to_string(open) + " of " + std::to_string(v.blocks.size()) + " conflicts left" : "All conflicts are solved");
    c.text(fontSmall_, all.x + kGap + 4, fy + (22 + sm.ascent - sm.descent) / 2, fit(c, fontSmall_, say, right - all.x - kGap - 8), open ? t.warning : t.added);
    c.line(all.x + kGap, all.bottom() - 1, all.right() - kGap, all.bottom() - 1, t.border, 0.75f);
}

// For the tests
void App::graphState(Json& j) const {
    auto* e = panes_[activePane_].current();
    if (!e) return;
    std::string s;
    if (e->doc->view && e->doc->view->graph) {
        auto& g = *e->doc->view->graph;
        for (int i = 0; i < std::min(40, (int)g.points.size()); i++) {
            s += (i ? "\n" : "") + std::string(i == e->main().head.line ? ">" : "") + std::to_string(g.points[i].lane) + " ";
            for (int k = g.nameAt[i]; k < g.nameAt[i + 1]; k++) s += "[" + std::string(g.names[k].here ? "*" : "") + g.names[k].text + "] ";
            s += g.points[i].text;
        }
        j.set("graph", s);
        s.clear();
        for (auto& b : g.bar) s += (s.empty() ? "" : " | ") + b.text;
        j.set("bar", s);
        s.clear();
        for (auto& b : g.about) s += (s.empty() ? "" : " | ") + (b.tag.empty() ? "" : b.tag + " ") + b.text;
        j.set("about", s);
        j.set("points", (int)g.points.size());
    }
    if (auto& v = e->doc->sides) {
        s = v->leftTitle + " | " + v->rightTitle + " | ";
        for (size_t i = 0; i < v->blocks.size(); i++) { unsigned f = v->blocks[i].flags; s += ((int)i == v->at ? ">" : "") + std::string(f & NIB_BLOCK_OPEN ? "open" : f & NIB_BLOCK_EDITED ? "edited" : !(f & NIB_BLOCK_RIGHT) ? "left" : !(f & NIB_BLOCK_LEFT) ? "right" : f & NIB_BLOCK_SWAPPED ? "right+left" : "left+right") + " "; }
        j.set("sides", s);
    }
}
