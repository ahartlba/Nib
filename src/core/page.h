#pragma once
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include "syntax.h"

// A read-only page that a plugin shows. One row is one line of the document that shows it.
struct PageRow {
    char kind = ' ';  // T title, M message, F file, H gap, or ' ', '+' and '-'
    std::string text;
    int oldNo = 0, newNo = 0;
    int from = 0, to = 0;  // the part that differs from its counterpart
    std::vector<Token> tokens;
    const Lang* lang = nullptr;  // of the rows below, for a file
};
struct PluginPart { int id, kind, colour; unsigned flags; std::string text, detail, tag, file; };
// Points on lanes, see nib_graph
struct Graph {
    struct Point { std::string id, text, detail, tag; int lane, colour; unsigned flags; };
    struct Line { int row, from, to, colour; };
    struct Name { int row, kind; bool here; std::string id, text; };
    std::vector<Point> points;
    std::vector<Line> lines;
    std::vector<Name> names;
    std::vector<int> lineAt, nameAt;  // where those of a row begin, one more than there are rows
    int lanes = 0;
    bool more = false;
    std::vector<PluginPart> bar, about;
    int aboutRev = 0;
    std::function<void(int what, int a, const std::string& said)> tell;
    std::string told;    // the point the plugin knows to be chosen
    size_t asked = 0;    // how many points there were when more were asked for
    void index();
};
// Two texts above a file, see nib_sides
struct Sides {
    struct Row { int left, right, block; unsigned fresh; std::string leftText, rightText; std::vector<Token> leftTokens, rightTokens; };
    struct Block { int line; unsigned flags; int row = 0, count = 0; };
    std::string leftTitle, rightTitle;
    std::vector<Row> rows;
    std::vector<Block> blocks;
    std::function<void(int what, int block)> tell;
    double scroll = 0, target = 0, x = 0;
    int at = 0;  // the block being looked at
    int open() const;
    void colour(const Lang& lang);
};
struct Page {
    std::string key;
    std::vector<PageRow> rows;
    bool markdown = false;   // formatted, with the text as its source
    std::string base;        // the folder its links and pictures are found from
    std::shared_ptr<Graph> graph;  // instead of rows
    int show = 0;            // NIB_SHOW_
    std::function<void(int row)> opened;  // a row was opened, or the page was closed: -1
};
std::string finishPage(Page& p);  // colours the rows and returns the text
