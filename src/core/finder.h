#pragma once
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "system.h"

struct FindOptions {
    bool matchCase = false, wholeWord = false, regex = false;
    bool operator==(const FindOptions&) const = default;
};
// Compiled search query. Matches never span lines.
class Finder {
public:
    Finder() = default;
    Finder(const std::string& query, FindOptions opt);
    ~Finder();
    Finder(const Finder&) = delete;
    Finder& operator=(const Finder&) = delete;
    bool valid() const { return error.empty() && !query_.empty(); }
    // First match at or after `from`. Groups are byte ranges for $0..$9 in replacements.
    bool next(const std::string& line, size_t from, size_t& start, size_t& end, std::vector<std::pair<int, int>>* groups = nullptr) const;
    std::string expand(const std::string& replacement, const std::string& line, const std::vector<std::pair<int, int>>& groups) const;
    std::string error;

private:
    std::string query_, folded_;
    FindOptions opt_;
    std::unique_ptr<sys::Regex> re_;
};
