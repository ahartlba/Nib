// Tests in the sidebar: those of Python, found by reading the files, and those a CMake build folder lists. Nothing of a
// project runs before somebody asks for it: looking for tests only reads. Results come from the lines the runners print.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <set>
#include "../core/project.h"
#include "../core/python.h"
#include "../core/system.h"
#include "kit.h"

namespace {
using namespace kit;
using Args = std::vector<std::string>;
enum { kRun = 1, kStop, kFailed, kNote, kFiles = 100 };
enum State { None, Waiting, Passed, Failed, Skipped };

struct Test {
    std::string group, name;   // a file, or a build folder; Class::test_x, or what CTest calls it
    int line = -1;
    State state = None;
    std::string time, output, message, at;  // at: file:line of what went wrong
};
struct Group { std::string path, title; bool python = true; std::vector<int> tests; };

// The tests in a file of Python, as pytest finds them: functions test…, and those in classes Test… or of unittest.
struct Found { std::string name; int line; };
std::vector<Found> pythonTests(const std::string& text) {
    std::vector<Found> r;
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
// The last place in a file of the project that an output names: a.py:12: or a.cpp:12: or File "a.py", line 12
std::string placeIn(const std::string& out, const std::string& root, const std::string& prefer) {
    std::string best, any;
    for (auto& l : ::split(out, '\n')) {
        std::string file;
        int line = 0;
        if (size_t q = l.find("File \""); q != l.npos) {
            size_t e = l.find("\", line ", q + 6);
            if (e == l.npos) continue;
            file = l.substr(q + 6, e - q - 6); line = atoi(l.c_str() + e + 8);
        } else {
            size_t c = l.find(':', l.size() > 2 && l[1] == ':' ? 2 : 0);
            if (c == l.npos || c + 1 >= l.size() || !isdigit((unsigned char)l[c + 1])) {
                size_t p = l.find('(');  // a.cpp(12): as on Windows
                if (p == l.npos || p + 1 >= l.size() || !isdigit((unsigned char)l[p + 1]) || l.find("):", p) == l.npos) continue;
                c = p;
            }
            size_t b = l.find_last_of(" \t", c);
            b = b == l.npos ? 0 : b + 1;
            file = l.substr(b, c - b); line = atoi(l.c_str() + c + 1);
        }
        if (file.empty() || line < 1 || file.find('.') == file.npos) continue;
        std::replace(file.begin(), file.end(), '\\', '/');
        std::string full = sys::isAbsolute(file) ? file : root + "/" + file;
        if (!startsWith(full, root + "/") || full.find("/site-packages/") != full.npos || !fileExists(full)) continue;
        any = full + ":" + std::to_string(line);
        if (full == prefer) best = any;
    }
    return best.empty() ? any : best;
}

struct Tests {
    std::string root;
    std::vector<Test> all;
    std::vector<Group> groups;
    std::set<std::string> open;      // groups whose tests are listed
    bool shown = false, looked = false;
    // The run
    int process = 0, step = 0;
    std::string rest, output, current, currentGroup;
    bool python = true, pytest = false, stopped = false, build = false;
    double began = 0, took = 0;
    std::vector<std::vector<int>> queue;  // tests that run together, all of one group
    std::vector<int> lastRun, running;
    std::map<std::string, int> asked;      // whether pytest is there, by Python
    std::map<std::string, bool> havePytest;
    std::string marked;

    int find(const std::string& group, const std::string& name) { for (int i = 0; i < (int)all.size(); i++) if (all[i].name == name && all[i].group == group) return i; return -1; }

    // ------------------------------------------------------------ looking

    void look() {
        root = info(0, NIB_INFO_FOLDER);
        looked = true;
        std::vector<Test> old = std::move(all);
        std::map<std::string, size_t> before;
        for (size_t i = 0; i < old.size(); i++) before[old[i].group + "\n" + old[i].name] = i;
        auto keep = [&](std::vector<int>& v) { std::vector<std::pair<std::string, std::string>> n; for (int i : v) if (i < (int)old.size()) n.push_back({old[i].group, old[i].name}); return n; };
        auto wasLast = keep(lastRun), wasRunning = keep(running);
        std::vector<std::vector<std::pair<std::string, std::string>>> wasQueue;
        for (auto& q : queue) wasQueue.push_back(keep(q));
        all.clear();
        groups.clear();
        auto add = [&](Group& g, Test t) {
            if (auto i = before.find(t.group + "\n" + t.name); i != before.end()) { int line = t.line; t = old[i->second]; t.line = line; }
            g.tests.push_back((int)all.size());
            all.push_back(std::move(t));
        };
        std::vector<std::string> skip;
        for (auto& x : settingOf("testing.exclude").a) skip.push_back(x.str());
        int left = 30000;
        std::vector<std::string> builds;
        std::function<void(const std::string&, int)> walk = [&](const std::string& dir, int deep) {
            if (deep > 12) return;
            for (auto& f : listDir(dir)) {
                if (--left < 0) return;
                std::string path = dir + "/" + f.name;
                if (f.dir) {
                    if (f.name[0] == '.' || excluded(f.name, skip) || fileExists(path + "/pyvenv.cfg")) continue;
                    if (fileExists(path + "/CMakeCache.txt")) { if (fileExists(path + "/CTestTestfile.cmake")) builds.push_back(path); continue; }
                    walk(path, deep + 1);
                } else if (isTestFile(f.name)) {
                    auto text = readFile(path);
                    if (!text) continue;
                    Group g{path, path.substr(root.size() + 1), true, {}};
                    for (auto& t : pythonTests(*text)) { Test x; x.group = path; x.name = t.name; x.line = t.line; add(g, std::move(x)); }
                    if (!g.tests.empty()) groups.push_back(std::move(g));
                }
            }
        };
        if (!root.empty()) walk(root, 0);
        for (auto& b : builds) {
            Group g{b, b.substr(root.size() + 1) + " (CTest)", false, {}};
            for (auto& t : old) if (t.group == b) add(g, t);
            groups.push_back(std::move(g));
        }
        if (groups.size() == 1 || (open.empty() && all.size() <= 30)) for (auto& g : groups) open.insert(g.path);
        auto again = [&](const std::vector<std::pair<std::string, std::string>>& n) { std::vector<int> v; for (auto& [g, t] : n) if (int i = find(g, t); i >= 0) v.push_back(i); return v; };
        lastRun = again(wasLast); running = again(wasRunning);
        queue.clear();
        for (auto& q : wasQueue) if (auto v = again(q); !v.empty()) queue.push_back(v);
        draw();
    }

    // ------------------------------------------------------------ showing

    static State sum(const std::vector<Test>& all, const std::vector<int>& v) {
        State s = v.empty() ? None : Passed;
        bool none = false, waiting = false, skipped = true;
        for (int i : v) { State x = all[i].state; if (x == Failed) return Failed; none |= x == None; waiting |= x == Waiting; skipped &= x == Skipped; }
        return waiting ? Waiting : none ? None : !v.empty() && skipped ? Skipped : s;
    }
    void draw() {
        int passed = 0, failed = 0, skipped = 0;
        for (auto& t : all) { passed += t.state == Passed; failed += t.state == Failed; skipped += t.state == Skipped; }
        status(process ? "Tests\u2026" : failed ? plural(failed, "test") + " failed" : "");
        mark();
        if (!shown) return;
        Parts p;
        const bool none = groups.empty();
        if (process) p.add(NIB_PART_BUTTON, kStop, build ? "Building\u2026 Stop" : "Stop", NIB_PART_STRONG);
        else if (!none) {
            p.add(NIB_PART_BUTTON, kRun, "Run All", NIB_PART_STRONG | (failed ? NIB_PART_JOINED : 0));
            if (failed) p.add(NIB_PART_BUTTON, kFailed, "Run Failed Again");
        }
        if (passed + failed + skipped) {
            std::string s = std::to_string(passed) + " passed";
            if (failed) s += ", " + std::to_string(failed) + " failed";
            if (skipped) s += ", " + std::to_string(skipped) + " skipped";
            if (!process && took > 0) { char b[32]; snprintf(b, sizeof b, " \u00b7 %.1f s", took); s += b; }
            p.add(NIB_PART_NOTE, 0, s, 0, failed ? NIB_ERROR : NIB_MUTED);
        }
        auto signOf = [](State s) { return s == Passed ? "\u2713" : s == Failed ? "\u2717" : s == Waiting ? "\u2026" : s == Skipped ? "\u2013" : ""; };
        auto colour = [](State s) { return s == Failed ? NIB_ERROR : s == Skipped || s == Waiting ? NIB_MUTED : NIB_TEXT; };
        for (size_t g = 0; g < groups.size(); g++) {
            auto& x = groups[g];
            State s = sum(all, x.tests);
            std::string name = x.python ? baseName(x.path) : x.title, dir = x.python && x.title.size() > name.size() ? x.title.substr(0, x.title.size() - name.size() - 1) : "";
            auto& h = p.add(NIB_PART_ITEM, kFiles + (int)g, (open.count(x.path) ? "\u25be " : "\u25b8 ") + name, NIB_PART_RUN | NIB_PART_MENU, colour(s));
            h.detail = p.text.add(dir);
            h.tag = p.text.add(x.tests.empty() ? "" : std::string(signOf(s)) + " " + std::to_string(x.tests.size()));
            if (!open.count(x.path)) continue;
            if (x.tests.empty()) p.add(NIB_PART_ITEM, 0, "Run it once to see its tests", NIB_PART_INDENT, NIB_FAINT);
            std::string cls;
            for (int i : x.tests) {
                auto& t = all[i];
                size_t c = x.python ? t.name.find("::") : std::string::npos;
                std::string now = c == std::string::npos ? "" : t.name.substr(0, c);
                if (now != cls && !now.empty()) p.add(NIB_PART_ITEM, 0, now, NIB_PART_INDENT, NIB_MUTED);
                cls = now;
                auto& r = p.add(NIB_PART_ITEM, kFiles + 100000 + i, now.empty() ? t.name : t.name.substr(c + 2), NIB_PART_RUN | NIB_PART_MENU | (NIB_PART_INDENT * (now.empty() ? 1 : 2)), colour(t.state));
                r.detail = p.text.add(t.state == Failed ? t.message : "");
                r.tag = p.text.add((t.time.empty() ? "" : t.time + " ") + signOf(t.state));
            }
        }
        if (none) p.add(NIB_PART_HEADING, kNote, root.empty() ? "No folder is open" : "No tests found", 0, NIB_FAINT);
        showPanel(p);
    }
    std::map<std::string, NibDoc> docs;
    void mark(NibDoc only = 0) {  // what went wrong, after the line where it did
        std::string now;
        for (auto& t : all) if (t.state == Failed) now += t.at + "\n" + t.message + "\n";
        if (!only && now == marked) return;
        marked = now;
        for (auto& [path, d] : docs) {
            if (only && d != only) continue;
            Block text;
            std::vector<NibMark> v;
            std::set<int> had;
            for (auto& t : all) {
                if (t.state != Failed || !startsWith(t.at, path + ":")) continue;
                int l = atoi(t.at.c_str() + path.size() + 1) - 1;
                if (l < 0 || l >= nib_lines(d) || !had.insert(l).second) continue;
                v.push_back({{{l, 0}, {l, 0}}, NIB_MARK_END, NIB_ERROR, text.add("\u2717 " + (t.message.empty() ? "failed" : t.message.substr(0, 200)))});
            }
            std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.range.start.line < b.range.start.line; });
            nib_marks(d, nib_revision(d), 0, 0, 1 << 30, v.data(), (uint32_t)v.size(), text.s.data(), (uint32_t)text.s.size());
        }
    }
    void page(const std::string& title, const std::string& text) {
        std::vector<NibRow> rows;
        Block b;
        rows.push_back({NIB_ROW_TITLE, 0, 0, b.add(title), {}});
        for (auto& l : ::split(text, '\n')) if (rows.size() < 20000) rows.push_back({NIB_ROW_TEXT, 0, 0, b.add(l), {}});
        nib_page("output", 6, "Test Output", 11, rows.data(), (uint32_t)rows.size(), b.s.data(), (uint32_t)b.s.size(), 0);
    }

