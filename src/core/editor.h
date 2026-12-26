#pragma once
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include "document.h"
#include "system.h"

struct FindOptions {
    bool matchCase = false, wholeWord = false, regex = false;
};
// Compiled search query. Matches never span lines.
class Finder {
public:
    Finder() = default;
    Finder(const std::string& query, FindOptions opt);
    ~Finder();
    Finder(const Finder&) = delete;
    Finder& operator=(const Finder&) = delete;
    bool valid() const { return error.empty() && !query_.empty(); }
    // First match at or after `from`. Groups are byte ranges for $0..$9 in replacements.
    bool next(const std::string& line, size_t from, size_t& start, size_t& end, std::vector<std::pair<int, int>>* groups = nullptr) const;
    std::string expand(const std::string& replacement, const std::string& line, const std::vector<std::pair<int, int>>& groups) const;
    std::string error;

private:
    std::string query_, folded_;
    FindOptions opt_;
    std::unique_ptr<sys::Regex> re_;
};

class Terminal;
struct EditorOptions {
    int tabSize = 4;
    bool insertSpaces = true;
    bool autoClose = true;
    bool autoIndent = true;
    bool tabOut = true;  // Tab moves past a closing bracket, a quote or the like
};

struct CellBox { std::string key; double top = 0, text = 0, out = 0, bottom = 0; bool formatted = false; };  // y of its space, first line, outputs and end

// One view on a document: cursors plus every editing command.
class Editor {
public:
    explicit Editor(std::shared_ptr<Document> d);
    ~Editor();
    Editor(const Editor&) = delete;

    std::shared_ptr<Document> doc;
    std::vector<Cursor> cursors;  // sorted, disjoint; `primary` indexes the main one
    int primary = 0;
    EditorOptions opt;
    struct { bool on = false; float zoom = 0, x = 0, y = 0, shown = 1; } pic;  // shown as a picture; zoom 0 fits it in
    // A notebook: whether keys act on whole cells instead of the text, and where the cells were drawn last
    struct { bool command = false; int reveal = 0; std::vector<CellBox> cells; double end = 0, height = 0; std::string at; } note;
    std::shared_ptr<Terminal> term;  // a tab that shows a terminal; its document stays empty
    double scrollX = 0, scrollY = 0, targetX = 0, targetY = 0;

    Cursor& main() { return cursors[primary]; }
    const Cursor& main() const { return cursors[primary]; }
    void setCursor(Pos p, bool extend = false);
    void select(Range r);
    void addCursor(Cursor c);
    void normalize();

    enum Unit { Char, Word, WordPart, Line, LineEdge, Page, Doc };
    void move(Unit unit, int dir, bool extend, int count = 1);
    void selectAll();
    void selectLine();
    Range wordAt(Pos p) const;

    void type(const std::string& text);
    void insertRaw(const std::string& text);         // no auto close, one undo step
    void paste(const std::string& text, bool linewise);
    std::string copyText(bool& linewise) const;
    void cut();
    void newline();
    bool closeEnvironment();  // LaTeX: adds the \end that belongs to a \begin{...} just finished at the caret
    void insertLine(bool above);
    void backspace(Unit unit);
    void del(Unit unit);
    void tab();
    bool tabOut();
    void indentLines(int dir);
    void toggleComment(std::optional<bool> add = {});
    void toggleBlockComment();
    void moveLines(int dir);
    void copyLines(int dir);
    void deleteLines();
    void joinLines();
    void transformCase(int mode);  // 0 lower, 1 upper, 2 title
    void trimTrailing();
    void sortLines(bool descending);
    void undo();
    void redo();
    void cursorUndo();

    void addCursorVertical(int dir);
    void addNextMatch();
    void selectAllMatches();
    void cursorsAtLineEnds();
    void columnSelect(Pos anchor, double anchorCell, Pos head, double headCell);
    void singleCursor();
    void jumpBracket();
    std::optional<Pos> matchBracket(Pos p, Pos* self = nullptr) const;
    void expandSelection();
    void shrinkSelection();

    bool find(const Finder& f, bool forward, bool fromSelectionStart = false);
    std::vector<Range> findAll(const Finder& f, int limit = 20000) const;
    bool replaceOne(const Finder& f, const std::string& with, bool regex);
    int replaceAll(const Finder& f, const std::string& with, bool regex);

    void replaceBefore(int bytes, const std::string& text);  // swaps the text left of every cursor
    void reindentLisp();

    // Replace ranges with text, cursors follow the edits.
    void applyEdits(std::vector<Edit> edits);
    std::vector<int> selectedLines() const;
    std::string indentUnit() const;

private:
    template <class F> void editEach(Document::Kind kind, F make);
    Pos movePos(Pos p, Unit unit, int dir) const;
    int lispIndent(Pos p) const;
    bool inStringOrComment(Pos p) const;
    void pushHistory();
    void onChange(const Change& c);

    std::vector<std::vector<Cursor>> history_, expansions_;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};
