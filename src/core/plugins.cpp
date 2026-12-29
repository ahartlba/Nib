#include "plugins.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>
#include "config.h"
#include "programs.h"
#include "project.h"
#include "system.h"
#include "text.h"
#include "wasm.h"

static_assert(sizeof(NibEvent) == 44 && sizeof(NibMark) == 28 && sizeof(NibEdit) == 24 && sizeof(NibToken) == 16 && sizeof(NibItem) == 24 && sizeof(NibPart) == 44 && sizeof(NibRow) == 28 && sizeof(NibFile) == 16 && sizeof(NibPoint) == 48 && sizeof(NibLine) == 16 && sizeof(NibName) == 24 && sizeof(NibSide) == 32 && sizeof(NibBlock) == 8, "the same in every build");
static bool whole(int kind) { return kind >= NIB_MARK_GUTTER; }  // marks that belong to a line, not to a part of it
static_assert((int)Tok::Count == NIB_TOK_BUILTIN + 1 && (int)Tok::Comment == NIB_TOK_COMMENT && (int)Tok::Bracket == NIB_TOK_BRACKET);

bool PluginInfo::parse(const Json& j, PluginInfo& p, std::string& error, bool ours) {
    p = {};
    error.clear();
    p.name = j["name"].str();
    // One line each, because they are shown in lists and in questions
    auto line = [](std::string s, size_t most) {
        std::string out;
        for (size_t i = 0; i < s.size() && out.size() < most;) { uint32_t c = decodeUtf8(s, i); if (c >= 32 && c != 127 && (c < 0x80 || c > 0x9f) && !(c >= 0x2028 && c <= 0x202e) && !(c >= 0x2066 && c <= 0x2069)) appendUtf8(out, c); }
        return out;
    };
    p.title = line(j["title"].str(p.name), 60);
    p.description = line(j["description"].str(), 200);
    if (p.name.empty() || !std::all_of(p.name.begin(), p.name.end(), [](unsigned char c) { return isalnum(c) || c == '-' || c == '_'; })) { error = "\"name\" is missing or has other signs than letters, digits, - and _"; return false; }
    if (j["api"].integer() < 1 || j["api"].integer() > NIB_API) { error = p.name + " needs a newer Nib"; return false; }
    auto own = [&](const std::string& s) { return ours || (startsWith(s, p.name + ".") && s.size() > p.name.size() + 1); };
    for (auto& s : j["start"].a) p.start.push_back(s.str());
    for (auto& c : j["commands"].a) {
        if (!own(c["id"].str())) { error = "the command \"" + c["id"].str() + "\" has to begin with \"" + p.name + ".\""; return false; }
        p.commands.push_back({c["id"].str(), line(c["title"].str(), 100)});
    }
    for (auto& k : j["keybindings"].a) if (!own(k["command"].str())) { error = "a key can only run a command of " + p.name + " itself"; return false; }
    for (auto& k : j["keybindings"].a) p.keys.push_back({k["key"].str(), k["windows"].str(), k["command"].str(), k["when"].str()});
    p.settings = Json::object({});
    for (auto& [k, v] : j["settings"].o) {
        if (!own(k)) { error = "the setting \"" + k + "\" has to begin with \"" + p.name + ".\""; return false; }
        p.settings.set(k, v);
    }
    p.readFolder = j["permissions"]["files"].str() == "read";
    for (auto& n : j["permissions"]["names"].a) p.names.push_back(line(n.str(), 100));
    p.edit = j["permissions"]["edit"].boolean();
    for (auto& n : j["permissions"]["commands"].a) p.runs.push_back(line(n.str(), 100));
    for (auto& n : j["permissions"]["run"].a) p.programs.push_back(line(n.str(), 100));
    p.readKeys = j["permissions"]["keys"].boolean();
    p.gutter = j["gutter"].str();
    p.trash = j["permissions"]["trash"].boolean();
    if (auto& s = j["panel"]; s.isObject()) p.panel = {line(s["title"].str(p.title), 60), s["icon"].str(), s["command"].str(p.name + ".show")};
    if (!p.panel.title.empty() && !own(p.panel.command)) { error = "the command of the panel has to begin with \"" + p.name + ".\""; return false; }
    for (auto& f : j["fileMenu"].a) {
        if (!own(f["command"].str())) { error = "the menu can only have commands of " + p.name + " itself"; return false; }
        p.fileMenu.push_back({line(f["title"].str(), 60), f["command"].str(), f["when"].str()});
    }
    p.code = j["code"].str();
    if (p.code.find_first_of("/\\:") != std::string::npos || p.code == "..") { error = "\"code\" has to be a file beside plugin.json"; return false; }
    return true;
}
std::vector<std::string> PluginInfo::permissions() const {
    std::vector<std::string> r;
    if (readFolder) r.push_back("files:read");
    for (auto& n : names) r.push_back("name:" + n);
    if (edit) r.push_back("edit");
    for (auto& c : runs) r.push_back("command:" + c);
    for (auto& c : programs) r.push_back("run:" + c);
    if (trash) r.push_back("trash");
    if (readKeys) r.push_back("keys");
    return r;
}
std::string PluginInfo::describe(const std::string& p) {
    if (p == "files:read") return "read every file in the open folder";
    if (p == "edit") return "change the files you have open";
    if (p == "keys") return "receive every key you press in a file";
    if (p == "trash") return "move files in the open folder to the trash";
    if (startsWith(p, "run:")) return "start the program " + p.substr(4) + ", which can do everything you can, also use the network";
    if (startsWith(p, "name:")) return "read files named " + p.substr(5) + " in the folders above an open file";
    if (startsWith(p, "command:")) return "run Nib\u2019s command " + p.substr(8);
    return p;
}

// ---------------------------------------------------------------- both threads

struct PluginHost::Task {
    enum Kind { Text, Close, Edited, Event, Folder, Settings, Front, Start, Stop } kind;
    int plugin = -1;  // for all if -1
    NibEvent event{};
    std::string text, path, language;  // Text: the whole file. Folder: text
    const Lang* lang = nullptr;
    std::vector<std::string> lines;    // Edited: the new ones
    std::map<std::string, Json> settings;
    bool unsaved = false;
};
struct PluginHost::Plugin {
    PluginInfo info;
    NibPluginFn fn;
    bool on = true, running = false;  // main thread
    std::string stopped;
};
struct PluginHost::Open {
    NibDoc id;
    std::weak_ptr<Document> doc;
    const Document* raw;
    bool usable = false, sent = false;
    std::string path;
    const Lang* lang = nullptr;
    int first = -1, last = -1, revision = -1;
    std::deque<std::pair<int, Change>> log;             // the last changes, to bring late marks up to date
    std::map<int, std::vector<PluginMark>> marks;       // by plugin * 8 + layer
    std::map<int, std::array<int, NIB_OPT_COUNT>> options;
};
// The plugins' side. Everything below "the thread's own" is only touched there.
struct PluginHost::Shared {
    std::mutex m;
    std::condition_variable cv;
    std::deque<Task> tasks;
    bool quit = false, busy = false, started = false;
    std::thread thread;
    PluginHost* host = nullptr;  // main thread only, null once it is gone
    Confined confined;
    std::shared_ptr<WasmEngine> engine;  // under m
    bool finished = false;               // under m
    std::atomic<size_t> waiting{0}, waitingBytes{0};  // on their way to the window

    // The thread's own
    struct Copy { std::string path, language; const Lang* lang = nullptr; std::vector<std::string> lines; std::vector<int> states; int revision = 0; bool unsaved = false; };
    struct Runner { NibPluginFn fn = nullptr; PluginInfo info; bool on = false, loaded = false; Json store; std::unique_ptr<WasmPlugin> guest; };
    std::map<int, Runner> plugins;
    std::map<NibDoc, Copy> docs;
    std::map<std::string, Json> settings;
    std::string root, stateDir, said, page;
    int nextRun = 1, running = 0;
    NibDoc front = 0;
    struct Timer { std::chrono::steady_clock::time_point at; int id, plugin; };
    std::vector<Timer> timers;
    int nextTimer = 1, current = -1;
    std::shared_ptr<Shared> self;

    void run();
    void handle(Task& t);
    void tell(const NibEvent& e, int only = -1);
    void fail(int plugin, const std::string& why);
    bool guest() const { return current >= 0 && !plugins.at(current).info.code.empty(); }
    void toMain(std::function<void(PluginHost&)> f, size_t bytes = 0) {
        // The window may be busy, so there is a limit to what a plugin can pile up.
        if (guest() && (waiting > 2000 || waitingBytes > (64u << 20))) return stopWasmPlugin("it asks for more than Nib can do");
        waiting++;
        waitingBytes += bytes;
        postMain([s = self, bytes, f = std::move(f)] { s->waiting--; s->waitingBytes -= bytes; if (s->host) f(*s->host); });
    }
    Copy* doc(NibDoc d) { auto i = docs.find(d); return i == docs.end() ? nullptr : &i->second; }
    std::string storeFile() const { return stateDir + "/plugins/" + plugins.at(current).info.name + ".json"; }
};
static thread_local void* tShared = nullptr;

