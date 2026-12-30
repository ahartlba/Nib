// Drawing and mouse handling. Everything is redrawn from state each frame.
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include "app.h"
#include "text.h"

static const float kTitle = 40, kGap = 12;

float App::approach(float v, float goal, float speed) {
    if (platform_.reduceMotion() || std::fabs(goal - v) < 0.002f) return goal;
    float r = v + (goal - v) * (1 - std::exp(-speed * dt_));
    if (std::fabs(goal - r) < 0.002f) return goal;
    moving_ = true;
    return r;
}

// ---------------------------------------------------------------- small pieces

bool App::hot(Box b, std::function<void(const Mouse&)> down, bool hand) {
    bool over = mouseIn_ && b.has(mouse_.x, mouse_.y);
    if (over)  // something on a higher layer covers this spot
        for (auto& h : lastHots_) if (h.layer > layer_ && h.box.has(mouse_.x, mouse_.y)) { over = false; break; }
    hots_.push_back({b, layer_, std::move(down), nullptr, hand});
    if (over && hand) hand_ = true;
    return over;
}
void App::card(Canvas& c, Box b, float radius, std::function<void(float, float)> wheel) {
    auto& t = theme();
    c.shadow({b.x, b.y + 6, b.w, b.h}, t.shadow, radius, 22);
    c.rect(b, t.panel, radius);
    c.frame(b, t.border, radius, 1);
    layer_++;
    hots_.push_back({b, layer_, [](const Mouse&) {}, std::move(wheel), false});
}
std::string App::fit(Canvas& c, int f, const std::string& s, float w) {
    if (c.measure(f, s) <= w) return s;
    size_t lo = 0, hi = s.size();
    while (lo < hi) {
        size_t m = (lo + hi + 1) / 2;
        size_t cut = m;
        while (cut && ((unsigned char)s[cut < s.size() ? cut : 0] & 0xC0) == 0x80) cut--;
        if (c.measure(f, s.substr(0, cut) + "\u2026") <= w) lo = m; else hi = m - 1;
    }
    while (lo && lo < s.size() && ((unsigned char)s[lo] & 0xC0) == 0x80) lo--;
    return s.substr(0, lo) + "\u2026";
}
void App::drawHits(Canvas& c, int f, float x, float base, const std::string& full, const std::vector<int>& hits, Color normal, Color strong, float maxW) {
    std::string s = fit(c, f, full, maxW);
    for (size_t i = 0, h = 0; i < s.size();) {
        while (h < hits.size() && hits[h] < (int)i) h++;
        bool on = h < hits.size() && hits[h] == (int)i;
        size_t e = i;
        size_t k = h;
        while (e < s.size()) {
            bool m = k < hits.size() && hits[k] == (int)e;
            if (m != on) break;
            if (m) k++;
            e++;
        }
        x += c.text(f, x, base, std::string_view(s).substr(i, e - i), on ? strong : normal);
        i = e;
    }
}
void App::closeIcon(Canvas& c, Box b, Color col) {
    float cx = b.x + b.w / 2, cy = b.y + b.h / 2, r = 3.3f;
    c.line(cx - r, cy - r, cx + r, cy + r, col);
    c.line(cx + r, cy - r, cx - r, cy + r, col);
}
std::string keyLabel(const std::string& chord) {
    if (!sys::kMac) {  // written out: Ctrl+Shift+P
        std::string out;
        for (auto& part : split(chord, ' ')) {
            if (!out.empty()) out += "  ";
            for (size_t b = 0; b < part.size();) {
                size_t e = part.find('+', b + 1);
                std::string k = part.substr(b, e == std::string::npos ? e : e - b);
                static const std::map<std::string, std::string> names = {{"left", "\u2190"}, {"right", "\u2192"}, {"up", "\u2191"}, {"down", "\u2193"}, {"escape", "Esc"}, {"delete", "Del"}, {"insert", "Ins"}, {"pageup", "PgUp"}, {"pagedown", "PgDn"}};
                if (auto it = names.find(k); it != names.end()) k = it->second; else if (!k.empty()) k[0] = (char)toupper((unsigned char)k[0]);
                out += (b ? "+" : "") + k;
                if (e == std::string::npos) break;
                b = e + 1;
            }
        }
        return out;
    }
    static const std::map<std::string, std::string> names = {{"left", "\u2190"}, {"right", "\u2192"}, {"up", "\u2191"}, {"down", "\u2193"}, {"enter", "\u21A9"}, {"backspace", "\u232B"}, {"delete", "\u2326"}, {"escape", "esc"}, {"space", "space"}, {"tab", "\u21E5"}, {"pageup", "\u21DE"}, {"pagedown", "\u21DF"}};
    std::string out;
    for (auto& part : split(chord, ' ')) {
        std::string k = part;
        if (!out.empty()) out += "  ";
        for (auto& [m, g] : std::vector<std::pair<std::string, std::string>>{{"ctrl+", "\u2303"}, {"shift+", "\u21E7"}, {"alt+", "\u2325"}, {"cmd+", "\u2318"}})
            if (startsWith(k, m) && k.size() > m.size()) { out += g; k = k.substr(m.size()); }
        auto it = names.find(k);
        if (it != names.end()) out += it->second;
        else for (char ch : k) out += (char)toupper((unsigned char)ch);
    }
    return out;
}
void App::toggle(Canvas& c, Box b, const std::string& label, bool on, std::function<void()> f) {
    auto& t = theme();
    bool over = hot(b, [f](const Mouse&) { f(); });
    if (on || over) c.rect(b, on ? t.accent.alpha(0.18f) : t.currentLine, 6);
    float w = c.measure(fontSmall_, label);
    auto m = c.metrics(fontSmall_);
    c.text(fontSmall_, b.x + (b.w - w) / 2, b.y + (b.h + m.ascent - m.descent) / 2, label, on ? t.accent : t.muted);
}
void App::drawField(Canvas& c, Editor& e, Box b, const std::string& hint, bool focused, Focus focus) {
    auto& t = theme();
    const std::string plain = e.doc->line(0);
    const bool secret = pal_.open && pal_.secret && &e == pal_.input.get();
    // A password is drawn as stars, one for each byte.
    std::string s = plain;
    if (secret) { s.clear(); for (size_t i = 0; i < plain.size(); i++) s += "*"; }
    auto m = c.metrics(fontUi_);
    float base = b.y + (b.h + m.ascent - m.descent) / 2;
    int head = std::min(e.main().head.col, (int)s.size());
    float cx = c.measure(fontUi_, std::string_view(s).substr(0, head));
    float shift = std::max(0.f, cx - b.w + 4);
    hot(b, [=, this, &c, &e](const Mouse& m) {
        focus_ = focus;
        float x = m.x - b.x + shift;
        size_t best = 0;
        float bd = 1e9;
        for (size_t i = 0;; i = nextGrapheme(s, i)) {
            float d = std::fabs(c.measure(fontUi_, std::string_view(s).substr(0, i)) - x);
            if (d < bd) { bd = d; best = i; }
            if (i >= s.size()) break;
        }
        if (m.clicks >= 2) e.selectAll(); else e.setCursor({0, (int)best}, m.shift);
    }, false);
    c.pushClip({b.x - 1, b.y, b.w + 2, b.h});
    if (s.empty() && marked_.empty()) c.text(fontUi_, b.x, base, hint, t.faint);
    if (e.main().hasSelection()) {
        float a = c.measure(fontUi_, std::string_view(s).substr(0, e.main().lo().col)), z = c.measure(fontUi_, std::string_view(s).substr(0, e.main().hi().col));
        c.rect({b.x + a - shift, b.y + 3, z - a, b.h - 6}, focused ? t.selection : t.currentLine, 3);
    }
    c.text(fontUi_, b.x - shift, base, s, t.text);
    if (focused) {
        float x = b.x + cx - shift;
        if (!marked_.empty()) { float w = c.text(fontUi_, x, base, marked_, t.accent); x += w; }
        caret_ = {x, b.y, 2, b.h};
        if (blinkOn_ && active_) c.rect({x, base - m.ascent + 1, 1.5f, m.ascent + m.descent - 2}, t.cursor.value_or(t.accent));
    }
    c.popClip();
}

// ---------------------------------------------------------------- frame

int App::codeFont(Tok k) const {
    auto& t = theme();
    return fontCode_[(t.bold[(size_t)k] ? 1 : 0) + (t.italic[(size_t)k] ? 2 : 0)];
}
void App::layout(Canvas& c) {
    auto& s = config_.settings;
    width_ = c.width; height_ = c.height;
    float ui = (float)s.uiFontSize;
    fontUi_ = c.font({s.uiFontFamily, ui, false, false, true});
    fontUiBold_ = c.font({s.uiFontFamily, ui, true, false, true});
    fontSmall_ = c.font({s.uiFontFamily, ui - 1.5f, false, false, true});
    fontTitle_ = c.font({s.uiFontFamily, 30, true, false, true});
    std::string tf = s.terminalFontFamily.empty() ? s.fontFamily : s.terminalFontFamily;
    for (int i = 0; i < 4; i++) {
        fontCode_[i] = c.font({s.fontFamily, (float)s.fontSize, (i & 1) != 0, (i & 2) != 0, s.ligatures});
        fontTerm_[i] = c.font({tf, (float)s.terminalFontSize, (i & 1) != 0, (i & 2) != 0, false});
    }
    auto snap = [&](float v) { return std::round(v * c.scale) / c.scale; };
    float old = lineH_, oldCell = cell_;
    cell_ = std::max(2.f, snap(c.metrics(fontCode_[0]).advance));
    lineH_ = std::round((float)(s.fontSize * s.lineHeight));
    if (oldCell != cell_) for (auto& p : panes_) for (auto& t : p.tabs) for (double* x : {&t->targetX, &t->scrollX}) *x *= cell_ / oldCell;
    if (old != lineH_ && old > 0)
        for (auto& p : panes_) {
            // Zooming by hand keeps the line under the pointer where it is.
            float at = zoomAnchored_ && p.code.has(mouse_.x, mouse_.y) ? mouse_.y - p.code.y : 0, k = lineH_ / old;
            if (at > 0) zoomHeld_ = at;
            for (auto& t : p.tabs) {
                // But not when that would push the text out of view because the pointer is below its end.
                double most = std::max(t->targetY * k, textHeight(*t) - p.code.h);
                for (double* y : {&t->targetY, &t->scrollY}) *y = std::clamp((*y + at) * k - at, 0.0, std::max(0.0, most));
            }
        }
    zoomAnchored_ = false;
    term_.cell = std::max(2.f, snap(c.metrics(fontTerm_[0]).advance));
    term_.line = std::round((float)s.terminalFontSize * 1.35f);

    tree_.anim = approach(tree_.anim, tree_.open ? 1 : 0, 18);
    for (Dock d : {Dock::Bottom, Dock::Left, Dock::Right}) {
        auto& p = panel(d);
        int i = frontTerminal(d);
        p.front = i < 0 ? nullptr : term_.tabs[i].t.get();
        p.anim = approach(p.anim, term_.open && i >= 0 ? 1 : 0, 18);
    }
    problems_.anim = approach(problems_.anim, problems_.open ? 1 : 0, 18);
    float left = tree_.anim * (std::min(250.f, width_ * 0.35f) + kGap);
    float below = panel(Dock::Bottom).anim, l = panel(Dock::Left).anim * (panelSize(Dock::Left) + kGap), r = panel(Dock::Right).anim * (panelSize(Dock::Right) + kGap);
    float low = std::max(below * panelSize(Dock::Bottom), problems_.anim * std::clamp(height_ * 0.26f, 120.f, 260.f));
    if (low > 0) low += kGap * std::max(below, problems_.anim);
    work_ = {left + l, 0, width_ - left - l - r, height_ - low};
    placePanes();
}
// Leaves room for the text, however large the panel was made in a larger window.
float App::panelSize(Dock d) const {
    float s = term_.panels[(int)d].size;
    if (d == Dock::Bottom) return std::clamp(s > 0 ? s : std::clamp(height_ * 0.38f, 150.f, 420.f), 90.f, std::max(90.f, height_ - kTitle - 110));
    float other = term_.panels[(int)(d == Dock::Left ? Dock::Right : Dock::Left)].anim > 0 ? 200 : 0;
    float most = width_ - (tree_.open ? std::min(250.f, width_ * 0.35f) : 0) - other - 240;
    return std::clamp(s > 0 ? s : std::clamp(width_ * 0.36f, 280.f, 560.f), 160.f, std::max(160.f, most));
}
void App::placePanes() {
    auto r = grid_.place({work_.x, work_.y, work_.w, work_.h});
    for (size_t i = 0; i < panes_.size() && i < r.size(); i++) {
        auto& p = panes_[i];
        p.box = {r[i].x, r[i].y, r[i].w, r[i].h};
        float top = kTitle + (p.current() && p.current()->doc->notebook ? kNoteBar : 0);
        p.code = {p.box.x, p.box.y + top, p.box.w, std::max(0.f, p.box.h - top)};
        placeExtra(p);
        if (p.textX < p.box.x || p.textX > p.box.right()) p.textX = p.box.x + 60;  // until drawn
    }
}
bool App::frame(Canvas& c, double now) {
    dt_ = (float)std::clamp(now - last_, 0.0, 0.05);
    if (!now_ && toast_.until > 0) toast_.until += now;  // a message from before the clock was known
    last_ = now_ = now;
    moving_ = false;
    hand_ = overText_ = overPart_ = false;
    resize_ = 0;
    layer_ = 0;
    hots_.clear();
    nameBoxes_.clear();
    settleFocus();
    layout(c);
    updateFind(false);
    seen_.clear();
    for (int i = 0; i < (int)panes_.size(); i++) drawPane(c, i);
    for (auto& [d, lines] : seen_) eachHost([&, d = d, lines = lines](auto& h) { h.view(*d, lines.first, lines.second); });
    tellFront();
    std::vector<Grid::Divider> lines;
    grid_.place({work_.x, work_.y, work_.w, work_.h}, &lines);
    for (int i = 0; i < (int)lines.size(); i++) {
        auto& b = lines[i].box;
        bool rows = lines[i].rows, held = drag_ == Drag::Divider && divider_ == i;
        bool over = hot(rows ? Box{b.x, b.y - 3, b.w, 6} : Box{b.x - 3, b.y, 6, b.h}, [this, i](const Mouse& m) {
            if (m.clicks >= 2) { grid_.even(); return; }
            drag_ = Drag::Divider;
            divider_ = i;
        }, false);
        if (held || (over && drag_ == Drag::None)) resize_ = rows ? 2 : 1;
        Color col = held || (over && drag_ == Drag::None) ? theme().accent.alpha(0.7f) : theme().border;
        float wide = held ? 1.5f : 0.75f;
        if (rows) c.line(b.x + 14, b.y, b.x + b.w - 14, b.y, col, wide);
        else c.line(b.x, b.y + (b.y > 0 ? 14 : kTitle + 6), b.x, b.y + b.h - 14, col, wide);
    }
    if (tree_.anim > 0) { if (side()) drawSide(c); else drawTree(c); }
    if (problems_.anim > 0) drawProblems(c);
    for (Dock d : {Dock::Left, Dock::Right, Dock::Bottom}) if (panel(d).anim > 0) drawTerminal(c, d);
    if (!sys::kMac) {  // the menus, which macOS shows at the top of the screen
        Box b{12, 6, 30, 28};
        bool over = hot(b, [this](const Mouse&) { run("workbench.action.showMenu"); });
        if (over) c.rect(b, theme().currentLine, 7);
        for (int i = -1; i <= 1; i++) c.line(b.x + 9, b.y + 14 + i * 4.5f, b.right() - 9, b.y + 14 + i * 4.5f, over ? theme().text : theme().muted);
    }
    drawPill(c);
    if (find_.open && editor() && !editor()->drawn()) drawFind(c);
    followHint();
    if (sug_.open && !sug_.shown.empty() && focus_ == Focus::Editor) drawSuggest(c);
    if (hint_.open && editor()) drawHint(c);
    else if (hover_.open && editor() && !(sug_.open && !sug_.shown.empty() && focus_ == Focus::Editor)) drawHover(c);
    if (search_.open) drawSearch(c);
    if (pal_.open) drawPalette(c);
    drawDrag(c);
    drawToast(c);
    if (resize_) hand_ = overText_ = false;
    follow_ = false;
    if (hots_.size() != lastHots_.size()) moving_ = true;  // hover state settles on the next frame
    lastHots_ = hots_;
    return moving_;
}

// ---------------------------------------------------------------- editor pane

