#pragma once
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include "document.h"
#include "fold.h"
#include "page.h"
#include "snippet.h"
#include "wrap.h"
#include "system.h"

struct FindOptions {
    bool matchCase = false, wholeWord = false, regex = false;
    bool operator==(const FindOptions&) const = default;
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
    bool wrap = false;
    int wrapColumn = 0;     // at most this wide, if not 0
    bool wrapEdge = true;   // never wider than the pane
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
    struct { bool command = false; int reveal = 0; std::vector<CellBox> cells; double end = 0, height = 0; std::string at; bool page = false; } note;  // page: formatted Markdown, not cells
    bool drawn() const { return pic.on || note.page; }  // there is no text to edit on the screen
    std::shared_ptr<Terminal> term;  // a tab that shows a terminal; its document stays empty
    Wrap wrap;                    // which rows its lines take, set when it is drawn
    std::optional<bool> wrapped;  // turned on or off for this view, whatever the settings say
    bool wraps() const { return wrapped.value_or(opt.wrap) && !(doc->view && doc->view->graph); }
    int reveal = 0;               // the caret is shown once the rows are known: 1 at the edge, 2 in the middle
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
    int rowAt(Pos p) const { return wrap.top(p.line) + wrap.rowOf(*doc, p); }  // from the top of the text
    Pos rowsFrom(Pos p, int by, int& want) const;  // up or down; want: the cell to keep to, or -1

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

    // Puts a snippet in place of the bytes before every cursor, or of the selection. Tab then goes through its places.
    void insertSnippet(int before, const std::string& body, const SnippetVars& vars = {});
    bool inSnippet() const;
    void nextStop(int dir);
    void leaveSnippet() { fill_ = {}; }
    const std::vector<std::string>* stopChoices() const;  // to pick from at this place

    // Folding. A folded part acts as one line: it moves, is copied and is deleted as a whole.
    const std::vector<Fold>& folds() const { return folds_; }
    const std::vector<int>& foldable();  // see foldEnds
    int foldedTo(int line) const;        // the last line hidden below this one, or the line itself
    const Fold* foldOver(int line) const;  // the outermost one that hides it
    bool openFolds();                    // shows every cursor again that ended up in one
    void foldLine(int line, bool on, bool inner = false);  // inner: also what is inside
    enum Folding { FoldHere, UnfoldHere, ToggleFold, FoldAll, UnfoldAll, FoldInner, UnfoldInner, FoldComments, FoldSelection };
    void fold(Folding what);
    void foldLevel(int level);  // from 1

    // Replace ranges with text, cursors follow the edits.
    void applyEdits(std::vector<Edit> edits);
    std::vector<int> selectedLines() const;
    std::string indentUnit() const;

private:
    template <class F> void editEach(Document::Kind kind, F make);
    Pos movePos(Pos p, Unit unit, int dir) const;
    Pos rowEdge(Pos p, int dir) const;
    int lispIndent(Pos p) const;
    bool inStringOrComment(Pos p) const;
    void pushHistory();
    void onChange(const Change& c);
    void setFolds(std::vector<Fold> v);
    std::vector<Fold> folds_;  // sorted by their first line
    struct { int rev = -1; std::vector<int> ends; } foldable_;

    struct Fill { std::vector<int> order; int at = 0; std::vector<std::pair<int, Range>> stops; std::vector<std::pair<int, std::vector<std::string>>> choices; } fill_;
    void toStop();
    std::vector<std::vector<Cursor>> history_, expansions_;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};
