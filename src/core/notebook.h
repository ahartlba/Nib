#pragma once
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include "json.h"

class Document;
class Editor;

// A Jupyter notebook. The sources of all cells are one text, so that undo, several cursors, search and
// language servers work across cells. Each cell starts with a marker line: kMark, its type and its key.
// Everything else about a cell, such as its outputs, is kept here under that key. It stays when the cell is
// deleted, which is how undo brings the outputs back.
struct Notebook {
    static constexpr char kMark = '\x1e';
    struct Record {
        Json json;         // the cell as in the file, with an empty source
        bool list = true;  // the source was written as a list of lines
        int rev = 0;       // counts changes of the outputs
    };
    struct Cell { char type; std::string key; int head, first, last; };  // type: c, m or r. Lines; head is the marker's

    std::map<std::string, Record> records;

    static bool marker(std::string_view line) { return !line.empty() && line[0] == kMark; }
    static std::string mark(char type, const std::string& key) { return std::string(1, kMark) + type + key; }
    // Turns the file into the text of a document. Returns false when it cannot be shown as a notebook.
    bool load(const std::string& file, std::string& text, std::string& error);
    std::string dump(const Document& d) const;
    std::string language() const;  // lower case
    std::string kernel() const;    // the name of the kernel in the file
    std::string newKey();
    Record& record(const std::string& key);  // makes an empty one when needed
    static void put(Json& o, const std::string& name, Json v);  // in the order Jupyter writes them
    void setField(const std::string& key, const std::string& name, Json v);  // in the order Jupyter writes them
    void describePython(const std::string& version);  // fills in what a new notebook does not say yet

private:
    Json root_;
    int indent_ = 1;
    bool newline_ = true, crlf_ = false;
};
bool isNotebook(const std::string& path);  // by the name
// The lines of a file as the editor shows them, for comparisons and searches. Falls back to the lines of the file.
std::vector<std::string> notebookLines(std::string file);
std::string cellTitle(std::string_view marker);

// For language servers: line for line the same, without anything that is not Python.
std::string notebookCode(const Document& d);
// Structural changes. Each is one undo step; the caret follows. Cells are numbered from 0.
void insertCell(Editor& e, int at, char type, const std::string& source = "", const std::string& key = "");
void deleteCell(Editor& e, int cell);
void moveCell(Editor& e, int cell, int dir);
void changeCell(Editor& e, int cell, char type);
void headCell(Editor& e, int cell, int level);  // Markdown, its first line a heading
void splitCell(Editor& e);
void joinCells(Editor& e, int first);  // with the one after it
void repairCells(Document& d);  // gives every cell a line, after edits that did not know about cells
std::string cellSource(const Document& d, const Notebook::Cell& c);