double App::cellAt(const Pane& p, float x) const { return std::max(0.0, (x - p.textX + (p.current() ? p.current()->scrollX : 0)) / cell_); }
Pos App::posAt(const Pane& p, float x, float y) const {
    auto* e = p.current();
    if (!e) return {};
    double at = y - p.code.y + e->scrollY;
    if (at < 0 && !e->doc->notebook) return {0, 0};
    auto [l, row] = rowAtY(*e, at);
    return e->wrap.pos(*e->doc, l, row, cellAt(p, x), e->opt.tabSize);
}
void App::drawTabs(Canvas& c, int pi) {
    auto& p = panes_[pi];
    auto& t = theme();
    bool on = pi == activePane_;
    float lead = p.box.y == 0 && p.box.x <= work_.x && tree_.anim < 1 && (!fullScreen_ || !sys::kMac) ? leftButtons_ * (1 - tree_.anim) * (1 - panel(Dock::Left).anim) : 0;
    float trail = p.box.y == 0 && p.box.right() >= width_ - 1 && !fullScreen_ ? rightButtons_ : 0;
    Box strip{p.box.x + std::max(lead, 12.f), p.box.y, std::max(0.f, p.box.w - std::max(lead, 12.f) - std::max(trail, 12.f)), kTitle};
    std::vector<std::string> names;
    std::vector<float> w;
    float total = 0;
    std::map<std::string, int> same;
    for (auto& e : p.tabs) same[tabName(*e)]++;
    for (auto& e : p.tabs) {
        std::string n = tabName(*e);
        if (same[n] > 1 && !e->doc->path.empty()) { std::string d = dirName(e->doc->path); n = d.substr(d.rfind('/') + 1) + "/" + n; }
        names.push_back(n);
        w.push_back(std::min(220.f, c.measure(fontUi_, n)) + 38 + (e->term ? 15 : 0));
        total += w.back();
    }
    float x = 0;
    for (int i = 0; i < p.active && i < (int)w.size(); i++) x += w[i];
    float goal = total <= strip.w ? 0 : std::clamp(x + (p.active >= 0 ? w[p.active] : 0) / 2 - strip.w / 2, 0.f, total - strip.w);
    p.tabScroll = approach(p.tabScroll, goal);
    // Names sit centred over the text, like a running head on a page.
    x = strip.x + std::max(0.f, (strip.w - total) / 2) - p.tabScroll;
    auto m = c.metrics(fontUi_);
    p.tabBoxes.clear();
    float base = p.box.y + kTitle / 2 + (m.ascent - m.descent) / 2;
    c.pushClip(strip);
    // Beside the tabs. In the title area that place moves the window.
    if (p.box.y > 0) {
        hot({p.box.x, p.box.y, p.box.w, kTitle}, [this, pi](const Mouse&) { activePane_ = pi; focus_ = Focus::Editor; find_.rev = -1; updateTitle(); }, false);
        hots_.back().menu = [this, pi] { tabMenu(pi, -1); };
    }
    for (int i = 0; i < (int)p.tabs.size(); i++) {
        Box b{x, p.box.y + 6, w[i], kTitle - 12};
        p.tabBoxes.push_back(b);
        Box vis{std::max(b.x, strip.x), b.y, std::min(b.right(), strip.right()) - std::max(b.x, strip.x), b.h};
        bool act = i == p.active, dirty = p.tabs[i]->doc->dirty();
        bool over = vis.w > 0 && hot(vis, [this, pi, i](const Mouse& m) { selectTab(pi, i); auto e = panes_[pi].tabs[i]; grab(m, tabName(*e), e, ""); dnd_.term = e->term; });
        if (vis.w > 0) hots_.back().menu = [this, pi, i] { tabMenu(pi, i); };
        if (act && on) c.rect(b, t.currentLine, 8);
        std::string n = fit(c, fontUi_, names[i], 220);
        bool err = false;
        for (auto& s : p.tabs[i]->doc->diagnostics) for (auto& d : s.second) err |= d.severity == Severity::Error;
        Color ink = err ? t.error : act && on ? t.text : act ? t.muted : over ? t.text : t.muted.alpha(0.8f);
        float tx = x + 14;
        if (p.tabs[i]->term) {  // a prompt marks a terminal
            float y = b.y + b.h / 2;
            c.line(tx, y - 3.5f, tx + 3.5f, y, ink, 1.2f); c.line(tx + 3.5f, y, tx, y + 3.5f, ink, 1.2f); c.line(tx + 5, y + 4, tx + 9.5f, y + 4, ink, 1.2f);
            tx += 15;
        }
        c.text(fontUi_, tx, base, n, ink);
        Box x2{b.right() - 22, b.y + b.h / 2 - 8, 16, 16};
        if (over && x2.x + 16 < strip.right()) {
            bool xo = hot(x2, [this, pi, i](const Mouse&) { closeTab(pi, i); });
            if (xo) c.rect(x2, t.border, 5);
            closeIcon(c, x2, xo ? t.text : t.muted);
        } else if (dirty) c.rect({x2.x + 5, x2.y + 5, 6, 6}, t.accent, 3);
        x += w[i];
    }
    c.popClip();
}
void App::drawWelcome(Canvas& c, Box b) {
    auto& t = theme();
    if (panes_.size() > 1 || b.w < 340 || b.h < 330) {
        std::string s = fit(c, fontUi_, "Drop a file or a terminal here", b.w - 20);
        c.text(fontUi_, b.x + (b.w - c.measure(fontUi_, s)) / 2, b.y + b.h / 2, s, t.faint);
        return;
    }
    float x = b.x + b.w / 2 - 150, y = b.y + b.h * 0.3f;
    c.text(fontTitle_, x, y, "Nib", t.text);
    c.rect({x + c.measure(fontTitle_, "Nib") + 5, y - 22, 3, 25}, t.accent);
    y += 44;
    std::vector<std::pair<std::string, std::string>> rows = {{!sys::kMac ? "Open file" : "Open file or folder", "workbench.action.files.openFileFolder"}, {"Go to file", "workbench.action.quickOpen"}, {"All commands", "workbench.action.showCommands"}, {"New file", "workbench.action.files.newUntitledFile"}, {"Settings", "workbench.action.openSettings"}};
    if (!sys::kMac) rows.insert(rows.begin() + 1, {"Open folder", "workbench.action.files.openFolder"});
    if (!folders_.empty()) rows.insert(rows.begin() + 1 + !sys::kMac, {"Recent folders", "workbench.action.openRecent"});
    rows.insert(rows.end() - 4, {{"Connect over SSH", "remote.connect"}, {"Attach to a container", "container.attach"}});
    for (auto& [label, id] : rows) {
        Box r{x - 12, y - 19, 324, 30};
        bool over = hot(r, [this, id = id](const Mouse&) { run(id); });
        if (over) c.rect(r, t.currentLine, 8);
        c.text(fontUi_, x, y, label, over ? t.text : t.muted);
        std::string k = keyLabel(keyFor(id));
        c.text(fontUi_, x + 300 - c.measure(fontUi_, k), y, k, t.faint);
        y += 32;
    }
}
static const std::string kCarets[] = {"", "line", "block", "underline"};
void App::glide(Editor& e, double maxY) {
    const bool smooth = config_.settings.smoothScrolling && !platform_.reduceMotion();
    e.targetY = std::clamp(e.targetY, 0.0, maxY);
    // Far jumps land close by and glide the last bit.
    if (!smooth) e.scrollY = e.targetY;
    else if (std::fabs(e.targetY - e.scrollY) > 40 * lineH_) e.scrollY = e.targetY + (e.scrollY > e.targetY ? 1 : -1) * 4 * lineH_;
    auto step = [&](double v, double g) { if (std::fabs(g - v) < 0.3) return g; moving_ = true; return v + (g - v) * (1 - std::exp(-24.0 * dt_)); };
    e.scrollY = std::max(0.0, step(e.scrollY, e.targetY));
    e.scrollX = std::max(0.0, step(e.scrollX, e.targetX));
}
void App::drawPane(Canvas& c, int pi) {
    auto& p = panes_[pi];
    auto& t = theme();
    auto& s = config_.settings;
    auto* e = p.current();
    hots_.push_back({p.box, layer_, nullptr, [this, pi](float dx, float dy) {
        auto* e = panes_[pi].current();
        if (!e) return;
        e->targetY = std::clamp(e->targetY + dy, 0.0, mostScroll(*e, panes_[pi].code.h));
        e->targetX = std::clamp(e->targetX + dx, 0.0, 100000.0 * cell_);
    }, false});
    if (int i = terminalIndex(p.terminal()); p.terminal() && i >= 0) {
        hots_.push_back({p.box, layer_, nullptr, [this, t = p.terminal()](float, float dy) { scrollTerminal(terminalIndex(t), dy); }, false});
        Box g{p.code.x + 16, p.code.y + 4, std::max(0.f, p.code.w - 28), std::max(0.f, p.code.h - 12)};
        auto& v = term_.tabs[i];
        // Its size follows once the pane holds still, so that programs are not asked to draw again all the way.
        int cols = std::max(2, int(g.w / term_.cell)), rows = std::max(1, int(g.h / term_.line));
        if (g.w != v.grid.w || g.h != v.grid.h) moving_ = true;
        else if (cols != v.t->screen.cols || rows != v.t->screen.rows) { if (cols != v.t->screen.cols) v.sel.reset(); v.t->resize(cols, rows); }
        drawScreen(c, i, g, t.background);
        drawTabs(c, pi);
        return;
    }
    if (!e) { drawWelcome(c, p.code); drawTabs(c, pi); return; }
    if (e->pic.on) { drawPicture(c, pi); drawTabs(c, pi); return; }
    if (e->note.page) { drawPreview(c, pi); drawTabs(c, pi); return; }
    if (e->doc->view && e->doc->view->graph) { drawGraph(c, pi); drawTabs(c, pi); return; }
    if (e->doc->sides) drawSides(c, pi);
    Document& d = *e->doc;
    int lines = d.lineCount(), tab = e->opt.tabSize;

    // Geometry. A single pane keeps its text column centred.
    int top = lines;
    if (d.view) for (auto& r : d.view->rows) top = std::max({top, r.oldNo, r.newNo});
    int digits = std::max(2, (int)std::to_string(top).size());
    bool note = d.notebook != nullptr;
    bool column = false;
    eachHost([&](auto& h) { column |= h.beside(d); });
    float names = column ? 190 : 0;
    float small = cell_ * 0.92f;
    float gutter = (s.lineNumbers == "off" ? 0 : d.view ? (2 * digits + 1) * cell_ : digits * small) + 34 + names;
    if (note) gutter = 72;
    // Zooming scales the text and leaves its left edge in place, so the column is placed for the size it had at first.
    if (columnCell_ <= 0) columnCell_ = cell_;
    float resting = gutter - (s.lineNumbers == "off" || note ? 0 : (d.view ? 2 * digits + 1 : digits * 0.92f) * (cell_ - columnCell_));
    float full = resting + s.centeredColumns * columnCell_;
    float left = s.centered && !d.sides && p.box.w >= work_.w - 1 && p.box.w > full ? (p.box.w - full) / 2 : 6;
    left = std::max(2.f, left + resting - gutter);  // larger line numbers grow to the left
    p.textX = std::round(p.box.x + left + gutter);
    float right = p.box.right() - 12;
    if (note) {
        // Cells sit in the middle, with room for their numbers on the left and as much on the right.
        const float side = 64, pad = 14;
        float wide = p.box.w - 2 * side, most = s.centeredColumns * columnCell_ + 2 * pad;
        bool middle = s.centered && wide > 420;
        float margin = middle ? side + std::max(0.f, wide - most) / 2 : side;
        p.textX = std::round(p.box.x + margin) + pad;
        p.cellEnd = middle ? std::round(p.box.right() - margin) : p.box.right() - pad;
        right = p.cellEnd + 2;
    }

    // Long lines go on in the next row, at the end of the text column or of the pane.
    if (e->openFolds() && !e->reveal) e->reveal = 1;
    int wide = 0;
    if (e->wraps()) {
        float edge = right - 14;
        if (s.centered && !note && p.box.w >= work_.w - 1 && p.box.w > full) edge = std::min(edge, p.textX + s.centeredColumns * columnCell_);
        int most = std::max(10, int((edge - p.textX) / cell_));
        wide = !e->opt.wrapColumn ? most : e->opt.wrapEdge ? std::min(most, e->opt.wrapColumn) : e->opt.wrapColumn;
        if (wide <= most) e->targetX = e->scrollX = 0;
    }
    if (wide || e->wrap.on()) {
        // What is at the top stays there when the rows change, or under the pointer while zooming.
        const float held = pi == activePane_ ? zoomHeld_ : 0;
        struct { double* y; Pos at; double rest; } kept[] = {{&e->targetY, {}, 0}, {&e->scrollY, {}, 0}};
        for (auto& k : kept) {
            auto [l, row] = e->wrap.at((int)((*k.y + held) / lineH_), lines);
            k.at = {l, e->wrap.rows(d, l)[row].start};
            k.rest = *k.y - (e->wrap.top(l) + row) * (double)lineH_;
        }
        if (e->wrap.set(d, wide, tab) && !note) for (auto& k : kept) *k.y = std::max(0.0, e->rowAt(k.at) * (double)lineH_ + k.rest);
    }
    if (pi == activePane_) zoomHeld_ = 0;
    if (int how = e->reveal; how && !note) { e->reveal = 0; revealCaret(*e, how == 2); }
    if (note) {
        if (Notebook::marker(d.line(e->main().head.line))) e->normalize();  // the text was replaced
        layoutCells(c, p, *e);
    }
    const double maxY = mostScroll(*e, p.code.h);
    glide(*e, maxY);
    double sy = std::round(e->scrollY * c.scale) / c.scale, sx = std::round(e->scrollX * c.scale) / c.scale;

    auto [first, firstRow] = rowAtY(*e, sy);
    auto [last, lastRow] = rowAtY(*e, sy + p.code.h);
    auto shown = [&](int l) { return e->wrap.count(l) > 0 && (!note || lineShown(*e, l)); };
    auto m = c.metrics(fontCode_[0]);
    float rise = std::round((lineH_ + m.ascent - m.descent) / 2 * c.scale) / c.scale;
    auto lineY = [&](int l) { return p.code.y + (float)(lineTop(*e, l) - sy); };
    auto tall = [&](int l) { return e->wrap.count(l) * lineH_; };
    auto cellX = [&](int l, int row, int col) { return p.textX + (float)(e->wrap.cell(d, {l, col}, row, tab) * (double)cell_ - sx); };
    auto spot = [&](int l, int col) { int row = e->wrap.rowOf(d, {l, col}); return std::pair(cellX(l, row, col), lineY(l) + row * lineH_); };
    // The rows of a line that can be seen
    auto rowsOf = [&, first = first, last = last, firstRow = firstRow, lastRow = lastRow](int l) { return std::pair(l == first ? firstRow : 0, l == last ? lastRow : e->wrap.count(l) - 1); };
    // A part of a line, once for each row it is in: left, right and top
    auto pieces = [&](int l, int from, int to, auto f) {
        if (from >= to) { auto [x, y] = spot(l, from); return f(x, x, y); }
        for (auto [row, end] = rowsOf(l); row <= end; row++) {
            int a = std::max(from, e->wrap.rows(d, l)[row].start), z = std::min(to, e->wrap.end(d, l, row));
            if (a < z) f(cellX(l, row, a), cellX(l, row, z), lineY(l) + row * lineH_);
        }
    };
    auto folded = [&](int l) { return !e->folds().empty() && e->foldedTo(l) > l; };
    auto lineEnd = [&](int l) { auto at = spot(l, (int)d.line(l).size()); if (folded(l)) at.first += 4 * cell_; return at; };
    bool focused = pi == activePane_ && focus_ == Focus::Editor && !e->note.command;
    Pos head = e->main().head;

    if (note) drawNoteBar(c, pi);
    c.pushClip(p.code);
    float textLeft = p.textX - 5;
    if (note) { drawCells(c, pi, sy); right -= 2; }
    // Current line
    if (s.currentLine && pi == activePane_ && !e->main().hasSelection() && head.line >= first && head.line <= last && shown(head.line) && !e->note.command) {
        float x = note ? p.textX - 12 : p.box.x + left + 4;
        c.rect({x, lineY(head.line), right - x - (note ? 2 : 0), tall(head.line)}, t.currentLine, 6);
    }
    if (d.view)
        for (int l = first; l <= last; l++) {
            auto& r = d.view->rows[l];
            if (r.kind == 'F') c.rect({p.box.x + left - 6, lineY(l), right - p.box.x - left + 6, tall(l)}, t.selection.alpha(0.45f), 5);
            if (r.kind != '+' && r.kind != '-') continue;
            Color col = r.kind == '+' ? t.added : t.deleted;
            c.rect({p.box.x + left - 6, lineY(l), right - p.box.x - left + 6, tall(l)}, col.alpha(0.13f));
        }
    c.pushClip({textLeft, p.code.y, (note ? right : p.box.right()) - textLeft, p.code.h});
    if (d.view)
        for (int l = first; l <= last; l++)
            if (auto& r = d.view->rows[l]; r.to > r.from) pieces(l, r.from, r.to, [&](float x0, float x1, float y) { c.rect({x0, y + 1, x1 - x0, lineH_ - 2}, (r.kind == '+' ? t.added : t.deleted).alpha(0.28f), 3); });
    for (int r : s.rulers) { float x = p.textX + r * cell_ - (float)sx; c.line(x, p.code.y, x, p.code.bottom(), t.border.alpha(0.7f), 0.6f); }
    // Folded lines, with a sign at their end that opens them
    if (!e->folds().empty()) for (int l = first; l <= last; l++) {
        if (!shown(l) || !folded(l)) continue;
        c.rect({textLeft, lineY(l), right - textLeft, tall(l)}, t.selection.alpha(0.35f), 4);
        auto [x, y] = spot(l, (int)d.line(l).size());
        Box b{x + cell_ * 0.6f, y + 3, 3 * cell_, lineH_ - 6};
        bool over = hot(b, [this, pi, l](const Mouse&) { activePane_ = pi; if (auto* x = editor()) x->foldLine(l, false); touch(); });
        c.rect(b, over ? t.accent.alpha(0.25f) : t.border, 4);
        for (int i = -1; i <= 1; i++) c.rect({b.x + b.w / 2 + i * 5 - 1, b.y + b.h / 2 - 1, 2, 2}, over ? t.accent : t.muted, 1);
    }
    // Occurrences of the word under the caret
    if (pi == activePane_ && e->cursors.size() == 1 && e->main().lo().line == e->main().hi().line) {
        Range w = e->main().hasSelection() ? e->main().range() : e->wordAt(head);
        std::string word = d.slice(w);
        if (word.size() > 1 && isWordByte(word[0])) {
            Finder f(word, {true, !e->main().hasSelection(), false});
            for (int l = first; l <= last; l++) {
                if (d.line(l).size() > 5000 || !shown(l)) continue;
                size_t a, z, at = 0;
                while (f.next(d.line(l), at, a, z)) {
                    if (!(l == w.start.line && (int)a == w.start.col)) pieces(l, (int)a, (int)z, [&](float x0, float x1, float y) { c.rect({x0 - 1, y + 2, x1 - x0 + 2, lineH_ - 4}, t.selection.alpha(0.55f), 4); });
                    at = z;
                }
            }
        }
    }
    // Search matches
    if (find_.open && find_.doc == &d) {
        auto it = std::lower_bound(find_.hits.begin(), find_.hits.end(), first, [](const Range& r, int l) { return r.end.line < l; });
        for (; it != find_.hits.end() && it->start.line <= last; ++it) if (shown(it->start.line)) pieces(it->start.line, it->start.col, it->end.col, [&](float x0, float x1, float y) { c.rect({x0 - 1, y + 2, x1 - x0 + 2, lineH_ - 4}, t.match, 4); });
    }
    // Selections
    auto cur = std::lower_bound(e->cursors.begin(), e->cursors.end(), first, [](const Cursor& k, int l) { return k.hi().line < l; });
    for (auto it = cur; it != e->cursors.end() && it->lo().line <= last; ++it) {
        if (!it->hasSelection()) continue;
        Pos a = it->lo(), z = it->hi();
        for (int l = std::max(a.line, first); l <= std::min(z.line, last); l++) {
            if (!shown(l)) continue;
            int from = l == a.line ? a.col : 0, to = l == z.line ? z.col : (int)d.line(l).size();
            float rest = l == z.line ? 0 : cell_ * 0.6f;  // the line break is selected too
            float ends = lineEnd(l).second;
            pieces(l, from, to, [&](float x0, float x1, float y) {
                if (y == ends) x1 += rest;
                if (x1 > x0) c.rect({x0, y, x1 - x0, lineH_}, pi == activePane_ ? t.selection : t.selection.alpha(0.6f), a.line == z.line ? 4 : 2);
            });
        }
    }
    // Matching brackets
    if (focused && !e->main().hasSelection()) {
        if (bracket_.doc != &d || bracket_.rev != d.revision || bracket_.at != head) {
            bracket_.doc = &d; bracket_.rev = d.revision; bracket_.at = head;
            Pos self;
            bracket_.b = e->matchBracket(head, &self);
            if (bracket_.b) bracket_.a = self; else bracket_.a.reset();
        }
        for (auto& b : {bracket_.a, bracket_.b}) if (b && b->line >= first && b->line <= last && shown(b->line)) { auto [x, y] = spot(b->line, b->col); c.frame({x - 0.5f, y + 2.5f, cell_ + 1, lineH_ - 5}, t.accent.alpha(0.65f), 3); }
    }
    // What plugins marked
    if (auto [i, fresh] = seen_.insert({&d, {first, last + 1}}); !fresh) i->second = {std::min(i->second.first, first), std::max(i->second.second, last + 1)};
    std::vector<PluginMark> plugged;
    eachHost([&](auto& h) { auto m = h.marks(d, first, last + 1); plugged.insert(plugged.end(), m.begin(), m.end()); });
    if (guests_) std::stable_sort(plugged.begin(), plugged.end(), [](auto& a, auto& b) { return a.line != b.line ? a.line < b.line : a.from < b.from; });
    auto markColour = [&](int k) { return plugColour(k); };
    for (auto& m : plugged) {
        if (m.kind == NIB_MARK_COLOUR || m.kind == NIB_MARK_GUTTER || m.kind > NIB_MARK_LINE || !shown(m.line) || d.line(m.line).size() > 20000) continue;
        Color col = markColour(m.colour);
        if (m.kind == NIB_MARK_LINE) { c.rect({textLeft, lineY(m.line), right - textLeft, tall(m.line)}, col.alpha(0.12f)); continue; }
        pieces(m.line, m.from, m.to, [&](float x, float x1, float y) {
        float w = x1 - x;
        if (m.kind == NIB_MARK_BACK) c.rect({x - 1.5f, y + 2, w + 3, lineH_ - 4}, col.alpha(0.18f), 4);
        else if (m.kind == NIB_MARK_UNDERLINE) c.line(x, y + lineH_ - 3, x + w, y + lineH_ - 3, col);
        else c.squiggle(x, y + rise + 4, w, col);
        });
    }
    // Text
    size_t nextMark = 0;
    int guide = 0;
    for (int l = first; l <= last; l++) {
        if (!shown(l)) { guide = 0; continue; }
        const std::string& str = d.line(l);
        float y = lineY(l), base = y + rise;
        size_t ws = str.find_first_not_of(" \t");
        if (ws != std::string::npos) guide = visualColumn(str, ws, tab);
        if (s.indentGuides) for (int g = tab; g < guide; g += tab) { float x = std::round(p.textX + g * cell_ - (float)sx) + 0.5f; c.line(x, y, x, y + tall(l), t.border.alpha(0.6f), 0.5f); }
        // A broken line is drawn from the first row to be seen to the last one. An unbroken one is a single row, cut at the sides.
        const auto [topRow, lowRow] = rowsOf(l);
        const auto& rows = e->wrap.rows(d, l);
        const bool broken = rows.size() > 1;
        int row = topRow, rowEnd = e->wrap.end(d, l, row), vcol = rows[row].cell;
        const size_t skip = rows[row].start, stop = e->wrap.end(d, l, lowRow);
        float x0 = p.textX + (rows[row].shift - rows[row].cell) * cell_ - (float)sx;
        base += row * lineH_;
        int vis0 = broken ? -1 : (int)(sx / cell_) - 2, vis1 = broken ? INT_MAX : int((sx + p.box.right() - p.textX) / cell_) + 2;
        while (nextMark < plugged.size() && plugged[nextMark].line < l) nextMark++;
        const size_t marksHere = nextMark;
        auto draw = [&](size_t b, size_t e2, Tok k, const Color* paint = nullptr) {
            int f = codeFont(k);
            Color col = paint ? *paint : t.syntax[(size_t)k];
            b = std::max(b, skip);
            const size_t whole = std::min(e2, stop);
            const Color usual = col;
            while (b < whole && vcol < vis1) {
                // Up to where a plugin's colour begins or ends
                while ((int)b >= rowEnd && row < lowRow) {
                    row++;
                    rowEnd = e->wrap.end(d, l, row);
                    x0 = p.textX + (rows[row].shift - rows[row].cell) * cell_ - (float)sx;
                    base += lineH_;
                }
                e2 = std::min(whole, (size_t)rowEnd);
                col = usual;
                for (size_t i = marksHere; i < plugged.size() && plugged[i].line == l; i++) {
                    auto& m = plugged[i];
                    if (m.kind != NIB_MARK_COLOUR) continue;
                    if ((size_t)m.from > b) { e2 = std::min(e2, (size_t)m.from); break; }
                    if ((size_t)m.to > b) { col = markColour(m.colour); e2 = std::min(e2, (size_t)m.to); }
                }
                if (str[b] == '\t') { vcol += tab - vcol % tab; b++; continue; }
                size_t n = b;
                int cells = 0;
                while (n < e2 && str[n] != '\t' && (cells < 160 || (unsigned char)str[n] >= 0x80)) {
                    if ((unsigned char)str[n] < 0x80 && (n + 1 >= str.size() || (unsigned char)str[n + 1] < 0x80)) { n++; cells++; }
                    else { size_t g = nextGrapheme(str, n); cells += graphemeCells(str, n, g); n = std::min(g, std::max(e2, n + 1)); }
                    if (cells > 400) break;
                }
                if (vcol + cells > vis0) c.grid(f, x0 + vcol * cell_, base, cell_, std::string_view(str).substr(b, n - b), col);
                vcol += cells;
                b = n;
            }
        };
        size_t at = 0;
        int depth = t.brackets.empty() ? 0 : d.bracketDepth(l);
        for (auto& k : d.tokens(l)) {
            if (vcol >= vis1 || (size_t)k.start >= stop) break;
            size_t b = std::min<size_t>(k.start, str.size()), z = std::min<size_t>(k.start + k.len, str.size());
            if (b > at) draw(at, b, Tok::Text);
            const Color* paint = nullptr;
            if (k.kind == Tok::Bracket && !t.brackets.empty() && b < str.size()) {
                bool opens = strchr("([{", str[b]);
                if (!opens && depth) depth--;
                paint = &t.brackets[depth % t.brackets.size()];
                if (opens) depth++;
            }
            if (z > std::max(at, b)) draw(std::max(at, b), z, k.kind, paint);
            at = std::max(at, z);
        }
        if (at < str.size()) draw(at, str.size(), Tok::Text);
        // Whitespace dots
        if (s.whitespace != "none" && (broken || str.size() < 3000) && !(d.view && strchr("TMFH", d.view->rows[l].kind))) {
            int v = rows[topRow].cell, at = topRow;
            for (size_t i = skip; i < stop;) {
                while (at < lowRow && (int)i >= rows[at + 1].start) at++;
                bool blank = str[i] == ' ' || str[i] == '\t';
                int w = str[i] == '\t' ? tab - v % tab : 1;
                size_t n = i + 1;
                if (!blank) { n = nextGrapheme(str, i); w = n == i + 1 ? 1 : graphemeCells(str, i, n); }
                bool show = blank && s.whitespace == "all";
                if (blank && !show) for (auto it = cur; it != e->cursors.end() && it->lo().line <= l; ++it) if (it->lo() <= Pos{l, (int)i} && Pos{l, (int)i} < it->hi()) { show = true; break; }
                if (show) {
                    float x = p.textX + (v - rows[at].cell + rows[at].shift) * cell_ - (float)sx, my = y + (at + 0.5f) * lineH_;
                    if (str[i] == ' ') c.rect({x + cell_ / 2 - 0.9f, my - 0.9f, 1.8f, 1.8f}, t.faint, 0.9f);
                    else c.line(x + 3, my, x + w * cell_ - 3, my, t.faint, 0.8f);
                }
                v += w; i = n;
            }
        }
    }
    // Problems: squiggles, plus the message at the end of the caret's line
    const Diagnostic* near = nullptr;
    auto colour = [&](Severity v) { return v == Severity::Error ? t.error : v == Severity::Warning ? t.warning : t.info; };
    for (auto& src : d.diagnostics) for (auto& g : src.second) {
        if (g.range.start.line <= head.line && head.line <= g.range.start.line && (!near || g.severity < near->severity)) near = &g;
        if (g.range.end.line < first || g.range.start.line > last || g.severity == Severity::Hint) continue;
        for (int l = std::max(first, g.range.start.line); l <= std::min(last, g.range.end.line); l++) {
            if (!shown(l)) continue;
            int a = l == g.range.start.line ? g.range.start.col : (int)std::min(d.line(l).find_first_not_of(" \t"), d.line(l).size()), z = l == g.range.end.line ? g.range.end.col : (int)d.line(l).size();
            pieces(l, a, z, [&](float x0, float x1, float y) { c.squiggle(x0, y + rise + 4, std::max(x1 - x0, cell_), colour(g.severity)); });
        }
    }
    if (near && !e->note.command && pi == activePane_ && head.line >= first && head.line <= last) {
        auto [ex, ey] = lineEnd(head.line);
        float x = std::max(ex + 3 * cell_, textLeft);
        std::string msg = near->message.substr(0, near->message.find('\n'));
        if (right - x > 90) { auto sm = c.metrics(fontSmall_); c.text(fontSmall_, x, ey + (lineH_ + sm.ascent - sm.descent) / 2, fit(c, fontSmall_, msg, right - x - 12), colour(near->severity).alpha(0.9f)); }
    }
    // Words of plugins after a line. Notes only show at the caret and under the pointer, unless there is a problem to tell.
    if (!plugged.empty()) {
        auto sm = c.metrics(fontSmall_);
        const int caretLine = pi == activePane_ ? head.line : -1, under = overText_ && p.code.has(mouse_.x, mouse_.y) && mouse_.y - p.code.y + sy < textHeight(*e) ? posAt(p, mouse_.x, mouse_.y).line : -1;
        int line = -1;
        float x = 0;
        for (auto& m : plugged) {
            const bool note = m.kind == NIB_MARK_NOTE;
            if ((!note && m.kind != NIB_MARK_END && m.kind != NIB_MARK_BUTTONS) || !shown(m.line) || m.text.empty()) continue;
            if (note && m.line != caretLine && m.line != under) continue;
            if (near && m.line == head.line) continue;
            auto [ex, ey] = lineEnd(m.line);
            if (line != m.line) x = std::max(ex + 4 * cell_, textLeft);
            line = m.line;
            if (right - x < 90) continue;
            const float by = ey + (lineH_ + sm.ascent - sm.descent) / 2;
            if (m.kind != NIB_MARK_BUTTONS) { x += c.text(fontSmall_, x, by, fit(c, fontSmall_, m.text, std::min(right - x - 12, 460.f)), markColour(m.colour).alpha(note ? 0.75f : 0.9f)) + 2 * cell_; continue; }
            int k = 0;
            for (auto& label : ::split(m.text, '\t')) {
                float w = c.measure(fontSmall_, label) + 14;
                Box b{x, ey + 2, w, lineH_ - 4};
                if (b.right() > right - 8) break;
                bool over = hot(b, [this, doc = e->doc, m, k](const Mouse&) { eachHost([&](auto& h) { h.touched(*doc, m, k); }); });
                c.rect(b, markColour(m.colour).alpha(over ? 0.3f : 0.15f), 5);
                c.text(fontSmall_, x + 7, by, label, over ? t.text : markColour(m.colour));
                x += w + 6;
                k++;
            }
        }
    }
    // Carets
    const auto* reader = keyReader();
    for (auto it = cur; it != e->cursors.end() && it->head.line <= last + 1; ++it) {
        if (it->head.line < first || it->head.line > last || !shown(it->head.line) || e->note.command) continue;
        auto [x, y] = spot(it->head.line, it->head.col);
        bool main = &*it == &e->cursors[e->primary];
        if (main && focused) {
            if (!marked_.empty()) {
                float w = visualColumn(marked_, marked_.size(), tab) * cell_;
                c.rect({x, y, w, lineH_}, t.currentLine);
                c.grid(fontCode_[0], x, y + rise, cell_, marked_, t.text);
                c.line(x, y + lineH_ - 3, x + w, y + lineH_ - 3, t.accent);
                x += w;
            }
            caret_ = {x, y, 2, lineH_};
        }
        if (!focused || !active_) { c.rect({x - 1, y + 2, 2, lineH_ - 4}, t.faint, 1); continue; }
        if (!blinkOn_) continue;
        const std::string& style = pluginCaret_ && reader && reader->readsKeys(d) ? kCarets[pluginCaret_] : s.cursorStyle;
        if (style == "block" && pluginCaret_ && it->anchor < it->head) {  // on the last letter that is chosen, not behind it
            if (it->head.col) x = spot(it->head.line, (int)prevGrapheme(d.line(it->head.line), it->head.col)).first;
        }
        if (style == "block") c.rect({x, y + 1, cell_, lineH_ - 2}, t.cursor.value_or(t.accent).alpha(0.55f), 2);
        else if (style == "underline") c.rect({x, y + lineH_ - 3, cell_, 2}, t.cursor.value_or(t.accent));
        else c.rect({x - 1, y + 2, 2, lineH_ - 4}, t.cursor.value_or(t.accent), 1);
    }
    c.popClip();
    // Gutter
    float gx = p.box.x + left;
    bool stops = false;
    eachHost([&](auto& h) { stops |= !h.gutter().empty(); });
    const bool inGutter = mouseIn_ && mouse_.x > p.box.x && mouse_.x < textLeft + 5 && mouse_.y > p.code.y && mouse_.y < p.code.bottom();
    const std::vector<int>* ends = !note && !d.view && s.folding && (s.foldingControls == "always" || (s.foldingControls == "mouseover" && inGutter)) ? &e->foldable() : nullptr;
    for (int l = first; l <= last; l++) {
        if (!shown(l)) continue;
        float y = lineY(l);
        if (d.view) {
            auto& r = d.view->rows[l];
            if (s.lineNumbers != "off")
                for (auto& [no, end] : {std::pair<int, int>{r.oldNo, digits}, {r.newNo, 2 * digits + 1}})
                    if (no) { std::string n = std::to_string(no); c.grid(fontCode_[0], gx + (end - (int)n.size()) * cell_, y + rise, cell_, n, r.kind == ' ' ? t.faint : t.muted); }
            if (r.kind == '+' || r.kind == '-') c.grid(fontCode_[0], gx + gutter - 20, y + rise, cell_, r.kind == '+' ? "+" : "\u2212", r.kind == '+' ? t.added : t.deleted);
            continue;
        }
        if (names > 0) for (auto& k : plugged) if (k.line == l && k.kind == NIB_MARK_BESIDE) {
            // One label per run of lines that say the same
            bool over = hot({gx, y, names - 14, tall(l)}, [this, doc = e->doc, k](const Mouse&) { eachHost([&](auto& h) { h.touched(*doc, k, 0); }); });
            if (l != first && std::any_of(plugged.begin(), plugged.end(), [&](auto& o) { return o.line == l - 1 && o.kind == k.kind && o.text == k.text; })) continue;
            auto sm = c.metrics(fontSmall_);
            auto words = ::split(k.text, '\t');
            words.resize(std::max<size_t>(words.size(), 2));
            float w = c.measure(fontSmall_, words[1]), base = y + (lineH_ + sm.ascent - sm.descent) / 2;
            c.text(fontSmall_, gx, base, fit(c, fontSmall_, words[0], names - 30 - w), over ? t.text : t.muted);
            c.text(fontSmall_, gx + names - 14 - w, base, words[1], t.faint);
            c.line(gx, y, gx + names - 14, y, t.border.alpha(0.6f), 0.5f);
        }
        if (s.lineNumbers != "off" && !note) {
            std::string n = std::to_string(s.lineNumbers == "relative" && l != head.line ? std::abs(l - head.line) : l + 1);
            Color col = l == head.line && pi == activePane_ ? t.muted : t.faint;
            c.grid(fontCode_[0], gx + gutter - 24 - n.size() * cell_, y + rise, cell_, n, col);
        }
        if (const bool closed = folded(l); closed || (ends && (*ends)[l] > l)) {
            const float x = gx + gutter - 6.5f, m = y + lineH_ / 2;
            bool over = hot({x - 5, y, 11, lineH_}, [this, pi, l, closed](const Mouse&) { activePane_ = pi; if (auto* x = editor()) x->foldLine(l, !closed); touch(); });
            Color col = over ? t.text : closed ? t.accent : t.muted;
            if (closed) { c.line(x - 1.5f, m - 3.5f, x + 2, m, col); c.line(x + 2, m, x - 1.5f, m + 3.5f, col); }
            else { c.line(x - 3.5f, m - 1.5f, x, m + 2, col); c.line(x, m + 2, x + 3.5f, m - 1.5f, col); }
        }
        if (stops && !note) {
            const bool set = std::any_of(plugged.begin(), plugged.end(), [&](auto& m) { return m.line == l && m.kind == NIB_MARK_DOT; });
            bool over = hot({gx - 5, y, 17, lineH_}, [this, pi, l](const Mouse&) { activePane_ = pi; if (auto* x = editor()) for (auto* h : {plugins_.get(), guests_.get()}) if (h && !h->gutter().empty()) { h->gutterClicked(*x->doc, l); break; } });
            if (over && !set) c.rect({gx - 1, y + (lineH_ - 10) / 2, 10, 10}, t.error.alpha(0.4f), 5);
        }
        for (auto& m : plugged) if (m.line == l && m.kind == NIB_MARK_DOT) c.rect({gx - 1, y + (lineH_ - 10) / 2, 10, 10}, markColour(m.colour), 5);
        for (auto& m : plugged) if (m.line == l && m.kind == NIB_MARK_GUTTER) {  // a little flag
            float w = 7, h = 10, x = note ? p.textX - 26 : gx, top = y + (lineH_ - h) / 2;
            c.rect({x, top, w, h}, markColour(m.colour), 2);
        }
        for (auto& m : plugged) if (m.line == l && (m.kind == NIB_MARK_BAR || m.kind == NIB_MARK_GONE)) {
            float x = note ? p.textX - 12 : gx + gutter - 15;
            hot({x - 4, y, 11, tall(l)}, [this, pi, l](const Mouse&) {
                activePane_ = pi;
                if (!editor()) return;
                resetHover();
                hover_.at = {l, 0};
                eachHost([&](auto& h) { h.hover(*editor()->doc, {l, 0}, hover_.seq, true); });
            });
            if (m.kind == NIB_MARK_GONE) c.rect({x - 1, y - 2, 7, 3}, markColour(m.colour), 1.5f);
            else c.rect({x, y, 3, tall(l)}, markColour(m.colour), 1);
        }
    }
    c.popClip();

    // Scrollbar with marks for problems and changes
    float content = (float)textHeight(*e);
    if (content > p.code.h) {
        Box track{p.box.right() - 11, p.code.y + 4, 9, p.code.h - 8};
        auto mark = [&](int l, Color col) { c.rect({track.x + 2, track.y + track.h * (float)(lineTop(*e, l) / content), 5, 2}, col, 1); };
        int lastMark = -10;
        auto bar = [&](int l, int k) { if (std::abs(l - lastMark) * track.h / lines >= 1.5f) { mark(l, markColour(k).alpha(0.7f)); lastMark = l; } };
        eachHost([&](auto& h) { h.bars(d, bar); });
        if (d.view) for (int l = 0; l < (int)d.view->rows.size(); l++) if (char k = d.view->rows[l].kind; k == '+' || k == '-') bar(l, k == '+' ? NIB_ADDED : NIB_REMOVED);
        for (auto* g : d.allDiagnostics()) if (g->severity <= Severity::Warning) mark(g->range.start.line, colour(g->severity));
        float th = std::max(28.f, track.h * p.code.h / (content + p.code.h)), ty = track.y + (track.h - th) * (float)(sy / std::max(1.0, maxY));
        bool over = hot(track, [this, pi, th](const Mouse&) {
            drag_ = Drag::Scrollbar; dragPane_ = pi; dragCell_ = th;
        }, false);
        c.rect({track.x + 2, ty, 5, th}, t.faint.alpha(over || drag_ == Drag::Scrollbar ? 0.8f : 0.35f), 2.5f);
    }
    bool blocked = false;
    for (auto& h : lastHots_) if (h.layer > 0 && h.box.has(mouse_.x, mouse_.y)) blocked = true;
    if (mouseIn_ && !blocked && p.code.has(mouse_.x, mouse_.y) && mouse_.x > textLeft && mouse_.x < p.box.right() - 12) {
        overText_ = true;
        if (note) {
            auto [l, row] = rowAtY(*e, mouse_.y - p.code.y + sy);
            float y = lineY(l) + row * lineH_;
            overText_ = shown(l) && mouse_.y >= y - 8 && mouse_.y < y + lineH_ + 8;
        }
    }
    drawTabs(c, pi);
}

