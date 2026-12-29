#include "grid.h"
#include <algorithm>
#include <cmath>
#include <functional>

int Grid::count(const Node& n) {
    if (n.kids.empty()) return 1;
    int c = 0;
    for (auto& k : n.kids) c += count(k);
    return c;
}
int Grid::count() const { return count(root_); }
void Grid::even(Node& n) { for (auto& k : n.kids) { k.size = 1; even(k); } }
void Grid::row(int n) {
    root_ = {};
    if (n > 1) root_.kids.assign(n, Node{});
}

bool Grid::split(Node& n, int& pane, Side side, Node* parent, size_t at) {
    if (!n.kids.empty()) {
        for (size_t i = 0; i < n.kids.size(); i++) if (split(n.kids[i], pane, side, &n, i)) return true;
        return false;
    }
    if (pane-- > 0) return false;
    bool rows = side == Side::Up || side == Side::Down, before = side == Side::Left || side == Side::Up;
    if (parent && parent->rows == rows) {
        auto& k = parent->kids;
        // Equal neighbours stay equal. After resizing by hand only the split pane gives up space.
        bool same = std::all_of(k.begin(), k.end(), [&](auto& x) { return std::fabs(x.size - k[0].size) < 0.01f * k[0].size; });
        Node fresh;
        fresh.size = same ? k[at].size : k[at].size / 2;
        if (!same) k[at].size /= 2;
        k.insert(k.begin() + at + !before, fresh);
    } else {
        n.rows = rows;
        n.kids.assign(2, Node{});
    }
    return true;
}
int Grid::split(int pane, Side side) {
    int left = pane;
    split(root_, left, side, nullptr, 0);
    return pane + (side == Side::Right || side == Side::Down);
}
bool Grid::fits(Rect all, float minW, float minH, float slack) const {
    // Not rounded, or a pane that lost half a point to its neighbour would count as too small for good
    for (auto& r : place(all, nullptr, true)) if (r.w < minW - slack || r.h < minH - slack) return false;
    return true;
}
int Grid::splitWithin(int pane, Side side, Rect all, float minW, float minH) {
    Grid was = *this;
    bool before = fits(all, minW, minH, 0.5f);  // a tiny window does not forbid splitting altogether
    int i = split(pane, side);
    if (!before || fits(all, minW, minH)) return i;
    even();
    if (fits(all, minW, minH)) return i;
    *this = was;
    return -1;
}
bool Grid::remove(Node& n, int& pane) {
    for (size_t i = 0; i < n.kids.size(); i++) {
        if (n.kids[i].kids.empty()) {
            if (pane-- > 0) continue;
            n.kids.erase(n.kids.begin() + i);
            return true;
        }
        if (!remove(n.kids[i], pane)) continue;
        if (n.kids[i].kids.size() > 1) return true;
        // A group of one is no group. What was in it may now run the same way as this one.
        Node only = std::move(n.kids[i].kids[0]);
        only.size = n.kids[i].size;
        if (only.kids.empty() || only.rows != n.rows) { n.kids[i] = std::move(only); return true; }
        float sum = 0;
        for (auto& k : only.kids) sum += k.size;
        for (auto& k : only.kids) k.size *= only.size / sum;
        n.kids.erase(n.kids.begin() + i);
        n.kids.insert(n.kids.begin() + i, only.kids.begin(), only.kids.end());
        return true;
    }
    return false;
}
void Grid::remove(int pane) {
    remove(root_, pane);
    if (root_.kids.size() == 1) { Node only = std::move(root_.kids[0]); only.size = 1; root_ = std::move(only); }
}

template <class F, class G> void Grid::walk(Node& n, Rect r, bool exact, F& leaf, G& line) {
    auto snap = [&](float v) { return exact ? v : std::round(v); };
    if (n.kids.empty()) return leaf(r);
    float sum = 0, done = 0, full = n.rows ? r.h : r.w, start = n.rows ? r.y : r.x;
    for (auto& k : n.kids) sum += k.size;
    for (size_t i = 0; i < n.kids.size(); i++) {
        float a = snap(start + full * done / sum);
        done += n.kids[i].size;
        float b = i + 1 == n.kids.size() ? start + full : snap(start + full * done / sum);
        if (i) line(n, i, r, a, sum);
        walk(n.kids[i], n.rows ? Rect{r.x, a, r.w, b - a} : Rect{a, r.y, b - a, r.h}, exact, leaf, line);
    }
}
std::vector<Grid::Rect> Grid::place(Rect all, std::vector<Divider>* dividers, bool exact) const {
    std::vector<Rect> r;
    auto leaf = [&](Rect b) { r.push_back(b); };
    auto line = [&](Node& n, size_t, Rect b, float at, float) { if (dividers) dividers->push_back({n.rows ? Rect{b.x, at, b.w, 0} : Rect{at, b.y, 0, b.h}, n.rows}); };
    walk(const_cast<Node&>(root_), all, exact, leaf, line);
    return r;
}
void Grid::moveDivider(int divider, float to, Rect all, float minW, float minH) {
    auto leaf = [](Rect) {};
    std::function<void()> apply;
    auto line = [&](Node& n, size_t i, Rect b, float at, float sum) {
        if (divider-- != 0) return;
        float unit = (n.rows ? b.h : b.w) / sum, least = n.rows ? minH : minW;
        float pair = (n.kids[i - 1].size + n.kids[i].size) * unit, from = at - n.kids[i - 1].size * unit;
        if (unit <= 0 || pair < 2 * least) return;
        float a = std::clamp(to - from, least, pair - least);
        apply = [=, this, &n] {
            bool strict = fits(all, minW, minH, 0.5f);
            float was = n.kids[i - 1].size * unit, good = was, goal = a;
            auto set = [&](float v) { n.kids[i - 1].size = v / unit; n.kids[i].size = (pair - v) / unit; return !strict || fits(all, minW, minH); };
            if (set(goal)) return;
            // Panes nested behind the line have a least size too: go as far as they allow.
            float bad = goal;
            for (int k = 0; k < 14; k++) { float mid = (good + bad) / 2; if (set(mid)) good = mid; else bad = mid; }
            set(good);
        };
    };
    walk(root_, all, false, leaf, line);
    if (apply) apply();
}

std::string Grid::describe(const std::vector<std::string>& names) const {
    size_t next = 0;
    std::function<std::string(const Node&, bool)> say = [&](const Node& n, bool top) {
        if (n.kids.empty()) return next < names.size() ? names[next++] : std::string("?");
        std::string s;
        for (auto& k : n.kids) s += (s.empty() ? "" : n.rows ? " / " : " | ") + say(k, false);
        return top ? s : "(" + s + ")";
    };
    return say(root_, true);
}
Json Grid::save(const Node& n) {
    Json j = Json::object({{"size", (double)n.size}});
    if (n.kids.empty()) return j;
    Json kids = Json::array();
    for (auto& k : n.kids) kids.a.push_back(save(k));
    j.set("rows", n.rows);
    j.set("kids", kids);
    return j;
}
bool Grid::load(const Json& j, Node& n, int depth) {
    double s = j["size"].num();
    if (!(s > 1e-3 && s < 1e5) || depth > 16) return false;
    n.size = (float)s;
    n.rows = j["rows"].boolean();
    for (auto& k : j["kids"].a) { n.kids.emplace_back(); if (!load(k, n.kids.back(), depth + 1)) return false; }
    return n.kids.size() != 1;
}
bool Grid::load(const Json& j, int panes) {
    Node n;
    if (!load(j, n, 0) || count(n) != panes) return false;
    root_ = std::move(n);
    return true;
}
