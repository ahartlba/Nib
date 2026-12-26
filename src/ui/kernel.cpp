// Runs the cells of notebooks. A small Python program talks to Jupyter, so that nothing of it has to be built in.
#include <algorithm>
#include "app.h"
#include "system.h"
#include "text.h"

struct App::Kernel {
    enum State { Off, Starting, Idle, Busy } state = Off;
    std::shared_ptr<Process> process;
    std::string version;
    std::vector<std::string> queue;                   // cells to run, by key. The first may be running
    std::string running;
    std::set<std::string> cleared;                    // empty them when the next output comes
    std::map<std::string, std::vector<std::pair<std::string, int>>> shown;  // where a display id is: cell and output
    std::map<std::string, std::pair<bool, double>> last;  // how a cell ended and how long it took
    double began = 0;
};

std::string App::notebookPython(const Document& d) const {
    std::string set = config_.settings.notebookPython;
    if (!set.empty()) return startsWith(set, "~/") ? sys::home() + set.substr(1) : set;
    return projectPython(d.path);
}
std::string App::projectPython(const std::string& path) const {
    PythonEnv env = pythonEnv(path.empty() ? root_ : pythonRoot(path, root_));
    if (endsWith(env.source, "/pyvenv.cfg")) {
        std::string p = dirName(env.source) + (sys::kWindows ? "/Scripts/python.exe" : "/bin/python");
        if (fileExists(p)) return p;
    }
    if (!env.interpreter.empty()) return env.interpreter;
    std::string any = findProgram(sys::kWindows ? "python" : "python3");
    // On Windows the program of that name may only open the store.
    if (any.empty() || any.find("/WindowsApps/") != std::string::npos)
        for (auto* v : {"3.14", "3.13", "3.12", "3.11", "3.10"}) for (auto& p : sys::pythonPrograms(v)) if (std::string f = findProgram(p); !f.empty()) return f;
    return any;
}
App::Kernel& App::kernel(Document& d) {
    auto& k = kernels_[&d];
    if (!k) k = std::make_shared<Kernel>();
    return *k;
}
const App::Kernel* App::kernelOf(const Document& d) const {
    auto it = kernels_.find(const_cast<Document*>(&d));
    return it == kernels_.end() ? nullptr : it->second.get();
}
std::string App::kernelState(const Document& d) const {
    auto* k = kernelOf(d);
    return !k || k->state == Kernel::Off ? "off" : k->state == Kernel::Starting ? "starting" : k->running.empty() ? "idle" : "busy";
}
// ' ' not run, 'w' waiting, 'r' running, 'k' ran well, 'e' ended with an error
char App::cellState(const Document& d, const std::string& key, double* took) const {
    auto* k = kernelOf(d);
    if (!k) return ' ';
    if (k->running == key) return 'r';
    if (std::find(k->queue.begin(), k->queue.end(), key) != k->queue.end()) return 'w';
    auto it = k->last.find(key);
    if (it == k->last.end()) return ' ';
    if (took) *took = it->second.second;
    return it->second.first ? 'k' : 'e';
}
void App::stopKernel(Document* d) {
    auto it = kernels_.find(d);
    if (it == kernels_.end()) return;
    auto p = it->second->process;
    kernels_.erase(it);
    if (!p) return;
    p->write("{\"op\": \"quit\"}\n");
    p->closeInput();
    platform_.after(4000, [p] { p->kill(); });  // held until then, in case it does not listen
}
void App::startKernel(Document& d) {
    auto& k = kernel(d);
    if (k.state != Kernel::Off) return;
    std::string python = notebookPython(d), err, dir = d.path.empty() ? root_ : dirName(d.path);
    if (python.empty()) { k.queue.clear(); return toast("Running cells needs Python, which was not found", true); }
    if (dir.empty()) dir = sys::home();
    auto rest = std::make_shared<std::string>();
    std::weak_ptr<Kernel> weak = kernels_[&d];
    auto on = [this, weak, raw = &d, a = alive()](std::function<void(Kernel&)> f) {
        if (a.expired()) return;
        auto k = weak.lock();
        if (k && kernels_.count(raw) && kernels_[raw] == k) f(*k);
    };
    k.process = Process::start({python, "-u", platform_.resource("notebook/kernel.py"), dir, d.notebook->language(), d.notebook->kernel()}, dir,
        [this, on, raw = &d, rest](const char* p, size_t n) {
            rest->append(p, n);
            auto list = std::make_shared<std::vector<Json>>();
            size_t b = 0;
            for (size_t e; (e = rest->find('\n', b)) != std::string::npos; b = e + 1) list->push_back(Json::parse(std::string_view(*rest).substr(b, e - b)));
            rest->erase(0, b);
            if (!list->empty()) postMain([this, on, raw, list] { on([&](Kernel&) { for (auto& j : *list) if (kernels_.count(raw)) kernelEvent(*raw, j); }); });
        },
        [this, on, raw = &d](int) {
            postMain([this, on, raw] { on([&](Kernel& k) {
                if (k.state == Kernel::Off) return;
                bool early = k.state == Kernel::Starting;
                kernelEnded(*raw);
                toast(early ? "The Python program that runs cells did not start" : "The kernel has stopped. Running a cell starts a new one", true);
            }); });
        }, err);
    if (!k.process) { k.queue.clear(); return toast("Cannot start Python: " + err, true); }
    k.state = Kernel::Starting;
    touch();
}
void App::kernelEnded(Document& d) {
    auto& k = kernel(d);
    if (!k.running.empty()) { listOutputs(d, k.running); k.last[k.running] = {false, now_ - k.began}; }
    k.state = Kernel::Off;
    k.running.clear();
    k.queue.clear();
    k.shown.clear();
    k.process.reset();
    touch();
}
// Files hold texts as lists of lines. While a cell runs they are single strings, which are faster to add to.
static Json lineList(const Json& j) {
    if (!j.isString()) return j;
    Json r = Json::array();
    for (size_t b = 0; b < j.s.size();) {
        size_t e = j.s.find('\n', b);
        e = e == std::string::npos ? j.s.size() : e + 1;
        r.a.push_back(j.s.substr(b, e - b));
        b = e;
    }
    return r;
}
void App::listOutputs(Document& d, const std::string& key) {
    auto& r = d.notebook->record(key);
    if (!r.json.find("outputs")) return;
    Json list = r.json["outputs"];
    for (auto& o : list.a) {
        if (o.find("text")) o.set("text", lineList(o["text"]));
        if (!o.find("data")) continue;
        Json data = o["data"];
        for (auto& [mime, v] : data.o) if (startsWith(mime, "text/") || mime == "image/svg+xml" || mime == "application/javascript") v = lineList(v);
        o.set("data", data);
    }
    r.json.set("outputs", list);
}
void App::outputsChanged(Document& d, const std::string& key) {
    d.notebook->record(key).rev++;
    d.outputsChanged();
    touch();
}
void App::clearOutputs(Document& d, const std::string& key) {
    auto& r = d.notebook->record(key);
    bool had = !r.json["outputs"].a.empty() || r.json["execution_count"].isNumber();
    if (auto* k = kernelOf(d)) const_cast<Kernel*>(k)->last.erase(key);
    if (!had) return;
    if (part_.doc == &d && part_.key == key && part_.output) part_ = {};
    d.notebook->setField(key, "execution_count", Json());
    d.notebook->setField(key, "outputs", Json::array());
    outputsChanged(d, key);
}
void App::kernelEvent(Document& d, const Json& j) {
    auto& k = kernel(d);
    std::string what = j["event"].str(), key = j["cell"].str();
    auto outputs = [&](const std::string& c) -> std::vector<Json>& {
        auto& r = d.notebook->record(c);
        if (!r.json["outputs"].isArray()) d.notebook->setField(c, "outputs", Json::array());
        for (auto& [name, v] : r.json.o) if (name == "outputs") return v.a;
        return r.json.a;  // cannot happen
    };
    if (what == "ready") {
        k.state = Kernel::Idle;
        k.version = j["version"].str();
        if (d.notebook->language() == "python") d.notebook->describePython(k.version);
        runNext(d);
    } else if (what == "missing" || what == "failed") {
        k.state = Kernel::Off;
        k.process.reset();
        k.queue.clear();
        if (what == "failed") toast("Cannot run cells: " + j["why"].str("unknown reason"), true);
        else {
            std::string cmd = j["install"].str();
            int r = platform_.confirm("Running cells needs the package ipykernel", "It is not installed for " + relative(j["python"].str()) + ". This command adds it:\n\n" + cmd, {"Run in Terminal", "Cancel", "Copy Command"});
            if (r == 2) platform_.setClipboard(cmd);
            if (r == 0) {
                newTerminal();
                if (!term_.tabs.empty()) term_.tabs[term_.active].t->write(cmd + "\r");
            }
        }
    } else if (what == "count") {
        d.notebook->setField(key, "execution_count", j["count"]);
        outputsChanged(d, key);
    } else if (what == "output") {
        if (k.cleared.erase(key)) outputs(key).clear();
        auto& list = outputs(key);
        const Json& o = j["output"];
        const size_t most = 8 << 20;
        if (o["output_type"].str() == "stream" && !list.empty() && list.back()["name"].str() == o["name"].str() && list.back()["output_type"].str() == "stream") {
            Json& text = const_cast<Json&>(list.back()["text"]);
            if (!text.isString()) { std::string s; for (auto& x : text.a) s += x.str(); text = Json(s); }
            if (text.s.size() < most) { text.s += o["text"].str(); if (text.s.size() >= most) text.s += "\n[The rest was left out]\n"; }
        } else {
            list.push_back(o);
            if (std::string id = j["display"].str(); !id.empty()) k.shown[id].push_back({key, (int)list.size() - 1});
        }
        outputsChanged(d, key);
    } else if (what == "update") {
        for (auto& [cell, i] : k.shown[j["display"].str()]) {
            auto& list = outputs(cell);
            if (i >= (int)list.size() || !list[i].find("data")) continue;
            list[i].set("data", j["data"]);
            list[i].set("metadata", j["metadata"]);
            if (cell != k.running) listOutputs(d, cell);
            outputsChanged(d, cell);
        }
    } else if (what == "clear") {
        if (j["wait"].boolean()) k.cleared.insert(key);
        else { outputs(key).clear(); outputsChanged(d, key); }
    } else if (what == "input") {
        prompt(j["prompt"].str().empty() ? "The program asks for input" : trim(j["prompt"].str()), "", [this, raw = &d](const std::string& v) {
            if (kernels_.count(raw) && kernel(*raw).process) kernel(*raw).process->write(Json::object({{"op", "input"}, {"value", v}}).dump() + "\n");
        });
        pal_.secret = j["password"].boolean();
    } else if (what == "done") {
        bool ok = j["ok"].boolean();
        k.last[key] = {ok, now_ - k.began};
        k.running.clear();
        if (!k.queue.empty() && k.queue.front() == key) k.queue.erase(k.queue.begin());
        if (!ok) k.queue.clear();
        listOutputs(d, key);
        updateTitle();
        runNext(d);
    } else if (what == "died") {
        kernelEnded(d);
        toast("The kernel has stopped. Running a cell starts a new one", true);
    }
    touch();
}
void App::runNext(Document& d) {
    auto& k = kernel(d);
    if (k.state != Kernel::Idle || !k.running.empty()) return;
    while (!k.queue.empty()) {
        std::string key = k.queue.front(), code;
        bool there = false;
        for (auto& c : d.cells()) if (c.key == key && c.type == 'c') { code = cellSource(d, c); there = true; }
        clearOutputs(d, key);
        if (!there || trim(code).empty()) { k.queue.erase(k.queue.begin()); continue; }
        k.running = key;
        k.began = now_;
        k.cleared.erase(key);
        k.process->write(Json::object({{"op", "run"}, {"cell", key}, {"code", code}}).dump() + "\n");
        return;
    }
}
void App::runCells(Document& d, int from, int to) {
    auto cells = d.cells();
    auto& k = kernel(d);
    for (int i = std::max(from, 0); i < to && i < (int)cells.size(); i++)
        if (cells[i].type == 'c' && std::find(k.queue.begin(), k.queue.end(), cells[i].key) == k.queue.end()) k.queue.push_back(cells[i].key);
    if (k.queue.empty()) return;
    if (k.state == Kernel::Off) startKernel(d); else runNext(d);
    touch();
}
void App::interruptKernel(Document& d) {
    auto& k = kernel(d);
    if (k.running.empty()) { k.queue.clear(); return; }
    k.queue.resize(1);
    k.process->write("{\"op\": \"interrupt\"}\n");
}