// ---------------------------------------------------------------- panels

void App::drawTree(Canvas& c) {
    auto& t = theme();
    float w = std::min(250.f, width_ * 0.35f);
    Box b{kGap - (1 - tree_.anim) * (w + 30), kTitle, w, height_ - kTitle - kGap};
    const std::string there = remote::host(root_);
    float rowH = 26, head = there.empty() ? 38 : 56, content = tree_.rows.size() * rowH + 8;
    float maxS = std::max(0.f, content - (b.h - head));
    card(c, b, 12, [this, maxS](float, float dy) { tree_.scroll = std::clamp(tree_.scroll + dy, 0.f, maxS); });
    if (focus_ == Focus::Tree && follow_) {
        float y = tree_.sel * rowH;
        if (y < tree_.scroll) tree_.scroll = y;
        else if (y + rowH + 8 > tree_.scroll + b.h - head) tree_.scroll = y + rowH + 8 - (b.h - head);
    }
    tree_.scroll = std::clamp(tree_.scroll, 0.f, maxS);
    auto m = c.metrics(fontUi_);
    const float icons = sideIcons(c, b.right() - 38, b.y + 9, false);
    c.text(fontUiBold_, b.x + 16, b.y + 24, fit(c, fontUiBold_, root_.substr(root_.rfind('/') + 1), icons - 4 - b.x - 16), t.text);
    if (!there.empty()) {
        const auto s = remote::state(there);
        Box r{b.x + 8, b.y + 32, b.w - 16, 20};
        const bool over = hot(r, [this](const Mouse&) { run("remote.menu"); });
        if (over) c.rect(r, t.currentLine, 6);
        c.rect({b.x + 16, r.y + 7, 6, 6}, s == remote::State::On ? t.added : s == remote::State::Connecting ? t.warning : t.error, 3);
        c.text(fontSmall_, b.x + 28, b.y + 46, fit(c, fontSmall_, (remote::container(there).empty() ? "SSH: " : "Container: ") + remote::shown(there) + (s == remote::State::On ? "" : s == remote::State::Connecting ? " \u2026" : ", not connected"), b.w - 48), over ? t.text : t.muted);
    }
    Box plus{b.right() - 34, b.y + 9, 22, 22};
    bool po = hot(plus, [this](const Mouse&) { focus_ = Focus::Tree; run("explorer.newFile"); });
    if (po) c.rect(plus, t.currentLine, 6);
    float px = plus.x + 11, py = plus.y + 11;
    c.line(px - 4.5f, py, px + 4.5f, py, po ? t.text : t.muted); c.line(px, py - 4.5f, px, py + 4.5f, po ? t.text : t.muted);
    Box area{b.x + 1, b.y + head, b.w - 2, b.h - head - 6};
    hot(area, [this](const Mouse&) { focus_ = Focus::Tree; tree_.picked.clear(); }, false);
    hots_.back().menu = [this] { fileMenu(root_); };
    tree_.card = b; tree_.area = area;
    c.pushClip(area);
    std::string cur = editor() ? editor()->doc->path : "";
    auto picked = [&](int i) { return focus_ == Focus::Tree && i >= 0 && i < (int)tree_.rows.size() && (tree_.picked.empty() ? i == tree_.sel : tree_.picked.count(tree_.rows[i].path) > 0); };
    if (focus_ == Focus::Tree) {  // rows chosen next to each other are one block
        int i = std::min((int)(tree_.scroll / rowH), (int)tree_.rows.size());
        while (picked(i - 1)) i--;
        for (; i < (int)tree_.rows.size() && area.y + i * rowH - tree_.scroll < area.bottom(); i++) if (picked(i)) {
            int from = i;
            while (picked(i + 1)) i++;
            Box k{b.x + 7, area.y + from * rowH - tree_.scroll, b.w - 14, (i + 1 - from) * rowH};
            c.rect(k, t.selection, 7);
            c.frame(k, t.accent.alpha(0.6f), 7);
        }
    }
    for (int i = std::max(0, int(tree_.scroll / rowH)); i < (int)tree_.rows.size(); i++) {
        float y = area.y + i * rowH - tree_.scroll;
        if (y > area.bottom()) break;
        auto& r = tree_.rows[i];
        Box row{b.x + 7, y, b.w - 14, rowH};
        Box vis{row.x, std::max(row.y, area.y), row.w, std::min(row.bottom(), area.bottom()) - std::max(row.y, area.y)};
        bool over = hot(vis, [this, i](const Mouse& m) {
            // Opens on release, because the press may start a drag.
            const bool had = focus_ == Focus::Tree, more = m.shift || m.cmd;
            focus_ = Focus::Tree;
            auto r = tree_.rows[i];
            const bool among = tree_.picked.count(r.path);
            if (!more && !among) { tree_.picked.clear(); tree_.anchor = r.path; tree_.sel = i; }
            auto items = among ? fileTargets() : std::vector<std::string>{r.path};
            grab(m, items.size() > 1 ? std::to_string(items.size()) + " items" : nameOf(items[0]), nullptr, "", [this, path = r.path, m, had] { clickTree(path, m, had); });
            for (auto& p : items) if (dnd_.path.empty() && !isDir(p)) dnd_.path = p;
            dnd_.items = std::move(items);
        });
        hots_.back().menu = [this, path = r.path] { fileMenu(path); };
        if ((over || r.path == cur) && !picked(i)) c.rect(row, t.currentLine, 7);
        float x = b.x + 18 + r.depth * 14, my = y + rowH / 2;
        if (r.dir) {
            Color k = t.muted;
            if (r.open) { c.line(x - 1, my - 1.5f, x + 2.5f, my + 2, k); c.line(x + 2.5f, my + 2, x + 6, my - 1.5f, k); }
            else { c.line(x + 1, my - 3.5f, x + 4.5f, my, k); c.line(x + 4.5f, my, x + 1, my + 3.5f, k); }
        }
        bool dirty = false, err = false;
        const float faded = fileClip_.cut && std::any_of(fileClip_.paths.begin(), fileClip_.paths.end(), [&](auto& p) { return r.path == p || startsWith(r.path, p + "/"); }) ? 0.45f : 1;
        if (!r.dir) if (auto d = findDoc(r.path)) { dirty = d->dirty(); for (auto& s : d->diagnostics) for (auto& g : s.second) err |= g.severity == Severity::Error; }
        auto mark = fileMark_.find(r.path);
        Color changed = mark == fileMark_.end() ? t.muted : plugColour(mark->second.first);
        if (mark != fileMark_.end() && !r.dir && !dirty) if (auto& l = mark->second.second; !l.empty()) c.text(fontSmall_, row.right() - 8 - c.measure(fontSmall_, l), y + (rowH + m.ascent - m.descent) / 2, l, changed);
        c.text(fontUi_, x + 14, y + (rowH + m.ascent - m.descent) / 2, fit(c, fontUi_, r.name, row.right() - x - 30), (err ? t.error : mark != fileMark_.end() ? changed : r.path == cur ? t.text : r.name[0] == '.' ? t.faint : r.dir ? t.text.alpha(0.9f) : t.muted).alpha(faded));
        if (dirty) c.rect({row.right() - 14, my - 3, 6, 6}, t.accent, 3);
    }
    c.popClip();
    layer_--;
}
void App::drawProblems(Canvas& c) {
    auto& t = theme();
    float h = std::clamp(height_ * 0.26f, 120.f, 260.f);
    float x = work_.x + kGap;
    Box b{x, height_ - (h + kGap) * problems_.anim, work_.right() - x - kGap, h};
    std::vector<std::pair<std::shared_ptr<Document>, const Diagnostic*>> all;
    for (auto& d : docs()) for (auto* g : d->allDiagnostics()) all.push_back({d, g});
    float rowH = 26, head = 36, maxS = std::max(0.f, all.size() * rowH + 8 - (h - head));
    card(c, b, 12, [this, maxS](float, float dy) { problems_.scroll = std::clamp(problems_.scroll + dy, 0.f, maxS); });
    problems_.sel = std::clamp(problems_.sel, 0, std::max(0, (int)all.size() - 1));
    if (focus_ == Focus::Problems && follow_) {
        float y = problems_.sel * rowH;
        if (y < problems_.scroll) problems_.scroll = y; else if (y + rowH > problems_.scroll + h - head) problems_.scroll = y + rowH - (h - head);
    }
    problems_.scroll = std::clamp(problems_.scroll, 0.f, maxS);
    c.text(fontUiBold_, b.x + 16, b.y + 23, all.empty() ? "No problems in open files" : std::to_string(all.size()) + (all.size() == 1 ? " problem" : " problems"), t.text);
    Box x2{b.right() - 32, b.y + 8, 20, 20};
    bool xo = hot(x2, [this](const Mouse&) { problems_.open = false; focus_ = Focus::Editor; });
    if (xo) c.rect(x2, t.currentLine, 6);
    closeIcon(c, x2, t.muted);
    Box area{b.x + 1, b.y + head, b.w - 2, h - head - 6};
    auto m = c.metrics(fontUi_);
    c.pushClip(area);
    for (int i = std::max(0, int(problems_.scroll / rowH)); i < (int)all.size(); i++) {
        float y = area.y + i * rowH - problems_.scroll;
        if (y > area.bottom()) break;
        auto [d, g] = all[i];
        Box row{b.x + 7, y, b.w - 14, rowH};
        Box vis{row.x, std::max(row.y, area.y), row.w, std::min(row.bottom(), area.bottom()) - std::max(row.y, area.y)};
        bool over = hot(vis, [this, i](const Mouse&) { problems_.sel = i; focus_ = Focus::Problems; listKey("enter"); });
        if (focus_ == Focus::Problems && i == problems_.sel) c.rect(row, t.selection, 7); else if (over) c.rect(row, t.currentLine, 7);
        Color k = g->severity == Severity::Error ? t.error : g->severity == Severity::Warning ? t.warning : t.info;
        c.rect({b.x + 18, y + rowH / 2 - 3, 6, 6}, k, 3);
        float base = y + (rowH + m.ascent - m.descent) / 2;
        std::string where = placeName(*d, g->range.start.line), src = g->source + (g->code.empty() ? "" : " " + g->code);
        float rw = c.measure(fontSmall_, src);
        c.text(fontSmall_, row.right() - 10 - rw, base, src, focus_ == Focus::Problems && i == problems_.sel ? t.muted : t.faint);
        float lw = c.text(fontUi_, b.x + 34, base, where, t.muted);
        std::string msg = g->message;
        std::replace(msg.begin(), msg.end(), '\n', ' ');
        c.text(fontUi_, b.x + 34 + lw + 14, base, fit(c, fontUi_, msg, row.right() - rw - 30 - (b.x + 48 + lw)), t.text);
    }
    c.popClip();
    layer_--;
}
bool App::shellsBusy() const {
    return std::any_of(term_.tabs.begin(), term_.tabs.end(), [](auto& v) { return !v.t->exited && v.t->busy(); });
}
Screen::Link App::terminalLink(int i, const Mouse& m) const {
    auto& v = term_.tabs[i];
    if (!v.grid.has(m.x, m.y)) return {};
    auto& s = v.t->screen;
    return s.linkAt((int)std::floor((m.y - v.grid.y - v.scroll) / term_.line) + (int)s.history.size(), (int)((m.x - v.grid.x) / term_.cell));
}
void App::openLink(const std::string& url, const std::string& host) {
    std::string scheme = lower(url.substr(0, url.find(':')));
    if (scheme == "http" || scheme == "https") {
        std::string out = scheme;
        for (unsigned char ch : url.substr(scheme.size())) {
            static const char* hex = "0123456789ABCDEF";
            if (ch > ' ' && ch < 0x7F && ch != '"') out += (char)ch; else { out += '%'; out += hex[ch >> 4]; out += hex[ch & 15]; }
        }
        opened_ = out;
        platform_.openUrl(out);
    } else if (startsWith(url, "file://")) {
        // Some name the computer first: file://host/path. Files open here and are never run.
        size_t at = url.find('/', 7);
        std::string file = at == std::string::npos ? "" : uriToPath("file://" + url.substr(at));
        auto slash = [](char ch) { return ch == '/' || ch == '\\'; };
        while (file.size() > 1 && slash(file[0]) && slash(file[1])) file.erase(0, 1);  // never the computer of someone else
        opened_ = file;
        if (!host.empty() && !file.empty()) { file = remote::outer(host, file); if (isDir(file)) return toast(relative(file) + " is a folder"); }
        if (isDir(file)) platform_.reveal(file); else if (fileExists(file)) openFile(file); else toast((file.empty() ? url : file) + " was not found");
    } else toast("Only links to web pages and files can be opened");
}
bool App::reports(int i) const {
    // One that was killed cannot take its request back, and the shell would print what it is sent.
    if (i < 0 || !config_.settings.terminalMouse) return false;
    auto& v = term_.tabs[i];
    return v.t->screen.mouseMode && v.scroll < 1 && (v.t->screen.altActive || v.t->busy());
}
bool App::reportMouse(int i, Screen::MouseEvent e, int button, const Mouse& m) {
    auto& v = term_.tabs[i];
    auto& s = v.t->screen;
    Pos cell{std::clamp((int)std::floor((m.y - v.grid.y) / term_.line), 0, s.rows - 1), std::clamp((int)std::floor((m.x - v.grid.x) / term_.cell), 0, s.cols - 1)};
    if (e == Screen::MouseEvent::Move && cell == report_.cell && report_.shell.lock() == v.t) return false;
    report_.shell = v.t;
    report_.cell = cell;
    std::string out = s.mouse(e, button, cell.col, cell.line, m.alt, m.ctrl && button != 2);  // Control makes a right click of a left one
    if (!out.empty()) v.t->write(out);
    return !out.empty();
}
void App::scrollTerminal(int i, float dy) {
    if (i < 0) return;
    auto& v = term_.tabs[i];
    if (v.t->screen.mouseMode > 9 && !mouse_.shift && reports(i)) {
        static float acc = 0;
        acc += dy;
        Mouse m = mouse_;
        m.alt = m.ctrl = false;
        for (; std::fabs(acc) >= term_.line; acc -= acc > 0 ? term_.line : -term_.line) reportMouse(i, Screen::MouseEvent::Press, acc > 0 ? 65 : 64, m);
    } else if (v.t->screen.altActive) {  // full screen programs scroll with the arrow keys
        static float acc = 0;
        acc += dy;
        std::string k = v.t->screen.appCursor ? "\x1bO" : "\x1b[";
        while (std::fabs(acc) >= term_.line) { v.t->write(k + (acc > 0 ? "B" : "A")); acc -= acc > 0 ? term_.line : -term_.line; }
    } else v.scroll = std::clamp(v.scroll - dy, 0.f, v.t->screen.history.size() * term_.line);
}
// The text of a terminal, in its panel or pane.
void App::drawScreen(Canvas& c, int index, Box g, Color back) {
    auto& t = theme();
    auto& v = term_.tabs[index];
    Screen& s = v.t->screen;
    const bool mine = index == term_.active;
    const float cw = term_.cell, lh = term_.line;
    v.grid = g;
    const bool over = hot(g, [this, shell = v.t.get()](const Mouse& ms) {
        int i = terminalIndex(shell);
        if (i < 0) return;
        term_.active = i;
        focus_ = Focus::Terminal;
        auto& v = term_.tabs[i];
        // Before the program gets the click, which has no use for one on a link
        if (ms.cmd && !ms.alt) if (auto link = terminalLink(i, ms); !link.url.empty()) return openLink(link.url, term_.tabs[i].host);
        if (!ms.shift && reports(i)) {
            v.sel.reset();
            reportMouse(i, Screen::MouseEvent::Press, 0, ms);
            report_.button = 0;
            drag_ = Drag::Report;
            return;
        }
        Box g = v.grid;
        Pos p = {int(std::floor((ms.y - g.y - v.scroll) / term_.line)) + (int)v.t->screen.history.size(), std::max(0, int((ms.x - g.x) / term_.cell + 0.5f))};
        p.line = std::clamp(p.line, 0, v.t->screen.lineTotal() - 1);
        drag_ = Drag::Terminal;
        dragAnchor_ = p;
        v.sel.reset();
        if (ms.clicks == 2) {
            auto& r = v.t->screen.lineAt(p.line);
            int a = std::min(int((ms.x - g.x) / term_.cell), (int)r.size() - 1), z = a;
            auto solid = [&](int i) { return i >= 0 && i < (int)r.size() && !(r[i].ch.empty() && r[i].width) && r[i].ch != "\"" && r[i].ch != "'" && r[i].ch != "(" && r[i].ch != ")"; };
            while (solid(a - 1) && solid(a)) a--;
            while (solid(z)) z++;
            v.sel = {{p.line, a}, {p.line, z}};
        }
    }, false);
    hots_.back().shell = v.t.get();
    c.pushClip({g.x - 4, g.y, g.w + 8, g.h + 4});
    auto fm = c.metrics(fontTerm_[0]);
    float rise = std::round((lh + fm.ascent - fm.descent) / 2);
    auto colour = [&](int k, Color def) -> Color {
        if (k < 0) return def;
        if (k & 0x1000000) return {(k >> 16 & 255) / 255.f, (k >> 8 & 255) / 255.f, (k & 255) / 255.f, 1};
        if (k < 16) return t.ansi[k];
        if (k < 232) { k -= 16; auto f = [](int x) { return x ? (55 + 40 * x) / 255.f : 0.f; }; return {f(k / 36), f(k / 6 % 6), f(k % 6), 1}; }
        float g = (8 + (k - 232) * 10) / 255.f;
        return {g, g, g, 1};
    };
    v.scroll = std::clamp(v.scroll, 0.f, s.history.size() * lh);
    int total = s.lineTotal(), hist = (int)s.history.size();
    int from = std::max(0, hist - (int)std::ceil(v.scroll / lh));
    for (int l = from; l < total; l++) {
        float y = g.y + (l - hist) * lh + v.scroll;
        if (y > g.bottom()) break;
        const Row& r = s.lineAt(l);
        if (v.sel) {
            auto [a, z] = *v.sel;
            if (z < a) std::swap(a, z);
            if (l >= a.line && l <= z.line) { float x0 = l == a.line ? a.col * cw : 0, x1 = l == z.line ? z.col * cw : g.w; c.rect({g.x + x0, y, x1 - x0, lh}, t.selection); }
        }
        for (size_t i = 0; i < r.size();) {
            const TermCell& k = r[i];
            size_t e = i;
            std::string str;
            while (e < r.size() && r[e].fg == k.fg && r[e].bg == k.bg && r[e].attr == k.attr) { if (r[e].width) str += r[e].ch.empty() ? " " : r[e].ch; e++; }
            Color fg = colour((k.attr & TermCell::Bold) && k.fg >= 0 && k.fg < 8 ? k.fg + 8 : k.fg, t.text), bg = colour(k.bg, back);
            bool fill = k.bg >= 0;
            // Programs that only set the background count on white or black text, which may be hard to read on this theme's colours.
            if (fill && k.fg < 0) {
                auto light = [](Color c) { return 0.299f * c.r + 0.587f * c.g + 0.114f * c.b; };
                if (std::fabs(light(bg) - light(t.background)) > std::fabs(light(bg) - light(fg))) fg = t.background;
            }
            if (k.attr & TermCell::Inverse) { std::swap(fg, bg); fill = true; }
            if (k.attr & TermCell::Dim) fg = fg.alpha(0.6f);
            float x0 = g.x + i * cw;
            if (fill) c.rect({x0, y, (e - i) * cw, lh}, bg);
            if (str.find_first_not_of(' ') != std::string::npos) c.grid(fontTerm_[((k.attr & TermCell::Bold) ? 1 : 0) + ((k.attr & TermCell::Italic) ? 2 : 0)], x0, y + rise, cw, str, fg);
            if (k.attr & TermCell::Underline) c.line(x0, y + rise + 2.5f, x0 + (e - i) * cw, y + rise + 2.5f, fg, 1);
            if (k.attr & TermCell::Strike) c.line(x0, y + lh / 2, x0 + (e - i) * cw, y + lh / 2, fg, 1);
            i = e;
        }
    }
    if (s.cursorVisible) {
        float x0 = g.x + s.cx * cw, y = g.y + s.cy * lh + v.scroll;
        bool on = mine && focus_ == Focus::Terminal && active_;
        if (on) caret_ = {x0, y, 2, lh};
        if (!marked_.empty() && on) { c.rect({x0, y, visualColumn(marked_, marked_.size(), 8) * cw, lh}, t.currentLine); c.grid(fontTerm_[0], x0, y + rise, cw, marked_, t.text); }
        else if (!on) c.frame({x0, y, cw, lh}, t.muted, 2);
        else if (blinkOn_) c.rect({x0, y, cw, lh}, t.cursor.value_or(t.accent).alpha(0.6f), 2);
    }
    if (over && drag_ == Drag::None) if (auto link = terminalLink(index, mouse_); !link.url.empty()) {
        const bool ready = mouse_.cmd && !mouse_.alt;
        for (auto& p : link.parts) {
            float y = std::round(g.y + (p.line - hist) * lh + v.scroll + rise + 2.5f);
            c.line(g.x + p.from * cw, y, g.x + p.to * cw, y, ready ? t.accent : t.muted, ready ? 1.5f : 1.f);
        }
        if (ready) hand_ = true;
        if (ready && link.marked) {  // where it really leads
            auto m = c.metrics(fontSmall_);
            std::string to = fit(c, fontSmall_, link.url, std::max(60.f, g.w - 24));
            float w = c.measure(fontSmall_, to) + 16, y = g.y + (link.parts[0].line - hist) * lh + v.scroll - 26;
            for (auto& p : link.parts) if (y < g.y) y = g.y + (p.line + 1 - hist) * lh + v.scroll + 4;
            Box b{std::clamp(mouse_.x - w / 2, g.x, std::max(g.x, g.right() - w)), y, w, 22};
            c.rect(b, t.panel, 6);
            c.frame(b, t.border, 6);
            c.text(fontSmall_, b.x + 8, b.y + (b.h + m.ascent - m.descent) / 2, to, t.text);
        }
    }
    c.popClip();
}
void App::drawTerminal(Canvas& c, Dock dock) {
    auto& t = theme();
    const int front = frontTerminal(dock);
    if (front < 0) return;
    auto& pn = panel(dock);
    const float size = panelSize(dock);
    const bool below = dock == Dock::Bottom;
    Box b = below ? Box{work_.x + kGap, height_ - (size + kGap) * pn.anim, work_.w - 2 * kGap, size}
        : Box{dock == Dock::Left ? work_.x - size : width_ - (size + kGap) * pn.anim, kTitle, size, height_ - kTitle - kGap};
    const float h = b.h;
    pn.box = b;
    Screen& s = term_.tabs[front].t->screen;
    card(c, b, 12, [this, dock](float, float dy) { scrollTerminal(frontTerminal(dock), dy); });
    float tx = b.x + 10;
    auto m = c.metrics(fontUi_);
    // Taking a name moves that terminal, taking the row beside the names moves all of this panel.
    auto take = [this](const Mouse& m, int i, bool all) {
        if (i >= (int)term_.tabs.size()) return;
        auto& tb = term_.tabs[i];
        term_.active = i;
        focus_ = Focus::Terminal;
        grab(m, tb.t->screen.title.empty() ? tb.t->name : tb.t->screen.title, nullptr, "", nullptr);
        dnd_.term = tb.t;
        dnd_.all = all;
    };
    hot({b.x, b.y, b.w, 38}, [take, front](const Mouse& m) { take(m, front, true); }, false);
    for (int i = 0; i < (int)term_.tabs.size(); i++) {
        if (term_.tabs[i].dock != dock) continue;
        std::string n = term_.tabs[i].t->screen.title.empty() ? term_.tabs[i].t->name : term_.tabs[i].t->screen.title;
        n = fit(c, fontUi_, n, 180);
        float w = c.measure(fontUi_, n) + 38;
        if (tx + w > b.right() - 70) break;
        Box tb{tx, b.y + 7, w, 24};
        bool over = hot(tb, [take, i](const Mouse& m) { take(m, i, false); });
        if (i == front) c.rect(tb, t.currentLine, 7);
        c.text(fontUi_, tx + 12, tb.y + (24 + m.ascent - m.descent) / 2, n, i == front ? t.text : t.muted);
        Box cx{tb.right() - 21, tb.y + 4, 16, 16};
        if (over) { bool xo = hot(cx, [this, i](const Mouse&) { closeTerminal(i); }); if (xo) c.rect(cx, t.border, 5); closeIcon(c, cx, t.muted); }
        tx += w + 4;
    }
    Box plus{b.right() - 58, b.y + 8, 22, 22}, hide{b.right() - 34, b.y + 8, 22, 22};
    if (hot(plus, [this](const Mouse&) { newTerminal(); })) c.rect(plus, t.currentLine, 6);
    float px = plus.x + 11, py = plus.y + 11;
    c.line(px - 4.5f, py, px + 4.5f, py, t.muted); c.line(px, py - 4.5f, px, py + 4.5f, t.muted);
    if (hot(hide, [this](const Mouse&) { toggleTerminal(); })) c.rect(hide, t.currentLine, 6);
    closeIcon(c, hide, t.muted);

    float cw = term_.cell, lh = term_.line;
    Box g{b.x + 16, b.y + 38, b.w - 28, h - 46};
    pn.grid = g;
    const bool sizing = drag_ == Drag::Panel;
    if (pn.anim > 0.99f && (work_.w > 60 || !below)) for (auto& tb : term_.tabs) if (tb.dock == dock) {
        int cols = int(g.w / cw), rows = int(g.h / lh);
        if (sizing && s.history.size() > 1500) cols = tb.t->screen.cols;  // breaking many lines again waits until the mouse is released
        if (cols != tb.t->screen.cols) tb.sel.reset();
        tb.t->resize(cols, rows);
    }
    drawScreen(c, front, g, t.panel);
    // The edge towards the text changes the size.
    Box edge = below ? Box{b.x + 12, b.y - 6, b.w - 24, 11} : Box{dock == Dock::Left ? b.right() - 5 : b.x - 6, b.y + 12, 11, b.h - 24};
    bool held = sizing && divider_ == (int)dock;
    bool over = hot(edge, [this, dock, b](const Mouse& m) {
        if (m.clicks >= 2) { panel(dock).size = 0; return; }  // the usual size again
        drag_ = Drag::Panel;
        divider_ = (int)dock;
        held_ = dock == Dock::Bottom ? b.y - m.y : dock == Dock::Right ? b.x - m.x : b.right() - m.x;
    }, false);
    if (held || (over && drag_ == Drag::None)) {
        resize_ = below ? 2 : 1;
        Color col = t.accent.alpha(0.7f);
        if (below) c.line(b.x + 14, b.y, b.right() - 14, b.y, col, held ? 2.f : 1.5f);
        else { float x = dock == Dock::Left ? b.right() : b.x; c.line(x, b.y + 14, x, b.bottom() - 14, col, held ? 2.f : 1.5f); }
    }
    layer_--;
}
void App::drawPill(Canvas& c) {
    auto* e = editor();
    if (!e) return;
    auto& t = theme();
    struct Part { std::string text; Color col; std::string cmd; };
    std::vector<Part> parts;
    int errs = 0, warns = 0;
    for (auto& d : docs()) for (auto* g : d->allDiagnostics()) { errs += g->severity == Severity::Error; warns += g->severity == Severity::Warning; }
    if (!pending_.empty()) parts.push_back({keyLabel(pending_) + " \u2026", t.accent, ""});
    if (std::string h = remote::host(e->doc->path); !h.empty()) parts.push_back({fit(c, fontSmall_, remote::shown(h), 120), remote::state(h) == remote::State::On ? t.muted : t.error, "remote.menu"});
    if (errs) parts.push_back({std::to_string(errs) + (errs == 1 ? " error" : " errors"), t.error, "workbench.actions.view.problems"});
    if (warns) parts.push_back({std::to_string(warns) + (warns == 1 ? " warning" : " warnings"), t.warning, "workbench.actions.view.problems"});
    for (auto& [plugin, text] : statuses_) {
        auto s = std::find_if(sides_.begin(), sides_.end(), [&, plugin = plugin](auto& x) { return x->plugin == plugin; });
        parts.push_back({fit(c, fontSmall_, text, 150), t.muted, s == sides_.end() ? "" : (*s)->command});
    }
    if (!e->doc->binary && isSvg(e->doc->path)) parts.push_back({e->pic.on ? "Edit as Text" : "Show Picture", t.accent, "picture.toggleSource"});
    if (e->pic.on) {
        if (std::string note = pictureNote(*e->doc); !note.empty()) parts.push_back({note, t.muted, ""});
        parts.push_back({std::to_string((int)std::lround(e->pic.shown * 100)) + "%", t.text, "workbench.action.zoomReset"});
    }
    if (e->doc->notebook) {
        std::string k = kernelState(*e->doc);
        parts.push_back({k == "off" ? "Not Running" : k == "starting" ? "Starting \u2026" : k == "busy" ? "Running" : "Ready", k == "busy" || k == "starting" ? t.accent : t.muted, "notebook.kernelMenu"});
    }
    if (!e->doc->view && !e->pic.on) parts.push_back({e->doc->lang->name + (e->doc->lang->id == "python" && !infos_[e->doc.get()].python.empty() ? " " + infos_[e->doc.get()].python : ""), t.muted, "workbench.action.editor.changeLanguageMode"});
    int sel = 0;
    if (e->cursors.size() == 1 && e->main().hasSelection() && e->main().hi().line - e->main().lo().line < 5000) { std::string s = e->doc->slice(e->main().range()); for (size_t i = 0; i < s.size(); i = nextGrapheme(s, i)) sel++; }
    Pos h = e->main().head;
    if (!e->drawn()) parts.push_back({e->cursors.size() > 1 ? std::to_string(e->cursors.size()) + " cursors" : e->doc->view && e->doc->view->graph ? std::to_string(h.line + 1) + " of " + std::to_string(e->doc->lineCount()) + (e->doc->view->graph->more ? "+" : "") : e->doc->notebook ? "Cell " + std::to_string(cellIndex(*e) + 1) + " of " + std::to_string(e->doc->cells().size()) : std::to_string(h.line + 1) + ":" + std::to_string(visualColumn(e->doc->line(h.line), h.col, e->opt.tabSize) + 1) + (sel ? " (" + std::to_string(sel) + ")" : ""), t.text, "workbench.action.gotoLine"});
    float w = 16;
    for (auto& p : parts) w += c.measure(fontSmall_, p.text) + 16;
    float bh = 28;
    Box b{work_.right() - w - 20, work_.bottom() - bh - 12, w, bh};
    c.shadow({b.x, b.y + 2, b.w, b.h}, t.shadow.alpha(0.5f), bh / 2, 10);
    c.rect(b, t.panel, bh / 2);
    c.frame(b, t.border, bh / 2);
    layer_++;
    hots_.push_back({b, layer_, [](const Mouse&) {}, nullptr, false});
    auto m = c.metrics(fontSmall_);
    float x = b.x + 8, base = b.y + (bh + m.ascent - m.descent) / 2;
    for (auto& p : parts) {
        float pw = c.measure(fontSmall_, p.text) + 16;
        if (!p.cmd.empty() && hot({x, b.y, pw, bh}, [this, cmd = p.cmd](const Mouse&) { run(cmd); })) c.rect({x + 1, b.y + 4, pw - 2, bh - 8}, t.currentLine, 8);
        c.text(fontSmall_, x + 8, base, p.text, p.col);
        x += pw;
    }
    layer_--;
}

