#include "terminal.h"
#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include "programs.h"
#include "system.h"
#include "text.h"

// Breaks the lines again for another width, so that none of the text is lost.
void Screen::reflow(std::vector<Row>& g, int& x, int& y, int c) {
    size_t hist = history.size(), total = hist + g.size(), kept = 0, at = 0;
    std::vector<Row> out;
    out.reserve(total);
    auto empty = [](const TermCell& k) { return k.ch.empty() && k.width == 1 && k.bg < 0 && !(k.attr & ~TermCell::Wrapped); };
    Row line;
    long caret = -1;
    size_t begin = 0;  // where the line starts in out
    for (size_t i = 0; i < total; i++) {
        Row& r = i < hist ? history[i] : g[i - hist];
        if (i == hist) kept = begin;
        if (i == hist + y) caret = (long)line.size() + x;
        bool more = !r.empty() && (r.back().attr & TermCell::Wrapped) && i + 1 < total;
        size_t n = r.size();
        // The gap before a wide character that did not fit
        if (more && n > 1 && empty(r[n - 1])) { const Row& next = i + 1 < hist ? history[i + 1] : g[i + 1 - hist]; if (next.size() > 1 && next[1].width == 0) n--; }
        if (!more) while (n && empty(r[n - 1])) n--;
        for (size_t k = 0; k < n; k++) { r[k].attr &= ~TermCell::Wrapped; line.push_back(std::move(r[k])); }
        if (more) continue;
        for (size_t b = 0;;) {
            size_t e = std::min(b + c, line.size());
            if (e < line.size() && line[e].width == 0 && e > b + 1) e--;  // a wide character stays whole
            bool last = e >= line.size();
            if (caret >= (long)b && (last || caret < (long)e)) { at = out.size(); x = (int)std::min<long>(caret - (long)b, c - 1); caret = -1; }
            Row row(std::make_move_iterator(line.begin() + b), std::make_move_iterator(line.begin() + e));
            row.resize(c);
            if (!last) row.back().attr |= TermCell::Wrapped;
            out.push_back(std::move(row));
            if (last) break;
            b = e;
        }
        line.clear();
        begin = out.size();
    }
    auto blankRow = [&](const Row& r) { return std::all_of(r.begin(), r.end(), empty); };
    while (out.size() > kept + g.size() && out.size() > at + 1 && blankRow(out.back())) out.pop_back();
    size_t top = std::min(out.size() > g.size() ? out.size() - g.size() : 0, at);
    history.assign(std::make_move_iterator(out.begin()), std::make_move_iterator(out.begin() + top));
    while (history.size() > 10000) history.pop_front();
    for (size_t i = 0; i < g.size(); i++) if (top + i < out.size()) g[i] = std::move(out[top + i]); else g[i] = Row(c);
    y = (int)(at - top);
}
void Screen::resize(int c, int r) {
    c = std::max(c, 2); r = std::max(r, 1);
    if (c == cols && r == rows) return;
    // The console of Windows breaks its lines itself and sends them again.
    if (c != cols && !grid.empty() && !sys::kWindows) { if (altActive) reflow(main_, mx_, my_, c); else reflow(grid, cx, cy, c); }
    auto fit = [&](std::vector<Row>& g, int& y, bool hist) {
        while ((int)g.size() > r) {
            if (y < (int)g.size() - 1) g.pop_back();  // drop blank lines below the cursor first
            else { if (hist) history.push_back(std::move(g.front())); g.erase(g.begin()); y--; }
        }
        while ((int)g.size() < r) {
            if (hist && !history.empty()) { g.insert(g.begin(), std::move(history.back())); history.pop_back(); y++; }
            else g.emplace_back();
        }
        for (auto& row : g) row.resize(c);
        y = std::clamp(y, 0, r - 1);
    };
    fit(grid, cy, !altActive);
    if (altActive) fit(main_, my_, true);
    cols = c; rows = r;
    cx = std::min(cx, c - 1);
    top_ = 0; bottom_ = r - 1;
    wrapNext_ = false;
}
void Screen::clearAll() {
    history.clear();
    Row keep = grid[cy];
    for (auto& r : grid) r.assign(cols, TermCell{});
    grid[0] = keep;
    cy = 0;
}
void Screen::scrollUp(int top, int n) {
    n = std::clamp(n, 0, bottom_ - top + 1);
    for (int i = 0; i < n; i++) {
        if (top == 0 && !altActive) {
            history.push_back(std::move(grid[0]));
            if (history.size() > 10000) history.pop_front();
        }
        grid.erase(grid.begin() + top);
        grid.insert(grid.begin() + bottom_, Row(cols, blank()));
    }
}
void Screen::scrollDown(int top, int n) {
    n = std::clamp(n, 0, bottom_ - top + 1);
    for (int i = 0; i < n; i++) {
        grid.erase(grid.begin() + bottom_);
        grid.insert(grid.begin() + top, Row(cols, blank()));
    }
}
void Screen::newlineFeed() {
    if (cy == bottom_) scrollUp(top_, 1);
    else if (cy < rows - 1) cy++;
}
void Screen::erase(int y, int from, int to) {
    for (int x = std::max(from, 0); x < std::min(to, cols); x++) grid[y][x] = blank();
}
void Screen::useAlt(bool on) {
    if (on == altActive) return;
    if (on) { main_ = grid; mx_ = cx; my_ = cy; for (auto& r : grid) r.assign(cols, TermCell{}); }
    else { grid = std::move(main_); main_.clear(); cx = std::min(mx_, cols - 1); cy = std::min(my_, rows - 1); }
    altActive = on;
    top_ = 0; bottom_ = rows - 1;
}
void Screen::put(uint32_t cp) {
    if (graphics_ && cp >= 0x60 && cp < 0x7F) {
        static const char* g[] = {"◆", "▒", "␉", "␌", "␍", "␊", "°", "±", "␤", "␋", "┘", "┐", "┌", "└", "┼", "⎺", "⎻", "─", "⎼", "⎽", "├", "┤", "┴", "┬", "│", "≤", "≥", "π", "≠", "£", "·"};
        std::string_view s = g[cp - 0x60];
        size_t i = 0;
        cp = decodeUtf8(s, i);
    }
    int w = cellWidth(cp);
    if (w == 0) {
        int x = wrapNext_ ? cx : cx - 1;
        if (x > 0 && grid[cy][x].width == 0) x--;
        if (x >= 0 && grid[cy][x].ch.size() < 32) { if (grid[cy][x].ch.empty()) grid[cy][x].ch = " "; appendUtf8(grid[cy][x].ch, cp); }
        return;
    }
    if ((wrapNext_ || cx + w > cols) && autowrap_) { grid[cy].back().attr |= TermCell::Wrapped; cx = 0; newlineFeed(); }
    wrapNext_ = false;
    if (cx + w > cols) cx = cols - w;
    Row& row = grid[cy];
    if (insert_) { row.insert(row.begin() + cx, w, blank()); row.resize(cols); }
    if (row[cx].width == 0 && cx) row[cx - 1] = blank();
    if (cx + w < cols && row[cx + w].width == 0) row[cx + w] = blank();
    TermCell c = pen_;
    c.ch.clear();
    if (cp != ' ') appendUtf8(c.ch, cp);
    c.width = (unsigned char)w;
    row[cx] = c;
    if (w == 2) { TermCell half = pen_; half.ch.clear(); half.width = 0; row[cx + 1] = half; }
    cx += w;
    if (cx >= cols) { cx = cols - 1; wrapNext_ = true; }
}
void Screen::control(unsigned char c) {
    if (c == '\r') { cx = 0; wrapNext_ = false; }
    else if (c == '\n' || c == 11 || c == 12) { newlineFeed(); wrapNext_ = false; }
    else if (c == 8) { if (cx) cx--; wrapNext_ = false; }
    else if (c == '\t') cx = std::min(cols - 1, (cx / 8 + 1) * 8);
    else if (c == 14) graphics_ = true;
    else if (c == 15) graphics_ = false;
}
void Screen::sgr() {
    if (args_.empty()) args_ = {0};
    for (size_t i = 0; i < args_.size(); i++) {
        int a = std::max(args_[i], 0);
        auto color = [&](int& out) {
            if (i + 2 < args_.size() && args_[i + 1] == 5) { out = std::clamp(args_[i + 2], 0, 255); i += 2; }
            else if (i + 4 < args_.size() && args_[i + 1] == 2) { out = 0x1000000 | (args_[i + 2] & 255) << 16 | (args_[i + 3] & 255) << 8 | (args_[i + 4] & 255); i += 4; }
        };
        if (a == 0) { int link = pen_.link; pen_ = TermCell{}; pen_.link = link; }
        else if (a == 1) pen_.attr |= TermCell::Bold;
        else if (a == 2) pen_.attr |= TermCell::Dim;
        else if (a == 3) pen_.attr |= TermCell::Italic;
        else if (a == 4) pen_.attr |= TermCell::Underline;
        else if (a == 7) pen_.attr |= TermCell::Inverse;
        else if (a == 9) pen_.attr |= TermCell::Strike;
        else if (a == 22) pen_.attr &= ~(TermCell::Bold | TermCell::Dim);
        else if (a == 23) pen_.attr &= ~TermCell::Italic;
        else if (a == 24) pen_.attr &= ~TermCell::Underline;
        else if (a == 27) pen_.attr &= ~TermCell::Inverse;
        else if (a == 29) pen_.attr &= ~TermCell::Strike;
        else if (a >= 30 && a < 38) pen_.fg = a - 30;
        else if (a == 38) color(pen_.fg);
        else if (a == 39) pen_.fg = -1;
        else if (a >= 40 && a < 48) pen_.bg = a - 40;
        else if (a == 48) color(pen_.bg);
        else if (a == 49) pen_.bg = -1;
        else if (a >= 90 && a < 98) pen_.fg = a - 82;
        else if (a >= 100 && a < 108) pen_.bg = a - 92;
    }
}
std::string Screen::mouse(MouseEvent e, int button, int x, int y, bool alt, bool ctrl) const {
    const bool press = e == MouseEvent::Press, move = e == MouseEvent::Move;
    if (!mouseMode || (mouseMode == 9 && (!press || button > 2)) || (e == MouseEvent::Release && button >= 64)) return "";
    if (move && mouseMode != 1003 && (mouseMode != 1002 || button == 3)) return "";
    x = std::clamp(x, 0, cols - 1) + 1;
    y = std::clamp(y, 0, rows - 1) + 1;
    int b = button + (move ? 32 : 0) + (mouseMode == 9 ? 0 : (alt ? 8 : 0) + (ctrl ? 16 : 0));
    std::string at = ";" + std::to_string(x) + ";" + std::to_string(y);
    if (mouseCode_ == 1006) return "\x1b[<" + std::to_string(b) + at + (e == MouseEvent::Release ? "m" : "M");
    if (e == MouseEvent::Release) b = b - button + 3;  // the older ways do not tell which one
    if (mouseCode_ == 1015) return "\x1b[" + std::to_string(b + 32) + at + "M";
    if (x > 223 || y > 223) return "";
    return std::string("\x1b[M") + (char)(b + 32) + (char)(x + 32) + (char)(y + 32);
}
void Screen::csi(char f) {
    if (prefix_ == '?') {
        if (f == 'h' || f == 'l') {
            bool on = f == 'h';
            for (int a : args_) {
                if (a == 1) appCursor = on;
                else if (a == 7) autowrap_ = on;
                else if (a == 25) cursorVisible = on;
                else if (a == 47 || a == 1047 || a == 1049) useAlt(on);
                else if (a == 2004) bracketedPaste = on;
                else if (a == 9 || a == 1000 || a == 1002 || a == 1003) mouseMode = on ? a : 0;
                else if (a == 1006 || a == 1015) mouseCode_ = on ? a : 0;
            }
        }
        return;
    }
    if (prefix_) return;
    if (inter_ && !(inter_ == ' ' && f == 'q')) return;
    int n = arg(0, 1);
    if (f != 'm') wrapNext_ = false;
    switch (f) {
        case 'A': cy = std::max(cy >= top_ ? top_ : 0, cy - std::min(n, rows)); break;
        case 'B': case 'e': cy = std::min(cy <= bottom_ ? bottom_ : rows - 1, cy + std::min(n, rows)); break;
        case 'C': case 'a': cx = std::min(cols - 1, cx + std::min(n, cols)); break;
        case 'D': cx = std::max(0, cx - std::min(n, cols)); break;
        case 'E': cx = 0; cy = std::min(rows - 1, cy + std::min(n, rows)); break;
        case 'F': cx = 0; cy = std::max(0, cy - std::min(n, rows)); break;
        case 'G': case '`': cx = std::clamp(n - 1, 0, cols - 1); break;
        case 'd': cy = std::clamp(n - 1, 0, rows - 1); break;
        case 'H': case 'f': cy = std::clamp(n - 1, 0, rows - 1); cx = std::clamp(arg(1, 1) - 1, 0, cols - 1); break;
        case 'J': {
            int m = arg(0, 0);
            if (m == 0) { erase(cy, cx, cols); for (int y = cy + 1; y < rows; y++) erase(y, 0, cols); }
            else if (m == 1) { for (int y = 0; y < cy; y++) erase(y, 0, cols); erase(cy, 0, cx + 1); }
            else if (m == 2) for (int y = 0; y < rows; y++) erase(y, 0, cols);
            else if (m == 3) history.clear();
            break;
        }
        case 'K': { int m = arg(0, 0); erase(cy, m == 0 ? cx : 0, m == 1 ? cx + 1 : cols); break; }
        case 'L': if (cy >= top_ && cy <= bottom_) scrollDown(cy, n); break;
        case 'M':
            if (cy >= top_ && cy <= bottom_)
                for (int i = 0; i < std::min(n, bottom_ - cy + 1); i++) { grid.erase(grid.begin() + cy); grid.insert(grid.begin() + bottom_, Row(cols, blank())); }
            break;
        case 'P': { n = std::min(n, cols - cx); auto& r = grid[cy]; r.erase(r.begin() + cx, r.begin() + cx + n); r.resize(cols, blank()); break; }
        case '@': { n = std::min(n, cols - cx); auto& r = grid[cy]; r.insert(r.begin() + cx, n, blank()); r.resize(cols); break; }
        case 'X': erase(cy, cx, cx + std::min(n, cols)); break;
        case 'S': scrollUp(top_, n); break;
        case 'T': scrollDown(top_, n); break;
        case 'r': {
            int t = arg(0, 1) - 1, b = arg(1, rows) - 1;
            b = std::min(b, rows - 1);
            if (t < b) { top_ = t; bottom_ = b; cx = cy = 0; }
            break;
        }
        case 'm': sgr(); break;
        case 'h': case 'l': if (arg(0, 0) == 4) insert_ = f == 'h'; break;
        case 's': sx_ = cx; sy_ = cy; spen_ = pen_; break;
        case 'u': cx = std::min(sx_, cols - 1); cy = std::min(sy_, rows - 1); pen_ = spen_; break;
        case 'n':
            if (arg(0, 0) == 6) reply += "\x1b[" + std::to_string(cy + 1) + ";" + std::to_string(cx + 1) + "R";
            else if (arg(0, 0) == 5) reply += "\x1b[0n";
            break;
        case 'c': reply += "\x1b[?62;22c"; break;
    }
}
void Screen::osc() {
    if (startsWith(text_, "0;") || startsWith(text_, "2;")) {
        title = text_.substr(2);
        // Windows names a console after its program: "Administrator: C:\\...\\pwsh.exe" says less than "pwsh".
        if (size_t cut = title.rfind('\\'); cut != std::string::npos && endsWith(lower(title), ".exe")) title = title.substr(cut + 1, title.size() - cut - 5);
    } else if (startsWith(text_, "8;")) {
        size_t at = text_.find(';', 2);
        std::string url = at == std::string::npos || text_.size() >= 4096 ? "" : text_.substr(at + 1);
        pen_.link = 0;
        if (url.empty()) return;
        // Programs that draw again and again repeat their links
        for (size_t i = links_.size(), n = 0; i-- && n < 64; n++) if (links_[i] == url) { pen_.link = linkBase_ + (int)i; return; }
        links_.push_back(std::move(url));
        if (links_.size() > 5000) { links_.pop_front(); linkBase_++; }
        pen_.link = linkBase_ + (int)links_.size() - 1;
    }
}
// Whether a character can be part of an address.
static bool inUrl(const TermCell& k) {
    if (k.ch.empty()) return false;
    unsigned char c = k.ch[0];
    if (c < 0x80) return c > ' ' && c != 0x7F && !strchr("<>\"`{}|\\^", c);
    size_t i = 0;
    uint32_t cp = decodeUtf8(k.ch, i);
    // Quotes, dots and spaces of typography, frames and symbols, and the punctuation of Chinese and Japanese
    return cp >= 0xA1 && cp != 0xAB && cp != 0xBB && !(cp >= 0x2000 && cp < 0x2C00) && !(cp >= 0x3000 && cp < 0x3040) && !(cp >= 0xFF00 && cp < 0xFF66) && cp != 0xFFFD && !(cp >= 0xE000 && cp < 0xF900);
}
Screen::Link Screen::linkAt(int line, int col) const {
    Link out;
    const int total = lineTotal();
    if (line < 0 || line >= total || col < 0 || col >= (int)lineAt(line).size()) return out;
    if (int id = lineAt(line)[col].link; id >= linkBase_ && id < linkBase_ + (int)links_.size()) {
        out.url = links_[id - linkBase_];
        out.marked = true;
        auto spans = [&](int l) {  // false where the row has none of it
            const Row& r = lineAt(l);
            bool any = false;
            for (int x = 0; x < (int)r.size(); x++) if (r[x].link == id) {
                int a = x;
                while (x < (int)r.size() && r[x].link == id) x++;
                out.parts.push_back({l, a, x});
                any = true;
            }
            return any;
        };
        int top = line;
        while (top > 0 && line - top < 50) { auto& r = lineAt(top - 1); if (std::none_of(r.begin(), r.end(), [&](auto& k) { return k.link == id; })) break; top--; }
        for (int l = top; l < total && l < line + 50 && spans(l); l++) {}
        return out;
    }
    if (!inUrl(lineAt(line)[col]) && lineAt(line)[col].width) return out;
    auto first = [](const Row& r) { int x = 0; while (x < (int)r.size() && r[x].ch.empty()) x++; return x; };
    auto alone = [](const Row& r, int x) {  // one word and nothing else, so hardly a sentence
        while (x < (int)r.size() && (!r[x].ch.empty() || !r[x].width)) x++;
        return std::all_of(r.begin() + x, r.end(), [](auto& k) { return k.ch.empty(); });
    };
    auto starts = [](const Row& r, int x) {
        for (const char* s : {"https://", "http://"}) {
            size_t n = strlen(s), k = 0;
            while (k < n && x + k < r.size() && r[x + k].ch.size() == 1 && tolower((unsigned char)r[x + k].ch[0]) == s[k]) k++;
            if (k == n) return (int)n;
        }
        return 0;
    };
    for (int top = line; top >= 0 && line - top < 40; top--) {
        const Row& head = lineAt(top);
        if (top < line && first(head) == (int)head.size()) break;
        for (int x = 0; x < (int)head.size(); x++) {
            const int scheme = starts(head, x);
            if (!scheme) continue;
            struct Piece { std::string ch; int line, col; };
            std::vector<Piece> text;
            int l = top, at = x, begin = x;
            while (true) {
                const Row& r = lineAt(l);
                int e = at;
                for (; e < (int)r.size() && (inUrl(r[e]) || (!r[e].width && e > at)); e++) if (r[e].width) text.push_back({r[e].ch, l, e});
                if (l + 1 >= total || l + 1 - top >= 40) break;
                const Row& next = lineAt(l + 1);
                const int n = first(next), width = (int)r.size();
                if (n >= (int)next.size() || !inUrl(next[n])) break;
                bool rest = false;  // more text behind it in this row
                for (int k = e; k < width; k++) rest |= !r[k].ch.empty();
                if (rest) break;
                bool wrapped = !r.empty() && (r.back().attr & TermCell::Wrapped);
                // Programs that break their lines themselves fill them and go on below, some with the same margin.
                if (wrapped ? n != 0 || e < width - 1 : starts(next, n) || !((n == 0 && e == width) || (n == begin && n > 0 && e >= width - 3 && alone(next, n)))) break;
                l++;
                at = begin = n;
            }
            // What ends the sentence does not belong to it, nor a bracket that was opened before it.
            while ((int)text.size() > scheme) {
                const std::string& z = text.back().ch;
                bool drop = z.size() == 1 && strchr(".,;:!?'*", z[0]);
                if (z == ")" || z == "]") {
                    int open = 0;
                    for (auto& p : text) open += p.ch == (z == ")" ? "(" : "[") ? 1 : p.ch == z ? -1 : 0;
                    drop = open < 0;
                }
                if (!drop) break;
                text.pop_back();
            }
            if ((int)text.size() > scheme) {
                Link k;
                bool hit = false;
                for (auto& p : text) {
                    k.url += p.ch;
                    int to = p.col + std::max<int>(1, lineAt(p.line)[p.col].width);
                    if (k.parts.empty() || k.parts.back().line != p.line) k.parts.push_back({p.line, p.col, to}); else k.parts.back().to = to;
                    hit |= p.line == line && col >= p.col && col < to;
                }
                if (hit) return k;
            }
            if (l == top) x = std::max(x, text.empty() ? x : text.back().col);
        }
    }
    return out;
}
void Screen::feed(const char* p, size_t n) {
    for (size_t i = 0; i < n; i++) {
        unsigned char c = p[i];
        if (state_ == Osc || state_ == OscEsc) {
            if (c == 7 || (state_ == OscEsc && c == '\\')) { osc(); state_ = Ground; }
            else if (c == 27) state_ = OscEsc;
            else { state_ = Osc; if (text_.size() < 4096) text_ += (char)c; }
            continue;
        }
        if (state_ == Ignore || state_ == IgnoreEsc) {
            if (c == 7 || (state_ == IgnoreEsc && c == '\\')) state_ = Ground;
            else state_ = c == 27 ? IgnoreEsc : Ignore;
            continue;
        }
        if (c == 27) { state_ = Esc; need_ = 0; continue; }
        if (c < 32) { control(c); continue; }
        switch (state_) {
            case Ground:
                if (need_) {
                    if ((c & 0xC0) == 0x80) { cp_ = cp_ << 6 | (c & 63); if (!--need_) put(cp_); continue; }
                    need_ = 0;
                    put(0xFFFD);
                }
                if (c < 0x7F) put(c);
                else if (c >= 0xC2 && c < 0xE0) { cp_ = c & 31; need_ = 1; }
                else if (c >= 0xE0 && c < 0xF0) { cp_ = c & 15; need_ = 2; }
                else if (c >= 0xF0 && c < 0xF5) { cp_ = c & 7; need_ = 3; }
                else if (c >= 0x80) put(0xFFFD);
                break;
            case Esc:
                state_ = Ground;
                if (c == '[') { state_ = Csi; args_.clear(); prefix_ = inter_ = 0; }
                else if (c == ']') { state_ = Osc; text_.clear(); }
                else if (c == 'P' || c == '_' || c == '^' || c == 'X') state_ = Ignore;
                else if (c == '(') state_ = Charset;
                else if (c == ')' || c == '*' || c == '+' || c == '#') { state_ = Charset; inter_ = 1; continue; }
                else if (c == '7') { sx_ = cx; sy_ = cy; spen_ = pen_; }
                else if (c == '8') { cx = std::min(sx_, cols - 1); cy = std::min(sy_, rows - 1); pen_ = spen_; }
                else if (c == 'D') newlineFeed();
                else if (c == 'E') { cx = 0; newlineFeed(); }
                else if (c == 'M') { if (cy == top_) scrollDown(top_, 1); else if (cy) cy--; }
                else if (c == 'c') { int a = cols, b = rows; auto h = std::move(history); auto l = std::move(links_); int base = linkBase_; *this = Screen(a, b); history = std::move(h); links_ = std::move(l); linkBase_ = base; }
                inter_ = 0;
                break;
            case Charset: if (!inter_) graphics_ = c == '0'; inter_ = 0; state_ = Ground; break;
            case Csi:
                if (c >= '0' && c <= '9') { if (args_.empty()) args_.push_back(-1); int& a = args_.back(); a = std::min(std::max(a, 0) * 10 + c - '0', 99999); }
                else if (c == ';' || c == ':') { if (args_.empty()) args_.push_back(-1); if (args_.size() < 32) args_.push_back(-1); }
                else if (c >= '<' && c <= '?') prefix_ = (char)c;
                else if (c >= 0x20 && c < 0x30) inter_ = (char)c;
                else if (c >= 0x40) { state_ = Ground; csi((char)c); }
                break;
            default: break;
        }
    }
}

