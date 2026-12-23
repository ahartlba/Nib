#pragma once
#include <memory>
#include <string>
#include <vector>
#include "document.h"

// A git command line that only reads. A repository's own configuration can name programs to run
// (monitors, hooks, signature checks, transports), so those are switched off.
std::vector<std::string> gitArgs(std::vector<std::string> args, const std::vector<std::string>& environment = {});
// Content filters set by the repository itself, switched off for commands that read the working files.
// Takes the output of kGitFilters and returns additions for the environment.
extern const std::vector<std::string> kGitFilters;
std::vector<std::string> gitFilterOverrides(const std::string& out);

struct Commit {
    std::string hash, author, mail, subject, body;
    long long time = 0;
    std::string path;  // of the file in question, relative to the repository
};
struct Blame {
    std::vector<Commit> commits;
    std::vector<int> line;  // index into commits for every line
    std::vector<int> orig;  // line number in that commit, from 1
};
Blame parseBlame(const std::string& porcelain);
extern const char* const kGitLogFormat;
std::vector<Commit> parseLog(const std::string& out, const std::string& path = "");
struct GitFile { std::string path, from; char state; bool staged = false; };  // M, A, D, R, U (conflict) or ? (not tracked)
std::vector<GitFile> parseStatus(const std::string& out);  // one entry per file
struct GitChanges {
    std::string branch, upstream;
    int ahead = 0, behind = 0;
    std::vector<GitFile> staged, open;  // a file can be in both
};
GitChanges parseChanges(const std::string& out);  // of git status --porcelain=v1 -b -z
// A git command line that changes the repository the way the terminal would, hooks and filters included.
// Run it with its errors in the output.
std::vector<std::string> gitWriteArgs(std::vector<std::string> args, bool literalPaths);

std::string timeAgo(long long then, long long now);
std::string timeText(long long t);

// A read-only page of changes. One row is one line of the document that shows it.
struct DiffRow {
    char kind = ' ';  // T title, M message, F file, H gap, or the usual ' ', '+' and '-'
    std::string text, path;
    int oldNo = 0, newNo = 0;
    int from = 0, to = 0;  // the part that differs from its counterpart
    std::vector<Token> tokens;
    const Lang* lang = nullptr;  // of a file, where its name does not tell
};
struct DiffView {
    std::string key, root;  // root is the repository
    std::vector<DiffRow> rows;
    int rowFor(const std::string& path, int newNo) const;  // closest row, 0 if the file is absent
};
void addChanges(DiffView& v, const std::string& path, const std::vector<std::string>& base, const Document& now);
void addPatch(DiffView& v, const std::string& patch);
void addCommit(DiffView& v, const std::string& out, long long now);  // git show with kGitShowFormat
extern const char* const kGitShowFormat;
std::string finishView(DiffView& v);  // colours the rows and returns the text

// The block of uncommitted lines around a line: lines [a, b) of the document stand for [c, d) of the base.
struct ChangeBlock { int a = 0, b = 0, c = 0, d = 0; bool any() const { return a < b || c < d; } };
ChangeBlock changeAt(const Document& d, int line);
Edit revertEdit(const Document& d, const ChangeBlock& b);