// ---------------------------------------------------------------- the plugins' thread

void PluginHost::Shared::tell(const NibEvent& e, int only) {
    for (auto& [i, p] : plugins) {
        if (!p.on || (only >= 0 && i != only)) continue;
        current = i;
        std::string why;
        bool good = true;
        if (p.fn) p.fn(&e, "");
        else good = p.guest && p.guest->event(e, why);
        current = -1;
        if (!good) fail(i, why);
    }
}
void PluginHost::Shared::fail(int plugin, const std::string& why) {
    auto& p = plugins[plugin];
    p.on = false;
    p.guest.reset();
    std::erase_if(timers, [&](auto& x) { return x.plugin == plugin; });
    toMain([=](PluginHost& h) { h.failed(plugin, why); });
}
void PluginHost::Shared::handle(Task& t) {
    if (t.kind == Task::Event) said = std::move(t.text); else said.clear();
    if (t.event.kind == NIB_RAN) running--;
    if (auto* d = doc(t.event.doc); d && t.kind != Task::Event) d->unsaved = t.unsaved;
    switch (t.kind) {
        case Task::Start: {
            auto& p = plugins[t.plugin];
            if (!p.fn) {
                std::string code, why;
                if (!engine) { auto e = WasmEngine::load(confined.library, confined.limitMs, why); std::lock_guard l(m); engine = e; }
                auto file = sys::fileInfo(p.info.code);
                if (engine && file && file->size > 32 << 20) why = "its file is larger than 32 MB";
                else if (engine && sys::readFile(p.info.code, code, why)) p.guest = WasmPlugin::load(engine, code, why);
                if (!p.guest) { fail(t.plugin, why); break; }
            }
            p.on = true;
            tell(NibEvent{NIB_START}, t.plugin);
            break;
        }
        case Task::Stop: tell(NibEvent{NIB_STOP}, t.plugin); plugins[t.plugin].on = false; plugins[t.plugin].guest.reset(); std::erase_if(timers, [&](auto& x) { return x.plugin == t.plugin; }); break;
        case Task::Folder: root = t.text; for (auto& [i, p] : plugins) p.loaded = false; tell(NibEvent{NIB_FOLDER}); break;
        case Task::Settings: settings = std::move(t.settings); tell(NibEvent{NIB_SETTINGS}); break;
        case Task::Front: front = t.event.doc; page = t.path; if (front) tell(t.event); break;
        case Task::Event:
            if (auto* d = doc(t.event.doc); d && t.event.kind == NIB_DOC_SAVED) d->unsaved = false;
            tell(t.event, t.plugin);
            // After everything that this event led to has reached the window
            if (t.event.kind == NIB_KEY || t.event.kind == NIB_PICK) toMain([](PluginHost& h) { if (h.keyBusy_ && !--h.keyBusy_ && h.window_.keyDone) h.window_.keyDone(); });
            break;
        case Task::Close: tell(t.event); docs.erase(t.event.doc); break;
        case Task::Text: {
            auto& d = docs[t.event.doc];
            d.path = t.path; d.language = t.language; d.lang = t.lang; d.revision = t.event.revision; d.unsaved = t.unsaved;
            d.states.clear();
            d.lines.clear();
            for (size_t b = 0;;) {
                size_t e = t.text.find('\n', b);
                d.lines.push_back(t.text.substr(b, e == std::string::npos ? e : e - b));
                if (e == std::string::npos) break;
                b = e + 1;
            }
            break;
        }
        case Task::Edited: {
            auto* d = doc(t.event.doc);
            if (!d) break;
            int at = t.event.range.start.line, gone = t.event.a, n = (int)t.lines.size(), both = std::min(gone, n);
            if (at < 0 || at + gone > (int)d->lines.size()) break;
            std::move(t.lines.begin(), t.lines.begin() + both, d->lines.begin() + at);
            if (n > gone) d->lines.insert(d->lines.begin() + at + both, std::make_move_iterator(t.lines.begin() + both), std::make_move_iterator(t.lines.end()));
            else d->lines.erase(d->lines.begin() + at + both, d->lines.begin() + at + gone);
            if ((int)d->states.size() > at) d->states.resize(at);
            d->revision = t.event.revision;
            break;
        }
    }
}
void PluginHost::Shared::run() {
    tShared = this;
    std::unique_lock l(m);
    while (true) {
        auto ready = [&] { return quit || !tasks.empty(); };
        if (tasks.empty()) busy = false;
        if (timers.empty()) cv.wait(l, ready);
        else cv.wait_until(l, std::min_element(timers.begin(), timers.end(), [](auto& a, auto& b) { return a.at < b.at; })->at, ready);
        if (quit) break;
        busy = true;
        std::deque<Task> now;
        now.swap(tasks);
        l.unlock();
        for (size_t i = 0; i < now.size(); i++) {
            auto& t = now[i];
            if (t.kind == Task::Edited) {
                // Changes that follow each other in one file are told as one.
                NibEvent e = t.event;
                handle(t);
                while (i + 1 < now.size() && now[i + 1].kind == Task::Edited && now[i + 1].event.doc == e.doc) {
                    auto& n = now[++i];
                    int s2 = n.event.range.start.line, was2 = n.event.a, new2 = n.event.range.end.line - s2, new1 = e.range.end.line - e.range.start.line;
                    int a = std::min(e.range.start.line, s2), z = std::max(e.range.end.line, s2 + was2);
                    e.a = z - a - (new1 - e.a);
                    e.range = {{a, 0}, {z + new2 - was2, 0}};
                    e.revision = n.event.revision;
                    handle(n);
                }
                tell(e);
                continue;
            }
            // Of several places in a row only the last one matters.
            auto later = [&](auto same) { for (size_t k = i + 1; k < now.size(); k++) { if (same(now[k])) return true; if (now[k].kind != Task::Front && !(now[k].kind == Task::Event && now[k].event.kind == NIB_VIEW)) return false; } return false; };
            if (t.kind == Task::Front && later([&](Task& n) { return n.kind == Task::Front; })) continue;
            if (t.kind == Task::Event && t.event.kind == NIB_VIEW && later([&](Task& n) { return n.kind == Task::Event && n.event.kind == NIB_VIEW && n.event.doc == t.event.doc; })) continue;
            handle(t);
        }
        for (auto at = std::chrono::steady_clock::now(); ;) {
            auto t = std::find_if(timers.begin(), timers.end(), [&](auto& x) { return x.at <= at; });
            if (t == timers.end()) break;
            Timer x = *t;
            timers.erase(t);
            tell(NibEvent{NIB_TIMER, x.id}, x.plugin);
        }
        l.lock();
    }
    l.unlock();
    tell(NibEvent{NIB_STOP});
    for (auto& [i, p] : plugins) p.guest.reset();
    l.lock();
    finished = true;
    cv.notify_all();
}

// ---------------------------------------------------------------- what plugins call

