// A debugger for C, C++ and Python. It speaks the Debug Adapter Protocol with lldb-dap or debugpy, which do the work.
// Breakpoints are kept for each folder. What to start comes from .vscode/launch.json, or is the file or program at hand.
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <set>
#include "../core/programs.h"
#include "../core/project.h"
#include "../core/python.h"
#include "../core/remote.h"
#include "../core/tools.h"
#include "../core/system.h"
#include "kit.h"

namespace {
using namespace kit;
using Args = std::vector<std::string>;
enum { kStart = 1, kOther, kContinue, kOver, kInto, kOut, kStop, kAgain, kPause, kField, kNote, kVariables, kWatch, kStack, kBreaks, kOutput, kRows = 100 };
enum { kDots, kHere };  // layers

struct Break { std::string path; int line = 0; std::string condition; bool verified = true, on = true; std::string why; };
struct Config { std::string name; bool python = false; Json launch; std::string build; Args compile; };  // build: a folder for CMake
struct Value { std::string name, value, type; int more = 0; };  // more: what to ask for, to see what is inside
struct Frame { int id = 0, line = 0; std::string name, path; };

struct Debug {
    std::string root;
    std::vector<Break> breaks;
    std::vector<std::string> watches;
    std::map<std::string, NibDoc> docs;
    bool shown = false;

    // The session
    int adapter = 0, building = 0, seq = 1;
    bool ready = false, stopped = false, ending = false, again = false, python = false, launched = false;
    Config config;
    std::string in, output, state, buildLog;
    std::map<int, std::function<void(const Json&, const std::string&)>> waiting;
    std::vector<Json> filters;           // kinds of exceptions it can stop at
    std::set<std::string> stopAt;
    int thread = 0, frame = 0;
    std::vector<std::pair<int, std::string>> threads;
    std::vector<Frame> stack;
    std::vector<Value> scopes;
    std::map<int, std::vector<Value>> inside;
    std::map<std::string, Value> watched;
    std::set<std::string> openOnes;      // names of what is unfolded, with those they are in
    std::string temporary, place;        // place: where the programs run, also without an open folder
    Break untilHere;

    std::map<int, std::function<void()>> pressed;
    std::map<int, std::string> rowKey;
    std::map<int, std::function<void(int, std::string)>> asked;
    int nextAsk = 1;

    // ------------------------------------------------------------ talking with the adapter

    void write(Json m) {
        std::string s = m.dump();
        s = "Content-Length: " + std::to_string(s.size()) + "\r\n\r\n" + s;
        nib_send(adapter, s.data(), (uint32_t)s.size());
    }
    void request(const std::string& command, Json args, std::function<void(const Json& body, const std::string& error)> f = nullptr) {
        const int id = seq++;
        if (f) waiting[id] = std::move(f);
        // The adapter knows the files where it runs as its own
        if (remote::is(place) && (command == "launch" || command == "attach" || command == "setBreakpoints")) args = thereOf(std::move(args));
        write(Json::object({{"seq", id}, {"type", "request"}, {"command", command}, {"arguments", std::move(args)}}));
    }
    Json thereOf(Json j) const {
        if (j.isString()) j.s = remote::innerArguments(remote::host(place), {j.s})[0];
        for (auto& x : j.a) x = thereOf(std::move(x));
        for (auto& [k, v] : j.o) v = thereOf(std::move(v));
        return j;
    }
    std::string outside(const std::string& path) const { return path.empty() || !remote::is(place) ? path : besides(place, path); }
    void received(const std::string& s) {
        in += s;
        while (true) {
            size_t head = in.find("\r\n\r\n");
            if (head == std::string::npos) return;
            size_t at = lower(in.substr(0, head)).find("content-length:");
            if (at == std::string::npos) { in.erase(0, head + 4); continue; }
            size_t n = strtoul(in.c_str() + at + 15, nullptr, 10);
            if (n > 256u << 20) { in.clear(); return end(); }
            if (in.size() < head + 4 + n) return;
            Json m = Json::parse(std::string_view(in).substr(head + 4, n));
            in.erase(0, head + 4 + n);
            message(m);
        }
    }
    void message(const Json& m) {
        std::string type = m["type"].str();
        if (type == "response") {
            auto i = waiting.find(m["request_seq"].integer());
            if (i == waiting.end()) return;
            auto f = std::move(i->second);
            waiting.erase(i);
            std::string error;
            if (!m["success"].boolean()) {
                const Json& e = m["body"]["error"];
                error = e["format"].str(m["message"].str("it gave no reason"));
                for (auto& [k, v] : e["variables"].o) if (size_t p = error.find("{" + k + "}"); p != error.npos) error.replace(p, k.size() + 2, v.str());
            }
            f(m["body"], error);
        } else if (type == "event") event(m["event"].str(), m["body"]);
        else if (type == "request") write(Json::object({{"seq", seq++}, {"type", "response"}, {"request_seq", m["seq"]}, {"command", m["command"]}, {"success", false}, {"message", "not supported"}}));
    }
    void event(const std::string& name, const Json& b) {
        if (name == "initialized") {
            std::set<std::string> files;
            for (auto& x : breaks) files.insert(x.path);
            for (auto& f : files) sendBreaks(f);
            sendExceptions();
            request("configurationDone", Json::object({}));
            ready = true;
            if (!stopped) state = "Running";
            draw();
        } else if (name == "stopped") {
            stopped = true;
            if (b.find("threadId")) thread = b["threadId"].integer();
            std::string why = b["reason"].str(), text = b["text"].str(b["description"].str());
            state = why == "breakpoint" ? "Stopped at a breakpoint" : why == "step" ? "Stopped" : why == "pause" ? "Paused" : why == "exception" ? "Stopped: " + (text.empty() ? "an exception" : text) : why == "entry" ? "Stopped at the start" : "Stopped: " + (text.empty() ? why : text);
            if (!untilHere.path.empty()) { std::string p = untilHere.path; untilHere = {}; sendBreaks(p); }
            context("debug.stopped", true);
            look(true);
        } else if (name == "continued") { if (b["allThreadsContinued"].boolean(true) || b["threadId"].integer() == thread) went(); }
        else if (name == "output") {
            std::string kind = b["category"].str("console");
            if (kind != "telemetry") print(b["output"].str());
        } else if (name == "breakpoint") {
            const Json& x = b["breakpoint"];
            std::string path = outside(x["source"]["path"].str());
            for (auto& k : breaks) if (k.path == path && k.line == x["line"].integer() - 1) { k.verified = x["verified"].boolean(); }
            mark();
        } else if (name == "exited") { if (b["exitCode"].integer() || !config.python) print("The program ended with " + std::to_string(b["exitCode"].integer()) + "\n"); }
        else if (name == "terminated") end();
    }
    void print(const std::string& s) {
        output += s;
        if (output.size() > 4u << 20) output.erase(0, output.size() / 2);
        if (!drawing) { drawing = nib_timer(60); }
    }
    int drawing = 0;

