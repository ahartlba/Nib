#include "wrap.h"
#include <algorithm>
#include <cstring>
#include "text.h"

static const std::vector<Wrap::Row> kWhole = {{}};

// Whether it fits for certain, without looking at its characters: none takes more cells than bytes, except for a tab.
static bool fits(const std::string& s, int columns, int tab) {
    if ((int)s.size() * tab <= columns) return true;
    return (int)s.size() <= columns && !memchr(s.data(), '\t', s.size());
}
std::vector<Wrap::Row> Wrap::split(const std::string& s, int columns, int tab) {
    if (fits(s, columns, tab)) return kWhole;
    std::vector<Row> out = {{}};
    size_t text = std::min(s.find_first_not_of(" \t"), s.size());
    int indent = visualColumn(s, text, tab);
    if (indent > columns / 2) indent = 0;  // nothing would be left for the text
    int cell = 0, used = 0;                // used: of the row
    size_t spot = 0;                       // the last good place to break, with its cell
    int spotCell = 0;
    unsigned char before = 0;
    bool wide = false;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = s[i];
        size_t n = c == '\t' || (c < 0x80 && (i + 1 >= s.size() || (unsigned char)s[i + 1] < 0x80)) ? i + 1 : nextGrapheme(s, i);
        int w = c == '\t' ? tab - cell % tab : n == i + 1 ? 1 : graphemeCells(s, i, n);
        bool blank = c == ' ' || c == '\t';
        if (i > (size_t)out.back().start && i > text && !blank) {
            bool good = before == ' ' || before == '\t' || (w > 1 && c >= 0x80) || wide;
            if (!good && before) good = strchr("})]?|/&,;-", before) || (strchr("([{", c) && !strchr("([{", before)) || (before == '.' && !isdigit(c));
            if (good && before == '-' && !isalnum(c)) good = false;  // ->, --, -=
            if (good && c && strchr("})],;.?!:\"'", c) && before != ' ' && before != '\t') good = false;  // stay with what they end
            if (good) { spot = i; spotCell = cell; }
        }
        if (blank && i > (size_t)out.back().start) { spot = i; spotCell = cell; }
        // One blank may hang over the edge, so that no row begins with it
        if (used + w > columns && !(blank && used <= columns) && i > (size_t)out.back().start) {
            if (spot <= (size_t)out.back().start) { spot = i; spotCell = cell; }
            out.push_back({(int)spot, spotCell, indent});
            used = indent + cell - spotCell;
        }
        used += w;
        cell += w;
        before = c;
        wide = w > 1 && c >= 0x80;
        i = n;
    }
    return out;
}

int Wrap::measure(const Document& d, int l) const { return !columns_ || fits(d.line(l), columns_, tab_) ? 1 : (int)split(d.line(l), columns_, tab_).size(); }
bool Wrap::set(const Document& d, int columns, int tab) {
    columns = columns > 0 ? std::max(columns, 10) : 0;
    if (columns == columns_ && (tab == tab_ || !columns_) && (!on() || (int)counts_.size() == d.lineCount())) return false;
    columns_ = columns;
    tab_ = tab;
    cache_.clear();
    tops_.clear();
    known_ = 0;
    if (!on()) { counts_.clear(); return true; }
    const bool same = (int)counts_.size() == d.lineCount();
    counts_.resize(d.lineCount());
    for (int l = 0; l < d.lineCount(); l++) if (!same || !hiding_ || counts_[l]) counts_[l] = measure(d, l);
    return true;
}
void Wrap::hide(const Document& d, const std::vector<std::pair<int, int>>& lines) {
    if (lines.empty() && !hiding_) return;
    if (!on()) counts_.assign(d.lineCount(), 1);
    hiding_ = !lines.empty();
    known_ = 0;
    if (!on()) { counts_.clear(); tops_.clear(); return; }
    size_t k = 0;
    for (int l = 0; l < (int)counts_.size(); l++) {
        while (k < lines.size() && lines[k].second < l) k++;
        const bool gone = k < lines.size() && lines[k].first <= l;
        if (gone) counts_[l] = 0; else if (!counts_[l]) counts_[l] = measure(d, l);
    }
}
void Wrap::changed(const Document& d, const Change& c) {
    if (!on()) return;
    int from = c.start.line, old = c.oldEnd.line - from, now = c.newEnd.line - from;
    if (now > old) counts_.insert(counts_.begin() + from, now - old, 1);
    else counts_.erase(counts_.begin() + from, counts_.begin() + from + old - now);
    for (int l = from; l <= c.newEnd.line; l++) counts_[l] = measure(d, l);
    known_ = std::min(known_, from);
}
void Wrap::index() const {
    tops_.resize(counts_.size() + 1);
    tops_[0] = 0;
    for (int l = known_; l < (int)counts_.size(); l++) tops_[l + 1] = tops_[l] + counts_[l];
    known_ = (int)counts_.size();
}
int Wrap::top(int line) const {
    if (!on()) return line;
    if (known_ < (int)counts_.size() || tops_.size() != counts_.size() + 1) index();
    return tops_[std::min<size_t>(line, counts_.size())];
}
std::pair<int, int> Wrap::at(int row, int lines) const {
    if (row < 0) return {0, 0};
    if (!on()) return {std::min(row, lines - 1), 0};
    if (row >= top(lines)) {
        int l = lines - 1;
        while (l && !counts_[l]) l--;
        return {l, std::max(counts_[l], 1) - 1};
    }
    int line = int(std::upper_bound(tops_.begin(), tops_.end(), row) - tops_.begin()) - 1;
    return {line, row - tops_[line]};
}
const std::vector<Wrap::Row>& Wrap::rows(const Document& d, int line) const {
    if (!on() || counts_[line] <= 1) return kWhole;
    if (cache_.empty()) cache_.resize(512);
    auto& slot = cache_[line % cache_.size()];
    if (slot.line != line || slot.rev != d.revision) slot = {line, d.revision, split(d.line(line), columns_, tab_)};
    return slot.rows;
}
int Wrap::rowOf(const Document& d, Pos p) const {
    auto& r = rows(d, p.line);
    return int(std::upper_bound(r.begin() + 1, r.end(), p.col, [](int col, const Row& x) { return col < x.start; }) - r.begin()) - 1;
}
int Wrap::end(const Document& d, int line, int row) const {
    auto& r = rows(d, line);
    return row + 1 < (int)r.size() ? r[row + 1].start : (int)d.line(line).size();
}
double Wrap::cell(const Document& d, Pos p, int row, int tab) const {
    auto& r = rows(d, p.line)[row];
    return r.shift - r.cell + visualColumn(d.line(p.line), p.col, tab, r.start, r.cell);
}
Pos Wrap::pos(const Document& d, int line, int row, double cell, int tab) const {
    auto& all = rows(d, line);
    auto& r = all[row];
    auto& s = d.line(line);
    size_t at = byteFromVisual(s, cell - r.shift + r.cell, tab, r.start, r.cell);
    // The place after the last character of a broken row is the start of the next one
    if (row + 1 < (int)all.size() && (int)at >= all[row + 1].start) at = std::max<size_t>(r.start, prevGrapheme(s, all[row + 1].start));
    return {line, (int)at};
}
