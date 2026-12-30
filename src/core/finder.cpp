#include "finder.h"
#include <algorithm>
#include <cstring>
#include "text.h"

static std::string escapeRegex(const std::string& s) {
    std::string r;
    for (char c : s) { if (strchr("\\^$.|?*+()[]{}", c)) r += '\\'; r += c; }
    return r;
}
Finder::Finder(const std::string& q, FindOptions o) : query_(q), folded_(o.matchCase ? q : lower(q)), opt_(o) {
    bool ascii = std::all_of(q.begin(), q.end(), [](unsigned char c) { return c < 0x80; });
    if (q.empty() || (!o.regex && (o.matchCase || ascii))) return;
    auto re = std::make_unique<sys::Regex>(o.regex ? q : escapeRegex(q), o.matchCase, error);
    if (error.empty()) re_ = std::move(re);
}
Finder::~Finder() = default;
bool Finder::next(const std::string& line, size_t from, size_t& st, size_t& en, std::vector<std::pair<int, int>>* groups) const {
    if (!valid()) return false;
    while (from <= line.size()) {
        if (re_) {
            std::vector<std::pair<int, int>> m;
            if (!re_->find(line, from, m)) return false;
            st = m[0].first; en = m[0].second;
            if (en == st) {  // skip empty matches
                if (st >= line.size()) return false;
                from = nextGrapheme(line, st);
                continue;
            }
            if (groups) *groups = std::move(m);
        } else {
            const char *b = line.data(), *hit = nullptr;
            size_t n = folded_.size();
            if (opt_.matchCase) { size_t at = line.find(folded_, from); if (at != line.npos) hit = b + at; }
            else if (line.size() >= n) {
                auto same = [&](const char* p) {
                    for (size_t k = 0; k < n; k++) if ((p[k] >= 'A' && p[k] <= 'Z' ? p[k] + 32 : p[k]) != folded_[k]) return false;
                    return true;
                };
                char lo = folded_[0], up = lo >= 'a' && lo <= 'z' ? lo - 32 : lo;
                for (size_t i = from; i + n <= line.size(); i++)
                    if ((b[i] == lo || b[i] == up) && same(b + i)) { hit = b + i; break; }
            }
            if (!hit) return false;
            st = hit - b; en = st + n;
            if (groups) *groups = {{(int)st, (int)en}};
        }
        if (opt_.wholeWord) {
            auto w = [&](size_t i) { return i < line.size() && isWordByte(line[i]); };
            if ((st && w(st - 1) && w(st)) || (w(en) && w(en - 1))) { from = st + 1; continue; }
        }
        return true;
    }
    return false;
}
std::string Finder::expand(const std::string& r, const std::string& line, const std::vector<std::pair<int, int>>& g) const {
    std::string out;
    for (size_t i = 0; i < r.size(); i++) {
        char c = r[i], n = i + 1 < r.size() ? r[i + 1] : 0;
        if (c == '$' && n == '$') { out += '$'; i++; }
        else if (c == '$' && (isdigit((unsigned char)n) || n == '&')) {
            size_t k = n == '&' ? 0 : n - '0';
            if (k < g.size() && g[k].first >= 0) out.append(line, g[k].first, g[k].second - g[k].first);
            i++;
        } else if (c == '\\' && n == 'n') { out += '\n'; i++; }
        else if (c == '\\' && n == 't') { out += '\t'; i++; }
        else out += c;
    }
    return out;
}
