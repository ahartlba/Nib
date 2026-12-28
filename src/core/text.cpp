#include "text.h"
#include <algorithm>
#include <cctype>
#include <cstring>

void appendUtf8(std::string& out, uint32_t c) {
    if (c < 0x80) out += (char)c;
    else if (c < 0x800) { out += (char)(0xC0 | c >> 6); out += (char)(0x80 | (c & 63)); }
    else if (c < 0x10000) { out += (char)(0xE0 | c >> 12); out += (char)(0x80 | (c >> 6 & 63)); out += (char)(0x80 | (c & 63)); }
    else { out += (char)(0xF0 | c >> 18); out += (char)(0x80 | (c >> 12 & 63)); out += (char)(0x80 | (c >> 6 & 63)); out += (char)(0x80 | (c & 63)); }
}

uint32_t decodeUtf8(std::string_view s, size_t& i) {
    unsigned char c = s[i];
    if (c < 0x80) { i++; return c; }
    int n = c >= 0xF0 && c < 0xF5 ? 3 : c >= 0xE0 && c < 0xF0 ? 2 : c >= 0xC2 && c < 0xE0 ? 1 : 0;
    if (!n || i + n >= s.size()) { i++; return 0xFFFD; }
    uint32_t cp = c & (0x3F >> n);
    for (int k = 1; k <= n; k++) {
        unsigned char d = s[i + k];
        if ((d & 0xC0) != 0x80) { i++; return 0xFFFD; }
        cp = cp << 6 | (d & 63);
    }
    static const uint32_t least[] = {0, 0x80, 0x800, 0x10000};
    if (cp < least[n] || cp > 0x10FFFF || (cp >= 0xD800 && cp < 0xE000)) { i++; return 0xFFFD; }
    i += n + 1;
    return cp;
}

static bool isCombining(uint32_t c) {
    return (c >= 0x300 && c <= 0x36F) || (c >= 0x483 && c <= 0x489) || (c >= 0x591 && c <= 0x5BD) || (c >= 0x610 && c <= 0x61A) ||
           (c >= 0x64B && c <= 0x65F) || (c >= 0x93A && c <= 0x94F && c != 0x93D) || (c >= 0xE31 && c <= 0xE3A && c != 0xE32 && c != 0xE33) ||
           (c >= 0xE47 && c <= 0xE4E) || (c >= 0x1AB0 && c <= 0x1AFF) || (c >= 0x1DC0 && c <= 0x1DFF) || (c >= 0x200B && c <= 0x200F) ||
           (c >= 0x20D0 && c <= 0x20FF) || (c >= 0xFE00 && c <= 0xFE0F) || (c >= 0xFE20 && c <= 0xFE2F) || c == 0xFEFF ||
           (c >= 0x1F3FB && c <= 0x1F3FF) || (c >= 0xE0100 && c <= 0xE01EF) || (c >= 0xE0020 && c <= 0xE007F);
}
int cellWidth(uint32_t c) {
    if (c < 0x300) return 1;
    if (isCombining(c)) return 0;
    if ((c >= 0x1100 && c <= 0x115F) || (c >= 0x2E80 && c <= 0x303E) || (c >= 0x3041 && c <= 0xA4CF) || (c >= 0xAC00 && c <= 0xD7A3) ||
        (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFE30 && c <= 0xFE6F) || (c >= 0xFF00 && c <= 0xFF60) || (c >= 0xFFE0 && c <= 0xFFE6) ||
        (c >= 0x1F300 && c <= 0x1F64F) || (c >= 0x1F680 && c <= 0x1F6FF) || (c >= 0x1F900 && c <= 0x1F9FF) || (c >= 0x1FA70 && c <= 0x1FAFF) ||
        (c >= 0x1F1E6 && c <= 0x1F1FF) || (c >= 0x20000 && c <= 0x3FFFD) || c == 0x2705 || c == 0x274C || c == 0x2728 || c == 0x26A1 ||
        c == 0x2B50 || c == 0x231A || c == 0x231B || c == 0x23F0 || c == 0x23F3 || c == 0x2753 || c == 0x2757 || c == 0x2795 || c == 0x2796)
        return 2;
    return 1;
}
size_t nextGrapheme(std::string_view s, size_t i) {
    if (i >= s.size()) return s.size();
    if ((unsigned char)s[i] < 0x80 && (i + 1 >= s.size() || (unsigned char)s[i + 1] < 0x80)) return i + 1;
    uint32_t first = decodeUtf8(s, i);
    bool flag = first >= 0x1F1E6 && first <= 0x1F1FF;
    while (i < s.size() && (unsigned char)s[i] >= 0x80) {
        size_t j = i;
        uint32_t c = decodeUtf8(s, j);
        if (c == 0x200D) {  // joiner glues the next character on
            i = j;
            if (i < s.size() && (unsigned char)s[i] >= 0x80) decodeUtf8(s, i);
        } else if (isCombining(c)) i = j;
        else if (flag && c >= 0x1F1E6 && c <= 0x1F1FF) { i = j; flag = false; }
        else break;
    }
    return i;
}
size_t prevGrapheme(std::string_view s, size_t i) {
    if (i == 0) return 0;
    i = std::min(i, s.size());
    if ((unsigned char)s[i - 1] < 0x80) return i - 1;
    // Re-scan from the closest ASCII byte, which is always a boundary.
    size_t st = i - 1;
    while (st > 0 && (unsigned char)s[st] >= 0x80) st--;
    size_t p = st;
    while (true) {
        size_t n = nextGrapheme(s, p);
        if (n >= i) return p;
        p = n;
    }
}
int graphemeCells(std::string_view s, size_t b, size_t e) {
    int w = 0;
    while (b < e) {
        uint32_t c = decodeUtf8(s, b);
        if (c == 0xFE0F) w = 2;  // emoji presentation
        w = std::max(w, cellWidth(c));
    }
    return std::max(w, 1);
}