// ---------------------------------------------------------------- overlays

void App::drawPalette(Canvas& c) {
    auto& t = theme();
    layer_ += 5;
    // Clicking anywhere else closes the palette.
    hots_.push_back({{0, 0, width_, height_}, layer_, [this](const Mouse&) { closePalette(true); }, [](float, float) {}, false});
    float w = std::min(620.f, width_ - 60), rowH = 30, top = std::max(56.f, height_ * 0.11f), fieldH = 48;
    bool titled = !pal_.title.empty();
    float headH = fieldH + (titled ? 18 : 0);
    int maxRows = std::clamp(int((height_ - top - headH - 60) / rowH), 3, 12), n = (int)pal_.shown.size(), rows = std::min(n, maxRows);
    bool none = n == 0 && pal_.mode != PMode::Prompt;
    float listH = rows ? rows * rowH + 10 : none ? 40 : 0;
    Box b{(width_ - w) / 2, top, w, headH + listH};
    float maxS = std::max(0.f, (n - rows) * rowH);
    card(c, b, 14, [this, maxS](float, float dy) { pal_.scroll = std::clamp(pal_.scroll + dy, 0.f, maxS); });
    if (titled) c.text(fontSmall_, b.x + 20, b.y + 23, fit(c, fontSmall_, pal_.title, w - 40), t.muted);
    const char* hint = pal_.mode == PMode::Files ? (root_.empty() ? "Go to a recent file, or type > for commands" : "Go to file, or type > for commands, / for your own, @ for symbols, : for a line") : pal_.mode == PMode::Themes ? "Choose a theme" : pal_.mode == PMode::Language ? "Choose a language" : pal_.mode == PMode::Places ? pal_.other ? "Filter, or type another one" : "Filter" : "";
    drawField(c, *pal_.input, {b.x + 20, b.y + headH - fieldH + 8, w - 40, fieldH - 16}, hint, focus_ == Focus::Palette, Focus::Palette);
    if (none) c.text(fontUi_, b.x + 20, b.y + headH + 18, pal_.mode == PMode::Files && indexing_ ? "Reading the folder\u2026" : "Nothing matches", t.faint);
    if (rows) {
        c.line(b.x + 1, b.y + headH, b.right() - 1, b.y + headH, t.border, 0.75f);
        pal_.sel = std::clamp(pal_.sel, 0, n - 1);
        static int lastSel = -1;
        if (pal_.sel != lastSel) {  // follow keyboard selection, leave wheel scrolling alone
            float y = pal_.sel * rowH;
            if (y < pal_.scroll) pal_.scroll = y; else if (y + rowH > pal_.scroll + rows * rowH) pal_.scroll = y + rowH - rows * rowH;
            lastSel = pal_.sel;
        }
        pal_.scroll = std::clamp(pal_.scroll, 0.f, maxS);
        Box area{b.x + 1, b.y + headH + 5, w - 2, rows * rowH};
        auto m = c.metrics(fontUi_);
        c.pushClip(area);
        for (int i = std::max(0, int(pal_.scroll / rowH)); i < n; i++) {
            float y = area.y + i * rowH - pal_.scroll;
            if (y > area.bottom()) break;
            auto& it = pal_.shown[i];
            Box row{b.x + 7, y, w - 14, rowH};
            Box vis{row.x, std::max(row.y, area.y), row.w, std::min(row.bottom(), area.bottom()) - std::max(row.y, area.y)};
            bool over = hot(vis, [this, i](const Mouse&) { pal_.sel = i; focus_ = Focus::Palette; listKey("enter"); });
            if (i == pal_.sel) c.rect(row, t.selection, 8); else if (over) c.rect(row, t.currentLine, 8);
            float base = y + (rowH + m.ascent - m.descent) / 2, rw = 0;
            if (!it.right.empty()) { std::string k = keyLabel(it.right); rw = c.measure(fontSmall_, k) + 14; c.text(fontSmall_, row.right() - rw, base, k, t.muted); }
            float lw = std::min(c.measure(fontUi_, it.label), row.w - 30 - rw - (it.detail.empty() ? 0 : 110));
            drawHits(c, fontUi_, b.x + 20, base, it.label, it.hits, t.text, t.accent, lw + 1);
            if (!it.detail.empty()) c.text(fontSmall_, b.x + 20 + lw + 12, base, fit(c, fontSmall_, it.detail, row.right() - rw - 14 - (b.x + 32 + lw)), t.muted);
        }
        c.popClip();
    }
    layer_ -= 6;
}
void App::drawFind(Canvas& c) {
    auto& t = theme();
    auto& p = pane();
    float w = std::min(430.f, p.box.w - 24), rowH = 40;
    Box b{p.box.right() - w - 18, p.code.y + 6, w, rowH * (find_.replace ? 2 : 1)};
    layer_ += 2;
    card(c, b, 12);
    bool bad = find_.regexError;
    std::string count;
    if (!find_.query->doc->line(0).empty()) {
        int at = 0;
        auto it = std::lower_bound(find_.hits.begin(), find_.hits.end(), p.current()->main().lo(), [](const Range& r, Pos q) { return r.start < q; });
        if (it != find_.hits.end() && it->start == p.current()->main().lo() && it->end == p.current()->main().hi()) at = int(it - find_.hits.begin()) + 1;
        count = bad ? "bad pattern" : find_.hits.empty() ? "none" : (at ? std::to_string(at) + " of " : "") + std::to_string(find_.hits.size());
    }
    float bx = b.right() - 10;
    auto btn = [&](const char* label, bool on, bool FindOptions::*f) { bx -= 28; toggle(c, {bx, b.y + 8, 26, 24}, label, on, [this, f] { find_.opt.*f = !(find_.opt.*f); updateFind(false); }); };
    btn(".*", find_.opt.regex, &FindOptions::regex); btn("ab", find_.opt.wholeWord, &FindOptions::wholeWord); btn("Aa", find_.opt.matchCase, &FindOptions::matchCase);
    float cw = c.measure(fontSmall_, count);
    auto m = c.metrics(fontSmall_);
    c.text(fontSmall_, bx - cw - 8, b.y + (rowH + m.ascent - m.descent) / 2, count, bad || (find_.hits.empty() && !count.empty()) ? t.error : t.muted);
    drawField(c, *find_.query, {b.x + 16, b.y + 6, bx - cw - 20 - b.x - 16, rowH - 12}, "Find", focus_ == Focus::Find, Focus::Find);
    if (find_.replace) {
        c.line(b.x + 1, b.y + rowH, b.right() - 1, b.y + rowH, t.border, 0.75f);
        float r = b.right() - 10;
        toggle(c, {r - 34, b.y + rowH + 8, 34, 24}, "All", false, [this] { run("editor.action.replaceAll"); });
        toggle(c, {r - 78, b.y + rowH + 8, 42, 24}, "Next", false, [this] { run("editor.action.replaceOne"); });
        drawField(c, *find_.with, {b.x + 16, b.y + rowH + 6, r - 90 - b.x - 16, rowH - 12}, "Replace with", focus_ == Focus::Replace, Focus::Replace);
    }
    layer_ -= 3;
}
void App::drawSearch(Canvas& c) {
    auto& t = theme();
    layer_ += 3;
    hots_.push_back({{0, 0, width_, height_}, layer_, [this](const Mouse&) { search_.open = false; focus_ = Focus::Editor; }, [](float, float) {}, false});
    float w = std::min(820.f, width_ - 60), top = 56, headH = search_.replace ? 88 : 48, rowH = 25;
    const float fieldH = 32;
    Box b{(width_ - w) / 2, top, w, height_ - top - 48};
    // Rows: one header per file, then its hits.
    struct R { int hit; bool header; };
    std::vector<R> rows;
    int filesN = 0;
    for (int i = 0; i < (int)search_.hits.size(); i++) {
        if (!i || search_.hits[i].path != search_.hits[i - 1].path) { rows.push_back({i, true}); filesN++; }
        rows.push_back({i, false});
    }
    bool typed = !search_.query->doc->line(0).empty();
    if (!typed) b.h = headH;
    else if (rows.empty()) b.h = headH + 44;
    else b.h = std::min(b.h, headH + 36 + rows.size() * rowH + 10);
    float viewH = b.h - headH - 40, maxS = std::max(0.f, rows.size() * rowH - viewH);
    card(c, b, 14, [this, maxS](float, float dy) { search_.scroll = std::clamp(search_.scroll + dy, 0.f, maxS); });
    float bx = b.right() - 12;
    auto btn = [&](const char* label, bool on, bool FindOptions::*f) { bx -= 28; toggle(c, {bx, b.y + 12, 26, 24}, label, on, [this, f] { search_.opt.*f = !(search_.opt.*f); startSearch(); }); };
    btn(".*", search_.opt.regex, &FindOptions::regex); btn("ab", search_.opt.wholeWord, &FindOptions::wholeWord); btn("Aa", search_.opt.matchCase, &FindOptions::matchCase);
    drawField(c, *search_.query, {b.x + 20, b.y + 8, bx - b.x - 32, fieldH}, "Search in " + root_.substr(root_.rfind('/') + 1), focus_ == Focus::Search, Focus::Search);
    if (search_.replace) {
        c.line(b.x + 1, b.y + 46, b.right() - 1, b.y + 46, t.border, 0.75f);
        toggle(c, {b.right() - 12 - 78, b.y + 55, 78, 24}, "Replace All", false, [this] { run("search.action.replaceAll"); });
        drawField(c, *search_.with, {b.x + 20, b.y + 51, w - 130, fieldH}, "Replace with", focus_ == Focus::SearchReplace, Focus::SearchReplace);
    }
    if (typed) {
        c.line(b.x + 1, b.y + headH, b.right() - 1, b.y + headH, t.border, 0.75f);
        int n = (int)search_.hits.size();
        std::string sum = !search_.title.empty() ? search_.title : n ? std::to_string(n) + (n >= 5000 ? "+" : "") + (n == 1 ? " result in " : " results in ") + std::to_string(filesN) + (filesN == 1 ? " file" : " files") : search_.running ? "Searching\u2026" : "No results";
        if (search_.busy) sum = "Replacing\u2026";
        else if (!search_.note.empty()) sum = search_.note + (n ? ".  " + sum : "");
        float right = b.right() - 12;
        toggle(c, {right - 60, b.y + headH + 7, 60, 24}, "Replace", search_.replace, [this] { search_.replace = !search_.replace; focus_ = search_.replace ? Focus::SearchReplace : Focus::Search; });
        right -= 66;
        if (!search_.note.empty() && !replaced_.empty()) { toggle(c, {right - 46, b.y + headH + 7, 46, 24}, "Undo", false, [this] { undoReplaced(); }); right -= 52; }
        c.text(fontSmall_, b.x + 20, b.y + headH + 24, fit(c, fontSmall_, sum, right - b.x - 30), search_.title.empty() ? t.muted : t.error);
    }
    if (!rows.empty()) {
        static int lastSel = -1;
        search_.sel = std::clamp(search_.sel, 0, (int)search_.hits.size() - 1);
        if (search_.sel != lastSel) {
            lastSel = search_.sel;
            for (size_t i = 0; i < rows.size(); i++) if (!rows[i].header && rows[i].hit == search_.sel) {
                float y = i * rowH;
                if (y - rowH < search_.scroll) search_.scroll = std::max(0.f, y - rowH); else if (y + rowH > search_.scroll + viewH) search_.scroll = y + rowH - viewH;
            }
        }
        search_.scroll = std::clamp(search_.scroll, 0.f, maxS);
        Box area{b.x + 1, b.y + headH + 34, w - 2, viewH};
        c.pushClip(area);
        // Only a row under the mouse, or the chosen one, has buttons
        auto actions = [&](float y, const char* label, std::function<bool(const SearchHit&)> which) {
            float bw = c.measure(fontSmall_, label) + 14, x = b.right() - 14 - 24;
            Box drop{x, y + 2, 22, rowH - 4}, swap{x - bw - 2, y + 2, bw, rowH - 4};
            if (y < area.y || y + rowH > area.bottom()) return b.right() - 14;
            if (hot(drop, [this, which](const Mouse&) {
                for (auto& h : search_.hits) if (which(h)) search_.dropped.push_back(h);
                std::erase_if(search_.hits, which);
                touch();
            })) c.rect(drop, t.border, 5);
            closeIcon(c, drop, t.muted);
            toggle(c, swap, label, false, [this, which] {
                std::vector<SearchHit> v;
                for (auto& h : search_.hits) if (which(h)) v.push_back(h);
                replaceFound(v, false);
            });
            return swap.x - 6;
        };
        const Finder found(search_.query->doc->text(), search_.opt);
        const std::string with = search_.with->doc->text();
        auto m = c.metrics(fontUi_), cm = c.metrics(fontCode_[0]);
        for (size_t i = std::max(0, int(search_.scroll / rowH)); i < rows.size(); i++) {
            float y = area.y + i * rowH - search_.scroll;
            if (y > area.bottom()) break;
            auto& h = search_.hits[rows[i].hit];
            if (rows[i].header) {
                size_t sl = h.path.rfind('/');
                float x = b.x + 20 + c.text(fontUiBold_, b.x + 20, y + (rowH + m.ascent - m.descent) / 2, sl == std::string::npos ? h.path : h.path.substr(sl + 1), t.text);
                if (search_.replace && mouseIn_ && Box{b.x, y, w, rowH}.has(mouse_.x, mouse_.y)) actions(y, "Replace in File", [path = h.path](const SearchHit& x) { return x.path == path; });
                if (sl != std::string::npos) c.text(fontSmall_, x + 10, y + (rowH + m.ascent - m.descent) / 2, h.path.substr(0, sl), t.muted);
                continue;
            }
            int idx = rows[i].hit;
            Box row{b.x + 7, y, w - 14, rowH};
            Box vis{row.x, std::max(row.y, area.y), row.w, std::min(row.bottom(), area.bottom()) - std::max(row.y, area.y)};
            bool over = hot(vis, [this, idx](const Mouse&) { search_.sel = idx; focus_ = Focus::Search; listKey("enter"); });
            if (idx == search_.sel) c.rect(row, t.selection, 7); else if (over) c.rect(row, t.currentLine, 7);
            float end = row.right();
            if (search_.replace && (over || idx == search_.sel || (mouseIn_ && vis.has(mouse_.x, mouse_.y)))) end = actions(y, "Replace", [h](const SearchHit& x) { return x.path == h.path && x.line == h.line && x.start == h.start; });
            float base = y + (rowH + cm.ascent - cm.descent) / 2;
            std::string ln = std::to_string(h.line + 1);
            c.grid(fontCode_[0], b.x + 60 - ln.size() * cell_, base, cell_, ln, idx == search_.sel ? t.muted : t.faint);
            std::string text = h.text;
            size_t lead = std::min(text.find_first_not_of(" \t"), text.size());
            int len = h.end - h.start;
            size_t at = std::min<size_t>(h.start - h.offset, text.size());
            lead = std::min(lead, at);
            std::string show = text.substr(lead);
            std::replace(show.begin(), show.end(), '\t', ' ');
            int maxCols = std::max(8, int((end - b.x - 80) / cell_));
            if (search_.replace) {  // what goes and what comes
                size_t a, z;
                std::vector<std::pair<int, int>> groups;
                std::string next = with;
                if (search_.opt.regex && found.next(text, at, a, z, &groups) && a == at) next = found.expand(with, text, groups);
                for (size_t k = 0; (k = next.find('\n', k)) != next.npos; k += 3) next.replace(k, 1, "\u23ce");
                std::replace(next.begin(), next.end(), '\t', ' ');
                at -= lead;
                size_t stop = std::min(at + len, show.size());
                int col = 0;
                auto part = [&](const std::string& s, const Color* back, bool gone) {
                    std::string v = s.substr(0, byteFromVisual(s, maxCols - col, 4));
                    if (v.empty()) return;
                    float x = b.x + 76 + col * cell_, wide = visualColumn(v, v.size(), 4) * cell_;
                    if (back) c.rect({x, y + 3, wide, rowH - 6}, back->alpha(0.28f), 3);
                    c.grid(fontCode_[0], x, base, cell_, v, gone ? t.muted : t.text);
                    if (gone) c.line(x, y + rowH / 2, x + wide, y + rowH / 2, t.muted);
                    col += visualColumn(v, v.size(), 4);
                };
                part(show.substr(0, at), nullptr, false);
                part(show.substr(at, stop - at), &t.deleted, true);
                part(next, &t.added, false);
                part(show.substr(stop), nullptr, false);
                continue;
            }
            size_t cut = byteFromVisual(show, maxCols, 4);
            show.resize(cut);
            at -= lead;
            if (at < show.size()) { float x0 = b.x + 76 + visualColumn(show, at, 4) * cell_, x1 = b.x + 76 + visualColumn(show, std::min(at + len, show.size()), 4) * cell_; c.rect({x0 - 1, y + 3, x1 - x0 + 2, rowH - 6}, t.match, 3); }
            c.grid(fontCode_[0], b.x + 76, base, cell_, show, t.text);
        }
        c.popClip();
    }
    layer_ -= 4;
}
void App::drawSuggest(Canvas& c) {
    auto& t = theme();
    auto& p = pane();
    auto* e = editor();
    if (caret_.y + lineH_ < p.code.y || caret_.y > p.code.bottom()) return;
    float rowH = 25, w = 200;
    int n = (int)sug_.shown.size(), rows = std::min(n, 9);
    for (int i = 0; i < std::min(n, 60); i++) {
        auto& x = sug_.all[sug_.shown[i]];
        w = std::max(w, 66 + (float)visualColumn(x.label, x.label.size(), 4) * cell_ + (x.detail.empty() ? 0 : std::min(200.f, c.measure(fontSmall_, x.detail)) + 18));
    }
    w = std::min(w, 520.f);
    float h = rows * rowH + 10;
    float x = p.textX + spotOf(*e, e->doc->clamp(sug_.start)).first - (float)e->scrollX - 40;
    x = std::clamp(x, 8.f, std::max(8.f, width_ - w - 10));
    float y = caret_.y + lineH_ + 5;
    if (y + h > height_ - 8 && caret_.y - h - 5 > 0) y = caret_.y - h - 5;
    float maxS = (n - rows) * rowH;
    layer_ += 2;
    card(c, {x, y, w, h}, 10, [this, maxS](float, float dy) { sug_.scroll = std::clamp(sug_.scroll + dy, 0.f, maxS); });
    static int lastSel = -1;
    if (sug_.sel != lastSel) {
        lastSel = sug_.sel;
        float sy = sug_.sel * rowH;
        if (sy < sug_.scroll) sug_.scroll = sy; else if (sy + rowH > sug_.scroll + rows * rowH) sug_.scroll = sy + rowH - rows * rowH;
    }
    sug_.scroll = std::clamp(sug_.scroll, 0.f, std::max(0.f, maxS));
    Box area{x + 1, y + 5, w - 2, rows * rowH};
    c.pushClip(area);
    auto m = c.metrics(fontCode_[0]);
    for (int i = std::max(0, int(sug_.scroll / rowH)); i < n; i++) {
        float ry = area.y + i * rowH - sug_.scroll;
        if (ry > area.bottom()) break;
        auto& it = sug_.all[sug_.shown[i]];
        Box row{x + 5, ry, w - 10, rowH};
        bool over = hot(row, [this, i](const Mouse&) { sug_.sel = i; acceptSuggestion(); });
        if (i == sug_.sel) c.rect(row, t.selection, 6); else if (over) c.rect(row, t.currentLine, 6);
        float base = ry + (rowH + m.ascent - m.descent) / 2;
        Tok k = Tok::Text;
        const char* tag = "abc";
        switch (it.kind) {
            case 2: case 3: case 4: k = Tok::Function; tag = "fn"; break;
            case 5: case 10: k = Tok::Key; tag = "fld"; break;
            case 6: k = Tok::Text; tag = "var"; break;
            case 7: case 8: case 22: case 13: case 25: k = Tok::Type; tag = "typ"; break;
            case 9: k = Tok::Preproc; tag = "mod"; break;
            case 14: k = Tok::Keyword; tag = "key"; break;
            case 12: case 20: case 21: k = Tok::Constant; tag = "val"; break;
            case 15: k = Tok::Preproc; tag = "snp"; break;
            case 17: case 19: tag = "file"; break;
        }
        c.text(fontSmall_, x + 13, base, tag, t.syntax[(size_t)k].alpha(0.75f));
        float lx = x + 41;
        int maxCols = int((w - 60) / cell_);
        std::string label = it.label.substr(0, byteFromVisual(it.label, maxCols, 4));
        c.grid(fontCode_[0], lx, base, cell_, label, t.text);
        for (int hi : it.hits) if (hi < (int)label.size()) c.grid(fontCode_[0], lx + visualColumn(label, hi, 4) * cell_, base, cell_, std::string_view(label).substr(hi, 1), t.accent);
        float used = lx + visualColumn(label, label.size(), 4) * cell_ + 14, room = x + w - 12 - used;
        if (!it.detail.empty() && room > 30) { std::string dt = fit(c, fontSmall_, it.detail, room); c.text(fontSmall_, x + w - 12 - c.measure(fontSmall_, dt), base, dt, t.muted); }
    }
    c.popClip();
    layer_ -= 3;
}
void App::drawHover(Canvas& c) {
    auto& t = theme();
    auto& p = pane();
    auto* e = editor();
    Pos at = e->doc->clamp(hover_.at);
    auto [spotX, spotY] = spotOf(*e, at);
    float ax = p.textX + spotX - (float)e->scrollX, ay = p.code.y + (float)(spotY - e->scrollY);
    if (ay < p.code.y - lineH_ || ay > p.code.bottom()) return;
    struct L { std::string s; Color col; bool code; };
    std::vector<L> lines, below;
    float maxW = std::min(560.f, width_ - 40), w = 0;
    auto wrap = [&](const std::string& text, Color col, bool code) {
        for (auto& para : ::split(text, '\n')) {
            std::string rest = para;
            do {
                int f = code ? fontCode_[0] : fontUi_;
                size_t n = rest.size();
                if (c.measure(f, rest) > maxW - 28) {
                    size_t good = 0;
                    for (size_t i = 0; i < rest.size() && i < 400; i = nextGrapheme(rest, i)) {
                        if (c.measure(f, rest.substr(0, i)) > maxW - 28) break;
                        if (rest[i] == ' ' || !good) good = i;
                        n = i;
                    }
                    if (good > 8 && rest[good] == ' ') n = good;
                    n = std::max<size_t>(n, 1);
                }
                lines.push_back({rest.substr(0, n), col, code});
                rest = n < rest.size() ? rest.substr(rest[n] == ' ' ? n + 1 : n) : "";
            } while (!rest.empty() && lines.size() < 22);
            if (lines.size() >= 22) { lines.push_back({"\u2026", t.muted, false}); return; }
        }
    };
    const Preview* pv = nullptr;
    if (auto i = previews_.find(hover_.preview); i != previews_.end()) pv = &i->second;
    if (pv && pv->busy) wrap("Rendering\u2026", t.muted, false);
    if (pv && !pv->busy && !pv->error.empty()) wrap(pv->error, t.error, false);
    for (auto& g : hover_.diags) wrap(g.message + (g.source.empty() ? "" : "  (" + g.source + (g.code.empty() ? "" : " " + g.code) + ")"), g.severity == Severity::Error ? t.error : g.severity == Severity::Warning ? t.warning : t.info, false);
    if (!hover_.text.empty()) { if (!lines.empty()) lines.push_back({"", t.text, false}); wrap(hover_.text, t.text, true); }
    struct Act { std::string label; std::function<void()> f; };
    std::vector<Act> acts;
    if (!hover_.diags.empty() && provider(*e->doc, "codeActionProvider")) acts.push_back({"Quick fix  " + keyLabel(keyFor("editor.action.quickFix")), [this] { if (auto* x = editor()) { x->setCursor(hover_.at); quickFix(); } }});
    if (!hover_.cards.empty()) {
        // Built like the text above, then set apart with a line.
        std::swap(lines, below);
        for (auto& [plugin, all] : hover_.cards) for (auto& k : all) {
            if (k.kind == NIB_PART_BUTTON) acts.push_back({k.text, [this, plugin = plugin, id = k.id, doc = e->doc] { eachHost([&](auto& h) { h.tell(plugin, NIB_CARD, id, 0, "", doc.get(), hover_.at); }); }});
            else if (k.flags & NIB_PART_CODE) lines.push_back({k.text, plugColour(k.colour), true});
            else wrap(k.text, plugColour(k.colour), false);
        }
        std::swap(lines, below);
    }
    for (auto& l : below) w = std::max(w, c.measure(l.code ? fontCode_[0] : fontUi_, l.s));
    float actW = 0;
    for (auto& k : acts) actW += c.measure(fontSmall_, k.label) + 22;
    w = std::min(std::max(w, actW - 8), maxW - 28);
    for (auto& l : lines) w = std::max(w, c.measure(l.code ? fontCode_[0] : fontUi_, l.s));
    float lh = 20, low = acts.empty() ? 0 : below.size() * lh + 28, h = lines.size() * lh + 20, iw = 0, ih = 0, pad = 0;
    if (pv && pv->image) {
        float fit = std::min({1.f, (std::min(720.f, width_ - 40) - 40) / pv->w, std::max(120.f, height_ * 0.55f) / pv->h});
        iw = pv->w * fit; ih = pv->h * fit;
        pad = pv->paper ? 8 : 0;
        w = std::max(w, iw + 2 * pad);
        h += ih + 2 * pad + (lines.empty() ? 0 : 8);
    }
    float split = lines.empty() && iw == 0 ? 0 : 13;
    if (low > 0) h += low + split;
    w += 28;
    float y = ay - h - 4;
    if (y < 8) y = ay + lineH_ + 4;
    y = std::max(8.f, std::min(y, height_ - h - 8));
    if (hover_.x >= 0) ax = hover_.x;
    float x = std::clamp(ax - 14, 8.f, std::max(8.f, width_ - w - 10));
    layer_ += 2;
    card(c, {x, y, w, h}, 10);
    hover_.box = {x, y, w, h};
    auto m = c.metrics(fontUi_);
    float top = y + 10;
    if (iw > 0) {
        Box at{x + 14 + pad, top + pad, iw, ih};
        if (pad) c.rect(at.inset(-pad), {1, 1, 1, 1}, 5);  // drawings are made for white paper
        c.image(pv->image, at);
        top += ih + 2 * pad + 8;
    }
    for (size_t i = 0; i < lines.size(); i++) c.text(lines[i].code ? fontCode_[0] : fontUi_, x + 14, top + i * lh + (lh + m.ascent - m.descent) / 2, lines[i].s, lines[i].col);
    if (low > 0) {
        float b = y + h - 10 - low;
        if (split > 0) c.line(x + 14, b - 7, x + w - 14, b - 7, t.border, 0.75f);
        c.pushClip({x + 8, b, w - 16, low + 4});
        for (size_t i = 0; i < below.size(); i++) c.text(below[i].code ? fontCode_[0] : fontUi_, x + 14, b + i * lh + (lh + m.ascent - m.descent) / 2, below[i].s, below[i].col);
        auto sm = c.metrics(fontSmall_);
        float bx = x + 8, by = b + below.size() * lh + 6;
        for (auto& k : acts) {
            float bw = c.measure(fontSmall_, k.label) + 12;
            bool over = hot({bx, by, bw, 22}, [this, f = k.f](const Mouse&) { hover_.open = false; f(); });
            if (over) c.rect({bx, by, bw, 22}, t.currentLine, 6);
            c.text(fontSmall_, bx + 6, by + (22 + sm.ascent - sm.descent) / 2, k.label, over ? t.text : t.muted);
            bx += bw + 10;
        }
        c.popClip();
    }
    layer_ -= 3;
}
void App::drawToast(Canvas& c) {
    toast_.anim = approach(toast_.anim, toast_.until > 0 ? 1 : 0, 16);
    if (toast_.anim <= 0.01f) return;
    auto& t = theme();
    float maxW = std::min(720.f, width_ - 60);
    std::string s = fit(c, fontUi_, toast_.text, maxW - 48);
    float w = c.measure(fontUi_, s) + 48, h = 38;
    Box b{(width_ - w) / 2, height_ - (h + 26) * toast_.anim, w, h};
    layer_ += 8;
    card(c, b, 12);
    hot(b, [this](const Mouse&) { bool open = toast_.error && !config_.problems.empty() && startsWith(toast_.text, config_.problems[0]); toast_.until = 0; if (open) openFile(startsWith(toast_.text, "keybindings") ? config_.keysPath() : config_.settingsPath()); });
    auto m = c.metrics(fontUi_);
    c.rect({b.x + 16, b.y + h / 2 - 3, 6, 6}, toast_.error ? t.error : t.accent, 3);
    c.text(fontUi_, b.x + 32, b.y + (h + m.ascent - m.descent) / 2, s, t.text);
    layer_ -= 9;
}