    // ------------------------------------------------------------ what to start

    std::string filled(std::string s, const std::string& file) {
        std::string name = baseName(file);
        size_t dot = name.rfind('.');
        for (auto& [k, v] : std::vector<std::pair<std::string, std::string>>{{"${workspaceFolder}", root}, {"${workspaceRoot}", root}, {"${fileDirname}", file.empty() ? root : dirName(file)}, {"${fileBasenameNoExtension}", name.substr(0, dot)},
                 {"${fileBasename}", name}, {"${relativeFile}", startsWith(file, root + "/") ? file.substr(root.size() + 1) : file}, {"${file}", file}, {"${userHome}", homeOf(root.empty() ? file : root)}, {"${cwd}", root}, {"${pathSeparator}", "/"}})
            for (size_t p = 0; (p = s.find(k, p)) != s.npos; p += v.size()) s.replace(p, k.size(), v);
        return s;
    }
    Json filled(Json j, const std::string& file) {
        if (j.isString()) return Json(filled(j.s, file));
        for (auto& x : j.a) x = filled(x, file);
        for (auto& [k, v] : j.o) v = filled(v, file);
        return j;
    }
    std::string buildOf(const std::string& program) { for (std::string d = dirName(program); d.size() > root.size() && !root.empty(); d = dirName(d)) if (fileExists(d + "/CMakeCache.txt")) return d; return ""; }
    std::vector<Config> choices(const std::string& file, const std::string& language) {
        std::vector<Config> r;
        if (auto text = root.empty() ? std::nullopt : readFile(root + "/.vscode/launch.json")) {
            std::string error;
            Json all = Json::parse(*text, &error);
            if (!error.empty()) toast("launch.json: " + error, true);
            for (auto& c : all["configurations"].a) {
                std::string type = c["type"].str();
                Config x;
                x.name = c["name"].str("unnamed");
                x.python = type == "python" || type == "debugpy";
                static const std::set<std::string> known = {"lldb", "lldb-dap", "cppdbg", "cppvsdbg", "codelldb"};
                if (!x.python && !known.count(type)) continue;
                Json j = filled(c, file);
                if (type == "cppdbg" || type == "cppvsdbg") {  // these name the environment in another way
                    Json env = Json::object({});
                    for (auto& e : j["environment"].a) env.set(e["name"].str(), e["value"].str());
                    if (!env.o.empty()) j.set("env", env);
                    if (j.find("stopAtEntry")) j.set("stopOnEntry", j["stopAtEntry"]);
                }
                x.launch = j;
                if (!x.python) x.build = buildOf(j["program"].str());
                r.push_back(x);
            }
        }
        if (language == "python" && !file.empty()) {
            Config x;
            x.name = baseName(file); x.python = true;
            x.launch = Json::object({{"request", "launch"}, {"program", file}, {"cwd", root.empty() ? dirName(file) : root}});
            r.push_back(x);
        }
        std::vector<std::string> found;
        if (!root.empty()) found = builtPrograms(root);
        for (auto& p : found) {
            Config x;
            x.name = p.substr(root.size() + 1);
            x.build = buildOf(p);
            x.launch = Json::object({{"request", "launch"}, {"program", p}, {"cwd", root}});
            r.push_back(x);
        }
        if (language == "c" || language == "cpp") {
            Config x;
            x.name = baseName(file) + ", compiled by itself";
            x.compile = {language == "c" ? "cc" : "c++", "-g", "-O0", file, "-o"};
            if (language == "cpp") x.compile.insert(x.compile.begin() + 1, "-std=c++20");
            x.launch = Json::object({{"request", "launch"}, {"cwd", root.empty() ? dirName(file) : root}});
            r.push_back(x);
        }
        return r;
    }
    void choose(std::vector<Config> all, const std::string& title) {
        Block b;
        std::vector<NibItem> v;
        for (auto& c : all) v.push_back({b.add(c.name), b.add(c.python ? "Python" : c.compile.empty() ? "" : "C and C++"), {}});
        asked[nextAsk] = [this, all](int i, std::string) { if (i >= 0 && i < (int)all.size()) { store("choice", all[i].name); start(all[i]); } };
        nib_pick(nextAsk++, title.data(), (uint32_t)title.size(), v.data(), (uint32_t)v.size(), b.s.data(), (uint32_t)b.s.size());
    }
    void begin(NibDoc d, bool ask) {
        if (adapter || building) { if (ask) toast("Stop what is running first"); return; }
        if (!d) d = nib_front();
        std::string file = info(d, NIB_INFO_PATH), language = info(d, NIB_INFO_LANGUAGE);
        if (!root.empty() && !file.empty() && remote::host(root) != remote::host(file)) { file.clear(); language.clear(); }  // it is on another computer than the project
        place = root.empty() ? dirName(file) : root;
        auto all = choices(file, language);
        if (all.empty()) return toast("There is nothing to start. Open a Python, C or C++ file, build the project, or write a .vscode/launch.json");
        std::string last = stored("choice");
        if (!ask) {
            for (auto& c : all) if (c.name == last) return start(c);
            if (language == "python") for (auto& c : all) if (c.python && c.name == baseName(file)) return start(c);
            if (all.size() == 1) return start(all[0]);
        }
        choose(all, "What to debug");
    }
    void start(const Config& c) {
        config = c;
        output.clear();
        temporary.clear();
        command("workbench.action.files.saveAll");
        if (!shown) command("workbench.view.debug.show");
        if (!c.compile.empty()) {
            temporary = workFolder(place, "nib-debug");
            if (temporary.empty()) { idle(); return toast("Could not create a temporary folder", true); }
            std::string out = temporary + "/" + (systemOf(place) == "windows" ? "program.exe" : "program");
            Args a = c.compile;
            a.push_back(out);
            config.launch.set("program", out);
            return build(a, dirName(c.compile[c.compile.size() - 2]));
        }
        if (!c.build.empty() && setting("debug.buildFirst")) return build({"cmake", "--build", c.build, "-j"}, root);
        launch();
    }
    void build(const Args& a, const std::string& dir) {
        std::string s = joinArgs(a);
        buildLog.clear();
        state = "Building\u2026";
        building = nib_run(dir.data(), (uint32_t)dir.size(), s.data(), (uint32_t)s.size(), "", 0, 1800000, NIB_RUN_ERRORS);
        running();
        draw();
    }
    // The program that speaks the protocol, and its arguments, if the settings name one
    Args found(const char* key) {
        Args a;
        for (auto& x : settingOf(key).a) a.push_back(x.str());
        return toolFor(place, a);
    }
    Args lldb() {
        if (Args a = found("debug.lldbDap"); !a.empty()) return a;
        std::vector<std::string> all = {"lldb-dap", "lldb-vscode"};
        std::string xcode = remote::is(place) ? "/var/db/xcode_select_link" : sys::realPath("/var/db/xcode_select_link");
        for (auto& d : {xcode + "/usr/bin", std::string("/Library/Developer/CommandLineTools/usr/bin"), std::string("/Applications/Xcode.app/Contents/Developer/usr/bin"), std::string("/opt/homebrew/opt/llvm/bin"), std::string("/usr/local/opt/llvm/bin"), std::string("C:/Program Files/LLVM/bin")}) all.push_back(d + "/lldb-dap" + (systemOf(place) == "windows" ? ".exe" : ""));
        for (int v = 25; v > 14; v--) all.push_back("lldb-dap-" + std::to_string(v));
        if (std::string f = findTool(place, all); !f.empty()) return {f};
        return {};
    }
    std::string own() { return (remote::is(place) ? homeOf(place) + "/.nib" : info(0, NIB_INFO_OWN)) + "/debugpy"; }
    std::string ownPython() { return own() + (systemOf(place) == "windows" ? "/Scripts/python.exe" : "/bin/python"); }
    void launch() {
        python = config.python;
        if (!python) {
            Args a = lldb();
            if (a.empty()) { idle(); return toast(systemOf(place) == "windows" ? "The debugger needs lldb-dap, which is part of LLVM" : "The debugger needs lldb-dap" + (remote::is(place) ? " on " + remote::shown(remote::host(place)) : "") + ". " + toolHint(place, "llvm"), true); }
            return connect(a);
        }
        if (Args a = found("debug.pythonAdapter"); !a.empty()) return connect(a);
        std::string file = config.launch["program"].str(), exe = config.launch["python"].str(projectPython(file.empty() ? "" : besides(place, remote::inner(file)), root));
        if (exe.empty()) { idle(); return toast("No Python found", true); }
        // debugpy: in the project's Python, or in a place that is Nib's own
        std::string own = ownPython(), a = joinArgs({exe, "-c", "import importlib.util,sys; sys.exit(importlib.util.find_spec('debugpy') is None)"});
        state = "Starting\u2026";
        running();
        draw();
        after(a, [this, exe, own](int status, std::string) {
            if (status == 0) return connect({exe, "-m", "debugpy.adapter"});
            if (fileExists(own)) return connect({own, "-m", "debugpy.adapter"});
            idle();
            std::string q = "Install debugpy to debug Python?", detail = std::string("It is the debugger that Python programs need. pip downloads it from pypi.org into a folder of Nib's own") + (remote::is(place) ? " on " + remote::shown(remote::host(place)) : "") + ", so your project stays as it is.", b = "Install debugpy\nCancel";
            asked[nextAsk] = [this, exe](int i, std::string) { if (i == 0) install(exe); };
            nib_ask(nextAsk++, q.data(), (uint32_t)q.size(), detail.data(), (uint32_t)detail.size(), b.data(), (uint32_t)b.size());
        });
    }
    std::map<int, std::function<void(int, std::string)>> runs;
    void after(const std::string& args, std::function<void(int, std::string)> f, int ms = 20000) { int id = nib_run(place.data(), (uint32_t)place.size(), args.data(), (uint32_t)args.size(), "", 0, ms, NIB_RUN_ERRORS); runs[id] = std::move(f); }
    void install(const std::string& exe) {
        std::string dir = own();
        toast("Installing debugpy\u2026");
        after(joinArgs({exe, "-m", "venv", dir}), [this](int status, std::string out) {
            if (status) return toast("debugpy could not be installed: " + trim(out), true);
            after(joinArgs({ownPython(), "-m", "pip", "install", "--disable-pip-version-check", "debugpy"}), [this](int status, std::string out) {
                if (status) return toast("debugpy could not be installed: " + trim(out).substr(0, 300), true);
                toast("Installed debugpy");
                start(config);
            }, 300000);
        }, 120000);
    }
    void connect(const Args& a) {
        std::string s = joinArgs(a), dir = config.launch["cwd"].str(place);
        if (remote::is(place)) dir = besides(place, remote::inner(dir));
        in.clear(); waiting.clear(); seq = 1;
        ready = stopped = ending = launched = false;
        thread = frame = 0;
        state = "Starting\u2026";
        adapter = nib_start(dir.data(), (uint32_t)dir.size(), s.data(), (uint32_t)s.size(), 0);
        running();
        request("initialize", Json::object({{"clientID", "nib"}, {"clientName", "Nib"}, {"adapterID", python ? "debugpy" : "lldb-dap"}, {"pathFormat", "path"}, {"linesStartAt1", true}, {"columnsStartAt1", true}, {"supportsVariableType", true}, {"supportsRunInTerminalRequest", false}}),
            [this](const Json& caps, const std::string& error) {
                if (!error.empty()) { toast("The debugger did not start: " + error, true); return end(); }
                filters = caps["exceptionBreakpointFilters"].a;
                for (auto& f : filters) if (f["default"].boolean()) stopAt.insert(f["filter"].str());
                Json l = config.launch;
                std::erase_if(l.o, [](auto& x) { return x.first == "type" || x.first == "name" || x.first == "preLaunchTask" || x.first == "MIMode"; });
                if (python) {
                    l.set("type", "python"); l.set("console", "internalConsole"); l.set("redirectOutput", true); l.set("subProcess", false);
                    if (!l.find("justMyCode")) l.set("justMyCode", setting("debug.justMyCode"));
                    if (!l.find("python")) l.set("python", Json::array({Json(projectPython(l["program"].str().empty() ? "" : besides(place, remote::inner(l["program"].str())), root))}));
                    else if (l["python"].isString()) l.set("python", Json::array({l["python"]}));
                }
                if (l["args"].isString()) { Json v = Json::array(); for (auto& x : ::split(l["args"].str(), ' ')) if (!x.empty()) v.a.push_back(x); l.set("args", v); }
                std::string how = l["request"].str("launch");
                std::erase_if(l.o, [](auto& x) { return x.first == "request"; });
                request(how, l, [this](const Json&, const std::string& error) {
                    launched = error.empty();
                    if (!error.empty()) { print("It did not start: " + error + "\n"); toast("The program did not start: " + error, true); end(); }
                });
            });
        draw();
    }
    void running() { context("debug.running", adapter || building); context("debug.stopped", stopped); }
    void idle() { state.clear(); stopped = false; running(); draw(); }

