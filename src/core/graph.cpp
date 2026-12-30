#include "graph.h"
#include <algorithm>
#include <climits>
#include <cstdlib>
#include <unordered_map>
#include "project.h"
#include "text.h"

using Lines = std::vector<std::string>;

const char* const kGraphFormat = "--format=%x1e%H%x1f%P%x1f%an%x1f%ae%x1f%at%x1f%s%x1f";
std::vector<GraphCommit> parseGraph(const std::string& out) {
    std::vector<GraphCommit> r;
    for (size_t i = out.find('\x1e'); i != std::string::npos;) {
        size_t e = out.find('\x1e', i + 1);
        auto f = ::split(out.substr(i + 1, e == std::string::npos ? e : e - i - 1), '\x1f');
        i = e;
        if (f.size() < 7 || f[0].size() < 40) continue;
        GraphCommit c;
        c.hash = f[0]; c.author = f[2]; c.mail = f[3]; c.time = atoll(f[4].c_str()); c.subject = f[5];
        for (auto& p : ::split(f[1], ' ')) if (!p.empty()) c.parents.push_back(p);
        r.push_back(std::move(c));
    }
    return r;
}

Lanes layLanes(const std::vector<GraphCommit>& commits, bool more) {
    Lanes r;
    const int n = (int)commits.size();
    std::unordered_map<std::string, int> rows;
    for (int i = 0; i < n; i++) rows[commits[i].hash] = i;
    struct Lane { int to = -1, colour = 0; };  // to: the row it leads to, n: one that is not there, -1: free
    std::vector<Lane> lanes;
    struct Edge { int from, lane; };
    std::vector<Edge> edges;  // from the row before to this one
    int colours = 0;
    auto room = [&] {
        for (int i = 0; i < (int)lanes.size(); i++) if (lanes[i].to < 0) return i;
        lanes.push_back({});
        return (int)lanes.size() - 1;
    };
    for (int i = 0; i < n; i++) {
        int mine = -1;
        for (int k = 0; k < (int)lanes.size() && mine < 0; k++) if (lanes[k].to == i) mine = k;
        const bool tip = mine < 0;
        if (tip) { mine = room(); lanes[mine] = {i, colours++}; }
        r.lane.push_back(mine);
        r.colour.push_back(lanes[mine].colour);
        for (auto& e : edges) r.lines.push_back({i - 1, e.from, lanes[e.lane].to == i ? mine : e.lane, lanes[e.lane].colour});
        edges.clear();
        const int colour = lanes[mine].colour;
        for (auto& l : lanes) if (l.to == i) l.to = -1;
        struct Fresh { int lane; bool was; };  // was: another line leads there already
        std::vector<Fresh> fresh;
        bool first = true;
        for (auto& p : commits[i].parents) {
            auto it = rows.find(p);
            int to = it != rows.end() ? it->second : more ? n : -1;
            if (to >= 0 && to <= i) to = -1;  // above this one, which only a wrong order can cause
            if (to < 0) { first = false; continue; }
            int at = -1;
            bool was = false;
            if (first) { at = mine; lanes[mine] = {to, colour}; }
            else {
                for (int k = 0; k < (int)lanes.size() && at < 0; k++) if (lanes[k].to == to && to < n) { at = k; was = true; }
                if (at < 0) { at = room(); lanes[at] = {to, colours++}; }
            }
            first = false;
            fresh.push_back({at, was});
        }
        for (int k = 0; k < (int)lanes.size(); k++) if (lanes[k].to > i && std::none_of(fresh.begin(), fresh.end(), [&](auto& f) { return f.lane == k && !f.was; })) edges.push_back({k, k});
        for (auto& f : fresh) edges.push_back({mine, f.lane});
        r.count = std::max(r.count, (int)lanes.size());
        while (!lanes.empty() && lanes.back().to < 0) lanes.pop_back();
    }
    if (more) for (auto& e : edges) r.lines.push_back({n - 1, e.from, e.lane, lanes[e.lane].colour});
    return r;
}

