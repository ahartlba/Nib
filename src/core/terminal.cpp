#include "terminal.h"
#include <fcntl.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>
#include <util.h>
#include <algorithm>
#include <cerrno>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>
#include "process.h"
#include "text.h"

void Screen::resize(int c, int r) {
    c = std::max(c, 2); r = std::max(r, 1);
    if (c == cols && r == rows) return;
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
    if ((wrapNext_ || cx + w > cols) && autowrap_) { cx = 0; newlineFeed(); }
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
        if (a == 0) { pen_ = TermCell{}; }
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
    if (startsWith(text_, "0;") || startsWith(text_, "2;")) title = text_.substr(2);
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
                else if (c == 'c') { int a = cols, b = rows; auto h = std::move(history); *this = Screen(a, b); history = std::move(h); }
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

struct Terminal::Shared {
    int fd = -1;
    std::mutex m;
    std::condition_variable cv;
    std::string pending, input;
    bool scheduled = false, closed = false;
    Terminal* owner = nullptr;  // main thread only
};

std::shared_ptr<Terminal> Terminal::start(const std::string& shellIn, const std::string& cwd, int cols, int rows, std::string& error) {
    std::string shell = shellIn;
    if (shell.empty()) { auto* pw = getpwuid(getuid()); shell = pw && pw->pw_shell && *pw->pw_shell ? pw->pw_shell : "/bin/zsh"; }
    shell = findProgram(shell);
    if (shell.empty()) { error = "Shell not found: " + shellIn; return nullptr; }
    winsize ws{(unsigned short)rows, (unsigned short)cols, 0, 0};
    std::string base = shell.substr(shell.rfind('/') + 1), arg0 = "-" + base;
    std::vector<std::string> env;
    for (auto& e : toolEnvironment()) if (!startsWith(e, "TERM=") && !startsWith(e, "TERM_PROGRAM") && !startsWith(e, "COLORTERM=")) env.push_back(e);
    env.push_back("TERM=xterm-256color"); env.push_back("COLORTERM=truecolor"); env.push_back("TERM_PROGRAM=Nib");
    if (!getenv("LANG")) env.push_back("LANG=en_US.UTF-8");
    std::vector<char*> ev;
    for (auto& e : env) ev.push_back(e.data());
    ev.push_back(nullptr);
    char* av[] = {arg0.data(), nullptr};
    int fd, maxFd = getdtablesize();
    pid_t pid = forkpty(&fd, nullptr, nullptr, &ws);
    if (pid < 0) { error = strerror(errno); return nullptr; }
    if (!pid) {
        if (!cwd.empty()) (void)!chdir(cwd.c_str());
        for (int i = 3; i < std::min(maxFd, 1024); i++) close(i);
        for (int s = 1; s < 32; s++) signal(s, SIG_DFL);
        execve(shell.c_str(), av, ev.data());
        _exit(127);
    }
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    auto t = std::make_shared<Terminal>();
    t->pid_ = pid;
    t->name = base;
    t->screen.resize(cols, rows);
    auto io = t->io_ = std::make_shared<Shared>();
    io->fd = fd;
    io->owner = t.get();
    std::thread([io, pid] {
        char buf[65536];
        while (true) {
            ssize_t k = read(io->fd, buf, sizeof buf);
            if (k < 0 && errno == EINTR) continue;
            if (k <= 0) break;
            std::unique_lock l(io->m);
            io->cv.wait(l, [&] { return io->pending.size() < 4 << 20 || io->closed; });  // slow down floods
            if (io->closed) break;
            io->pending.append(buf, k);
            if (!io->scheduled) {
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
            }
        }
        int st;
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
        { std::lock_guard g(io->m); io->closed = true; }
        io->cv.notify_all();
        close(io->fd);
        postMain([io] { if (io->owner) { io->owner->exited = true; if (io->owner->onExit) io->owner->onExit(); } });
    }).detach();
    std::thread([io] {  // writer, so a busy program never blocks the UI
        while (true) {
            std::string d;
            {
                std::unique_lock l(io->m);
                io->cv.wait(l, [&] { return !io->input.empty() || io->closed; });
                if (io->closed) break;
                d.swap(io->input);
            }
            for (size_t n = 0; n < d.size();) {
                ssize_t k = ::write(io->fd, d.data() + n, d.size() - n);
                if (k < 0 && errno == EINTR) continue;
                if (k <= 0) break;
                n += k;
            }
        }
    }).detach();
    return t;
}
Terminal::~Terminal() {
    if (!io_) return;
    io_->owner = nullptr;
    if (!exited) killpg(pid_, SIGHUP);
    { std::lock_guard g(io_->m); io_->closed = true; }
    io_->cv.notify_all();
}
void Terminal::write(const std::string& s) {
    { std::lock_guard g(io_->m); io_->input += s; }
    io_->cv.notify_all();
}
void Terminal::resize(int c, int r) {
    if (c == screen.cols && r == screen.rows) return;
    screen.resize(c, r);
    winsize ws{(unsigned short)screen.rows, (unsigned short)screen.cols, 0, 0};
    std::lock_guard g(io_->m);
    if (!io_->closed) ioctl(io_->fd, TIOCSWINSZ, &ws);
}