// ---------------------------------------------------------------- mouse

bool App::inTitleBar(float x, float y) const {
    if (y > kTitle) return false;
    for (auto& h : lastHots_) if (h.down && h.box.has(x, y)) return false;
    return true;
}
void App::mouseDown(const Mouse& m) {
    mouse_ = m; mouseIn_ = true;
    blinkFrom_ = now_; blinkOn_ = true;
    pending_.clear();
    hoverGen_++;
    drag_ = Drag::None;
    dnd_ = {};
    touch();
    const Hot* best = nullptr;
    for (auto& h : lastHots_) if (h.down && h.box.has(m.x, m.y) && (!best || h.layer >= best->layer)) best = &h;
    if (best) {
        if (m.right) {
            if (int i = best->shell ? terminalIndex(best->shell) : -1; !best->menu && !m.shift && reports(i)) {
                term_.active = i;
                focus_ = Focus::Terminal;
                reportMouse(i, Screen::MouseEvent::Press, 2, m);
                reportMouse(i, Screen::MouseEvent::Release, 2, m);
            }
            // Asked for once this event is over, because the menu waits for its own answer.
            if (best->menu) platform_.after(0, [f = best->menu, a = alive()] { if (!a.expired()) f(); });
            return;
        }
        if (best->layer < 2 || !sug_.open) closeSuggest();
        auto f = best->down;
        f(m);
        if (drag_ == Drag::Scrollbar) mouseDrag(m);
        return;
    }
    closeSuggest();
    hover_.open = false;
    for (int i = 0; i < (int)panes_.size(); i++) {
        auto& p = panes_[i];
        if (!p.code.has(m.x, m.y)) continue;
        if (i != activePane_) { activePane_ = i; find_.rev = -1; updateTitle(); }
        focus_ = Focus::Editor;
        auto* e = p.current();
        if (!e || m.right) return;
        e->note.command = false;
        dragPane_ = i;
        Pos at = posAt(p, m.x, m.y);
        dragAnchor_ = at;
        dragCell_ = cellAt(p, m.x);
        if (m.cmd && !m.alt) { e->setCursor(at); definition(at); return; }
        if (m.clicks == 2 && e->doc->view) { openFromView(at.line); return; }
        if (m.shift && m.alt) { drag_ = Drag::Column; dragAnchor_ = e->main().anchor; dragCell_ = spotOf(*e, dragAnchor_).first / cell_; mouseDrag(m); return; }
        if (m.x < p.textX - 6 || m.clicks >= 3) {  // gutter or triple click selects lines
            drag_ = Drag::Line;
            if (m.shift) at = std::min(at, e->main().anchor);
            e->select({{at.line, 0}, at.line + 1 < e->doc->lineCount() ? Pos{at.line + 1, 0} : e->doc->clamp({at.line, 1 << 30})});
            return;
        }
        if (m.alt) { e->addCursor(Cursor::at(at)); drag_ = Drag::Text; return; }
        if (m.clicks == 2) { drag_ = Drag::Word; dragRange_ = e->wordAt(at); e->select(dragRange_); return; }
        e->setCursor(at, m.shift);
        drag_ = Drag::Text;
        return;
    }
}
void App::mouseDrag(const Mouse& m) {
    mouse_ = m;
    touch();
    if (drag_ == Drag::None) return;
    if (drag_ == Drag::Item) {
        if (!dnd_.on && std::hypot(m.x - dnd_.x, m.y - dnd_.y) > 5 && (!dnd_.items.empty() || !dnd_.path.empty() || !dnd_.name.empty() || !dnd_.tab.expired() || !dnd_.term.expired())) { dnd_.on = true; hover_.open = false; closeSuggest(); }
        return;
    }
    if (drag_ == Drag::Divider) return grid_.moveDivider(divider_, [&] {
        std::vector<Grid::Divider> lines;
        grid_.place({work_.x, work_.y, work_.w, work_.h}, &lines);
        return divider_ < (int)lines.size() && lines[divider_].rows ? m.y : m.x;
    }(), {work_.x, work_.y, work_.w, work_.h}, 140, 100);
    if (drag_ == Drag::Panel) {
        Dock d = (Dock)divider_;
        float at = (d == Dock::Bottom ? m.y : m.x) + held_;
        panel(d).size = std::max(1.f, d == Dock::Bottom ? height_ - kGap - at : d == Dock::Right ? width_ - kGap - at : at - (work_.x - panelSize(d)));
        panel(d).size = panelSize(d);
        return;
    }
    if (drag_ == Drag::Report) {
        auto t = report_.shell.lock();
        if (int i = t ? terminalIndex(t.get()) : -1; i >= 0) reportMouse(i, Screen::MouseEvent::Move, report_.button, m);
        return;
    }
    if (drag_ == Drag::Terminal) {
        if (!term()) return;
        auto& v = *term();
        Box g = v.grid;
        Pos p{int(std::floor((m.y - g.y - v.scroll) / term_.line)) + (int)v.t->screen.history.size(), std::max(0, int((m.x - g.x) / term_.cell + 0.5f))};
        p.line = std::clamp(p.line, 0, v.t->screen.lineTotal() - 1);
        if (p != dragAnchor_) v.sel = {dragAnchor_, p};
        return;
    }
    if (dragPane_ >= (int)panes_.size()) return;
    auto& p = panes_[dragPane_];
    auto* e = p.current();
    if (!e) return;
    if (drag_ == Drag::Part) return partDrag(m);
    if (drag_ == Drag::Picture) { e->pic.x = m.x - panX_; e->pic.y = m.y - panY_; return; }
    if (drag_ == Drag::Scrollbar) {
        double f = std::clamp((m.y - p.code.y - 4 - dragCell_ / 2) / std::max(1.0, p.code.h - 8 - dragCell_), 0.0, 1.0);
        e->targetY = e->scrollY = f * mostScroll(*e, p.code.h);
        return;
    }
    Pos at = posAt(p, m.x, m.y);
    if (drag_ == Drag::Text) { e->main().head = at; e->main().want = -1; if (e->cursors.size() > 1) e->normalize(); }
    else if (drag_ == Drag::Word) {
        Range w = e->wordAt(at);
        e->cursors = {at < dragRange_.start ? Cursor{dragRange_.end, w.start, -1} : Cursor{dragRange_.start, std::max(w.end, dragRange_.end), -1}};
        e->primary = 0;
    } else if (drag_ == Drag::Line) {
        int a = std::min(at.line, dragAnchor_.line), z = std::max(at.line, dragAnchor_.line);
        Pos lo{a, 0}, hi = z + 1 < e->doc->lineCount() ? Pos{z + 1, 0} : e->doc->clamp({z, 1 << 30});
        e->cursors = {at.line < dragAnchor_.line ? Cursor{hi, lo, -1} : Cursor{lo, hi, -1}};
        e->primary = 0;
    } else if (drag_ == Drag::Column) {
        e->columnSelect(dragAnchor_, dragCell_, at, std::round(cellAt(p, m.x)));
    }
    // Keep scrolling while the pointer is outside the text.
    if (m.y < p.code.y) e->targetY -= lineH_; else if (m.y > p.code.bottom()) e->targetY += lineH_;
    float wide = e->doc->notebook ? p.cellEnd : p.box.right() - 16;
    if (m.x > wide) e->targetX += cell_ * 2; else if (m.x < p.textX) e->targetX = std::max(0.0, e->targetX - cell_ * 2);
}
static bool copies(const Mouse& m) { return m.alt || (!sys::kMac && m.cmd); }
void App::mouseUp(const Mouse& m) {
    mouse_ = m;
    bool item = drag_ == Drag::Item;
    if (drag_ == Drag::Report) {
        auto t = report_.shell.lock();
        if (int i = t ? terminalIndex(t.get()) : -1; i >= 0) reportMouse(i, Screen::MouseEvent::Release, report_.button, m);
        report_.button = 3;
    }
    drag_ = Drag::None;
    auto d = std::move(dnd_);
    dnd_ = {};
    touch();
    if (!item) return;
    if (!d.on) { if (d.click) d.click(); return; }
    if (!d.name.empty()) {
        if (auto* to = nameAt(m.x, m.y); to && to->id != d.name) if (auto g = to->graph.lock()) g->tell(NIB_GRAPH_DROP, 0, d.name + "\n" + to->id);
        return;
    }
    if (auto shell = d.term.lock()) {
        int i = terminalIndex(shell.get());
        if (Dock to = dockAt(m.x, m.y); to != Dock::None) moveTerminal(i, to, d.all);
        else if (auto tab = d.tab.lock()) drop(dropAt(m.x, m.y), tab, {}, false);
        else dropTerminal(dropAt(m.x, m.y), i, d.all);
        return;
    }
    if (std::string dir = treeFolderAt(m.x, m.y); !dir.empty()) {
        const Transfer how = copies(m) ? Transfer::Copy : Transfer::Move;
        // Later, because there may be a question
        if (canTransfer(d.items, dir, how)) platform_.after(0, [this, from = d.items, dir, how, a = alive()] { if (!a.expired()) transfer(from, dir, how, config_.settings.confirmDrop); });
        return;
    }
    std::vector<std::string> paths;
    for (auto& p : d.items) if (!isDir(p)) paths.push_back(p);
    if (d.items.empty() && !d.path.empty()) paths.push_back(d.path);
    drop(dropAt(m.x, m.y), d.tab.lock(), paths, m.alt);
}
// The sides of the window are for panels, the room between them for panes. Over a panel it goes there.
App::Dock App::dockAt(float x, float y) const {
    for (Dock d : {Dock::Bottom, Dock::Left, Dock::Right}) if (term_.open && term_.panels[(int)d].front && term_.panels[(int)d].box.has(x, y)) return d;
    float r = width_ - x, b = height_ - y, near = std::min({x, r, b});
    return near > 90 ? Dock::None : near == b ? Dock::Bottom : near == x ? Dock::Left : Dock::Right;
}
App::Drop App::dropSpot() const {
    Drop d = dropAt(mouse_.x, mouse_.y);
    auto tab = dnd_.tab.lock();  // a terminal alone in its pane has nothing to split off from
    if (tab && tab->term && d.pane >= 0 && d.side != Side::Center && panes_[d.pane].tabs.size() == 1 && panes_[d.pane].tabs[0] == tab) d.pane = -1;
    return d;
}
// Where in the tree a file would go: into the folder under the mouse, or next to the file there.
void App::drawTreeDrop(Canvas& c) {
    auto& t = theme();
    const float x = mouse_.x, y = mouse_.y;
    std::string dir = dnd_.items.empty() && !dnd_.outside ? "" : treeFolderAt(x, y);
    Box area = tree_.area;
    if (!dir.empty() && area.has(x, y)) {  // near the ends the tree scrolls along
        float most = std::max(0.f, tree_.rows.size() * 26.f + 8 - area.h - 6), to = tree_.scroll;
        if (y < area.y + 22) to -= 260 * dt_; else if (y > area.bottom() - 22) to += 260 * dt_;
        to = std::clamp(to, 0.f, most);
        if (to != tree_.scroll) { tree_.scroll = to; moving_ = true; follow_ = false; }
    }
    if (!dnd_.items.empty() && !canTransfer(dnd_.items, dir, copies(mouse_) ? Transfer::Copy : Transfer::Move)) dir.clear();
    if (dir != dnd_.into) {
        dnd_.into = dir;
        // A closed folder opens when the mouse stays on it.
        if (int gen = ++dragGen_; !dir.empty() && dir != root_ && !tree_.expanded.count(dir)) platform_.after(700, [this, gen, dir, a = alive()] {
            if (a.expired() || gen != dragGen_ || !dnd_.on || dnd_.into != dir) return;
            tree_.expanded.insert(dir);
            refreshTree();
        });
    }
    if (dir.empty()) return;
    Box k = area;
    if (dir != root_) {
        int from = -1, to = 0;
        for (int i = 0; i < (int)tree_.rows.size(); i++) if (tree_.rows[i].path == dir || startsWith(tree_.rows[i].path, dir + "/")) { if (from < 0) from = i; to = i + 1; }
        if (from < 0) return;
        float y0 = std::max(area.y, area.y + from * 26 - tree_.scroll), y1 = std::min(area.bottom(), area.y + to * 26 - tree_.scroll);
        k = {area.x + 6, y0, area.w - 12, y1 - y0};
    } else k = {area.x + 6, area.y, area.w - 12, area.h};
    if (k.h <= 0) return;
    c.rect(k, t.accent.alpha(0.14f), 7);
    c.frame(k, t.accent.alpha(0.6f), 7);
}
void App::drawDrag(Canvas& c) {
    if (!dnd_.on) return;
    drawTreeDrop(c);
    auto& t = theme();
    hand_ = overText_ = false;
    auto d = dropSpot();
    if (auto shell = dnd_.term.lock()) {
        int i = terminalIndex(shell.get());
        Dock to = dockAt(mouse_.x, mouse_.y);
        if (i < 0 || (to != Dock::None && to == term_.tabs[i].dock)) d.pane = -1;
        else if (to != Dock::None) {
            float s = panelSize(to), left = tree_.anim * (std::min(250.f, width_ * 0.35f) + kGap);
            d.pane = 0;
            d.tab = -1;
            d.mark = panel(to).anim > 0.5f ? panel(to).box : to == Dock::Bottom ? Box{work_.x + kGap, height_ - s - kGap, work_.w - 2 * kGap, s} : Box{to == Dock::Left ? left + kGap : width_ - s - kGap, kTitle, s, height_ - kTitle - kGap};
        }
    }
    if ((!dnd_.items.empty() && dnd_.path.empty()) || !dnd_.name.empty()) d.pane = -1;  // folders do not open in panes
    // The place it would take slides from one half to the next.
    if (d.pane >= 0) {
        Box& k = dnd_.mark;
        if (k.w <= 0 || d.tab >= 0) k = d.mark;
        k = {approach(k.x, d.mark.x, 24), approach(k.y, d.mark.y, 24), approach(k.w, d.mark.w, 24), approach(k.h, d.mark.h, 24)};
        c.rect(k, t.accent.alpha(d.tab >= 0 ? 1 : 0.14f), d.tab >= 0 ? 1 : 10);
        if (d.tab < 0) c.frame(k, t.accent.alpha(0.6f), 10);
    } else dnd_.mark = {};
    if (dnd_.outside || dnd_.label.empty()) return;
    auto m = c.metrics(fontUi_);
    auto* onto = dnd_.name.empty() ? nullptr : nameAt(mouse_.x, mouse_.y);
    std::string s = fit(c, fontUi_, (!dnd_.into.empty() && copies(mouse_) ? "Copy " : "") + dnd_.label + (onto ? " \u2192 " + onto->text : ""), onto ? 420 : 240);
    Box b{mouse_.x + 12, mouse_.y + 10, c.measure(fontUi_, s) + 24, 28};
    b.x = std::min(b.x, width_ - b.w - 6); b.y = std::min(b.y, height_ - b.h - 6);
    c.shadow({b.x, b.y + 2, b.w, b.h}, t.shadow.alpha(0.5f), 8, 10);
    c.rect(b, t.panel, 8);
    c.frame(b, t.border, 8);
    c.text(fontUi_, b.x + 12, b.y + (b.h + m.ascent - m.descent) / 2, s, t.text);
}
void App::modifiers(bool cmd) {
    if (mouse_.cmd == cmd) return;
    mouse_.cmd = cmd;
    if (mouseIn_) touch();
}
void App::mouseLeave() { mouseIn_ = false; hoverGen_++; touch(); }
void App::mouseMove(const Mouse& m) {
    if (mouseIn_ && m.x == mouse_.x && m.y == mouse_.y) return;
    mouse_ = m; mouseIn_ = true;
    int gen = ++hoverGen_;
    if (hover_.open && !hover_.box.inset(-14).has(m.x, m.y)) {
        auto* e = editor();
        Pos at = e ? posAt(pane(), m.x, m.y) : Pos{};
        bool same = hover_.shot.kind != TexShot::None && hover_.shot.range.start <= at && at <= hover_.shot.range.end;
        if (e && !hover_.cards.empty() && hover_.text.empty() && hover_.diags.empty() && hover_.preview.empty() && at.line == hover_.at.line) same = true;
        if (!same && (at.line != hover_.at.line || std::abs(at.col - hover_.at.col) > 12)) { hover_.open = false; hover_.seq++; }
    }
    touch();
    if (drag_ == Drag::None && !m.shift) {
        const Hot* best = nullptr;
        for (auto& h : lastHots_) if (h.down && h.box.has(m.x, m.y) && (!best || h.layer >= best->layer)) best = &h;
        if (int i = best && best->shell ? terminalIndex(best->shell) : -1; i >= 0 && term_.tabs[i].t->screen.mouseMode == 1003 && reports(i)) reportMouse(i, Screen::MouseEvent::Move, 3, m);
    }
    if (!overText_ || sug_.open || pal_.open || search_.open) return;
    platform_.after(420, [this, gen, a = alive()] {
        if (a.expired() || gen != hoverGen_ || !overText_ || !editor() || hover_.open || drag_ != Drag::None) return;
        auto& p = pane();
        if (!p.code.has(mouse_.x, mouse_.y)) return;
        auto* e = editor();
        Pos at = posAt(p, mouse_.x, mouse_.y);
        // Only when really on a character, not in the empty space around the text.
        double cell = cellAt(p, mouse_.x), y = mouse_.y - p.code.y + e->scrollY;
        auto [line, row] = rowAtY(*e, y);
        double ends = e->wrap.cell(*e->doc, {line, e->wrap.end(*e->doc, line, row)}, row, e->opt.tabSize);
        if (y > textHeight(*e) || cell > ends || trim(e->doc->slice(e->wordAt(at))).empty()) {
            // Beside the text there are only plugins to ask.
            if (y > textHeight(*e)) return;
            resetHover();
            hover_.at = at;
            hover_.x = mouse_.x;
            eachHost([&](auto& h) { h.hover(*e->doc, at, hover_.seq, false); });
            return;
        }
        requestHover(at, true);
    });
}
void App::scroll(float dx, float dy, bool precise) {
    if (!precise) { dx *= lineH_ * 3; dy *= lineH_ * 3; }
    const Hot* best = nullptr;
    for (auto& h : lastHots_) if (h.wheel && h.box.has(mouse_.x, mouse_.y) && (!best || h.layer >= best->layer)) best = &h;
    if (!best) return;
    if (std::fabs(dy) > std::fabs(dx) * 1.5f) dx = 0;
    auto f = best->wheel;
    int layer = best->layer;
    f(dx, dy);
    if (precise && layer == 0)  // follow the fingers exactly
        for (auto& p : panes_) if (auto* e = p.current(); e && p.box.has(mouse_.x, mouse_.y)) { e->scrollY = std::clamp(e->targetY, 0.0, mostScroll(*e, p.code.h)); e->scrollX = e->targetX; }
    if (layer == 0) { hover_.open = false; hoverGen_++; }
    touch();
}