    // ------------------------------------------------------------ while it runs

    Json at() const { return Json::object({{"threadId", thread}}); }
    void went() { stopped = false; state = "Running"; stack.clear(); scopes.clear(); inside.clear(); watched.clear(); frame = 0; context("debug.stopped", false); mark(); if (!drawing) drawing = nib_timer(120); }  // a step is over quickly
    void step(const char* what) { if (!adapter) return toast("Nothing is being debugged"); if (!stopped) return toast("The program is running. Pause it first"); request(what, at(), [](const Json&, const std::string& e) { if (!e.empty()) toast(e, true); }); went(); }
    void pause() { if (adapter && !stopped) request("pause", Json::object({{"threadId", thread ? thread : threads.empty() ? 1 : threads[0].first}})); }
    void stop() {
        if (building) { nib_end(building); building = 0; idle(); return; }
        if (!adapter) return;
        if (ending) return end();  // asked twice: at once
        ending = true;
        request("disconnect", Json::object({{"terminateDebuggee", config.launch["request"].str("launch") == "launch"}}), [this](const Json&, const std::string&) { end(); });
        ender = nib_timer(3000);
    }
    int ender = 0;
    void end() {
        if (adapter) nib_end(adapter);
        adapter = 0; ready = stopped = false;
        waiting.clear(); threads.clear(); stack.clear(); scopes.clear(); inside.clear(); watched.clear(); filters.clear();
        if (!temporary.empty()) { dropFolder(temporary); temporary.clear(); }
        for (auto& b : breaks) b.verified = true;
        idle();
        mark();
        if (again) { again = false; start(config); }
    }
    void look(bool go) {  // reads everything about where it stopped
        const int asked = thread;
        request("threads", Json::object({}), [this](const Json& b, const std::string&) { threads.clear(); for (auto& t : b["threads"].a) threads.push_back({t["id"].integer(), t["name"].str()}); draw(); });
        request("stackTrace", Json::object({{"threadId", thread}, {"startFrame", 0}, {"levels", 100}}), [this, go, asked](const Json& b, const std::string&) {
            if (!stopped || asked != thread) return;
            stack.clear();
            for (auto& f : b["stackFrames"].a) stack.push_back({f["id"].integer(), f["line"].integer(), f["name"].str(), f["source"]["sourceReference"].integer() ? "" : outside(f["source"]["path"].str())});
            // The first one that has a text here
            int best = 0;
            for (int i = 0; i < (int)stack.size(); i++) if (!stack[i].path.empty() && fileExists(stack[i].path)) { best = i; break; }
            choose(best, go);
        });
    }
    void choose(int i, bool go) {
        if (i >= (int)stack.size()) return draw();
        frame = stack[i].id;
        chosen = i;
        if (go && !stack[i].path.empty()) open(stack[i].path + ":" + std::to_string(stack[i].line));
        mark();
        scopes.clear(); inside.clear();
        request("scopes", Json::object({{"frameId", frame}}), [this, f = frame](const Json& b, const std::string&) {
            if (f != frame) return;
            scopes.clear();
            for (auto& s : b["scopes"].a) {
                scopes.push_back({s["name"].str(), "", "", s["variablesReference"].integer()});
                std::string key = "/" + scopes.back().name;
                if (scopes.size() == 1 && !s["expensive"].boolean() && !known.count(key)) openOnes.insert(key);
                known.insert(key);
            }
            fetch("", scopes);
            draw();
        });
        for (auto& w : watches) watch(w);
        draw();
    }
    std::set<std::string> known;
    int chosen = 0;
    void fetch(const std::string& key, const std::vector<Value>& v) {  // what is unfolded in these
        for (auto& x : v) if (x.more && openOnes.count(key + "/" + x.name) && !inside.count(x.more)) load(x.more, key + "/" + x.name);
    }
    void load(int more, const std::string& key) {
        request("variables", Json::object({{"variablesReference", more}, {"count", 200}}), [this, more, key, f = frame](const Json& b, const std::string&) {
            if (f != frame || !stopped) return;
            auto& v = inside[more];
            v.clear();
            for (auto& x : b["variables"].a) { if (v.size() >= 500) break; v.push_back({x["name"].str(), x["value"].str(), x["type"].str(), x["variablesReference"].integer()}); }
            fetch(key, std::vector<Value>(v));
            draw();
        });
    }
    void watch(const std::string& w) {
        if (!stopped) return;
        request("evaluate", Json::object({{"expression", w}, {"frameId", frame}, {"context", "watch"}}), [this, w](const Json& b, const std::string& e) {
            watched[w] = {w, e.empty() ? b["result"].str() : "not here", b["type"].str(), b["variablesReference"].integer()};
            fetch("w", {watched[w]});
            draw();
        });
    }
    void evaluate(const std::string& s) {
        if (trim(s).empty()) return;
        nib_field("", 0);
        if (!stopped) return toast(adapter ? "The program is running. Pause it first" : "Nothing is being debugged");
        print("> " + s + "\n");
        request("evaluate", Json::object({{"expression", s}, {"frameId", frame}, {"context", "repl"}}), [this](const Json& b, const std::string& e) {
            std::string r = e.empty() ? b["result"].str() : e;
            if (!r.empty()) print(r + (r.back() == '\n' ? "" : "\n"));
            // It may have changed something
            inside.clear();
            fetch("", scopes);
            for (auto& w : watches) watch(w);
        });
    }