struct PluginCalls {
    using Host = PluginHost;
    static Host::Shared& shared() { return *(Host::Shared*)tShared; }
    static uint32_t give(std::string_view s, char* out, uint32_t room) { if (s.size() <= room && !s.empty()) memcpy(out, s.data(), s.size()); return (uint32_t)s.size(); }
    static Json& store() {
        auto& s = shared();
        auto& p = s.plugins[s.current];
        if (!p.loaded) { p.store = Json::parse(readTextFile(s.storeFile()))[s.root]; if (!p.store.isObject()) p.store = Json::object({}); p.loaded = true; }
        return p.store;
    }
    static void store(const std::string& key, const std::string& value) {
        auto& all = store();
        size_t size = key.size() + value.size();
        for (auto& [k, v] : all.o) if (k != key) size += k.size() + v.s.size();
        if (size > 8u << 20) return stopWasmPlugin("it keeps more than 8 MB");
        if (all[key].isString() && all[key].s == value) return;
        all.set(key, value);
        save();
    }
    static void save() {
        auto& s = shared();
        // Other windows keep things for their folders in the same file.
        Json all = Json::parse(readTextFile(s.storeFile()));
        if (!all.isObject()) all = Json::object({});
        all.set(s.root, store());
        sys::makeFolders(s.stateDir + "/plugins");
        writeTextFile(s.storeFile(), all.dump(1));
    }
    static bool allowed(const std::string& path) {
        auto& s = shared();
        auto& info = s.plugins[s.current].info;
        if (!sys::isAbsolute(path) || path.find("/../") != std::string::npos) return false;
        if (info.code.empty()) return true;  // comes with Nib
        if (std::find(info.names.begin(), info.names.end(), nameOf(path)) != info.names.end()) {
            std::string dir = dirName(path);
            if (!endsWith(dir, "/")) dir += "/";
            for (auto& [id, d] : s.docs) if (startsWith(d.path, dir)) return true;
        }
        if (!info.readFolder || s.root.empty()) return false;
        std::string real = sys::realPath(path), root = sys::realPath(s.root);
        return !real.empty() && startsWith(real, root + "/");
    }
    static std::string part(NibText t, const char* text, uint32_t size, size_t most = 1000) { return t.at > size || t.size > size - t.at ? std::string() : clean({text + t.at, t.size}, most); }
    static void marks(NibDoc doc, int rev, int layer, int first, int last, const NibMark* m, uint32_t n, const char* text, uint32_t size) {
        std::vector<PluginMark> v;
        auto* d = shared().doc(doc);
        if (!d || layer < 0 || layer > 7) return;
        const int lines = (int)d->lines.size(), end = std::min(last, lines), wide = 1 << 29;
        v.reserve(std::min(n, 1u << 20));
        for (uint32_t i = 0; i < n; i++) {
            auto& r = m[i].range;
            if (m[i].kind > NIB_MARK_DOT || m[i].colour >= NIB_COLOURS || r.start.line < first || r.start.line >= last || r.start.byte < 0) continue;
            if (v.size() > 4u << 20) return stopWasmPlugin("it marks too much");
            if (whole(m[i].kind)) v.push_back({r.start.line, 0, 0, m[i].kind, m[i].colour, m[i].text.size ? part(m[i].text, text, size) : ""});
            else for (int l = r.start.line; l <= std::min(r.end.line, end - 1) && v.size() <= 4u << 20; l++) v.push_back({l, l == r.start.line ? std::min(r.start.byte, wide) : 0, l == r.end.line ? std::clamp(r.end.byte, 0, wide) : wide, m[i].kind, m[i].colour});
        }
        auto& s = shared();
        const size_t bytes = v.size() * sizeof(PluginMark);
        s.toMain([=, plugin = s.current, v = std::move(v)](Host& h) mutable { h.place(doc, plugin * 8 + layer, rev, std::max(first, 0), std::max(last, 0), std::move(v)); }, bytes);
    }
    // Nib's settings decide which programs are started, so plugins from others keep out of them.
    static bool mayChange(Host& h, const Document& d, int plugin) {
        if (h.plugins_[plugin]->info.code.empty()) return true;
        if (!h.plugins_[plugin]->info.edit) return false;
        std::string real = sys::realPath(d.path);
        for (auto& f : {h.shared_->confined.settings, h.shared_->stateDir}) if (std::string own = sys::realPath(f); !own.empty() && startsWith(lower(real), lower(own) + "/")) return false;
        return true;
    }
    static std::string clean(std::string_view s, size_t most) {  // valid UTF-8 of a sensible length
        std::string out;
        for (size_t i = 0; i < s.size() && out.size() < most;) appendUtf8(out, decodeUtf8(s, i));
        return out;
    }
    template <class F> static void withDoc(NibDoc doc, F f, size_t bytes = 0) {
        shared().toMain([doc, f = std::move(f), plugin = shared().current](Host& h) {
            if (auto* o = h.byId(doc); o && h.plugins_[plugin]->running) if (auto d = o->doc.lock()) f(h, *o, *d, plugin);
        }, bytes);
    }
    static void edit(NibDoc doc, int rev, const NibEdit* e, uint32_t n, const char* text, uint32_t size) {
        std::vector<Edit> v;
        size_t total = 0;
        for (uint32_t i = 0; i < n; i++) {
            if ((total += sizeof(Edit) + e[i].text.size) > 64u << 20) return stopWasmPlugin("it changes too much at once");
            if (e[i].text.at > size || e[i].text.size > size - e[i].text.at) return;
            v.push_back({{{e[i].range.start.line, e[i].range.start.byte}, {e[i].range.end.line, e[i].range.end.byte}}, clean({text + e[i].text.at, e[i].text.size}, SIZE_MAX)});
        }
        withDoc(doc, [rev, v = std::move(v)](Host& h, Host::Open&, Document& d, int plugin) {
            if (d.revision != rev || !mayChange(h, d, plugin)) return;
            auto inside = [&](Pos p) { auto& l = d.line(p.line); return p.col < (int)l.size() && ((unsigned char)l[p.col] & 0xC0) == 0x80; };
            Pos last;
            for (auto& e : v) {  // a wrong place must not reach the text
                if (d.clamp(e.range.start) != e.range.start || d.clamp(e.range.end) != e.range.end || e.range.end < e.range.start || e.range.start < last || inside(e.range.start) || inside(e.range.end)) return;
                last = e.range.end;
            }
            if (h.window_.edit) h.window_.edit(d, v);
        }, total);
    }
    static void select(NibDoc doc, NibRange r) {
        withDoc(doc, [r](Host& h, Host::Open&, Document& d, int) { if (h.window_.select) h.window_.select(d, {d.clamp({r.start.line, r.start.byte}), d.clamp({r.end.line, r.end.byte})}); });
    }
    static void option(NibDoc doc, int which, int value) {
        if (which < 0 || which >= NIB_OPT_COUNT) return;
        if (which == NIB_OPT_TAB_SIZE && value >= 0) value = std::clamp(value, 1, 16);
        withDoc(doc, [=](Host& h, Host::Open& o, Document& d, int plugin) {
            if (!mayChange(h, d, plugin)) return;
            auto at = o.options.find(plugin);
            if (at == o.options.end()) { at = o.options.emplace(plugin, std::array<int, NIB_OPT_COUNT>{}).first; at->second.fill(-1); }
            if (at->second[which] == value) return;
            at->second[which] = value;
            if (h.window_.options) h.window_.options(d);
        });
    }
    static std::vector<PluginItem> list(const NibItem* items, uint32_t n, const char* text, uint32_t size) {
        std::vector<PluginItem> v;
        for (uint32_t i = 0; i < std::min(n, 20000u); i++) v.push_back({part(items[i].label, text, size), part(items[i].detail, text, size), part(items[i].tag, text, size, 100)});
        return v;
    }
    static std::function<void(int)> answer(Host& h, int plugin, int id) {
        return [s = std::weak_ptr<Host::Shared>(h.shared_), plugin, id](int which) {
            auto x = s.lock();
            if (!x || !x->host) return;
            Host::Task t{Host::Task::Event, plugin};
            t.event.kind = NIB_PICK; t.event.id = id; t.event.a = which;
            if (x->host->keys_.plugin == t.plugin) x->host->keyBusy_++;
            x->host->post(std::move(t));
        };
    }
    // Only while the plugin is on, with its name in front of what others say
    template <class F> static void show(F f, size_t bytes = 0) {
        shared().toMain([f = std::move(f), plugin = shared().current](Host& h) mutable { if (h.plugins_[plugin]->running) f(h, plugin, h.plugins_[plugin]->info); }, bytes);
    }
    static std::string titled(const PluginInfo& i, const std::string& s) { return i.code.empty() ? s : i.title + ": " + clean(s, 300); }
    static void menu(int id, const NibItem* items, uint32_t n, const char* text, uint32_t size) {
        show([id, v = list(items, std::min(n, 200u), text, size)](Host& h, int plugin, const PluginInfo&) { if (h.window_.menu) h.window_.menu(v, answer(h, plugin, id)); });
    }
    static void ask(int id, std::string question, std::string detail, std::string buttons) {
        question = clean(question, 300); detail = clean(detail, 2000);
        auto b = split(clean(buttons, 300), '\n');
        show([=](Host& h, int plugin, const PluginInfo& i) { if (h.window_.ask) h.window_.ask(titled(i, question), detail, b, answer(h, plugin, id)); });
    }
    static void prompt(int id, std::string title, std::string text) {
        text = clean(text, 10000);
        show([=](Host& h, int plugin, const PluginInfo& i) {
            if (h.window_.prompt) h.window_.prompt(titled(i, title), text, [s = std::weak_ptr<Host::Shared>(h.shared_), name = i.name, id](std::string said) { if (auto x = s.lock(); x && x->host) x->host->tell(name, NIB_PICK, id, 0, said); });
        });
    }
    static void copy(std::string text) { if (text.size() < 32u << 20) show([text = clean(text, SIZE_MAX)](Host& h, int, const PluginInfo&) { if (h.window_.copy) h.window_.copy(text); }, text.size()); }
    static std::vector<PluginPart> parts(const NibPart* p, uint32_t n, const char* text, uint32_t size) {
        std::vector<PluginPart> v;
        for (uint32_t i = 0; i < std::min(n, 100000u); i++) v.push_back({p[i].id, p[i].kind, p[i].colour, p[i].flags, part(p[i].text, text, size, 4000), part(p[i].detail, text, size), part(p[i].tag, text, size, 100), part(p[i].file, text, size, 4000)});
        return v;
    }
    static void panel(std::string title, const NibPart* p, uint32_t n, const char* text, uint32_t size) {
        title = clean(title, 200);
        show([title, v = parts(p, n, text, size)](Host& h, int, const PluginInfo& i) mutable { if (h.window_.panel && !i.panel.title.empty()) h.window_.panel(i.name, title, std::move(v)); }, 100 * n + size);
    }
    static void card(int ticket, const NibPart* p, uint32_t n, const char* text, uint32_t size) {
        show([ticket, v = parts(p, std::min(n, 200u), text, size)](Host& h, int, const PluginInfo& i) mutable { if (h.window_.card) h.window_.card(i.name, ticket, std::move(v)); }, 100 * n + size);
    }
    static void field(std::string text) { text = clean(text, 100000); show([text](Host& h, int, const PluginInfo& i) { if (h.window_.field) h.window_.field(i.name, text); }); }
    static void status(std::string text) { text = clean(text, 100); show([text](Host& h, int, const PluginInfo& i) { if (h.window_.status) h.window_.status(i.name, text); }); }
    static void files(const NibFile* f, uint32_t n, const char* text, uint32_t size) {
        std::vector<PluginFile> v;
        for (uint32_t i = 0; i < std::min(n, 100000u); i++) if (f[i].colour < NIB_COLOURS) v.push_back({part(f[i].path, text, size, 4000), clean({f[i].tag, strnlen(f[i].tag, sizeof f[i].tag)}, 4), f[i].colour});
        show([v = std::move(v)](Host& h, int, const PluginInfo& i) mutable { if (h.window_.files) h.window_.files(i.name, std::move(v)); }, 100 * n);
    }
    static void context(std::string name, bool on) {
        if (!startsWith(name, shared().plugins[shared().current].info.name + ".")) return;
        show([=](Host& h, int, const PluginInfo&) { if (h.window_.context) h.window_.context(name, on); });
    }
    static void page(std::string key, std::string title, const NibRow* rows, uint32_t n, const char* text, uint32_t size, int at) {
        auto& s = shared();
        auto p = std::make_shared<Page>();
        p->key = s.plugins[s.current].info.name + ":" + key;
        for (uint32_t i = 0; i < std::min(n, 200000u); i++) {
            if (rows[i].kind < 0 || rows[i].kind >= NIB_ROW_KINDS) continue;
            PageRow r;
            r.kind = " TMFH+-"[rows[i].kind];
            r.text = part(rows[i].text, text, size, 1 << 20);
            for (char& c : r.text) if (c == '\n' || c == '\r') c = ' ';
            r.oldNo = std::max(rows[i].before, 0); r.newNo = std::max(rows[i].after, 0);
            if (r.kind == 'F') r.lang = langById(part(rows[i].language, text, size, 100));
            p->rows.push_back(std::move(r));
        }
        std::string all = n ? finishPage(*p) : "";  // here, because a long page takes a while
        title = clean(title, 200);
        show([=, all = std::move(all)](Host& h, int, const PluginInfo& i) {
            p->opened = [s = std::weak_ptr<Host::Shared>(h.shared_), name = i.name, key](int row) { if (auto x = s.lock(); x && x->host) x->host->tell(name, NIB_PAGE, 0, row, key); };
            if (h.window_.page) h.window_.page(p, title, all, at);
        }, (size_t)size + 200 * n);
    }
    static std::string line(NibText t, const char* text, uint32_t size, size_t most) {
        std::string s = part(t, text, size, most);
        for (char& c : s) if (c == '\n' || c == '\r') c = ' ';
        return s;
    }
    static void graph(std::string title, const NibPoint* points, uint32_t n, const NibLine* lines, uint32_t ln, const NibName* names, uint32_t nn, const char* text, uint32_t size, int flags) {
        auto& s = shared();
        auto p = std::make_shared<Page>();
        auto g = p->graph = std::make_shared<Graph>();
        p->key = s.plugins[s.current].info.name + ":graph";
        std::string all;
        int go = -1;
        n = std::min(n, 500000u);
        std::vector<std::string> named(n);
        for (uint32_t i = 0, last = 0; i < std::min(nn, 100000u); i++) {
            auto& x = names[i];
            if (x.row < (int)last || x.row >= (int)n || x.kind >= NIB_NAME_KINDS) continue;
            last = x.row;
            g->names.push_back({x.row, x.kind, x.here != 0, line(x.id, text, size, 2000), line(x.text, text, size, 300)});
            named[x.row] += "  " + g->names.back().text;
        }
        for (uint32_t i = 0; i < n; i++) {
            auto& x = points[i];
            if (x.flags & NIB_POINT_GO) go = (int)i;
            g->points.push_back({line(x.id, text, size, 200), line(x.text, text, size, 1000), line(x.detail, text, size, 200), line(x.tag, text, size, 100), std::clamp(x.lane, 0, 1000), x.colour, x.flags});
            auto& q = g->points.back();
            std::string find = line(x.find, text, size, 300);
            all += (i ? "\n" : "") + q.text + named[i] + "  " + q.detail + (find.empty() ? "" : "  " + find);
        }
        for (uint32_t i = 0, last = 0; i < std::min(ln, 5000000u); i++) {
            auto& x = lines[i];
            if (x.row < (int)last || x.row >= (int)n || x.from < 0 || x.to < 0 || std::min(x.from, x.to) > 60) continue;
            last = x.row;
            g->lines.push_back({x.row, x.from, x.to, std::max(0, x.colour)});
        }
        g->index();
        g->more = flags & NIB_GRAPH_MORE;
        title = clean(title, 200);
        show([=, all = std::move(all)](Host& h, int, const PluginInfo& i) {
            g->tell = [s = std::weak_ptr<Host::Shared>(h.shared_), name = i.name](int what, int a, const std::string& said) { if (auto x = s.lock(); x && x->host) x->host->tell(name, NIB_GRAPH, what, a, said); };
            p->opened = [g = std::weak_ptr<Graph>(g)](int row) {
                auto x = g.lock();
                if (!x) return;
                if (row < 0) x->tell(NIB_GRAPH_CLOSED, 0, ""); else if (row < (int)x->points.size()) x->tell(NIB_GRAPH_DO, 0, x->points[row].id);
            };
            if (h.window_.graph) h.window_.graph(p, title, all, flags & NIB_GRAPH_OPEN, go);
        }, (size_t)size + 100 * n + 16 * ln);
    }
    static void about(int where, const NibPart* p, uint32_t n, const char* text, uint32_t size) {
        show([where, v = parts(p, n, text, size)](Host& h, int, const PluginInfo& i) mutable { if (h.window_.about) h.window_.about(i.name, where, std::move(v)); }, 100 * n + size);
    }
    static void sides(NibDoc doc, std::string titles, const NibSide* rows, uint32_t n, const NibBlock* blocks, uint32_t bn, const char* text, uint32_t size) {
        std::shared_ptr<Sides> v;
        if (n || bn) {
            v = std::make_shared<Sides>();
            auto t = ::split(titles, '\n');
            t.resize(std::max<size_t>(t.size(), 2));
            v->leftTitle = clean(t[0], 200); v->rightTitle = clean(t[1], 200);
            for (uint32_t i = 0; i < std::min(bn, 100000u); i++) v->blocks.push_back({std::max(0, blocks[i].line), blocks[i].flags});
            for (uint32_t i = 0; i < std::min(n, 500000u); i++) {
                auto& r = rows[i];
                const int b = r.block >= 0 && r.block < (int)v->blocks.size() ? r.block : -1;
                v->rows.push_back({std::max(0, r.left), std::max(0, r.right), b, r.fresh, line(r.left_text, text, size, 1 << 20), line(r.right_text, text, size, 1 << 20), {}, {}});
                if (b < 0) continue;
                if (!v->blocks[b].count++) v->blocks[b].row = (int)i;
            }
        }
        withDoc(doc, [=](Host& h, Host::Open& o, Document& d, int plugin) {
            if (!mayChange(h, d, plugin)) return;
            if (v) v->tell = [s = std::weak_ptr<Host::Shared>(h.shared_), name = h.plugins_[plugin]->info.name, d = o.doc](int what, int block) { auto x = s.lock(); auto l = d.lock(); if (x && x->host && l) x->host->tell(name, NIB_SIDES, what, block, "", l.get()); };
            if (h.window_.sides) h.window_.sides(d, v);
        }, (size_t)size + 200 * n);
    }
    static std::vector<std::string> words(std::string_view args) {
        std::vector<std::string> v;
        for (size_t i = 0; i < args.size();) { size_t e = std::min(args.find('\0', i), args.size()); v.push_back(std::string(args.substr(i, e - i))); i = e + 1; }
        return v;
    }
    static bool mayRun(const std::vector<std::string>& v) {
        auto& s = shared();
        if (v.empty()) return false;
        if (!s.guest()) return true;
        auto& may = s.plugins[s.current].info.programs;
        return std::find(may.begin(), may.end(), v[0]) != may.end() && s.running <= 20;
    }
    static int run(std::string folder, std::string_view args, std::string input, int ms, int flags) {
        auto& s = shared();
        auto v = words(args);
        if (!mayRun(v)) return 0;
        s.running++;
        const int id = s.nextRun++;
        s.toMain([=, plugin = s.current, v = std::move(v), input = std::move(input)](Host& h) mutable { h.run(plugin, id, std::move(v), folder, std::move(input), std::clamp(ms, 1, 3600000), flags & NIB_RUN_ERRORS); }, input.size());
        return id;
    }
    static int start(std::string folder, std::string_view args, int flags) {
        auto& s = shared();
        auto v = words(args);
        if (!mayRun(v)) return 0;
        const int id = s.nextRun++;
        s.running++;
        s.toMain([=, plugin = s.current, v = std::move(v)](Host& h) mutable { h.start(plugin, id, std::move(v), folder, flags & NIB_RUN_ERRORS); });
        return id;
    }
    static void send(int id, std::string text) {
        const size_t size = text.size();
        shared().toMain([id, plugin = shared().current, text = std::move(text)](Host& h) mutable { if (auto i = h.live_.find(id); i != h.live_.end() && i->second.first == plugin && i->second.second) i->second.second->write(std::move(text)); }, size);
    }
    static void end(int id) {
        shared().toMain([id, plugin = shared().current](Host& h) { if (auto i = h.live_.find(id); i != h.live_.end() && i->second.first == plugin && i->second.second) i->second.second->kill(); });
    }
    static void keys(bool text, std::string_view names) {
        auto& i = shared().plugins[shared().current].info;
        if (!i.code.empty() && !i.readKeys) return;
        std::set<std::string> all;
        for (auto& n : ::split(std::string(names), ' ')) if (!n.empty()) all.insert(n);
        shared().toMain([text, all = std::move(all), plugin = shared().current](Host& h) mutable {
            if (!h.plugins_[plugin]->running) return;
            if (!text && all.empty()) { if (h.keys_.plugin == plugin) h.keys_ = {}; return; }
            h.keys_ = {plugin, text, std::move(all)};
        });
    }
    static void again(Host& h) { if (h.window_.keyAgain) h.window_.keyAgain(); }
    static void caret(int style) { show([style](Host& h, int, const PluginInfo& i) { if (h.window_.caret) h.window_.caret(i.name, std::clamp(style, 0, 3)); }); }
    static void join(NibDoc doc, bool on) {
        withDoc(doc, [doc, on](Host& h, Host::Open&, Document& d, int plugin) {
            if (!mayChange(h, d, plugin)) return;
            auto& j = h.joined_[plugin];
            if (on) { d.breakUndo(); j = {doc, d.undoSteps()}; } else if (j.first == doc) { d.joinUndo(j.second); j = {}; }
        });
    }
    static void markdown(std::string_view key, std::string title, std::string folder, std::string text, int at, int flags) {
        auto p = std::make_shared<Page>();
        p->key = shared().plugins[shared().current].info.name + ":" + std::string(key);
        p->markdown = true;
        p->base = std::move(folder);
        p->show = flags;
        const size_t size = text.size();
        show([=, key = std::string(key), title = clean(title, 200), text = clean(text, SIZE_MAX)](Host& h, int, const PluginInfo& i) {
            p->opened = [s = std::weak_ptr<Host::Shared>(h.shared_), name = i.name, key](int row) { if (auto x = s.lock(); x && x->host) x->host->tell(name, NIB_PAGE, 0, row, key); };
            if (h.window_.page) h.window_.page(p, title, text, at);
        }, size);
    }
    static int stamp(const std::string& path) {
        auto f = allowed(path) ? sys::fileInfo(path) : std::nullopt;
        return f ? (int)(std::hash<std::string>{}(std::to_string(f->modified) + "/" + std::to_string(f->size)) & 0x7ffffffe) + 1 : 0;
    }
    static void trash(std::string path) {
        auto& i = shared().plugins[shared().current].info;
        if (!i.code.empty() && (!i.trash || !allowed(path))) return;
        show([path](Host& h, int, const PluginInfo&) { if (h.window_.trash) h.window_.trash(path); });
    }
    static void reload(NibDoc doc) {
        if (!doc) return show([](Host& h, int, const PluginInfo&) { if (h.window_.reload) h.window_.reload(nullptr); });
        withDoc(doc, [](Host& h, Host::Open&, Document& d, int plugin) { if (h.window_.reload && mayChange(h, d, plugin)) h.window_.reload(&d); });
    }
    static void set(std::string key, std::string value) {
        auto& own = shared().plugins[shared().current].info.settings;
        if (value.size() > 100000 || std::none_of(own.o.begin(), own.o.end(), [&](auto& x) { return x.first == key; })) return;
        show([=](Host& h, int, const PluginInfo&) { if (h.window_.set) h.window_.set(key, Json::parse(value)); });
    }
    static void pick(int id, std::string title, const NibItem* items, uint32_t n, const char* text, uint32_t size) {
        auto v = list(items, n, text, size);
        shared().toMain([=, v = std::move(v), plugin = shared().current](Host& h) {
            if (!h.window_.pick || !h.plugins_[plugin]->running) return;
            h.window_.pick(h.plugins_[plugin]->info.code.empty() ? title : h.plugins_[plugin]->info.title + ": " + clean(title, 200), v, answer(h, plugin, id));
        }, 100 * n);
    }
    static void toast(std::string text, bool error) {
        text = clean(text, 1000);
        const bool named = error || shared().guest();
        shared().toMain([=, plugin = shared().current](Host& h) { if (h.window_.toast) h.window_.toast(named ? h.plugins_[plugin]->info.title + ": " + text : text, error); });
    }
    static void open(std::string place) {
        auto& s = shared();
        if (s.guest()) {
            std::string file = place, tail;
            for (int k = 0; k < 2; k++) if (auto c = file.rfind(':'); c != std::string::npos && c + 1 < file.size() && file.size() - c < 10 && std::all_of(file.begin() + c + 1, file.end(), [](unsigned char x) { return isdigit(x); })) { tail = file.substr(c) + tail; file.resize(c); }
            std::string real = sys::isAbsolute(file) ? sys::realPath(file) : "", root = s.root.empty() ? "" : sys::realPath(s.root);
            bool known = !root.empty() && startsWith(real, root + "/");
            for (auto& [id, d] : s.docs) known |= !d.path.empty() && d.path == file;
            auto info = sys::fileInfo(file);
            if (!known || !info || !info->regular) return;
            place = file + tail;
        }
        s.toMain([=](Host& h) { if (h.window_.open) h.window_.open(place); }); }
    static void command(std::string id) {
        auto& s = shared();
        auto& info = s.plugins[s.current].info;
        if (s.guest() && !startsWith(id, info.name + ".") && std::find(info.runs.begin(), info.runs.end(), id) == info.runs.end()) return;
        s.toMain([=](Host& h) { if (h.window_.command) h.window_.command(id); }); }
    static uint32_t tokens(NibDoc doc, int line, int count, NibToken* out, uint32_t room) {
        auto* d = shared().doc(doc);
        if (!d || !d->lang || line < 0 || count <= 0 || line >= (int)d->lines.size()) return 0;
        while ((int)d->states.size() < line) d->states.push_back(lexLine(*d->lang, d->lines[d->states.size()], d->states.empty() ? 0 : d->states.back(), nullptr));
        uint32_t n = 0;
        std::vector<Token> t;
        for (int l = line; l < std::min<long long>((long long)line + count, (long long)d->lines.size()); l++) {
            t.clear();
            int after = lexLine(*d->lang, d->lines[l], l ? d->states[l - 1] : 0, &t);
            if ((int)d->states.size() == l) d->states.push_back(after);
            for (auto& x : t) if (x.kind != Tok::Text) { if (n < room) out[n] = {l, x.start, x.len, (int)x.kind}; n++; }
        }
        return n;
    }
    static int timer(int ms) {
        auto& s = shared();
        if (s.timers.size() > 1000) { stopWasmPlugin("it sets too many timers"); return 0; }
        s.timers.push_back({std::chrono::steady_clock::now() + std::chrono::milliseconds(std::clamp(ms, 1, 86400000)), s.nextTimer, s.current});
        return s.nextTimer++;
    }
    static uint32_t text(NibDoc doc, int line, int count, char* out, uint32_t room) {
        auto* d = shared().doc(doc);
        if (!d || line < 0 || count <= 0 || line >= (int)d->lines.size()) return 0;
        int end = (int)std::min<long long>((long long)line + count, (long long)d->lines.size());
        size_t size = end - line - 1;
        for (int l = line; l < end; l++) size += d->lines[l].size();
        if (size > room) return (uint32_t)std::min<size_t>(size, UINT32_MAX);
        for (int l = line; l < end; l++) {
            if (l > line) *out++ = '\n';
            memcpy(out, d->lines[l].data(), d->lines[l].size());
            out += d->lines[l].size();
        }
        return (uint32_t)size;
    }
    static uint32_t info(NibDoc doc, int what, char* out, uint32_t room) {
        auto& s = shared();
        if (what == NIB_INFO_FOLDER) return give(s.root, out, room);
        if (what == NIB_INFO_SYSTEM) return give(sys::kSystem, out, room);
        if (what == NIB_INFO_OWN) return give(s.guest() ? "" : s.stateDir + "/plugins/" + s.plugins[s.current].info.name, out, room);
        if (what == NIB_INFO_PAGE) {  // only of its own pages
            std::string own = s.plugins[s.current].info.name + ":";
            return startsWith(s.page, own) ? give(std::string_view(s.page).substr(own.size()), out, room) : 0;
        }
        auto* d = s.doc(doc);
        return !d ? 0 : give(what == NIB_INFO_PATH ? d->path : what == NIB_INFO_LANGUAGE ? d->language : what == NIB_INFO_UNSAVED && d->unsaved ? "1" : "", out, room);
    }
    static uint32_t setting(const std::string& key, char* out, uint32_t room) {
        auto& s = shared();
        auto& own = s.plugins[s.current].info.settings;
        bool known = std::any_of(own.o.begin(), own.o.end(), [&](auto& x) { return x.first == key; });
        if (!known) return 0;
        auto i = s.settings.find(key);
        return give((i == s.settings.end() ? own[key] : i->second).dump(), out, room);
    }
    static int read(const std::string& path, char* out, uint32_t room) {
        std::string text, error;
        auto file = allowed(path) ? sys::fileInfo(path) : std::nullopt;
        if (!file || !file->regular || file->size > 64 << 20 || !sys::readFile(path, text, error) || text.size() > INT32_MAX) return -1;
        return (int)give(text, out, room);
    }
};
extern "C" {
uint32_t nib_text(NibDoc d, int32_t line, int32_t count, char* out, uint32_t room) { return PluginCalls::text(d, line, count, out, room); }
int32_t nib_lines(NibDoc d) { auto* c = PluginCalls::shared().doc(d); return c ? (int)c->lines.size() : 0; }
int32_t nib_revision(NibDoc d) { auto* c = PluginCalls::shared().doc(d); return c ? c->revision : -1; }
NibDoc nib_front(void) { return PluginCalls::shared().front; }
uint32_t nib_info(NibDoc d, int32_t what, char* out, uint32_t room) { return PluginCalls::info(d, what, out, room); }
uint32_t nib_tokens(NibDoc d, int32_t line, int32_t count, NibToken* out, uint32_t room) { return PluginCalls::tokens(d, line, count, out, room); }
void nib_edit(NibDoc d, int32_t revision, const NibEdit* e, uint32_t n, const char* text, uint32_t size) { PluginCalls::edit(d, revision, e, n, text, size); }
void nib_select(NibDoc d, NibRange r) { PluginCalls::select(d, r); }
void nib_open(const char* place, uint32_t size) { PluginCalls::open({place, size}); }
void nib_option(NibDoc d, int32_t option, int32_t value) { PluginCalls::option(d, option, value); }
void nib_marks(NibDoc d, int32_t revision, int32_t layer, int32_t first, int32_t last, const NibMark* m, uint32_t n, const char* text, uint32_t size) { PluginCalls::marks(d, revision, layer, first, last, m, n, text, size); }
uint32_t nib_said(char* out, uint32_t room) { return PluginCalls::give(PluginCalls::shared().said, out, room); }
void nib_menu(int32_t id, const NibItem* items, uint32_t n, const char* text, uint32_t size) { PluginCalls::menu(id, items, n, text, size); }
void nib_ask(int32_t id, const char* q, uint32_t qs, const char* d, uint32_t ds, const char* b, uint32_t bs) { PluginCalls::ask(id, {q, qs}, {d, ds}, {b, bs}); }
void nib_prompt(int32_t id, const char* title, uint32_t ts, const char* text, uint32_t size) { PluginCalls::prompt(id, {title, ts}, {text, size}); }
void nib_copy(const char* text, uint32_t size) { PluginCalls::copy({text, size}); }
void nib_panel(const char* title, uint32_t ts, const NibPart* p, uint32_t n, const char* text, uint32_t size) { PluginCalls::panel({title, ts}, p, n, text, size); }
void nib_field(const char* text, uint32_t size) { PluginCalls::field({text, size}); }
void nib_card(int32_t id, const NibPart* p, uint32_t n, const char* text, uint32_t size) { PluginCalls::card(id, p, n, text, size); }
void nib_page(const char* key, uint32_t ks, const char* title, uint32_t ts, const NibRow* rows, uint32_t n, const char* text, uint32_t size, int32_t at) { PluginCalls::page({key, ks}, {title, ts}, rows, n, text, size, at); }
void nib_graph(const char* title, uint32_t ts, const NibPoint* p, uint32_t n, const NibLine* l, uint32_t ln, const NibName* names, uint32_t nn, const char* text, uint32_t size, int32_t flags) { PluginCalls::graph({title, ts}, p, n, l, ln, names, nn, text, size, flags); }
void nib_about(int32_t where, const NibPart* p, uint32_t n, const char* text, uint32_t size) { PluginCalls::about(where, p, n, text, size); }
void nib_sides(NibDoc d, const char* titles, uint32_t ts, const NibSide* r, uint32_t n, const NibBlock* b, uint32_t bn, const char* text, uint32_t size) { PluginCalls::sides(d, {titles, ts}, r, n, b, bn, text, size); }
void nib_files(const NibFile* f, uint32_t n, const char* text, uint32_t size) { PluginCalls::files(f, n, text, size); }
void nib_status(const char* text, uint32_t size) { PluginCalls::status({text, size}); }
void nib_context(const char* name, uint32_t size, int32_t on) { PluginCalls::context({name, size}, on); }
int32_t nib_run(const char* folder, uint32_t fs, const char* args, uint32_t size, const char* input, uint32_t is, int32_t ms, int32_t flags) { return PluginCalls::run({folder, fs}, {args, size}, {input, is}, ms, flags); }
int32_t nib_start(const char* folder, uint32_t fs, const char* args, uint32_t size, int32_t flags) { return PluginCalls::start({folder, fs}, {args, size}, flags); }
void nib_send(int32_t id, const char* text, uint32_t size) { PluginCalls::send(id, {text, size}); }
void nib_end(int32_t id) { PluginCalls::end(id); }
void nib_keys(int32_t text, const char* names, uint32_t size) { PluginCalls::keys(text, {names, size}); }
void nib_again(void) { PluginCalls::show([](PluginHost& h, int, const PluginInfo&) { PluginCalls::again(h); }); }
void nib_caret(int32_t style) { PluginCalls::caret(style); }
void nib_join(NibDoc d, int32_t on) { PluginCalls::join(d, on); }
void nib_markdown(const char* key, uint32_t ks, const char* title, uint32_t ts, const char* folder, uint32_t fs, const char* text, uint32_t size, int32_t at, int32_t flags) { PluginCalls::markdown({key, ks}, {title, ts}, {folder, fs}, {text, size}, at, flags); }
int32_t nib_stamp(const char* path, uint32_t size) { return PluginCalls::stamp({path, size}); }
void nib_trash(const char* path, uint32_t size) { PluginCalls::trash({path, size}); }
void nib_reload(NibDoc d) { PluginCalls::reload(d); }
void nib_set(const char* key, uint32_t ks, const char* json, uint32_t size) { PluginCalls::set({key, ks}, {json, size}); }
void nib_pick(int32_t id, const char* title, uint32_t title_size, const NibItem* items, uint32_t n, const char* text, uint32_t size) { PluginCalls::pick(id, {title, title_size}, items, n, text, size); }
void nib_toast(const char* text, uint32_t size, int32_t error) { PluginCalls::toast({text, size}, error); }
void nib_command(const char* id, uint32_t size) { PluginCalls::command({id, size}); }
uint32_t nib_setting(const char* key, uint32_t size, char* out, uint32_t room) { return PluginCalls::setting({key, size}, out, room); }
void nib_store(const char* key, uint32_t key_size, const char* value, uint32_t size) { PluginCalls::store({key, key_size}, {value, size}); }
uint32_t nib_stored(const char* key, uint32_t key_size, char* out, uint32_t room) { return PluginCalls::give(PluginCalls::store()[std::string(key, key_size)].str(), out, room); }
int32_t nib_timer(int32_t ms) { return PluginCalls::timer(ms); }
int32_t nib_read(const char* path, uint32_t size, char* out, uint32_t room) { return PluginCalls::read({path, size}, out, room); }
}

