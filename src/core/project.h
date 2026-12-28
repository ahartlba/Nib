#pragma once
#include <atomic>
#include <functional>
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

struct SearchHit { std::string path; int line; int start, end; std::string text; };
struct SearchJob { std::atomic<bool> cancel{false}; };
std::shared_ptr<SearchJob> searchFiles(const std::string& root, std::vector<std::string> files, std::string query, FindOptions opt,
                                       std::function<void(std::vector<SearchHit>, bool finished)> batch, int limit = 5000);

// Line diff between committed and current text, as per line marks. `from` receives the committed line
// each current line stands for, or -1.
std::vector<char> diffMarks(const std::vector<std::string>& base, const Document& doc, std::vector<int>* from = nullptr);