// ---------------------------------------------------------------- the shell behind it

struct Terminal::Shared {
    std::mutex m;
    std::condition_variable cv;
    std::string pending;
    bool scheduled = false, closed = false;
    Terminal* owner = nullptr;  // main thread only
};
std::shared_ptr<Terminal> Terminal::start(const std::string& program, const std::string& cwd, int cols, int rows, std::string& error, const std::vector<std::string>& variables, const std::string& commands) {
    auto io = std::make_shared<Shared>();
    auto out = [io](const char* p, size_t n) {
        std::unique_lock l(io->m);
        io->cv.wait(l, [&] { return io->pending.size() < 4 << 20 || io->closed; });  // slow down floods
        if (io->closed) return;
        io->pending.append(p, n);
        if (io->scheduled) return;
        io->scheduled = true;
        postMain([io] {
            std::string d;
            { std::lock_guard g(io->m); d.swap(io->pending); io->scheduled = false; }
            io->cv.notify_all();
            if (!io->owner) return;
            io->owner->screen.feed(d.data(), d.size());
            std::string r;
            r.swap(io->owner->screen.reply);
            if (!r.empty()) io->owner->write(r);
            if (io->owner->onUpdate) io->owner->onUpdate();
        });
    };
    auto ended = [io] { postMain([io] { if (io->owner) { io->owner->exited = true; if (io->owner->onExit) io->owner->onExit(); } }); };
    auto shell = Shell::start({program, cwd, cols, rows, variables, commands}, out, ended, error);
    if (!shell) return nullptr;
    auto t = std::make_shared<Terminal>();
    t->name = shell->name;
    t->screen.resize(cols, rows);
    t->shell_ = shell;
    t->io_ = io;
    io->owner = t.get();
    return t;
}
Terminal::~Terminal() {
    if (!io_) return;
    io_->owner = nullptr;
    { std::lock_guard g(io_->m); io_->closed = true; }
    io_->cv.notify_all();
}
void Terminal::write(const std::string& s) { shell_->write(s); }
bool Terminal::busy() const { return shell_->busy(); }
void Terminal::resize(int c, int r) {
    if (c == screen.cols && r == screen.rows) return;
    screen.resize(c, r);
    shell_->resize(screen.cols, screen.rows);
}