    // ------------------------------------------------------------ running

    void run(std::vector<int> v) {
        if (process) return toast("Tests are running already");
        if (v.empty()) return toast("There is no test to run");
        std::set<std::string> gs;
        lastRun = v;
        queue.clear();
        std::vector<int> py;
        for (int i : v) { gs.insert(all[i].group); all[i].state = Waiting; all[i].message = all[i].output = all[i].at = all[i].time = ""; }
        for (auto& g : groups) if (gs.count(g.path)) {
            std::vector<int> mine;
            for (int i : v) if (all[i].group == g.path) mine.push_back(i);
            if (g.python) py.insert(py.end(), mine.begin(), mine.end()); else queue.push_back(mine);
        }
        if (!py.empty()) queue.insert(queue.begin(), py);
        begin();
    }
    void runGroups(bool everything, const std::string& path) {  // also build folders whose tests are not known yet
        std::vector<int> v;
        bool unknown = false;
        for (auto& g : groups) if (everything || g.path == path) { v.insert(v.end(), g.tests.begin(), g.tests.end()); unknown |= g.tests.empty(); }
        if (process) return toast("Tests are running already");
        if (!unknown) return run(v);
        lastRun = v;
        queue.clear();
        std::vector<int> py;
        for (int i : v) { all[i].state = Waiting; all[i].message = all[i].output = all[i].at = ""; }
        for (auto& g : groups) if (everything || g.path == path) { if (g.python) py.insert(py.end(), g.tests.begin(), g.tests.end()); else { whole.push_back(g.path); } }
        if (!py.empty()) queue.push_back(py);
        begin();
    }
    std::vector<std::string> whole;  // build folders to run altogether
    void begin() {
        if (setting("testing.saveBeforeTest")) command("workbench.action.files.saveAll");
        output.clear();
        began = seconds();
        stopped = false;
        step = 0;
        proceed();
    }
    void launch(const std::string& dir, const Args& args) {
        rest.clear(); current.clear();
        std::string a = joinArgs(args);
        output += "$ " ;
        for (auto& x : args) output += (x.size() > 300 ? x.substr(0, 300) + "\u2026" : x) + " ";
        output += "\n";
        process = nib_start(dir.data(), (uint32_t)dir.size(), a.data(), (uint32_t)a.size(), NIB_RUN_ERRORS);
        draw();
    }
    void proceed() {
        build = false;
        if (stopped || (queue.empty() && whole.empty())) return finish();
        if (queue.empty()) { currentGroup = whole.back(); running.clear(); return cmake(); }
        running = queue.front();
        currentGroup = all[running[0]].group;
        python = true;
        for (auto& g : groups) if (g.path == currentGroup) python = g.python;
        if (!python) return cmake();
        std::string how = settingOf("testing.python").str("auto"), exe = projectPython(currentGroup, root);
        if (exe.empty()) { toast("No Python found", true); for (int i : running) all[i].state = None; queue.erase(queue.begin()); return proceed(); }
        if (how == "auto" && !havePytest.count(exe)) {
            std::string a = joinArgs({exe, "-c", "import importlib.util,sys; sys.exit(importlib.util.find_spec('pytest') is None)"});
            asked.clear();
            asked[exe] = process = nib_run(root.data(), (uint32_t)root.size(), a.data(), (uint32_t)a.size(), "", 0, 20000, 0);
            return draw();
        }
        pytest = how == "auto" ? havePytest[exe] : how == "pytest";
        Args args = {exe, "-m"};
        std::set<std::string> files;
        for (int i : running) files.insert(all[i].group);
        auto wholeFile = [&](const std::string& f) { for (auto& g : groups) if (g.path == f) return std::all_of(g.tests.begin(), g.tests.end(), [&](int i) { return std::find(running.begin(), running.end(), i) != running.end(); }); return false; };
        if (pytest) {
            args.insert(args.end(), {"pytest", "-v", "--tb=short", "--color=no", "-o", "console_output_style=classic"});
            for (auto& f : files) if (wholeFile(f)) args.push_back(f); else for (int i : running) if (all[i].group == f) args.push_back(f + "::" + all[i].name);
        } else {
            args.insert(args.end(), {"unittest", "-v"});
            for (auto& f : files) if (wholeFile(f)) args.push_back(module(f)); else for (int i : running) if (all[i].group == f) args.push_back(module(f) + "." + dotted(all[i].name));
        }
        launch(root, args);
    }
    std::string module(const std::string& f) const { std::string m = f.substr(root.size() + 1); m.resize(m.size() - 3); std::replace(m.begin(), m.end(), '/', '.'); return m; }
    static std::string dotted(std::string n) { if (size_t c = n.find("::"); c != n.npos) n.replace(c, 2, "."); return n; }
    std::string buildType() {
        auto s = readFile(currentGroup + "/CMakeCache.txt");
        size_t a = s ? s->find("CMAKE_CONFIGURATION_TYPES:") : std::string::npos;
        return a == std::string::npos ? "" : "Debug";
    }
    void cmake() {
        python = false;
        std::string type = buildType();
        if (setting("testing.buildFirst") && step == 0) {
            step = 1; build = true;
            Args a = {"cmake", "--build", currentGroup, "-j"};
            if (!type.empty()) a.insert(a.end(), {"--config", type});
            return launch(root, a);
        }
        step = 0;
        Args a = {"ctest", "--test-dir", currentGroup, "--output-on-failure", "--no-tests=ignore"};
        if (!type.empty()) a.insert(a.end(), {"-C", type});
        if (!running.empty()) {
            size_t of = 0;
            for (auto& g : groups) if (g.path == currentGroup) of = g.tests.size();
            if (running.size() < of) {
                std::string only;
                for (int i : running) { only += (only.empty() ? "^(" : "|"); for (char c : all[i].name) { if (strchr("\\^$.|?*+()[]{}", c)) only += '\\'; only += c; } }
                a.insert(a.end(), {"-R", only + ")$"});
            }
        }
        launch(root, a);
    }
    void finish() {
        process = 0;
        took = seconds() - began;
        queue.clear(); whole.clear(); running.clear();
        int failed = 0, passed = 0;
        for (auto& t : all) if (t.state == Waiting) t.state = None;
        for (int i : lastRun) if (i < (int)all.size()) { failed += all[i].state == Failed; passed += all[i].state == Passed; }
        for (auto& g : groups) if (sum(all, g.tests) == Failed) open.insert(g.path);
        if (!shown && !stopped) toast(failed ? std::to_string(failed) + " of " + plural(failed + passed, "test") + " failed" : plural(passed, "test") + " passed", failed);
        draw();
    }

