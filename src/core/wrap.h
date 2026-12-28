#pragma once
#include <string>
#include <utility>
#include <vector>
#include "document.h"

// Which rows of the screen the lines of a document take when long ones go on below. Rows count from the top of the text.
// Off, every line is one row. Lines that are folded away take none.
class Wrap {
public:
    // Where a row starts in its line: the byte, the cell in the unbroken line, and how far in it is drawn.
    struct Row { int start = 0, cell = 0, shift = 0; };

    // Zero columns turn it off. Returns whether rows moved.
    bool set(const Document& d, int columns, int tab);
    void changed(const Document& d, const Change& c);
    void hide(const Document& d, const std::vector<std::pair<int, int>>& lines);  // from and to, both hidden; replaces the last ones
    bool on() const { return columns_ > 0 || hiding_; }
    bool wide() const { return columns_ > 0; }  // whether long lines are broken

    int top(int line) const;               // the first row of a line; one after the last is allowed
    int count(int line) const { return on() ? counts_[line] : 1; }
    std::pair<int, int> at(int row, int lines) const;  // the line and which of its rows, clamped to the text
    // Good until a few hundred other lines were asked for
    const std::vector<Row>& rows(const Document& d, int line) const;

    int rowOf(const Document& d, Pos p) const;  // within its line
    int end(const Document& d, int line, int row) const;  // the byte after it
    double cell(const Document& d, Pos p, int row, int tab) const;  // from the left of the text
    Pos pos(const Document& d, int line, int row, double cell, int tab) const;  // the nearest one that is drawn in this row

    static std::vector<Row> split(const std::string& s, int columns, int tab);

private:
    void index() const;
    int measure(const Document& d, int line) const;
    int columns_ = 0, tab_ = 4;
    bool hiding_ = false;
    std::vector<int> counts_;
    mutable std::vector<int> tops_;  // valid up to known_
    mutable int known_ = 0;
    struct Slot { int line = -1, rev = -1; std::vector<Row> rows; };
    mutable std::vector<Slot> cache_;
};