std::vector<Conflict> findConflicts(const Lines& l) {
    std::vector<Conflict> r;
    Conflict c;
    for (int i = 0; i < (int)l.size(); i++) {
        if (l[i].size() < 7) continue;
        if (l[i][0] == '<' && startsWith(l[i], "<<<<<<< ")) { c = {}; c.start = i; }
        else if (c.start < 0) continue;
        else if (startsWith(l[i], "|||||||") && c.middle < 0) c.base = i;
        else if (l[i] == "=======" && c.middle < 0) c.middle = i;
        else if (startsWith(l[i], ">>>>>>> ") && c.middle >= 0) {
            c.end = i;
            c.ours = Lines(l.begin() + c.start + 1, l.begin() + (c.base >= 0 ? c.base : c.middle));
            c.theirs = Lines(l.begin() + c.middle + 1, l.begin() + c.end);
            c.ourName = l[c.start].substr(8); c.theirName = l[c.end].substr(8);
            r.push_back(std::move(c));
            c = {};
        }
    }
    return r;
}

Merge::Merge(const Lines& now) {
    for (auto& c : findConflicts(now)) parts.push_back({c.start, c.end + 1, Lines(now.begin() + c.start, now.begin() + c.end + 1), c.ours, c.theirs});
}
static Lines both(const Lines& a, const Lines& b) { Lines r = a; r.insert(r.end(), b.begin(), b.end()); return r; }
unsigned Merge::holds(const Part& p, const Lines& now, int start, int end) {
    if (start < 0 || end < start || end > (int)now.size()) return Edited;
    auto is = [&](const Lines& l) { return (int)l.size() == end - start && std::equal(l.begin(), l.end(), now.begin() + start); };
    if (is(p.marked)) return Open;
    if (is(p.ours)) return Left;
    if (is(p.theirs)) return Right;
    if (is(both(p.ours, p.theirs))) return Left | Right;
    if (is(both(p.theirs, p.ours))) return Left | Right | Swapped;
    for (int i = start; i < end; i++) if (startsWith(now[i], "<<<<<<< ") || startsWith(now[i], ">>>>>>> ")) return Open;
    return Edited;
}
void Merge::changed(const Lines& before, int at, int old, const Lines& fresh) {
    int n = (int)fresh.size(), pre = 0, suf = 0;
    old = std::min(old, (int)before.size() - at);
    while (pre < std::min(old, n) && before[at + pre] == fresh[pre]) pre++;
    while (suf < std::min(old, n) - pre && before[at + old - 1 - suf] == fresh[n - 1 - suf]) suf++;
    const int a = at + pre, gone = old - pre - suf, come = n - pre - suf, by = come - gone;
    if (!gone && !come) return;
    for (int i = 0; i < (int)parts.size(); i++) {
        auto& p = parts[i];
        if (a + gone < p.start || (a + gone == p.start && gone)) { p.start += by; p.end += by; }
        else if (a > p.end || (a == p.end && gone)) continue;
        else if (!gone && (a == p.start || a == p.end)) {
            tries_.push_back({i, p.start, p.end + come});
            if (a == p.start) { p.start += by; p.end += by; }
        } else if (a >= p.start && a + gone <= p.end) p.end += by;
        else {  // it reaches over the edge
            tries_.push_back({i, std::min(p.start, a), std::max(p.end, a + gone) + by});
            if (a < p.start) { int e = p.end; p.start = a + come; p.end = std::max(p.start, e + by); }
            else p.end = a + come;
        }
    }
}
void Merge::settle(const Lines& now) {
    for (auto& t : tries_) {
        auto& p = parts[t.part];
        const bool free = (!t.part || parts[t.part - 1].end <= t.start) && (t.part + 1 == (int)parts.size() || t.end <= parts[t.part + 1].start);
        if (free && holds(p, now, p.start, p.end) == Edited && holds(p, now, t.start, t.end) != Edited) { p.start = t.start; p.end = t.end; }
        else if (free && holds(p, now, t.start, t.end) & (Left | Right | Open) && t.end - t.start > p.end - p.start) { p.start = t.start; p.end = t.end; }
    }
    tries_.clear();
    auto all = findConflicts(now);
    if (all.size() == parts.size()) for (size_t i = 0; i < all.size(); i++) { parts[i].start = all[i].start; parts[i].end = all[i].end + 1; }
    for (auto& p : parts) {
        p.start = std::clamp(p.start, 0, (int)now.size()); p.end = std::clamp(p.end, p.start, (int)now.size());
        p.state = holds(p, now, p.start, p.end);
    }
}
int Merge::open() const { return (int)std::count_if(parts.begin(), parts.end(), [](auto& p) { return p.state & Open; }); }
Lines Merge::chosen(int part, bool right) const {
    auto& p = parts[part];
    unsigned had = p.state & (Left | Right), want = had ^ (right ? Right : Left);
    if (!want) return p.marked;
    if (want == Left) return p.ours;
    if (want == Right) return p.theirs;
    return right ? both(p.ours, p.theirs) : both(p.theirs, p.ours);  // the one that was there first stays first
}

