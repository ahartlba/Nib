#pragma once
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct TermCell {
    std::string ch;            // empty means blank
    int fg = -1, bg = -1;      // -1 default, 0..255 palette, 0x1000000 | rgb
    int link = 0;              // of a link the program marked itself, else 0
    unsigned char attr = 0;    // Attr bits
    unsigned char width = 1;   // 0 for the right half of a wide cell
    enum Attr { Bold = 1, Dim = 2, Italic = 4, Underline = 8, Inverse = 16, Strike = 32, Wrapped = 64 };  // Wrapped: at the end of a row whose line goes on below
};
using Row = std::vector<TermCell>;

// Screen state for an xterm compatible terminal.
class Screen {
public:
    Screen(int cols, int rows) { resize(cols, rows); }
    void feed(const char* p, size_t n);
    void resize(int cols, int rows);
    void clearAll();
    int cols = 0, rows = 0, cx = 0, cy = 0;
    bool cursorVisible = true, appCursor = false, bracketedPaste = false, altActive = false;
    // The mouse, for programs that ask for it. What to send for an event, or nothing if they did not ask for this kind.
    // Buttons: 0 left, 1 middle, 2 right, 3 none, 64 to 67 the wheel up, down, left and right.
    enum class MouseEvent { Press, Release, Move };
    int mouseMode = 0;  // 9 presses, 1000 releases as well, 1002 drags as well, 1003 every movement
    std::string mouse(MouseEvent e, int button, int x, int y, bool alt = false, bool ctrl = false) const;
    std::vector<Row> grid;
    std::deque<Row> history;
    std::string title, reply;  // reply holds answers to device queries
    const Row& lineAt(int i) const { return i < (int)history.size() ? history[i] : grid[i - (int)history.size()]; }
    int lineTotal() const { return (int)history.size() + rows; }
    // The web address under a cell, also one that goes on in the next rows, or what the program linked there (OSC 8).
    struct Link {
        struct Part { int line, from, to; };
        std::string url;
        std::vector<Part> parts;  // the cells it covers
        bool marked = false;      // the text may say something else than the address
    };
    Link linkAt(int line, int col) const;

private:
    void put(uint32_t cp);
    void control(unsigned char c);
    void csi(char final);
    void osc();
    void sgr();
    void scrollUp(int top, int n);
    void scrollDown(int top, int n);
    void newlineFeed();
    void erase(int y, int from, int to);
    void useAlt(bool on);
    void reflow(std::vector<Row>& rows, int& x, int& y, int cols);
    int arg(size_t i, int def) const { return i < args_.size() && args_[i] > 0 ? args_[i] : def; }
    TermCell blank() const { TermCell c; c.bg = pen_.bg; return c; }

    enum State { Ground, Esc, Csi, Osc, OscEsc, Charset, Ignore, IgnoreEsc } state_ = Ground;
    std::vector<int> args_;
    std::string text_;
    char prefix_ = 0, inter_ = 0;
    TermCell pen_;
    bool wrapNext_ = false, autowrap_ = true, graphics_ = false, insert_ = false;
    int top_ = 0, bottom_ = 0, sx_ = 0, sy_ = 0;
    TermCell spen_;
    std::vector<Row> main_;
    int mx_ = 0, my_ = 0;
    uint32_t cp_ = 0;
    int need_ = 0;
    std::deque<std::string> links_;  // the newest ones; cells hold their numbers
    int linkBase_ = 1;               // number of the first one
    int mouseCode_ = 0;  // how the mouse is written: 0, 1006 or 1015
};

// A shell running on a pseudo terminal.
class Terminal {
public:
    static std::shared_ptr<Terminal> start(const std::string& shell, const std::string& cwd, int cols, int rows, std::string& error,
                                           const std::vector<std::string>& variables = {}, const std::string& commands = "");  // NAME=value, and a folder for the PATH
    ~Terminal();
    void write(const std::string& s);
    void resize(int cols, int rows);
    bool busy() const;  // a program runs in the shell
    Screen screen{80, 24};
    bool exited = false;
    std::string name;
    std::function<void()> onUpdate, onExit;

private:
    struct Shared;
    std::shared_ptr<Shared> io_;
    std::shared_ptr<class Shell> shell_;
};
