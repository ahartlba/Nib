#pragma once
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include "document.h"
#include "editor.h"

struct FileEntry { std::string name; bool dir; };
bool excluded(const std::string& name, const std::vector<std::string>& patterns);  // * and ? match within a name
std::vector<FileEntry> listDir(const std::string& path);  // folders first
bool isDir(const std::string& path);
bool fileExists(const std::string& path);  // files and folders
bool dirExists(const std::string& path);
std::string dirName(const std::string& path);
std::string nameOf(const std::string& path);  // the last part
std::string absolutePath(const std::string& path);

// All project files, relative to root. Honours .gitignore inside git repositories.
void indexFiles(const std::string& root, std::vector<std::string> exclude, std::function<void(std::vector<std::string>)> done);

struct SearchHit { std::string path; int line; int start, end; std::string text; int offset = 0; };  // text: around it, from offset in its line on
struct SearchJob {
    std::atomic<bool> cancel{false};
    std::string error;              // why it found nothing, once it is finished
    std::function<void()> stopped;  // it runs on another computer, which has to be told
    void stop() { if (!cancel.exchange(true) && stopped) stopped(); }
};
std::shared_ptr<SearchJob> searchFiles(const std::string& root, std::vector<std::string> files, std::string query, FindOptions opt,
                                       std::function<void(std::vector<SearchHit>, bool finished)> batch, int limit = 5000,
                                       std::map<std::string, std::string> open = {});  // open: texts that take the place of a file's
// How much of a long line is kept with a match
void keepLine(SearchHit& h, const std::string& line);
void searchText(const std::string& path, const std::string& text, const Finder& f, size_t limit, std::vector<SearchHit>& out);

// The edits that replace hits of one line. Hits that are not there any more, or not in the same words, are left out.
struct HitEdit { int start, end; std::string text; };
std::vector<HitEdit> replaceHits(const std::string& line, const SearchHit* first, const SearchHit* last, const Finder& f, const std::string& with, bool regex);
// The same in a file, whose other bytes stay as they are. Hits by line and start.
struct FileReplaced { std::string path, before, after, error; int count = 0, skipped = 0; std::vector<Edit> edits; };
void replaceInFiles(const std::string& root, std::map<std::string, std::vector<SearchHit>> hits, std::string query, FindOptions opt, std::string with,
                    std::function<void(std::vector<FileReplaced>)> done);

// Line diff between committed and current text, as per line marks. `from` receives the committed line
// each current line stands for, or -1.
struct LineMark { enum : char { None, Added, Modified, DeletedAbove }; };
std::vector<char> diffMarks(const std::vector<std::string>& base, const std::vector<std::string>& now, std::vector<int>* from = nullptr);

bool isPicture(const std::string& path);  // by the name; SVG counts as text