    // ------------------------------------------------------------ what the runners print

    void set(int i, State s, const std::string& time = "") { if (i < 0) return; all[i].state = s; all[i].time = time; }
    void lineOf(const std::string& l) {
        if (build) return;
        if (python && pytest) {
            size_t a = l.find("::");
            if (a == l.npos || l[0] == ' ' || !endsWith(l.substr(0, a), ".py")) return;
            for (auto& [word, s] : {std::pair<const char*, State>{" PASSED", Passed}, {" FAILED", Failed}, {" ERROR", Failed}, {" SKIPPED", Skipped}, {" XFAIL", Skipped}, {" XPASS", Passed}}) {
                size_t e = l.rfind(word);
                if (e == l.npos || e < a) continue;
                std::string f = l.substr(0, a), name = l.substr(a + 2, e - a - 2);
                if (size_t b = name.find('['); b != name.npos) name.resize(b);  // each set of values is a run of the same test
                int i = find(root + "/" + f, name);
                if (i < 0) for (int k = 0; k < (int)all.size(); k++) if (all[k].name == name && endsWith(all[k].group, "/" + f)) i = k;
                if (i >= 0 && !(all[i].state == Failed && s != Failed)) set(i, s);
                return;
            }
        } else if (python) {  // test_x (pkg.test_a.TestX.test_x) ... ok, before 3.11 without the last part. A docstring puts the end on another line
            size_t open = l.find(" ("), close = l.find(')', open == l.npos ? 0 : open);
            if (startsWith(l, "test") && open != l.npos && close != l.npos) {
                std::string name = l.substr(0, open), where = l.substr(open + 2, close - open - 2);
                current = endsWith(where, "." + name) ? where : where + "." + name;
            }
            size_t e = l.rfind(" ... ");
            if (e == l.npos && !startsWith(l, "ok") && !startsWith(l, "FAIL") && !startsWith(l, "ERROR")) return;
            std::string r = e == l.npos ? l : l.substr(e + 5);
            State s = r == "ok" || startsWith(r, "expected failure") ? Passed : startsWith(r, "FAIL") || startsWith(r, "ERROR") ? Failed : startsWith(r, "skipped") ? Skipped : None;
            if (s != None && !current.empty()) { set(byModule(current), s); current.clear(); }
        } else {  //  1/10 Test  #1: unit .............   Passed    1.20 sec
            size_t a = l.find(" Test"), h = l.find('#');
            if (a == l.npos || h == l.npos || l.find('/') > a) { if (int i = find(currentGroup, current); i >= 0 && all[i].state == Failed && l.find(" Start") == l.npos) all[i].output += l + "\n"; return; }
            size_t c = l.find(": ", h), sec = l.rfind(" sec");
            if (c == l.npos || sec == l.npos) return;
            std::string s = l.substr(c + 2, sec - c - 2);
            size_t t = s.find_last_of(" ");
            std::string time = trim(s.substr(t + 1));
            size_t dots = s.find(" ...");
            State st = s.find(" Passed ") != s.npos ? Passed : s.find("Not Run") != s.npos || s.find("***Skipped") != s.npos ? Skipped : Failed;
            size_t e = dots != s.npos ? dots : s.find(st == Passed ? " Passed " : "***");
            std::string name = trim(s.substr(0, e));
            int i = find(currentGroup, name);
            if (i < 0) for (auto& g : groups) if (g.path == currentGroup) { i = (int)all.size(); all.push_back({currentGroup, name}); g.tests.push_back(i); lastRun.push_back(i); }
            current = name;
            char b[32];
            snprintf(b, sizeof b, "%.*f s", atof(time.c_str()) < 10 ? 2 : 0, atof(time.c_str()));
            set(i, st, b);
        }
    }
    int byModule(const std::string& where) {  // pkg.test_a.TestX.test_x
        for (int i = 0; i < (int)all.size(); i++) if (std::string m = endsWith(all[i].group, ".py") ? module(all[i].group) + "." + dotted(all[i].name) : ""; !m.empty() && (m == where || endsWith(m, "." + where))) return i;
        return -1;
    }
    // Why tests failed stands at the end
    void reasons(const std::string& out) {
        auto lines = ::split(out, '\n');
        int now = -1;
        bool failures = false;
        for (size_t k = 0; k < lines.size(); k++) {
            auto& l = lines[k];
            if (pytest && startsWith(l, "====")) { failures = l.find(" FAILURES ") != l.npos || l.find(" ERRORS ") != l.npos; now = -1; continue; }
            if (pytest && failures && startsWith(l, "____")) {  // ___ TestX.test_b[1] ___
                std::string name = trim(l.substr(std::min(l.find(' '), l.size())));
                if (size_t e = name.rfind(" ___"); e != name.npos) name = trim(name.substr(0, name.find(" __")));
                if (size_t e = name.find('['); e != name.npos) name.resize(e);
                for (auto* w : {"ERROR at setup of ", "ERROR at teardown of "}) if (startsWith(name, w)) name = name.substr(strlen(w));
                now = -1;
                for (int i : running) if (dotted(all[i].name) == name && all[i].state == Failed && (now < 0 || all[now].output.size())) if (all[i].output.empty()) { now = i; break; }
                continue;
            }
            if (!pytest && startsWith(l, "====") && l.size() > 60) { now = -1; continue; }
            if (!pytest && (startsWith(l, "FAIL: ") || startsWith(l, "ERROR: "))) {
                size_t a = l.find(' ') + 1, open = l.find(" (", a), close = l.find(')', open == l.npos ? 0 : open);
                if (open == l.npos || close == l.npos) continue;
                std::string name = l.substr(a, open - a), where = l.substr(open + 2, close - open - 2);
                now = byModule(endsWith(where, "." + name) ? where : where + "." + name);
                if (k + 1 < lines.size() && startsWith(lines[k + 1], "----")) k++;
                continue;
            }
            if (!pytest && startsWith(l, "Ran ")) now = -1;
            if (now >= 0) all[now].output += l + "\n";
        }
        for (int i : running) explain(all[i]);
    }
    void explain(Test& t) {
        if (t.state != Failed) return;
        const bool py = endsWith(t.group, ".py");
        t.at = placeIn(t.output, root, py ? t.group : "");
        if (t.at.empty() && py && t.line >= 0) t.at = t.group + ":" + std::to_string(t.line + 1);
        std::string last;
        for (auto& l : ::split(t.output, '\n')) {
            std::string s = trim(l);
            if (py && startsWith(l, "E ")) { if (last.empty()) last = trim(l.substr(1)); }
            else if (!pytest && py && !s.empty() && l[0] != ' ' && l.find("Error") != l.npos) last = s;
            else if (!py && last.empty() && (s.find("FAILED") != s.npos || s.find("error") != s.npos || s.find("Failure") != s.npos || s.find("ssertion") != s.npos)) last = s;
        }
        if (startsWith(last, "AssertionError: ")) last = last.substr(16);
        t.message = last;
    }
    void ended(int status, const std::string& why) {
        if (!rest.empty()) { lineOf(rest); rest.clear(); }
        process = 0;
        if (status == -1 && !stopped) { output += why + "\n"; toast(python ? "Python did not start: " + why : (build ? "cmake" : "ctest") + std::string(" did not start: ") + why, true); }
        if (build) {
            if (status && !stopped) { toast("The build failed", true); page("Building " + currentGroup.substr(root.size() + 1), output); stopped = true; }
            else return cmake();
        }
        if (python) reasons(output.substr(output.rfind("\n$ ") == std::string::npos ? 0 : output.rfind("\n$ ")));
        else for (auto& t : all) if (t.group == currentGroup) explain(t);
        if (python && status && !stopped && std::none_of(running.begin(), running.end(), [&](int i) { return all[i].state == Failed; })) { toast("The tests did not run", true); page("Tests", output); }
        for (int i : running) if (all[i].state == Waiting) all[i].state = None;
        if (!queue.empty()) queue.erase(queue.begin()); else if (!whole.empty()) whole.pop_back();
        proceed();
    }