    // ------------------------------------------------------------ breakpoints

    void sendBreaks(const std::string& path) {
        if (!adapter) return;
        Json list = Json::array();
        std::vector<int> lines;
        for (auto& b : breaks) if (b.path == path && b.on) {
            Json j = Json::object({{"line", b.line + 1}});
            if (!b.condition.empty()) j.set("condition", b.condition);
            list.a.push_back(j);
            lines.push_back(b.line);
        }
        if (untilHere.path == path) list.a.push_back(Json::object({{"line", untilHere.line + 1}}));
        request("setBreakpoints", Json::object({{"source", Json::object({{"name", baseName(path)}, {"path", path}})}, {"breakpoints", list}}), [this, path, lines](const Json& b, const std::string&) {
            auto& got = b["breakpoints"].a;
            for (size_t i = 0; i < got.size() && i < lines.size(); i++) for (auto& x : breaks) if (x.path == path && x.line == lines[i]) { x.verified = got[i]["verified"].boolean(); x.why = got[i]["message"].str(); }
            mark();
            draw();
        });
    }
    void sendExceptions() {
        if (filters.empty()) return;
        Json f = Json::array();
        for (auto& x : filters) if (stopAt.count(x["filter"].str())) f.a.push_back(x["filter"]);
        request("setExceptionBreakpoints", Json::object({{"filters", f}}));
    }
    int find(const std::string& path, int line) { for (int i = 0; i < (int)breaks.size(); i++) if (breaks[i].path == path && breaks[i].line == line) return i; return -1; }
    bool may(NibDoc d) {
        static const std::set<std::string> ok = {"c", "cpp", "python", "objectivec", "rust", "swift", "zig"};
        return ok.count(info(d, NIB_INFO_LANGUAGE)) || setting("debug.allowBreakpointsEverywhere");
    }
    void toggle(NibDoc d, int line) {
        std::string path = info(d, NIB_INFO_PATH);
        if (path.empty()) return toast("Save the file first");
        if (int i = find(path, line); i >= 0) breaks.erase(breaks.begin() + i);
        else if (!may(d)) return toast("Breakpoints work in C, C++ and Python files");
        else breaks.push_back({path, line});
        changed(path);
    }
    void changed(const std::string& path) {
        std::sort(breaks.begin(), breaks.end(), [](auto& a, auto& b) { return a.path != b.path ? a.path < b.path : a.line < b.line; });
        save();
        if (ready) sendBreaks(path);
        mark();
        draw();
    }
    void condition(NibDoc d, int line) {
        std::string path = info(d, NIB_INFO_PATH);
        if (path.empty() || !may(d)) return toast("Breakpoints work in C, C++ and Python files");
        int i = find(path, line);
        std::string t = "Stop here only if", old = i < 0 ? "" : breaks[i].condition;
        asked[nextAsk] = [this, path, line](int, std::string s) {
            int i = find(path, line);
            if (i < 0) { breaks.push_back({path, line}); i = (int)breaks.size() - 1; }
            breaks[i].condition = trim(s);
            changed(path);
        };
        nib_prompt(nextAsk++, t.data(), (uint32_t)t.size(), old.data(), (uint32_t)old.size());
    }
    void save() {
        Json a = Json::array(), w = Json::array();
        for (auto& b : breaks) { Json j = Json::object({{"path", startsWith(b.path, root + "/") && !root.empty() ? b.path.substr(root.size() + 1) : b.path}, {"line", b.line}}); if (!b.condition.empty()) j.set("condition", b.condition); if (!b.on) j.set("off", true); a.a.push_back(j); }
        for (auto& x : watches) w.a.push_back(x);
        store("breakpoints", a.dump());
        store("watch", w.dump());
    }
    void load() {
        root = info(0, NIB_INFO_FOLDER);
        breaks.clear(); watches.clear();
        for (auto& j : Json::parse(stored("breakpoints")).a) {
            std::string p = j["path"].str();
            if (p.empty()) continue;
            breaks.push_back({sys::isAbsolute(p) ? p : root + "/" + p, j["line"].integer(), j["condition"].str()});
            breaks.back().on = !j["off"].boolean();
        }
        for (auto& j : Json::parse(stored("watch")).a) watches.push_back(j.str());
        mark();
        draw();
    }
    void mark() {
        for (auto& [path, d] : docs) {
            std::vector<NibMark> v;
            const int n = nib_lines(d);
            for (auto& b : breaks) if (b.path == path && b.line < n && b.line >= 0) v.push_back({{{b.line, 0}, {b.line, 0}}, NIB_MARK_DOT, (uint16_t)(!b.on || (ready && !b.verified) ? NIB_FAINT : b.condition.empty() ? NIB_ERROR : NIB_WARNING), {}});
            nib_marks(d, nib_revision(d), kDots, 0, 1 << 30, v.data(), (uint32_t)v.size(), "", 0);
            v.clear();
            if (stopped && chosen < (int)stack.size() && stack[chosen].path == path && stack[chosen].line <= n && stack[chosen].line > 0) { int l = stack[chosen].line - 1; v.push_back({{{l, 0}, {l, 0}}, NIB_MARK_LINE, (uint16_t)(chosen ? NIB_ADDED : NIB_WARNING), {}}); }
            nib_marks(d, nib_revision(d), kHere, 0, 1 << 30, v.data(), (uint32_t)v.size(), "", 0);
        }
    }

