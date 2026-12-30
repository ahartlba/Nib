#include "tools.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include "programs.h"
#include "project.h"
#include "remote.h"
#include "system.h"
#include "text.h"

static Json listOf(const std::vector<std::string>& v) { Json j = Json::array(); for (auto& s : v) j.a.push_back(s); return j; }
static std::vector<std::string> strings(const Json& j) { std::vector<std::string> v; for (auto& x : j.a) v.push_back(x.str()); return v; }
// Asks over there. The path is what the question is about.
static std::optional<Json> asked(const char* what, const std::string& at, Json q = Json::object()) {
    Json r;
    std::string error;
    q.set("op", "tool");
    q.set("what", what);
    q.set("path", remote::inner(at));
    if (!remote::question(at, std::move(q), r, error)) return {};
    return r;
}
static std::string outside(const std::string& at, const std::string& path) { return path.empty() ? "" : remote::outer(remote::host(at), path); }

std::string systemOf(const std::string& at) { return remote::is(at) ? remote::about(remote::host(at)).system : sys::kSystem; }
std::string homeOf(const std::string& at) { return remote::is(at) ? outside(at, remote::about(remote::host(at)).home) : sys::home(); }
std::string besides(const std::string& root, const std::string& file) {
    if (!remote::is(root)) return sys::isAbsolute(file) ? file : root + "/" + file;
    const bool full = startsWith(file, "/") || (file.size() > 2 && isalpha((unsigned char)file[0]) && file[1] == ':' && file[2] == '/');
    return full ? outside(root, file) : root + "/" + file;
}
std::vector<std::string> toolFor(const std::string& at, std::vector<std::string> c) {
    if (!remote::is(at) || c.empty() || !sys::here::isAbsolute(c[0])) return c;
    if (std::string there = outside(at, c[0]); fileExists(there)) { c[0] = there; return c; }
    c[0] = nameOf(c[0]);
    if (endsWith(lower(c[0]), ".exe") && systemOf(at) != "windows") c[0].resize(c[0].size() - 4);
    return c;
}

std::string findTool(const std::string& at, const std::vector<std::string>& names) {
    if (remote::is(at)) {
        auto r = asked("find", at, Json::object({{"names", listOf(names)}}));
        return r ? outside(at, (*r)["found"].str()) : "";
    }
    for (auto& n : names) if (std::string p = findProgram(n); !p.empty()) return p;
    return "";
}
std::string findPython(const std::string& project, const std::string& v) {
    if (remote::is(project)) {
        // Asked again and again, to notice when the project wants another one
        struct Kept { std::string path; std::chrono::steady_clock::time_point until; };
        static std::mutex m;
        static std::map<std::string, Kept> kept;
        const auto now = std::chrono::steady_clock::now();
        const std::string key = project + "\n" + v;
        { std::lock_guard g(m); if (auto it = kept.find(key); it != kept.end() && now < it->second.until) return it->second.path; }
        auto r = asked("python", project, Json::object({{"version", v}}));
        std::lock_guard g(m);
        if (!r) return kept.count(key) ? kept[key].path : "";
        kept[key] = {outside(project, (*r)["found"].str()), now + std::chrono::seconds(60)};
        return kept[key].path;
    }
    for (auto& c : sys::pythonPrograms(v)) {
        std::string p = findProgram(c);
        // Not one from the project itself, nor a shim that decides by the current folder.
        if (p.empty() || startsWith(p, project + "/") || p.find("/shims/") != std::string::npos || p.find("/.venv/") != std::string::npos || p.find("/venv/") != std::string::npos) continue;
        return sys::isAbsolute(c) ? c : p;
    }
    return "";
}
std::string toolHint(const std::string& at, const std::string& name) {
    if (!remote::is(at)) return sys::installHint(name);
    auto r = asked("hint", at, Json::object({{"name", name}}));
    std::string s = r ? (*r)["hint"].str() : "";
    return startsWith(s, "Run: ") ? "Run on " + remote::shown(remote::host(at)) + ": " + s.substr(5) : s;
}
std::string workFolder(const std::string& at, const std::string& prefix) {
    if (!remote::is(at)) return sys::tempFolder(prefix);
    auto r = asked("folder", at, Json::object({{"prefix", prefix}}));
    return r ? outside(at, (*r)["folder"].str()) : "";
}
void dropFolder(const std::string& path) {
    std::string error;
    std::error_code ignored;
    if (remote::is(path)) remote::erase(path, error);
    else if (!path.empty()) std::filesystem::remove_all(sys::native(path), ignored);
}

// ---------------------------------------------------------------- what a project has

