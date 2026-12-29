#pragma once
#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include "notebook.h"
#include "syntax.h"

struct Page;

struct Pos {
    int line = 0, col = 0;  // col is a byte offset
    auto operator<=>(const Pos&) const = default;
};
struct Range {
    Pos start, end;
    bool empty() const { return start == end; }
    bool operator==(const Range&) const = default;
};
struct Cursor {
    Pos anchor, head;
    int want = -1;  // remembered visual column for vertical moves
    Pos lo() const { return std::min(anchor, head); }
    Pos hi() const { return std::max(anchor, head); }
    Range range() const { return {lo(), hi()}; }
    bool hasSelection() const { return anchor != head; }
    static Cursor at(Pos p) { return {p, p, -1}; }
};
struct Edit {
    Range range;
    std::string text;
};
// One replacement, reported after it has been applied.
struct Change {
    Pos start, oldEnd, newEnd;
    int startU16 = 0, oldEndU16 = 0;  // columns for language servers
    std::string text;
};
Pos adjustPos(Pos p, const Change& c);

enum class Severity { Error = 1, Warning = 2, Info = 3, Hint = 4 };
struct Diagnostic {
    Range range;
    Severity severity = Severity::Error;
    std::string message, source, code;
    std::string raw = {};  // as the server sent it, which it wants back when asked for fixes
};


class Document {
public:
    Document();
    static std::shared_ptr<Document> picture(const std::string& path);  // has no text and is never written
    static std::shared_ptr<Document> open(const std::string& path, std::string& error);
    static std::shared_ptr<Document> fromText(const std::string& path, std::string text);
    bool save(std::string& error);
    bool reload(std::string& error);
    std::string bytes() const;  // as save() writes them
    // Brings back unsaved changes, made to a file that was changed then and had that size
    bool restore(std::string bytes, long long modified, long long size, std::string& error);
    std::pair<long long, long long> stamped() const { return {mtime_, size_}; }
    bool changedOnDisk() const;

    std::string path;  // empty when untitled
    std::string untitled;
    std::shared_ptr<struct Sides> sides;  // shown above it by a plugin
    std::string notice;  // something to say when it is opened
    std::string name() const;
    std::string text() const;
    void setText(std::string_view text);  // initial content, clears undo

    int lineCount() const { return (int)lines_.size(); }
    const std::string& line(int i) const { return lines_[i]; }
    Pos end() const { return {lineCount() - 1, (int)lines_.back().size()}; }
    Pos clamp(Pos p) const;
    std::string slice(Range r) const;

    // Edits must be sorted and disjoint. Returns the range each new text covers.
    std::vector<Range> apply(std::vector<Edit> edits);
    enum Kind { Other, Typing, Deleting };
    void beginGroup(const std::vector<Cursor>& before, Kind kind = Other);
    void endGroup(const std::vector<Cursor>& after);
    void breakUndo() { mergeable_ = false; }
    long undoSteps() const { return (long)undo_.size(); }
    void joinUndo(long from);  // the steps after the first "from" ones become one
    bool undo(std::vector<Cursor>& cursors);
    bool redo(std::vector<Cursor>& cursors);
    bool dirty() const { return undo_.size() != (size_t)savedAt_ || forcedDirty_; }

    int revision = 0;
    std::vector<std::function<void(const Change&)>> listeners;

    const Lang* lang = nullptr;
    const Lang* langAt(int line) const;  // differs between the cells of a notebook
    void detectLang();
    void relex() { lexed_ = 0; depth_ = {0}; revision++; }  // after changing lang
    const std::vector<Token>& tokens(int line);  // cached for the last few hundred lines

    int bracketDepth(int line);  // open brackets before this line; 0 in very long files

    std::vector<std::pair<std::string, std::vector<Diagnostic>>> diagnostics;  // by source
    void setDiagnostics(const std::string& source, std::vector<Diagnostic> d);
    std::vector<const Diagnostic*> allDiagnostics() const;

    std::shared_ptr<Page> view;      // set for read-only pages of plugins
    bool binary = false;             // a picture
    std::shared_ptr<Notebook> notebook;  // set when the text is the cells of a notebook
    const std::vector<Notebook::Cell>& cells() const;
    int cellAt(int line) const;
    // For a brace typed in an f-string: it starts code, or doubles the one before, which makes it text
    enum class Brace { Plain, Code, Doubled };
    Brace braceAt(Pos p);
    bool openBrackets(int line, int from) const;  // inside brackets or a text that began on an earlier line
    void makeNotebook();                    // an empty one
    void outputsChanged() { forcedDirty_ = true; outputs++; }
    int outputs = 0;                 // counts those
    bool structural = false;         // edits may change the borders between cells
    bool refused = false;            // an edit of such a page was turned away

    bool crlf = false;
    bool finalNewlineWanted = false;
    bool trimOnSave = false;
    // Guessed from content when opening; 0 means unknown.
    int guessedIndent = 0;
    bool guessedTabs = false;

private:
    struct Op { Pos start; std::string removed, inserted; };
    struct Group { std::vector<Op> ops; std::vector<Cursor> before, after; Kind kind; };
    int lex(int line, std::vector<Token>* out);  // returns the state after the line
    void protectCells(std::vector<Edit>& edits) const;
    void replaceRaw(Range r, std::string_view text, std::string* removed);
    void ensureLexed(int line);
    void parse(std::string_view text);
    void stamp();
    bool replaceAll(std::string file, std::string& error);  // undoable, only where it differs

    std::vector<std::string> lines_;
    std::vector<int> states_;  // lexer state at the end of each line
    int lexed_ = 0;
    std::vector<int> depth_ = {0};  // known for the first lines, shortened by every edit
    struct TokenSlot { int line = -1, rev = -1; std::vector<Token> tokens; };
    std::vector<TokenSlot> cache_;
    std::vector<Group> undo_, redo_;
    Group open_;
    int groupDepth_ = 0;
    bool mergeable_ = false, forcedDirty_ = false, bom_ = false;
    mutable std::vector<Notebook::Cell> cells_;
    mutable int cellsRev_ = -1;
    long savedAt_ = 0;
    long long mtime_ = 0, size_ = 0;
};