    // ------------------------------------------------------------ the panel

    int row = 0;
    int on(const std::string& key, std::function<void()> f) {  // the same number for the same thing, so that the choice stays
        auto [i, fresh] = numbers.insert({key, kRows + (int)numbers.size()});
        if (f) pressed[i->second] = std::move(f);
        rowKey[i->second] = key;
        return i->second;
    }
    std::map<std::string, int> numbers;
    void values(Parts& p, const std::string& key, const std::vector<Value>& v, int deep) {
        for (auto& x : v) {
            if (p.v.size() > 3000) return;
            std::string k = key + "/" + x.name;
            const bool is = x.more && openOnes.count(k), scope = key.empty();
            int id = on(k, [this, k, x] {
                if (!x.more) return;
                if (openOnes.erase(k)) return draw();
                openOnes.insert(k);
                if (!inside.count(x.more)) load(x.more, k);
                draw();
            });
            auto& r = p.add(NIB_PART_ITEM, id, (x.more ? is ? "\u25be " : "\u25b8 " : "") + x.name, NIB_PART_INDENT * std::min(deep, 12) | NIB_PART_MENU, scope ? NIB_MUTED : NIB_TEXT);
            std::string t = x.value.substr(0, 300);
            for (char& c : t) if (c == '\n') c = ' ';
            r.detail = p.text.add(t);
            texts[id] = x.value.empty() ? x.name : x.value;
            if (is) if (auto i = inside.find(x.more); i != inside.end()) values(p, k, std::vector<Value>(i->second), deep + 1);
        }
    }
    std::map<int, std::string> texts;
    void draw() {
        status(state.empty() ? "" : building ? "Building\u2026" : stopped ? "Paused" : "Debugging");
        if (!shown) return;
        pressed.clear(); texts.clear();
        Parts p;
        if (!adapter && !building) {
            p.add(NIB_PART_BUTTON, kStart, state.empty() ? "Start" : state, NIB_PART_STRONG | NIB_PART_JOINED);
            p.add(NIB_PART_BUTTON, kOther, "Choose\u2026");
        } else {
            if (stopped) {
                p.add(NIB_PART_BUTTON, kContinue, "Continue", NIB_PART_STRONG | NIB_PART_JOINED);
                p.add(NIB_PART_BUTTON, kOver, "Step Over");
                p.add(NIB_PART_BUTTON, kInto, "Step Into", NIB_PART_JOINED);
                p.add(NIB_PART_BUTTON, kOut, "Step Out");
                p.add(NIB_PART_BUTTON, kAgain, "Start Again", NIB_PART_JOINED);
            } else if (adapter) p.add(NIB_PART_BUTTON, kPause, "Pause", NIB_PART_JOINED | (ready ? 0 : NIB_PART_OFF));
            p.add(NIB_PART_BUTTON, kStop, "Stop");
            p.add(NIB_PART_NOTE, kNote, state, 0, startsWith(state, "Stopped: ") ? NIB_ERROR : NIB_MUTED);
        }
        if (stopped) {
            auto& f = p.add(NIB_PART_FIELD, kField, "", NIB_PART_ENTER);
            f.detail = p.text.add(python ? "Evaluate, such as len(x)" : "Evaluate, such as x + 1");
            p.add(NIB_PART_HEADING, kVariables, "Variables");
            values(p, "", scopes, 0);
        }
        if (stopped || !watches.empty()) {
            p.add(NIB_PART_HEADING, kWatch, "Watch", NIB_PART_ADD);
            for (auto& w : watches) {
                size_t at = p.v.size();
                auto i = watched.find(w);
                values(p, "w", {i == watched.end() ? Value{w, "", "", 0} : i->second}, 0);
                if (at < p.v.size()) { p.v[at].flags |= NIB_PART_REMOVE; removers[p.v[at].id] = [this, w] { std::erase(watches, w); save(); draw(); }; }
            }
        }
        if (stopped) {
            p.add(NIB_PART_HEADING, kStack, "Call Stack");
            for (auto& [id, name] : threads) {
                if (threads.size() > 1) p.add(NIB_PART_ITEM, on("thread " + std::to_string(id), [this, id = id] { thread = id; look(true); }), name.empty() ? "Thread " + std::to_string(id) : name, 0, id == thread ? NIB_TEXT : NIB_MUTED);
                if (id != thread) continue;
                for (int i = 0; i < (int)stack.size(); i++) {
                    auto& f = stack[i];
                    auto& r = p.add(NIB_PART_ITEM, on("frame " + std::to_string(i), [this, i] { choose(i, true); }), f.name, threads.size() > 1 ? NIB_PART_INDENT : 0, i == chosen ? NIB_ACCENT : f.path.empty() ? NIB_FAINT : NIB_TEXT);
                    if (!f.path.empty()) r.detail = p.text.add(baseName(f.path) + ":" + std::to_string(f.line));
                }
            }
        }
        p.add(NIB_PART_HEADING, kBreaks, "Breakpoints", breaks.empty() ? 0 : NIB_PART_REMOVE);
        for (auto& x : filters) {
            std::string id = x["filter"].str();
            bool is = stopAt.count(id);
            p.add(NIB_PART_ITEM, on("filter " + id, [this, id] { if (!stopAt.erase(id)) stopAt.insert(id); sendExceptions(); draw(); }), (is ? "\u25cf " : "\u25cb ") + x["label"].str(id), 0, is ? NIB_TEXT : NIB_MUTED);
        }
        for (auto& b : breaks) {
            std::string k = b.path + ":" + std::to_string(b.line + 1);
            int id = on("break " + k, [k] { open(k); });
            auto& r = p.add(NIB_PART_ITEM, id, baseName(b.path) + ":" + std::to_string(b.line + 1), NIB_PART_REMOVE, !b.on || (ready && !b.verified) ? NIB_FAINT : NIB_TEXT);
            r.detail = p.text.add(!b.condition.empty() ? "if " + b.condition : ready && !b.verified ? b.why : "");
            removers[id] = [this, path = b.path, line = b.line] { if (int i = find(path, line); i >= 0) { breaks.erase(breaks.begin() + i); changed(path); } };
        }
        if (breaks.empty() && filters.empty()) p.add(NIB_PART_ITEM, 0, "Click beside a line number, or press F9", 0, NIB_FAINT);
        if (!output.empty()) {
            p.add(NIB_PART_HEADING, kOutput, "Output");
            auto lines = ::split(trim(output), '\n');
            for (size_t i = lines.size() > 12 ? lines.size() - 12 : 0; i < lines.size(); i++) p.add(NIB_PART_ITEM, on("output " + std::to_string(i % 12), [this] { console(); }), lines[i].substr(0, 400), NIB_PART_CODE, startsWith(lines[i], "> ") ? NIB_MUTED : NIB_TEXT);
        }
        showPanel(p);
    }
    std::map<int, std::function<void()>> removers;
    void console() {
        std::vector<NibRow> rows;
        Block b;
        for (auto& l : ::split(output, '\n')) rows.push_back({NIB_ROW_TEXT, 0, 0, b.add(l), {}});
        if (rows.size() > 50000) rows.erase(rows.begin(), rows.end() - 50000);
        nib_page("output", 6, "Debug Output", 12, rows.data(), (uint32_t)rows.size(), b.s.data(), (uint32_t)b.s.size(), std::max(0, (int)rows.size() - 1));
    }
    void addWatch() {
        std::string t = "Watch which expression?";
        asked[nextAsk] = [this](int, std::string s) { s = trim(s); if (s.empty() || std::count(watches.begin(), watches.end(), s)) return; watches.push_back(s); save(); watch(s); draw(); };
        nib_prompt(nextAsk++, t.data(), (uint32_t)t.size(), "", 0);
    }
    void panel(int id, int what) {
        if (what == NIB_DO_SHOWN) { shown = true; return draw(); }
        if (what == NIB_DO_TYPED) return;
        if (what == NIB_DO_SUBMIT) return evaluate(said());
        if (what == NIB_DO_REMOVE) { if (id == kBreaks) return removeAll(); if (auto i = removers.find(id); i != removers.end()) { auto f = i->second; f(); } return; }
        if (what == NIB_DO_MENU) {
            auto i = texts.find(id);
            if (i == texts.end()) return;
            std::string value = i->second, key = rowKey[id];
            Block b;
            NibItem v = {b.add("Copy Value"), {}, {}};
            asked[nextAsk] = [value](int which, std::string) { if (which == 0) nib_copy(value.data(), (uint32_t)value.size()); };
            return nib_menu(nextAsk++, &v, 1, b.s.data(), (uint32_t)b.s.size());
        }
        switch (id) {
            case kStart: return begin(0, false);
            case kOther: return begin(0, true);
            case kContinue: return step("continue");
            case kOver: return step("next");
            case kInto: return step("stepIn");
            case kOut: return step("stepOut");
            case kStop: return stop();
            case kAgain: return restart();
            case kPause: return pause();
            case kWatch: return addWatch();
            case kOutput: return console();
        }
        if (auto i = pressed.find(id); i != pressed.end()) { auto f = i->second; f(); }
    }
    void restart() { if (!adapter) return begin(0, false); again = true; stop(); }
    void removeAll() { std::set<std::string> files; for (auto& b : breaks) files.insert(b.path); breaks.clear(); for (auto& f : files) changed(f); }