// ---------------------------------------------------------------- the window's side

PluginHost::PluginHost(Window w, std::string stateDir, Confined confined) : window_(std::move(w)), shared_(std::make_shared<Shared>()) {
    shared_->host = this;
    shared_->stateDir = std::move(stateDir);
    shared_->confined = std::move(confined);
}
PluginHost::~PluginHost() {
    shared_->host = nullptr;
    {
        std::unique_lock l(shared_->m);
        shared_->quit = true;
        shared_->cv.notify_all();
        // One that hangs is not waited for.
        if (shared_->started && !shared_->cv.wait_for(l, std::chrono::milliseconds(300), [&] { return shared_->finished || !shared_->engine; }) && shared_->engine) shared_->engine->interrupt();
    }
    if (shared_->thread.joinable()) shared_->thread.join();
    shared_->self.reset();
}
void PluginHost::add(const PluginInfo& info, NibPluginFn fn) {
    plugins_.push_back(std::make_unique<Plugin>(Plugin{info, fn, true, false, ""}));
    int i = (int)plugins_.size() - 1;
    auto& r = shared_->plugins[i];  // the thread does not run yet
    r.fn = fn;
    r.info = info;
}
void PluginHost::post(Task t) {
    if (!shared_->started) return;
    { std::lock_guard l(shared_->m); shared_->tasks.push_back(std::move(t)); shared_->busy = true; }
    shared_->cv.notify_all();
}
bool PluginHost::idle() const { std::lock_guard l(shared_->m); return !shared_->busy && shared_->tasks.empty(); }
std::vector<PluginHost::Listed> PluginHost::list() const {
    std::vector<Listed> out;
    for (auto& p : plugins_) out.push_back({p->info, p->on, p->running, p->stopped});
    return out;
}
PluginHost::Open* PluginHost::find(const Document& d) { for (auto& o : docs_) if (o->raw == &d) return o.get(); return nullptr; }
const PluginHost::Open* PluginHost::find(const Document& d) const { for (auto& o : docs_) if (o->raw == &d) return o.get(); return nullptr; }
PluginHost::Open* PluginHost::byId(NibDoc id) { for (auto& o : docs_) if (o->id == id) return o.get(); return nullptr; }