    // ------------------------------------------------------------ events

    std::vector<int> atCaret(NibDoc d, int line) {
        std::string path = info(d, NIB_INFO_PATH);
        int best = -1;
        for (int i = 0; i < (int)all.size(); i++) if (all[i].group == path && all[i].line <= line && (best < 0 || all[i].line > all[best].line)) best = i;
        if (best < 0) return {};
        // On the line of a class: all of it
        std::string l = trim(textOf(d, line));
        if (startsWith(l, "class ")) { std::vector<int> v; for (int i = 0; i < (int)all.size(); i++) if (all[i].group == path && startsWith(l.substr(6), all[i].name.substr(0, all[i].name.find("::")))) v.push_back(i); return v; }
        return {best};
    }
    std::vector<int> failedOnes() { std::vector<int> v; for (int i = 0; i < (int)all.size(); i++) if (all[i].state == Failed) v.push_back(i); return v; }
    void stop() { if (!process) return; stopped = true; nib_end(process); }
    void showOutput(int test = -1) {
        if (test >= 0 && !all[test].output.empty()) return page(all[test].name, all[test].output);
        if (output.empty()) return toast("No tests have run yet");
        page("Tests", output);
    }
    void doIt(const NibEvent& e) {
        if (!looked || root != info(0, NIB_INFO_FOLDER)) look();
        switch (e.id) {
            case 0: return runGroups(true, "");
            case 1: { std::string p = info(e.doc, NIB_INFO_PATH); look(); return runGroups(false, p); }
            case 2: look(); return run(atCaret(e.doc, e.range.end.line));
            case 3: return run(failedOnes());
            case 4: return run(lastRun);
            case 5: return stop();
            case 6: return showOutput();
            case 7: havePytest.clear(); return look();
        }
    }
    std::string menuGroup;
    int menuTest = -1;
    void panel(int id, int what) {
        if (what == NIB_DO_SHOWN) { shown = true; return look(); }
        if (id == kRun) return runGroups(true, "");
        if (id == kStop) return stop();
        if (id == kFailed) return run(failedOnes());
        if (id < kFiles) return;
        const bool one = id >= kFiles + 100000;
        const int i = id - kFiles - (one ? 100000 : 0);
        if (i >= (int)(one ? all.size() : groups.size())) return;
        if (what == NIB_DO_MENU) {
            menuTest = one ? i : -1; menuGroup = one ? all[i].group : groups[i].path;
            Block b;
            std::vector<NibItem> v = {{b.add("Run"), {}, {}}, {b.add("Go to Test"), {}, {}}, {b.add("Show Output"), {}, {}}};
            return nib_menu(1, v.data(), (uint32_t)v.size(), b.s.data(), (uint32_t)b.s.size());
        }
        if (what == NIB_DO_RUN) return one ? run({i}) : runGroups(false, groups[i].path);
        if (what != NIB_DO_OPEN) return;
        if (!one) { if (!open.erase(groups[i].path)) open.insert(groups[i].path); return draw(); }
        go(i);
    }
    void go(int i) {
        auto& t = all[i];
        if (t.state == Failed && !t.at.empty()) return kit::open(t.at);
        if (endsWith(t.group, ".py")) return kit::open(t.group + ":" + std::to_string(t.line + 1));
        if (!t.output.empty()) showOutput(i);
    }
    void event(const NibEvent& e) {
        switch (e.kind) {
            case NIB_COMMAND: return doIt(e);
            case NIB_PANEL: return panel(e.id, e.a);
            case NIB_PICK:
                if (e.a == 0) return menuTest >= 0 ? run({menuTest}) : runGroups(false, menuGroup);
                if (e.a == 1) { if (menuTest >= 0) return go(menuTest); return kit::open(endsWith(menuGroup, ".py") ? menuGroup : root + "/CMakeLists.txt"); }
                return showOutput(menuTest);
            case NIB_FOLDER: stop(); all.clear(); groups.clear(); lastRun.clear(); looked = false; took = 0; if (shown) look(); else draw(); return;
            case NIB_ACTIVE: shown = shown && e.a & 2; return;
            case NIB_DOC_OPEN: { std::string p = info(e.doc, NIB_INFO_PATH); std::erase_if(docs, [&](auto& x) { return x.second == e.doc; }); if (!p.empty()) { docs[p] = e.doc; if (!marked.empty()) mark(e.doc); } return; }
            case NIB_DOC_CLOSE: std::erase_if(docs, [&](auto& x) { return x.second == e.doc; }); return;
            case NIB_DOC_SAVED: if (looked && shown && !process && isTestFile(baseName(info(e.doc, NIB_INFO_PATH)))) look(); return;
            case NIB_OUTPUT: {
                if (e.id != process) return;
                std::string s = said();
                std::erase(s, '\r');
                if (output.size() < 32u << 20) output += s;
                rest += s;
                size_t b = 0;
                for (size_t n; (n = rest.find('\n', b)) != std::string::npos; b = n + 1) lineOf(rest.substr(b, n - b));
                rest.erase(0, b);
                return draw();
            }
            case NIB_RAN:
                for (auto& [exe, id] : asked) if (id == e.id) { havePytest[exe] = e.a == 0; asked.clear(); process = 0; return proceed(); }
                if (e.id == process) ended(e.a, said());
                return;
            default: return;
        }
    }
};
std::unique_ptr<Tests> tests;
}

extern "C" NIB_PLUGIN(tests) {
    (void)text;
    if (e->kind == NIB_START) tests = std::make_unique<Tests>();
    if (tests) tests->event(*e);
    if (e->kind == NIB_STOP) tests.reset();
    return 0;
}
