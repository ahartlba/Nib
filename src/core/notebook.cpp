#include "notebook.h"
#include <algorithm>
#include <cstdio>
#include <random>
#include <set>
#include "editor.h"
#include "text.h"

bool isNotebook(const std::string& path) { return path.size() > 6 && lower(path.substr(path.size() - 6)) == ".ipynb"; }

static std::string joined(const Json& j) {
    if (j.isString()) return j.s;
    std::string r;
    for (auto& x : j.a) r += x.str();
    return r;
}
static Json listed(const std::string& s) {
    Json j = Json::array();
    for (size_t b = 0; b < s.size();) {
        size_t e = s.find('\n', b);
        e = e == std::string::npos ? s.size() : e + 1;
        j.a.push_back(s.substr(b, e - b));
        b = e;
    }
    return j;
}
// Jupyter sorts the names in its files.
static void put(Json& o, const std::string& key, Json v) {
    if (o.find(key)) { o.set(key, std::move(v)); return; }
    auto at = std::find_if(o.o.begin(), o.o.end(), [&](auto& m) { return m.first > key; });
    o.o.insert(at, {key, std::move(v)});
}
static void drop(Json& o, const std::string& key) { std::erase_if(o.o, [&](auto& m) { return m.first == key; }); }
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
std::string Notebook::language() const {
    const Json& m = root_["metadata"];
    std::string l = lower(m["language_info"]["name"].str(m["kernelspec"]["language"].str("python")));
    return l == "ipython" || l.empty() ? "python" : l == "c++" ? "cpp" : l;
}
std::string Notebook::kernel() const { return root_["metadata"]["kernelspec"]["name"].str(); }

std::string Notebook::dump(const Document& d) const {
    Json out = root_;
    std::vector<Json> list;
    std::set<std::string> seen, ids;
    bool named = root_["nbformat_minor"].integer() >= 5;
    auto& cells = d.cells();
    for (auto& c : cells) ids.insert(c.key);
    for (auto& c : cells) {
        auto it = records.find(c.key);
        bool again = !seen.insert(c.key).second;
        Json j = it != records.end() && !again ? it->second.json : Json::object({{"metadata", Json::object()}, {"source", Json::array()}});
        std::string was = j["cell_type"].str(), source = cellSource(d, c);
        std::string type = c.type == 'c' ? "code" : c.type == 'm' ? "markdown" : was == "code" || was == "markdown" || was.empty() ? "raw" : was;
        if (was != type) put(j, "cell_type", type);
        if (c.type == 'c') {
            if (!j.find("execution_count")) put(j, "execution_count", Json());
            if (!j.find("outputs")) put(j, "outputs", Json::array());
        } else if (type != was) { drop(j, "execution_count"); drop(j, "outputs"); }
        if (named && !j.find("id")) {
            std::string id = c.key;
            for (int i = 1; again && !ids.insert(id = c.key.substr(0, 50) + "-" + std::to_string(i)).second;) i++;
            put(j, "id", id);
        }
        bool asList = it == records.end() || it->second.list;
        put(j, "source", asList ? listed(source) : Json(source));
        list.push_back(std::move(j));
    }
    out.set("cells", Json::array(std::move(list)));
    std::string s = out.dump(indent_);
    if (newline_) s += '\n';
    if (crlf_) {
        std::string r;
        for (char ch : s) { if (ch == '\n') r += '\r'; r += ch; }
        return r;
    }
    return s;
}

std::string cellTitle(std::string_view m) { return m.size() > 1 && m[1] == 'c' ? "Code cell" : m.size() > 1 && m[1] == 'm' ? "Markdown cell" : "Raw cell"; }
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
std::string cellSource(const Document& d, const Notebook::Cell& c) {
    std::string s;
    for (int l = c.first; l <= c.last; l++) { if (l > c.first) s += '\n'; s += d.line(l); }
    return s;
}

std::string notebookCode(const Document& d) {
    std::string out;
    for (auto& c : d.cells()) {
        if (c.head) out += '\n';  // instead of the marker
        bool code = c.type == 'c' && d.lang->id == "python";
        if (code) {
            std::string first = trim(d.line(c.first));
            // Only these keep the rest of the cell Python.
            if (startsWith(first, "%%")) { std::string w = first.substr(0, first.find(' ')); code = w == "%%time" || w == "%%timeit" || w == "%%capture" || w == "%%prun"; }
        }
        for (int l = c.first; l <= c.last; l++) {
            out += '\n';
            if (!code) continue;
            const std::string& s = d.line(l);
            size_t i = s.find_first_not_of(" \t");
            if (i == std::string::npos) continue;
            size_t eq = s.find('='), v = eq == std::string::npos ? eq : s.find_first_not_of(' ', eq + 1), end = s.find_last_not_of(" \t");
            // An operator such as % or ? can also start or end a line inside brackets.
            bool open = d.openBrackets(l, c.first);
            if (!open && (s[i] == '%' || s[i] == '!' || s[i] == '?' || (s[end] == '?' && s.find('#') == std::string::npos))) out += s.substr(0, i) + "pass";
            else if (!open && v != std::string::npos && (s[v] == '!' || s[v] == '%') && v + 1 < s.size() && s[v + 1] != '=') out += s.substr(0, eq) + "= ...";
            else out += s;
        }
    }
    return out;
}

// ---------------------------------------------------------------- changing cells