static NibEvent about(int kind, NibDoc doc, int revision = 0) { NibEvent e{}; e.kind = kind; e.doc = doc; e.revision = revision; return e; }

// Hands over the whole text. Later only what changes.
void PluginHost::send(Open& o, int plugin) {
    auto d = o.doc.lock();
    if (!d || !o.usable) return;
    if (!o.sent || o.revision != d->revision || o.path != d->path || o.lang != d->lang) {
        Task t{Task::Text};
        t.event = about(0, o.id, d->revision);
        t.text = d->text();
        t.path = d->path;
        t.language = d->lang->id;
        t.lang = d->notebook ? nullptr : d->lang;
        t.unsaved = d->dirty();
        o.sent = true; o.revision = d->revision; o.path = d->path; o.lang = d->lang;
        o.log.clear();
        post(std::move(t));
    }
    Task t{Task::Event, plugin};
    t.event = about(NIB_DOC_OPEN, o.id, d->revision);
    post(std::move(t));
}
void PluginHost::activate(int i) {
    auto& p = *plugins_[i];
    if (p.running || !p.on || !p.stopped.empty()) return;
    p.running = true;
    if (!shared_->started) {
        shared_->started = true;
        shared_->self = shared_;
        shared_->root = root_;
        shared_->settings = settings_;
        shared_->front = front_;
        shared_->thread = std::thread([s = shared_.get()] { s->run(); });  // joined before it is gone
    }
    post({Task::Start, i});
    if (active_) { Task t{Task::Event, i}; t.event.kind = NIB_ACTIVE; t.event.a = active_; post(std::move(t)); }
    for (auto& o : docs_) {
        send(*o, i);
        if (!o->usable || o->first < 0) continue;
        Task v{Task::Event, i};
        v.event = about(NIB_VIEW, o->id, o->revision);
        v.event.range = {{o->first, 0}, {o->last, 0}};
        post(std::move(v));
    }
}
void PluginHost::deactivate(int i) {
    plugins_[i]->stopped.clear();
    if (!plugins_[i]->running) return;
    plugins_[i]->running = false;
    post({Task::Stop, i});
    clear(i);
}
void PluginHost::failed(int i, const std::string& why) {
    if (!plugins_[i]->running) return;
    plugins_[i]->running = false;
    plugins_[i]->stopped = why;
    clear(i);
    if (window_.toast) window_.toast(plugins_[i]->info.title + " was stopped: " + why, true);
}
void PluginHost::clear(int i) {
    for (auto& o : docs_) {
        std::erase_if(o->marks, [&](auto& x) { return x.first / 8 == i; });
        if (o->options.erase(i)) if (auto d = o->doc.lock(); d && window_.options) window_.options(*d);
    }
    std::erase_if(live_, [&](auto& x) { return x.second.first == i; });
    joined_.erase(i);
    if (window_.gone) window_.gone(plugins_[i]->info.name);
    if (keys_.plugin == i) { keys_ = {}; if (keyBusy_) { keyBusy_ = 0; if (window_.keyDone) window_.keyDone(); } }
    if (window_.redraw) window_.redraw();
}
// Starts what a file, or Nib itself, asks for.
void PluginHost::wake(const Document* d) {
    for (int i = 0; i < (int)plugins_.size(); i++) {
        auto& p = *plugins_[i];
        if (p.running || !p.on || !p.stopped.empty()) continue;
        for (auto& s : p.info.start) if (s == "always" || (d && (s == "file" || s == "language:" + d->lang->id))) { activate(i); break; }
    }
}
void PluginHost::configure(const std::set<std::string>& off, const std::map<std::string, Json>& settings) {
    bool other = settings.size() != settings_.size() || !std::equal(settings.begin(), settings.end(), settings_.begin(), [](auto& a, auto& b) { return a.first == b.first && a.second.dump() == b.second.dump(); });
    settings_ = settings;
    if (other) { Task t{Task::Settings}; t.settings = settings; post(std::move(t)); }
    for (int i = 0; i < (int)plugins_.size(); i++) {
        bool on = !off.count(plugins_[i]->info.name);
        if (!on) deactivate(i);
        plugins_[i]->on = on;
    }
    wake(nullptr);
    for (auto& o : docs_) if (auto d = o->doc.lock(); d && o->usable) wake(d.get());
}
void PluginHost::folder(const std::string& root) {
    if (root == root_) return;
    root_ = root;
    Task t{Task::Folder};
    t.text = root;
    post(std::move(t));
}
void PluginHost::opened(const std::shared_ptr<Document>& d) {
    if (find(*d)) return;
    auto o = std::make_unique<Open>();
    o->id = next_++;
    o->doc = d;
    o->raw = d.get();
    size_t size = 0;
    if (!d->binary && !d->view) for (int i = 0; i < d->lineCount() && size <= (20u << 20); i++) size += d->line(i).size() + 1;
    o->usable = !d->binary && !d->view && size <= (20u << 20);  // not worth a second copy beyond that
    docs_.push_back(std::move(o));
    if (!docs_.back()->usable) return;
    if (shared_->started) send(*docs_.back(), -1);
    wake(d.get());
}
void PluginHost::closed(const Document& d) {
    auto i = std::find_if(docs_.begin(), docs_.end(), [&](auto& o) { return o->raw == &d; });
    if (i == docs_.end()) return;
    if ((*i)->sent) { Task t{Task::Close}; t.event = about(NIB_DOC_CLOSE, (*i)->id); post(std::move(t)); }
    if (front_ == (*i)->id) front_ = 0;
    docs_.erase(i);
}
void PluginHost::changed(const Document& d, const Change& c) {
    auto* o = find(d);
    if (!o) return;
    for (auto& [i, v] : o->marks) {
        for (auto& m : v) {
            // Text put in front of a line takes its sign along.
            Pos a = adjustPos({m.line, m.from}, c), z = whole(m.kind) ? a : adjustPos({m.line, std::min(m.to, 1 << 29)}, c);
            m.line = a.line; m.from = whole(m.kind) ? 0 : a.col; m.to = whole(m.kind) ? 0 : z.line == a.line ? z.col : a.col;
        }
        std::erase_if(v, [](auto& m) { return !whole(m.kind) && m.from >= m.to; });
    }
    o->log.push_back({d.revision, c});
    if (o->log.size() > 300) o->log.pop_front();
    if (!o->sent) return;
    if (d.revision != o->revision + 1) { send(*o, -1); return; }  // it was changed without word
    o->revision = d.revision;
    Task t{Task::Edited};
    t.event = about(NIB_DOC_CHANGE, o->id, d.revision);
    t.event.range = {{c.start.line, 0}, {c.newEnd.line + 1, 0}};
    t.event.a = c.oldEnd.line - c.start.line + 1;
    t.unsaved = true;
    for (int l = c.start.line; l <= c.newEnd.line; l++) t.lines.push_back(d.line(l));
    post(std::move(t));
}
void PluginHost::saved(const Document& d) {
    auto* o = find(d);
    if (!o || !o->sent) return;
    if (o->path != d.path || o->lang != d.lang) send(*o, -1);
    Task t{Task::Event};
    t.event = about(NIB_DOC_SAVED, o->id, d.revision);
    post(std::move(t));
}
void PluginHost::view(const Document& d, int first, int last) {
    auto* o = find(d);
    if (!o || !o->usable) return;
    bool fresh = o->sent && (o->revision != d.revision || o->path != d.path || o->lang != d.lang);
    if (fresh) { wake(&d); send(*o, -1); }
    if (!fresh && first == o->first && last == o->last) return;
    o->first = first; o->last = last;
    if (!o->sent) return;
    Task t{Task::Event};
    t.event = about(NIB_VIEW, o->id, d.revision);
    t.event.range = {{first, 0}, {last, 0}};
    post(std::move(t));
}
void PluginHost::front(const Document* d, Range s) {
    auto* o = d ? find(*d) : nullptr;
    NibDoc id = o && o->usable ? o->id : 0;
    const std::string page = d && d->view ? d->view->key : "";
    if (id == front_ && s == selection_ && page == page_) return;
    front_ = id; selection_ = s; page_ = page;
    Task t{Task::Front};
    t.path = page;
    t.unsaved = d && d->dirty();
    t.event = about(NIB_SELECTION, id, d ? d->revision : 0);
    t.event.range = {{s.start.line, s.start.col}, {s.end.line, s.end.col}};
    post(std::move(t));
}
void PluginHost::command(const std::string& id, const std::string& about_) {
    for (int i = 0; i < (int)plugins_.size(); i++) {
        auto& all = plugins_[i]->info.commands;
        for (int k = 0; k < (int)all.size(); k++) {
            if (all[k].id != id) continue;
            if (!plugins_[i]->on) { if (window_.toast) window_.toast(plugins_[i]->info.title + " is turned off", false); return; }
            if (auto& why = plugins_[i]->stopped; !why.empty()) { if (window_.toast) window_.toast(plugins_[i]->info.title + " was stopped: " + why, true); return; }
            activate(i);
            Task t{Task::Event, i};
            auto* o = byId(front_);
            t.event = about(NIB_COMMAND, front_, o ? o->revision : 0);
            t.event.id = k;
            t.text = about_;
            t.event.range = {{selection_.start.line, selection_.start.col}, {selection_.end.line, selection_.end.col}};
            post(std::move(t));
            return;
        }
    }
}
void PluginHost::tell(const std::string& name, int kind, int id, int a, const std::string& said, const Document* d, Pos at) {
    for (int i = 0; i < (int)plugins_.size(); i++) {
        if (plugins_[i]->info.name != name || !plugins_[i]->running) continue;
        auto* o = d ? find(*d) : nullptr;
        Task t{Task::Event, i};
        t.event = about(kind, o ? o->id : 0, d ? d->revision : 0);
        t.event.id = id; t.event.a = a;
        if (kind == NIB_PICK && keys_.plugin == i) keyBusy_++;
        t.event.range = {{at.line, at.col}, {at.line, at.col}};
        t.text = said;
        post(std::move(t));
    }
}
void PluginHost::hover(const Document& d, Pos at, int ticket, bool bar) {
    auto* o = find(d);
    if (!o || !o->sent) return;
    Task t{Task::Event};
    t.event = about(NIB_HOVER, o->id, d.revision);
    t.event.id = ticket; t.event.a = bar;
    t.event.range = {{at.line, at.col}, {at.line, at.col}};
    post(std::move(t));
}
void PluginHost::touched(const Document& d, const PluginMark& m, int button) {
    if (auto* o = find(d)) for (auto& [key, v] : o->marks)
        if (std::any_of(v.begin(), v.end(), [&](auto& x) { return x.line == m.line && x.kind == m.kind && x.text == m.text; })) return tell(plugins_[key / 8]->info.name, NIB_TOUCH, m.kind, button, "", &d, {m.line, 0});
}
void PluginHost::active(bool front, bool sidebar) {
    int now = front | sidebar << 1;
    if (now == active_) return;
    active_ = now;
    Task t{Task::Event};
    t.event.kind = NIB_ACTIVE; t.event.a = now;
    post(std::move(t));
}
bool PluginHost::readsKeys(const Document& d) const {
    if (keys_.plugin < 0 || d.view || d.notebook || !plugins_[keys_.plugin]->running) return false;
    for (auto& o : docs_) if (o->doc.lock().get() == &d) return o->sent;
    return false;
}
bool PluginHost::key(const std::string& k, bool typed, const Document& d, Pos anchor, Pos head) {
    if (!readsKeys(d)) return false;
    auto* o = find(d);
    Task t{Task::Event, keys_.plugin};
    t.event = about(NIB_KEY, o->id, d.revision);
    t.event.a = typed;
    t.event.range = {{anchor.line, anchor.col}, {head.line, head.col}};
    t.text = k;
    keyBusy_++;
    post(std::move(t));
    return true;
}
std::string PluginHost::gutter() const { for (auto& p : plugins_) if (p->running && !p->info.gutter.empty()) return p->info.gutter; return ""; }
void PluginHost::gutterClicked(const Document& d, int line) { for (auto& p : plugins_) if (p->running && !p->info.gutter.empty()) return tell(p->info.name, NIB_TOUCH, NIB_MARK_GUTTER, 0, "", &d, {line, 0}); }
void PluginHost::start(int plugin, int id, std::vector<std::string> args, std::string folder, bool withErrors) {
    if (!plugins_[plugin]->running) return;
    // Comes from threads of the program, in the order it was written
    auto push = [s = std::weak_ptr<Shared>(shared_), plugin, id](int kind, int status, std::string text) {
        auto x = s.lock();
        if (!x) return;
        Task t{Task::Event, plugin};
        t.event.kind = kind; t.event.id = id; t.event.a = status;
        t.text = std::move(text);
        { std::lock_guard l(x->m); if (x->quit) return; x->tasks.push_back(std::move(t)); x->busy = true; }
        x->cv.notify_all();
    };
    std::string error;
    auto p = Process::start(args, folder, [push](const char* s, size_t n) { push(NIB_OUTPUT, 0, std::string(s, n)); }, [push](int status) { push(NIB_RAN, status, ""); }, error, withErrors);
    if (p) live_[id] = {plugin, p}; else push(NIB_RAN, -1, error);
}
void PluginHost::run(int plugin, int id, std::vector<std::string> args, std::string folder, std::string input, int ms, bool errors) {
    runAsync(std::move(args), std::move(folder), std::move(input), [s = std::weak_ptr<Shared>(shared_), plugin, id](int status, std::string out) {
        auto x = s.lock();
        if (!x || !x->host) return;
        Task t{Task::Event, plugin};
        t.event.kind = NIB_RAN; t.event.id = id; t.event.a = status;
        t.text = std::move(out);
        x->host->post(std::move(t));
    }, ms, errors);
}
void PluginHost::place(NibDoc id, int key, int revision, int first, int last, std::vector<PluginMark> fresh) {
    auto* o = byId(id);
    auto d = o ? o->doc.lock() : nullptr;
    if (!d || !plugins_[key / 8]->running) return;
    if (revision < d->revision) {
        if (o->log.empty() || o->log.front().first > revision + 1) return;  // too old; the plugin has heard of the changes
        for (auto& [rev, c] : o->log) {
            if (rev <= revision) continue;
            for (auto& m : fresh) { Pos a = adjustPos({m.line, m.from}, c), z = adjustPos({m.line, std::min(m.to, 1 << 29)}, c); m.line = a.line; m.from = a.col; m.to = z.line == a.line ? z.col : a.col; }
            first = adjustPos({first, 0}, c).line;
            last = adjustPos({last, 0}, c).line;
        }
    }
    auto& v = o->marks[key];
    std::erase_if(v, [&](auto& m) { return m.line >= first && m.line < last; });
    for (auto& m : fresh) {
        if (m.line < 0 || m.line >= d->lineCount()) continue;
        if (whole(m.kind)) m.from = m.to = 0;
        else {
            int size = (int)d->line(m.line).size();
            m.from = std::min(m.from, size); m.to = std::min(m.to, size);
            if (m.from >= m.to) continue;
        }
        v.push_back(std::move(m));
    }
    std::stable_sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.line != b.line ? a.line < b.line : a.from < b.from; });
    if (window_.redraw) window_.redraw();
}
std::vector<PluginMark> PluginHost::marks(const Document& d, int first, int last) const {
    std::vector<PluginMark> out;
    if (auto* o = find(d)) for (auto& [i, v] : o->marks) {
        auto a = std::lower_bound(v.begin(), v.end(), first, [](auto& m, int l) { return m.line < l; });
        for (; a != v.end() && a->line < last; ++a) out.push_back(*a);
    }
    if (out.size() > 1) std::stable_sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.line != b.line ? a.line < b.line : a.from < b.from; });
    return out;
}
void PluginHost::bars(const Document& d, const std::function<void(int, int)>& f) const {
    if (auto* o = find(d)) for (auto& [i, v] : o->marks) for (auto& m : v) if (m.kind == NIB_MARK_BAR || m.kind == NIB_MARK_GONE) f(m.line, m.colour);
}
bool PluginHost::beside(const Document& d) const {
    if (auto* o = find(d)) for (auto& [i, v] : o->marks) for (auto& m : v) if (m.kind == NIB_MARK_BESIDE) return true;
    return false;
}
int PluginHost::option(const Document& d, int which) const {
    int out = -1;
    if (auto* o = find(d)) for (auto& [i, v] : o->options) if (v[which] >= 0) out = v[which];
    return out;
}
