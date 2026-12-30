// Notebooks as they are read from a file: the part that searching on another computer needs too.
#include <algorithm>
#include <cstdio>
#include <random>
#include "notebook.h"
#include "text.h"

bool isNotebook(const std::string& path) { return path.size() > 6 && lower(path.substr(path.size() - 6)) == ".ipynb"; }

static std::string joined(const Json& j) {
    if (j.isString()) return j.s;
    std::string r;
    for (auto& x : j.a) r += x.str();
    return r;
}
// Jupyter sorts the names in its files.
void Notebook::put(Json& o, const std::string& key, Json v) {
    if (o.find(key)) { o.set(key, std::move(v)); return; }
    auto at = std::find_if(o.o.begin(), o.o.end(), [&](auto& m) { return m.first > key; });
    o.o.insert(at, {key, std::move(v)});
}
static bool goodKey(const std::string& s) {
    return !s.empty() && s.size() <= 64 && std::all_of(s.begin(), s.end(), [](unsigned char c) { return isalnum(c) || c == '-' || c == '_'; });
}

std::string Notebook::newKey() {
    static std::mt19937 rng{std::random_device{}()};
    while (true) {
        char b[9];
        snprintf(b, sizeof b, "%08x", (unsigned)rng());
        if (!records.count(b)) return b;
    }
}
Notebook::Record& Notebook::record(const std::string& key) {
    auto it = records.find(key);
    if (it != records.end()) return it->second;
    auto& r = records[key];
    r.json = Json::object({{"metadata", Json::object()}, {"source", Json::array()}});
    return r;
}
void Notebook::setField(const std::string& key, const std::string& name, Json v) { put(record(key).json, name, std::move(v)); }
void Notebook::describePython(const std::string& version) {
    Json m = root_["metadata"].isObject() ? root_["metadata"] : Json::object();
    if (m.find("kernelspec") || m.find("language_info")) return;
    put(m, "kernelspec", Json::object({{"display_name", "Python 3"}, {"language", "python"}, {"name", "python3"}}));
    put(m, "language_info", Json::object({{"file_extension", ".py"}, {"mimetype", "text/x-python"}, {"name", "python"}, {"version", version}}));
    put(root_, "metadata", m);
}

bool Notebook::load(const std::string& file, std::string& text, std::string& error) {
    text.clear();
    records.clear();
    if (trim(file).empty()) root_ = Json::object({{"cells", Json::array()}, {"metadata", Json::object()}, {"nbformat", 4}, {"nbformat_minor", 5}});
    else {
        root_ = Json::parse(file, &error);
        if (!error.empty()) return false;
        indent_ = 0;
        size_t nl = file.find('\n'), k = nl == std::string::npos ? nl : file.find_first_not_of(' ', nl + 1);
        if (k != std::string::npos && k < file.size() - 1) indent_ = std::max(1, (int)(k - nl - 1));
        newline_ = file.back() == '\n';
        crlf_ = nl != std::string::npos && nl && file[nl - 1] == '\r';
    }
    const Json* cells = root_.find("cells");
    if (!root_.isObject() || !cells || !cells->isArray()) { error = root_.find("worksheets") ? "it was written by an old version of Jupyter" : "it has no list of cells"; return false; }
    if (root_["nbformat"].integer() != 4) { error = "its format is version " + root_["nbformat"].dump() + ", not 4"; return false; }
    std::vector<Json> list = cells->a;
    root_.set("cells", Json::array());
    int n = 0;
    for (auto& c : list) {
        if (!c.isObject()) { error = "cell " + std::to_string(n + 1) + " is damaged"; return false; }
        std::string type = c["cell_type"].str(), key = c["id"].str(), source = joined(c["source"]);
        if (!goodKey(key) || records.count(key)) key = "n" + std::to_string(n);
        while (records.count(key)) key += "x";
        n++;
        if (source.find(std::string("\n") + kMark) != std::string::npos || marker(source)) { error = "it contains control characters"; return false; }
        auto& r = records[key];
        r.list = !c["source"].isString();
        if (c.find("source")) c.set("source", Json::array());
        r.json = std::move(c);
        if (!text.empty()) text += '\n';
        text += mark(type == "code" ? 'c' : type == "markdown" ? 'm' : 'r', key) + "\n" + source;
    }
    if (!n) { std::string key = newKey(); record(key); text = mark('c', key) + "\n"; }
    return true;
}
std::vector<std::string> notebookLines(std::string file) {
    if (trim(file).empty()) return {};
    Notebook n;
    std::string text, error;
    if (n.load(file, text, error)) file = std::move(text);
    auto lines = split(file, '\n');
    for (auto& l : lines) if (!l.empty() && l.back() == '\r') l.pop_back();
    if (lines.size() > 1 && lines.back().empty() && !error.empty()) lines.pop_back();
    return lines;
}
