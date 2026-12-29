#include "page.h"
#include <algorithm>

std::string finishPage(Page& v) {
    if (v.rows.empty()) v.rows.push_back({});
    const Lang* lang = plainLang();
    int before = 0, after = 0;
    for (size_t i = 0; i < v.rows.size(); i++) {
        auto& r = v.rows[i];
        int n = (int)r.text.size();
        r.tokens.clear();
        if (r.kind == 'F') lang = r.lang ? r.lang : plainLang();
        if (r.kind == 'F' || r.kind == 'H') before = after = 0;
        if (r.kind == 'M' || r.kind == 'H') { if (n) r.tokens.push_back({0, n, Tok::Comment}); }
        else if (r.kind == 'F') r.tokens.push_back({0, n, Tok::Function});
        else if (r.kind == '-') before = lexLine(*lang, r.text, before, &r.tokens);
        else if (r.kind == '+') after = lexLine(*lang, r.text, after, &r.tokens);
        else if (r.kind == ' ') { before = lexLine(*lang, r.text, before, nullptr); after = lexLine(*lang, r.text, after, &r.tokens); }
        // Removed lines followed by as many added ones are compared pair by pair.
        if (r.kind != '-' || (i && v.rows[i - 1].kind == '-')) continue;
        size_t a = i, b = i;
        while (b < v.rows.size() && v.rows[b].kind == '-') b++;
        size_t c = b;
        while (c < v.rows.size() && v.rows[c].kind == '+') c++;
        if (b - a != c - b) continue;
        for (size_t k = 0; k < b - a; k++) {
            auto &x = v.rows[a + k], &y = v.rows[b + k];
            const std::string &s = x.text, &t = y.text;
            size_t most = std::min(s.size(), t.size()), p = 0, q = 0;
            while (p < most && s[p] == t[p]) p++;
            while (p && p < s.size() && ((unsigned char)s[p] & 0xC0) == 0x80) p--;
            while (q < most - p && s[s.size() - 1 - q] == t[t.size() - 1 - q]) q++;
            while (q && ((unsigned char)s[s.size() - q] & 0xC0) == 0x80) q--;
            if ((p + q) * 3 < std::max(s.size(), t.size())) continue;  // too different to be worth pointing at
            x.from = y.from = (int)p; x.to = (int)(s.size() - q); y.to = (int)(t.size() - q);
        }
    }
    std::string text;
    for (size_t i = 0; i < v.rows.size(); i++) { if (i) text += '\n'; text += v.rows[i].text; }
    return text;
}

void Graph::index() {
    lineAt.assign(points.size() + 1, 0);
    nameAt.assign(points.size() + 1, 0);
    lanes = 0;
    for (auto& p : points) lanes = std::max(lanes, p.lane + 1);
    for (auto& l : lines) { lineAt[l.row + 1]++; lanes = std::max({lanes, l.from + 1, l.to + 1}); }
    for (auto& n : names) nameAt[n.row + 1]++;
    for (size_t i = 0; i < points.size(); i++) { lineAt[i + 1] += lineAt[i]; nameAt[i + 1] += nameAt[i]; }
}
int Sides::open() const { return (int)std::count_if(blocks.begin(), blocks.end(), [](auto& b) { return b.flags & 8; }); }
void Sides::colour(const Lang& lang) {
    int left = 0, right = 0;
    for (auto& r : rows) {
        r.leftTokens.clear(); r.rightTokens.clear();
        if (r.left) left = lexLine(lang, r.leftText, left, &r.leftTokens);
        if (r.right) right = lexLine(lang, r.rightText, right, &r.rightTokens);
    }
}