std::vector<SideRow> mergeRows(const Lines& ours, const Lines& theirs, const Lines& base, const Lines& now, const Merge& m) {
    // Where a part is in a whole file: that file is compared with the merged one, this side put in for every conflict.
    auto places = [&](const Lines& file, bool right) {
        Lines all;
        std::vector<std::pair<int, int>> at;
        int i = 0;
        for (auto& p : m.parts) {
            all.insert(all.end(), now.begin() + std::min(i, p.start), now.begin() + p.start);
            auto& side = right ? p.theirs : p.ours;
            at.push_back({(int)all.size(), (int)(all.size() + side.size())});
            all.insert(all.end(), side.begin(), side.end());
            i = p.end;
        }
        all.insert(all.end(), now.begin() + std::min(i, (int)now.size()), now.end());
        std::vector<int> from;
        diffMarks(file, all, &from);
        int low = 0;
        for (auto& [a, b] : at) {
            const int size = b - a;
            int x = -1;
            for (int k = a; k < b && x < 0; k++) if (k < (int)from.size() && from[k] >= 0) x = from[k] - (k - a);
            for (int k = a - 1; k >= 0 && x < 0; k--) if (from[k] >= 0) x = from[k] + 1;
            x = std::clamp(x < 0 ? 0 : x, low, (int)file.size());
            a = x; b = std::min(x + size, (int)file.size());
            low = b;
        }
        return at;
    };
    auto fresh = [&](const Lines& file) {
        std::vector<int> from;
        std::vector<char> r(file.size(), 0);
        if (base.empty()) return r;
        diffMarks(base, file, &from);
        for (size_t i = 0; i < r.size() && i < from.size(); i++) r[i] = from[i] < 0;
        return r;
    };
    auto l = places(ours, false), r = places(theirs, true);
    auto newL = fresh(ours), newR = fresh(theirs);
    std::vector<SideRow> rows;
    auto put = [&](int a, int b, int part) { rows.push_back({a, b, part, a >= 0 && newL[a], b >= 0 && newR[b]}); };
    auto between = [&](int a, int b, int c, int d) {  // lines both have stand side by side
        std::vector<int> from;
        diffMarks(Lines(ours.begin() + a, ours.begin() + b), Lines(theirs.begin() + c, theirs.begin() + d), &from);
        for (int k = c, i = a; k <= d; k++) {
            int same = k < d && k - c < (int)from.size() ? from[k - c] : -1;
            if (k < d && same < 0) continue;
            const int to = k < d ? a + same : b;
            int left = i, right = k;
            while (right > c && (from[right - 1 - c] < 0)) right--;
            for (; left < to || right < k; ) put(left < to ? left++ : -1, right < k ? right++ : -1, -1);
            if (k < d) put(to, k, -1);
            i = to + 1;
        }
    };
    int a = 0, c = 0;
    for (int i = 0; i < (int)m.parts.size(); i++) {
        between(a, l[i].first, c, r[i].first);
        const int n = std::max({1, l[i].second - l[i].first, r[i].second - r[i].first});
        for (int k = 0; k < n; k++) put(l[i].first + k < l[i].second ? l[i].first + k : -1, r[i].first + k < r[i].second ? r[i].first + k : -1, i);
        a = l[i].second; c = r[i].second;
    }
    between(a, (int)ours.size(), c, (int)theirs.size());
    return rows;
}