int utf16Length(std::string_view s) {
    int n = 0;
    for (size_t i = 0; i < s.size();) n += decodeUtf8(s, i) >= 0x10000 ? 2 : 1;
    return n;
}
size_t byteFromUtf16(std::string_view s, int u) {
    size_t i = 0;
    while (i < s.size() && u > 0) u -= decodeUtf8(s, i) >= 0x10000 ? 2 : 1;
    return i;
}

int visualColumn(std::string_view s, size_t byte, int tab, size_t from, int col) {
    byte = std::min(byte, s.size());
    for (size_t i = from; i < byte;) {
        if (s[i] == '\t') { col += tab - col % tab; i++; continue; }
        size_t n = nextGrapheme(s, i);
        col += n == i + 1 ? 1 : graphemeCells(s, i, n);
        i = n;
    }
    return col;
}
size_t byteFromVisual(std::string_view s, double cell, int tab, size_t from, int col) {
    for (size_t i = from; i < s.size();) {
        size_t n = s[i] == '\t' ? i + 1 : nextGrapheme(s, i);
        int w = s[i] == '\t' ? tab - col % tab : n == i + 1 ? 1 : graphemeCells(s, i, n);
        if (cell < col + w * 0.5) return i;
        col += w;
        i = n;
    }
    return s.size();
}

bool isWordByte(unsigned char c) { return isalnum(c) || c == '_' || c >= 0x80; }
std::string lower(std::string_view s) {
    std::string r(s);
    for (char& c : r) if (c >= 'A' && c <= 'Z') c += 32;
    return r;
}
std::string trim(std::string_view s) {
    size_t b = s.find_first_not_of(" \t\r\n"), e = s.find_last_not_of(" \t\r\n");
    return b == std::string_view::npos ? "" : std::string(s.substr(b, e - b + 1));
}
std::vector<std::string> split(std::string_view s, char sep) {
    std::vector<std::string> r;
    while (true) {
        size_t p = s.find(sep);
        r.emplace_back(s.substr(0, p));
        if (p == std::string_view::npos) return r;
        s.remove_prefix(p + 1);
    }
}
bool startsWith(std::string_view s, std::string_view p) { return s.substr(0, p.size()) == p; }
bool endsWith(std::string_view s, std::string_view p) { return s.size() >= p.size() && s.substr(s.size() - p.size()) == p; }

bool fuzzyMatch(std::string_view pat, std::string_view text, int& score, std::vector<int>* hits) {
    if (hits) hits->clear();
    score = 0;
    if (pat.empty()) return true;
    auto low = [](char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; };
    // Forward pass finds the earliest end, backward pass tightens the match from there.
    size_t p = 0, end = 0;
    for (size_t i = 0; i < text.size() && p < pat.size(); i++) {
        if (pat[p] == ' ') { p++; i--; continue; }
        if (low(text[i]) == low(pat[p])) { p++; end = i; }
    }
    while (p < pat.size() && pat[p] == ' ') p++;
    if (p < pat.size()) return false;
    // Prefer a match that lies entirely inside the file name part.
    size_t slash = text.rfind('/');
    if (slash != std::string_view::npos && end <= slash) {
        size_t q = 0, e2 = 0;
        for (size_t i = slash + 1; i < text.size() && q < pat.size(); i++)
            if (low(text[i]) == low(pat[q])) { q++; e2 = i; }
        if (q == pat.size()) { end = e2; score += 40; }
    }
    std::vector<int> pos;
    int k = (int)pat.size() - 1;
    for (int i = (int)end; i >= 0 && k >= 0; i--) {
        if (pat[k] == ' ') { k--; i++; continue; }
        if (low(text[i]) == low(pat[k])) { pos.push_back(i); k--; }
    }
    std::reverse(pos.begin(), pos.end());
    int prev = -2;
    for (int i : pos) {
        score += 10;
        if (i == prev + 1) score += 15;
        bool start = i == 0 || strchr("/_-. :", text[i - 1]) || (isupper((unsigned char)text[i]) && islower((unsigned char)text[i - 1]));
        if (start) score += 12;
        prev = i;
    }
    if (!pos.empty() && pos[0] == 0) score += 15;
    score -= (int)text.size() / 6;
    if (hits) *hits = std::move(pos);
    return true;
}