namespace {
struct Structural {  // lets edits through that touch marker lines
    Document& d;
    bool was;
    explicit Structural(Document& d) : d(d), was(d.structural) { d.structural = true; }
    ~Structural() { d.structural = was; }
};
int endCol(const Document& d, int line) { return (int)d.line(line).size(); }
std::string whole(const Document& d, const Notebook::Cell& c) { return d.slice({{c.head, 0}, {c.last, endCol(d, c.last)}}); }
}
void insertCell(Editor& e, int at, char type, const std::string& source, const std::string& key) {
    Document& d = *e.doc;
    auto cells = d.cells();
    std::string k = key.empty() ? d.notebook->newKey() : key;
    d.notebook->record(k);
    std::string text = Notebook::mark(type, k) + "\n" + source;
    int head = at < (int)cells.size() ? cells[at].head : d.lineCount();
    Pos p = at < (int)cells.size() ? Pos{head, 0} : d.end();
    {
        Structural s(d);
        e.applyEdits({{{p, p}, at < (int)cells.size() ? text + "\n" : "\n" + text}});
    }
    e.setCursor({head + 1, 0});
}
void deleteCell(Editor& e, int i) {
    Document& d = *e.doc;
    auto cells = d.cells();
    if (i < 0 || i >= (int)cells.size()) return;
    auto& c = cells[i];
    Structural s(d);
    if (cells.size() == 1) {
        std::string k = d.notebook->newKey();
        d.notebook->record(k);
        e.applyEdits({{{{0, 0}, d.end()}, Notebook::mark('c', k) + "\n"}});
        return e.setCursor({1, 0});
    }
    bool last = i + 1 == (int)cells.size();
    Range r = last ? Range{{c.head - 1, endCol(d, c.head - 1)}, d.end()} : Range{{c.head, 0}, {cells[i + 1].head, 0}};
    e.applyEdits({{r, ""}});
    e.setCursor({last ? cells[i - 1].first : c.head + 1, 0});
}
void moveCell(Editor& e, int i, int dir) {
    Document& d = *e.doc;
    auto cells = d.cells();
    int a = dir < 0 ? i - 1 : i, b = a + 1;
    if (i < 0 || a < 0 || b >= (int)cells.size()) return;
    Pos p = e.main().head;
    int off = p.line - cells[i].head, na = cells[a].last - cells[a].head + 1, nb = cells[b].last - cells[b].head + 1;
    Structural s(d);
    e.applyEdits({{{{cells[a].head, 0}, {cells[b].last, endCol(d, cells[b].last)}}, whole(d, cells[b]) + "\n" + whole(d, cells[a])}});
    e.setCursor({cells[a].head + (dir < 0 ? 0 : nb) + std::clamp(off, 1, (dir < 0 ? nb : na) - 1), p.col});
}
void changeCell(Editor& e, int i, char type) {
    Document& d = *e.doc;
    auto cells = d.cells();
    if (i < 0 || i >= (int)cells.size() || cells[i].type == type) return;
    Structural s(d);
    e.applyEdits({{{{cells[i].head, 1}, {cells[i].head, 2}}, std::string(1, type)}});
}
void headCell(Editor& e, int i, int level) {
    Document& d = *e.doc;
    auto cells = d.cells();
    if (i < 0 || i >= (int)cells.size()) return;
    int l = cells[i].first;
    auto& s = d.line(l);
    size_t n = std::min(s.find_first_not_of('#'), s.size());
    if (n && n < s.size() && s[n] != ' ') n = 0;  // such as #!
    while (n && n < s.size() && s[n] == ' ') n++;
    Structural st(d);
    e.applyEdits({{{{cells[i].head, 1}, {cells[i].head, 2}}, "m"}, {{{l, 0}, {l, (int)n}}, std::string(level, '#') + " "}});
    e.setCursor({l, 0});
}
void splitCell(Editor& e) {
    Document& d = *e.doc;
    auto c = d.cells()[d.cellAt(e.main().head.line)];
    Pos lo = e.main().lo();
    std::string k = d.notebook->newKey();
    d.notebook->record(k);
    // The line break next to the caret becomes the border.
    Pos z = lo.col == endCol(d, lo.line) && lo.line < c.last ? Pos{lo.line + 1, 0} : lo;
    Pos a = lo.col == 0 && lo.line > c.first ? Pos{lo.line - 1, endCol(d, lo.line - 1)} : lo;
    if (a != lo) z = lo;
    Structural s(d);
    e.applyEdits({{{a, z}, "\n" + Notebook::mark(c.type, k) + "\n"}});
    e.setCursor({a.line + 2, 0});
}
void joinCells(Editor& e, int i) {
    Document& d = *e.doc;
    auto cells = d.cells();
    if (i < 0 || i + 1 >= (int)cells.size()) return;
    Structural s(d);
    e.applyEdits({{{{cells[i].last, endCol(d, cells[i].last)}, {cells[i + 1].first, 0}}, "\n"}});
    e.setCursor({cells[i].last + 1, 0});
}
void repairCells(Document& d) {
    std::vector<Edit> edits;
    if (!Notebook::marker(d.line(0))) {
        std::string k = d.notebook->newKey();
        d.notebook->record(k);
        edits.push_back({{{0, 0}, {0, 0}}, Notebook::mark('c', k) + "\n"});
    }
    for (int l = 0; l < d.lineCount(); l++)
        if (Notebook::marker(d.line(l)) && (l + 1 == d.lineCount() || Notebook::marker(d.line(l + 1)))) { Pos p{l, endCol(d, l)}; edits.push_back({{p, p}, "\n"}); }
    Structural s(d);
    if (!edits.empty()) d.apply(std::move(edits));
}