    // ------------------------------------------------------------ events

    void run(const NibEvent& e) {
        const int line = e.range.end.line;
        switch (e.id) {
            case 0: if (stopped) return step("continue"); if (adapter || building) return; return begin(e.doc, false);
            case 1: return begin(e.doc, true);
            case 2: return stop();
            case 3: return restart();
            case 4: return pause();
            case 5: return step("next");
            case 6: return step("stepIn");
            case 7: return step("stepOut");
            case 8: if (e.doc) toggle(e.doc, line); return;
            case 9: if (e.doc) condition(e.doc, line); return;
            case 10: return removeAll();
            case 11: return addWatch();
            case 12: if (output.empty()) return toast("There is no output yet"); return console();
            case 13:
                if (!stopped) return toast("The program has to be stopped for this");
                untilHere = {info(e.doc, NIB_INFO_PATH), line};
                sendBreaks(untilHere.path);
                return step("continue");
        }
    }
    void hover(const NibEvent& e) {  // the value of what is under the pointer
        if (!stopped || e.a) return;
        std::string l = textOf(e.doc, e.range.start.line), path = info(e.doc, NIB_INFO_PATH);
        if (chosen >= (int)stack.size() || stack[chosen].path != path) return;
        int a = e.range.start.byte, b = a;
        if (a > (int)l.size()) return;
        while (b < (int)l.size() && isWordByte(l[b])) b++;
        while (a > 0 && (isWordByte(l[a - 1]) || l[a - 1] == '.' || (l[a - 1] == '>' && a > 1 && l[a - 2] == '-') || (l[a - 1] == '-' && l[a] == '>'))) a--;
        std::string s = l.substr(a, b - a);
        if (s.empty() || isdigit((unsigned char)s[0]) || s[0] == '.') return;
        request("evaluate", Json::object({{"expression", s}, {"frameId", frame}, {"context", "hover"}}), [s, ticket = e.id](const Json& r, const std::string& error) {
            if (!error.empty() || r["result"].str().empty()) return;
            Parts p;
            std::string v = r["result"].str(), type = r["type"].str();
            p.add(NIB_PART_NOTE, 0, s + " = " + v.substr(0, 400), NIB_PART_CODE);
            if (!type.empty()) p.add(NIB_PART_NOTE, 0, type, 0, NIB_MUTED);
            nib_card(ticket, p.v.data(), (uint32_t)p.v.size(), p.text.s.data(), (uint32_t)p.text.s.size());
        });
    }
    void event(const NibEvent& e) {
        switch (e.kind) {
            case NIB_START: load(); break;
            case NIB_STOP: if (adapter) { request("disconnect", Json::object({{"terminateDebuggee", true}})); nib_end(adapter); } break;
            case NIB_FOLDER: if (adapter || building) { again = false; end(); } load(); break;
            case NIB_COMMAND: run(e); break;
            case NIB_PANEL: panel(e.id, e.a); break;
            case NIB_ACTIVE: shown = shown && e.a & 2; break;
            case NIB_TOUCH: if (e.id == NIB_MARK_GUTTER) toggle(e.doc, e.range.start.line); break;
            case NIB_HOVER: hover(e); break;
            case NIB_DOC_OPEN: { std::string p = info(e.doc, NIB_INFO_PATH); std::erase_if(docs, [&](auto& x) { return x.second == e.doc; }); if (!p.empty()) { docs[p] = e.doc; mark(); } break; }
            case NIB_DOC_CLOSE: std::erase_if(docs, [&](auto& x) { return x.second == e.doc; }); break;
            case NIB_DOC_SAVED: { std::string p = info(e.doc, NIB_INFO_PATH); if (std::any_of(breaks.begin(), breaks.end(), [&](auto& b) { return b.path == p; })) { save(); if (ready && python) sendBreaks(p); } break; }
            case NIB_DOC_CHANGE: {
                const int first = e.range.start.line, was = e.a, by = e.range.end.line - first - was;
                if (!by) break;
                std::string p = info(e.doc, NIB_INFO_PATH);
                bool any = false;
                for (auto& b : breaks) if (b.path == p && b.line >= first) {
                    // Lines that were joined with others keep theirs at the first of them
                    if (b.line >= first + was) b.line += by; else if (b.line >= e.range.end.line) b.line = std::max(first, e.range.end.line - 1); else if (by > 0 && textOf(e.doc, b.line).empty() && b.line + by < nib_lines(e.doc)) b.line += by;
                    any = true;
                }
                if (!any) break;
                std::vector<Break> one;
                for (auto& b : breaks) if (std::none_of(one.begin(), one.end(), [&](auto& x) { return x.path == b.path && x.line == b.line; })) one.push_back(b);
                breaks = one;
                mark();
                draw();
                break;
            }
            case NIB_OUTPUT: if (e.id == adapter) received(said()); break;
            case NIB_TIMER:
                if (e.id == drawing) { drawing = 0; draw(); if (info(0, NIB_INFO_PAGE) == "output") console(); }
                if (e.id == ender && ending && adapter) end();
                break;
            case NIB_RAN: {
                if (e.id == building) {
                    building = 0;
                    if (e.a) { print(said()); state.clear(); running(); draw(); toast("It could not be built", true); console(); break; }
                    launch();
                } else if (e.id == adapter) {
                    std::string why = said();
                    const bool early = !launched && !ending;
                    adapter = 0;
                    end();
                    if (early) toast("The debugger stopped" + (why.empty() ? "" : ": " + why), true);
                } else if (auto i = runs.find(e.id); i != runs.end()) { auto f = std::move(i->second); runs.erase(i); f(e.a, said()); }
                break;
            }
            case NIB_PICK: if (auto i = asked.find(e.id); i != asked.end()) { auto f = std::move(i->second); asked.erase(i); f(e.a, said()); } break;
            default: break;
        }
    }
};
std::unique_ptr<Debug> debug;
}

extern "C" NIB_PLUGIN(debug) {
    (void)text;
    if (e->kind == NIB_START) debug = std::make_unique<Debug>();
    if (debug) debug->event(*e);
    if (e->kind == NIB_STOP) debug.reset();
    return 0;
}
