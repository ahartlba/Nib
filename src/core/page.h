#pragma once
#include <functional>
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
struct Page {
    std::string key;
    std::vector<PageRow> rows;
    bool markdown = false;   // formatted, with the text as its source
    std::string base;        // the folder its links and pictures are found from
    int show = 0;            // NIB_SHOW_
    std::function<void(int row)> opened;  // a row was opened, or the page was closed: -1
};
std::string finishPage(Page& p);  // colours the rows and returns the text