static bool isProgram(const std::string& p) {
    std::string n = nameOf(p);
    if (sys::kWindows) return endsWith(lower(n), ".exe");
    if (n.find('.') != n.npos || findProgram(p).empty()) return false;
    std::string h(4, 0);
    std::ifstream(sys::native(p), std::ios::binary).read(h.data(), 4);
    return h == "\x7f" "ELF" || h == "\xcf\xfa\xed\xfe" || h == "\xca\xfe\xba\xbe";
}
std::vector<std::string> builtPrograms(const std::string& root) {
    std::vector<std::string> found;
    if (remote::is(root)) {
        if (auto r = asked("programs", root)) for (auto& p : strings((*r)["found"])) found.push_back(outside(root, p));
        return found;
    }
    int left = 20000;
    std::function<void(const std::string&, int, bool)> walk = [&](const std::string& dir, int deep, bool built) {
        if (deep > 8) return;
        for (auto& f : listDir(dir)) {
            if (--left < 0) return;
            std::string p = dir + "/" + f.name;
            if (f.dir) {
                if (f.name == "CMakeFiles" || f.name == "_deps" || f.name == "node_modules" || f.name == "Testing" || f.name[0] == '.') continue;
                if (built && endsWith(f.name, ".app")) { std::string x = p + "/Contents/MacOS/" + f.name.substr(0, f.name.size() - 4); if (fileExists(x)) found.push_back(x); continue; }
                if (endsWith(f.name, ".dSYM")) continue;
                walk(p, deep + 1, built || fileExists(p + "/CMakeCache.txt") || f.name == "build" || f.name == "bin" || f.name == "out" || f.name == "builddir");
            } else if (built && isProgram(p)) found.push_back(p);
        }
    };
    walk(root, 0, false);
    return found;
}

// The tests in a file of Python, as pytest finds them: functions test…, and those in classes Test… or of unittest.
std::vector<FoundTest> pythonTests(const std::string& text) {
    std::vector<FoundTest> r;
    std::string cls, quote;
    size_t deep = 0;
    int l = 0;
    for (auto& raw : ::split(text, '\n')) {
        std::string_view s = raw;
        size_t in = s.find_first_not_of(" \t");
        const int line = l++;
        // Strings over several lines may hold anything
        const bool inside = !quote.empty();
        for (size_t i = 0; i + 2 < s.size(); i++) {
            if (quote.empty() && s[i] == '#') break;
            std::string three(s.substr(i, 3));
            if (quote.empty() ? three == "\"\"\"" || three == "'''" : three == quote) { quote = quote.empty() ? three : ""; i += 2; }
        }
        if (inside || in == std::string::npos || s[in] == '#') continue;
        if (!cls.empty() && in <= deep) cls.clear();
        std::string_view t = s.substr(in);
        auto word = [&](size_t from) { size_t e = from; while (e < t.size() && isWordByte(t[e])) e++; return std::string(t.substr(from, e - from)); };
        if (startsWith(t, "class ") && !in) {
            std::string n = word(6);
            if (startsWith(n, "Test") || t.find("TestCase") != t.npos) { cls = n; deep = in; }
        } else {
            size_t d = startsWith(t, "async def ") ? 10 : startsWith(t, "def ") ? 4 : 0;
            if (!d || (in && cls.empty())) continue;
            std::string n = word(d);
            if (startsWith(n, "test")) r.push_back({cls.empty() ? n : cls + "::" + n, line});
        }
    }
    return r;
}
bool isTestFile(const std::string& name) { return endsWith(name, ".py") && (startsWith(name, "test_") || startsWith(name, "tests.") || endsWith(name, "_test.py") || startsWith(name, "test.")); }
std::optional<TestPlaces> findTests(const std::string& root, const std::vector<std::string>& skip) {
    TestPlaces r;
    if (remote::is(root)) {
        auto j = asked("tests", root, Json::object({{"skip", listOf(skip)}}));
        if (!j) return {};
        for (auto& f : (*j)["python"].a) {
            r.python.push_back({outside(root, f["path"].str()), {}});
            for (auto& t : f["tests"].a) if (t.a.size() == 2) r.python.back().tests.push_back({t.a[0].str(), t.a[1].integer()});
        }
        for (auto& b : strings((*j)["builds"])) r.builds.push_back(outside(root, b));
        return r;
    }
    int left = 30000;
    std::function<void(const std::string&, int)> walk = [&](const std::string& dir, int deep) {
        if (deep > 12) return;
        for (auto& f : listDir(dir)) {
            if (--left < 0) return;
            std::string path = dir + "/" + f.name, text, error;
            if (f.dir) {
                if (f.name[0] == '.' || excluded(f.name, skip) || fileExists(path + "/pyvenv.cfg")) continue;
                if (fileExists(path + "/CMakeCache.txt")) { if (fileExists(path + "/CTestTestfile.cmake")) r.builds.push_back(path); continue; }
                walk(path, deep + 1);
            } else if (isTestFile(f.name) && sys::readFile(path, text, error)) {
                if (auto t = pythonTests(text); !t.empty()) r.python.push_back({path, std::move(t)});
            }
        }
    };
    walk(root, 0);
    return r;
}

