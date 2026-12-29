#pragma once
#include <string>
#include <vector>

// The commits of a repository as a graph, and the two sides of a merge next to each other. Only computes.

struct GraphCommit {
    std::string hash;
    std::vector<std::string> parents;
    std::string author, mail, subject;
    long long time = 0;
};
extern const char* const kGraphFormat;  // for git log
std::vector<GraphCommit> parseGraph(const std::string& out);

// Every commit gets a lane, and lines lead from the middle of a row to the middle of the next one.
struct Lanes {
    struct Line { int row, from, to, colour; };
    std::vector<int> lane, colour;  // of every row
    std::vector<Line> lines;        // by row
    int count = 0;
};
Lanes layLanes(const std::vector<GraphCommit>& commits, bool more);  // more: the history goes on below

// A conflict in a file, where git put its signs, and what the sides say.
struct Conflict {
    int start = -1, base = -1, middle = -1, end = -1;  // lines with the signs; base is -1 if there is none
    std::vector<std::string> ours, theirs;
    std::string ourName, theirName;
};
std::vector<Conflict> findConflicts(const std::vector<std::string>& lines);

// Follows the conflicts of a file while it is edited. Which side was taken is read from the text, so undo needs nothing special.
class Merge {
public:
    enum { Left = 1, Right = 2, Swapped = 4, Open = 8, Edited = 16 };  // Swapped: both, the right one first
    struct Part {
        int start, end;  // lines of the file, end not included
        std::vector<std::string> marked, ours, theirs;  // marked: with git's signs
        unsigned state = Open;
    };
    std::vector<Part> parts;

    explicit Merge(const std::vector<std::string>& now);
    // Lines [at, at + old) of the text "before" became "fresh".
    void changed(const std::vector<std::string>& before, int at, int old, const std::vector<std::string>& fresh);
    void settle(const std::vector<std::string>& now);  // after that, finds out what the parts hold
    int open() const;
    std::vector<std::string> chosen(int part, bool right) const;  // what to put there when this side is switched on or off
private:
    static unsigned holds(const Part& p, const std::vector<std::string>& now, int start, int end);
    struct Try { int part, start, end; };
    std::vector<Try> tries_;  // a line right beside a part belongs to it if that makes sense
};

struct SideRow { int left = -1, right = -1, part = -1; bool leftNew = false, rightNew = false; };  // lines of the sides, -1: none
// ours, theirs and base are the whole files as git has them, now is the file with its conflicts.
std::vector<SideRow> mergeRows(const std::vector<std::string>& ours, const std::vector<std::string>& theirs, const std::vector<std::string>& base, const std::vector<std::string>& now, const Merge& m);
