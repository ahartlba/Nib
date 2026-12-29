#pragma once
#include <string>
#include <vector>
#include "json.h"

enum class Side { Center, Left, Right, Up, Down };

// How panes share the window: rows and columns nested to any depth. Panes are known by their
// position in reading order, so a list of panes in that order is all the owner has to keep.
class Grid {
public:
    struct Rect { float x = 0, y = 0, w = 0, h = 0; };
    struct Divider { Rect box; bool rows; };  // rows: the line runs left to right

    int count() const;
    int split(int pane, Side side);  // returns the position of the new pane
    int splitWithin(int pane, Side side, Rect all, float minW, float minH);  // -1 when there is no room
    void remove(int pane);           // the last one stays
    bool fits(Rect all, float minW, float minH, float slack = 0) const;
    void even() { even(root_); }
    void row(int n);                 // n equal columns
    std::vector<Rect> place(Rect all, std::vector<Divider>* dividers = nullptr, bool exact = false) const;  // exact: not on whole points
    void moveDivider(int divider, float to, Rect all, float minW, float minH);
    std::string describe(const std::vector<std::string>& names) const;  // "a | (b / c)"
    Json save() const { return save(root_); }
    bool load(const Json& j, int panes);  // false, and unchanged, unless it holds that many panes

private:
    struct Node { float size = 1; bool rows = false; std::vector<Node> kids; };  // no kids: a pane
    static int count(const Node& n);
    static void even(Node& n);
    static bool split(Node& n, int& pane, Side side, Node* parent, size_t at);
    static bool remove(Node& n, int& pane);
    static Json save(const Node& n);
    static bool load(const Json& j, Node& n, int depth);
    template <class F, class G> static void walk(Node& n, Rect r, bool exact, F& leaf, G& line);
    Node root_;
};