bool isLispFile(const std::string& name) { std::string l = lower(name); return endsWith(l, ".lisp") || endsWith(l, ".cl") || endsWith(l, ".lsp") || endsWith(l, ".asd"); }
std::vector<LispDefinition> lispDefinitions(const std::string& root, const std::vector<std::string>& files, const std::map<std::string, std::string>& open, const std::string& want) {
    std::vector<LispDefinition> found;
    std::vector<std::string> here;
    if (remote::is(root)) {  // only the texts that are not saved are looked at here
        Json skip = Json::array();
        for (auto& f : files) if (open.count(f)) { here.push_back(f); skip.a.push_back(f); }
        Json r, q = Json::object({{"op", "lisp"}, {"path", remote::inner(root)}, {"want", want}, {"skip", skip}});
        std::string error;
        if (remote::question(root, q, r, error)) for (auto& d : r["found"].a) if (d.a.size() == 5) found.push_back({d.a[0].str(), d.a[1].str(), d.a[2].str(), d.a[3].integer(), d.a[4].integer()});
    }
    for (auto& f : remote::is(root) ? here : files) {
        std::string text, err;
        if (auto o = open.find(f); o != open.end()) text = o->second;
        else if (auto info = sys::fileInfo(root + "/" + f); !info || info->size > 4 << 20 || !sys::readFile(root + "/" + f, text, err)) continue;
        int n = 0;
        for (auto& line : split(text, '\n')) {
            size_t b = line.find_first_not_of(" \t");
            if (b != std::string::npos && startsWith(lower(line.substr(b, 4)), "(def")) {
                size_t sp = line.find(' ', b), from = sp == std::string::npos ? sp : line.find_first_not_of(" (", sp), to = from == std::string::npos ? from : line.find_first_of(" ()\r", from);
                int score;
                if (from != std::string::npos) if (std::string name = line.substr(from, to == std::string::npos ? to : to - from); fuzzyMatch(want, name, score)) found.push_back({name, line.substr(b + 1, sp - b - 1), f, n, (int)from});
            }
            n++;
            if (found.size() > 2000) return found;
        }
    }
    return found;
}

// ---------------------------------------------------------------- programs that must do no harm

void runBoxed(const std::string& at, std::vector<std::string> argv, std::vector<std::pair<std::string, std::string>> files, std::function<void(int, std::string)> done, int timeoutMs) {
    if (remote::is(at)) return remote::box(at, std::move(argv), files, std::move(done), timeoutMs);
    std::string prog = findProgram(argv[0]);
    if (prog.empty()) return done(-1, "");
    if (!sys::canConfine()) return done(-3, "");
    const std::string where = sys::tempFolder("nib-box");
    if (where.empty()) return done(-4, "");
    std::string error;
    for (auto& [name, text] : files) sys::saveFile(where + "/" + nameOf(name), text, error);
    argv[0] = prog;
    for (auto& a : argv) for (size_t i = 0; (i = a.find("{box}", i)) != a.npos; i += where.size()) a.replace(i, 5, where);
    runAsync(sys::confined(std::move(argv), {where}), where, "", [where, done](int status, std::string out) {
        dropFolder(where);
        done(status == -1 ? -4 : status, std::move(out));
    }, timeoutMs);
}

// ---------------------------------------------------------------- the other side

Json answerTool(const Json& q) {
    const std::string what = q["what"].str(), path = q["path"].str();
    if (what == "find") return Json::object({{"found", findTool("", strings(q["names"]))}});
    if (what == "python") return Json::object({{"found", findPython(path, q["version"].str())}});
    if (what == "hint") return Json::object({{"hint", sys::installHint(q["name"].str())}});
    if (what == "folder") return Json::object({{"folder", sys::tempFolder(q["prefix"].str())}});
    if (what == "programs") return Json::object({{"found", listOf(builtPrograms(path))}});
    if (what == "tests") {
        auto t = findTests(path, strings(q["skip"]));
        Json files = Json::array();
        for (auto& f : t->python) {
            Json v = Json::array();
            for (auto& x : f.tests) v.a.push_back(Json::array({x.name, x.line}));
            files.a.push_back(Json::object({{"path", f.path}, {"tests", v}}));
        }
        return Json::object({{"python", files}, {"builds", listOf(t->builds)}});
    }
    return Json::object({{"error", "the helper does not know " + what}});
}
