// Runs on the other computer and does there what a window of Nib asks for, over the ssh connection that started it.
// It ends with that connection. See wire.h for the messages and remote.cpp for the other side.
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#ifdef _WIN32
#include "../win/win.h"
#else
#include <signal.h>
#include <unistd.h>
#endif
#include "programs.h"
#include "project.h"
#include "system.h"
#include "text.h"
#include "tools.h"
#include "wire.h"
#ifdef __linux__
#include "../linux/desktop.h"
#endif

namespace {
std::mutex outLock;
bool put(const char* p, size_t n) {
    while (n) {
#ifdef _WIN32
        DWORD k = 0;
        if (!WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), p, (DWORD)std::min<size_t>(n, 1 << 16), &k, nullptr)) return false;
#else
        ssize_t k = ::write(1, p, n);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) return false;
#endif
        p += k;
        n -= k;
    }
    return true;
}
void send(const Json& head, std::string_view data = {}) {
    std::string s = packFrame(head, data);
    std::lock_guard g(outLock);
    if (!put(s.data(), s.size())) std::_Exit(0);  // nobody is there any more
}
long take(char* p, size_t n) {
#ifdef _WIN32
    DWORD k = 0;
    return ReadFile(GetStdHandle(STD_INPUT_HANDLE), p, (DWORD)n, &k, nullptr) ? (long)k : 0;
#else
    ssize_t k;
    while ((k = ::read(0, p, n)) < 0 && errno == EINTR) {}
    return (long)k;
#endif
}

// ---------------------------------------------------------------- folders that somebody looks at

std::mutex watchLock;
std::map<std::string, std::string> watched;  // and what was told of them

std::string join(const std::string& folder, const std::string& name) { return folder + (folder.back() == '/' ? "" : "/") + name; }
Json describe(const std::string& folder) {
    Json list = Json::array();
    auto add = [&](const std::string& name, char kind, const std::string& path) {
        auto f = sys::fileInfo(path);
        list.a.push_back(Json::array({name, std::string(1, kind), !f ? "-" : f->folder ? "d" : f->regular ? "r" : "o", f ? std::to_string(f->size) : "0", f ? std::to_string(f->modified) : "0"}));
    };
    if (sys::kWindows && folder == "/") {
        for (char c = 'A'; c <= 'Z'; c++) if (std::string d = std::string(1, c) + ":"; sys::fileInfo(d + "/")) add(d, 'd', d + "/");
        return Json::object({{"there", true}, {"list", list}});
    }
    auto f = sys::fileInfo(folder);
    if (!f || !f->folder) return Json::object({{"there", false}, {"list", list}});
    auto all = sys::entries(folder);
    std::sort(all.begin(), all.end(), [](auto& a, auto& b) { return a.name < b.name; });
    for (auto& e : all) add(e.name, e.kind == sys::Entry::Folder ? 'd' : e.kind == sys::Entry::File ? 'f' : e.kind == sys::Entry::Link ? 'l' : 'o', join(folder, e.name));
    return Json::object({{"there", true}, {"list", list}});
}
// Tells what is new there. Every message about a folder is sent under the lock, so the last one is always right.
void lookAgain(const std::string& folder) {
    std::lock_guard g(watchLock);
    auto it = watched.find(folder);
    if (it == watched.end()) return;
    Json now = describe(folder);
    std::string s = now.dump();
    if (s == it->second) return;
    it->second = std::move(s);
    now.set("ev", "folder");
    now.set("path", folder);
    send(now);
}
void lookEverywhere() {
    std::vector<std::string> all;
    { std::lock_guard g(watchLock); for (auto& w : watched) all.push_back(w.first); }
    for (auto& f : all) lookAgain(f);
}
void watch() {
    auto clock = [] { return std::chrono::steady_clock::now(); };
    auto next = clock();
    while (true) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        auto began = clock();
        if (began < next) continue;
        lookEverywhere();
        next = clock() + (clock() - began) * 20;  // slow disks and large folders are looked at less often
    }
}

// ---------------------------------------------------------------- programs

std::mutex programLock;
std::map<int, std::shared_ptr<Process>> programs;
struct Session {
    std::shared_ptr<Shell> shell;
    std::mutex m;
    std::condition_variable cv;
    long long ahead = 0;  // sent and not shown yet
    bool over = false;
};
std::map<int, std::shared_ptr<Session>> shells;

bool trash(const std::string& path, std::string& error) {
#ifdef __linux__
    if (desktop::trash(path)) return true;
    error = "there is none for this folder";
    return false;
#elif defined(__APPLE__)
    // Only for what is on the disk of the home folder. The system asks before a program may look into the trash, so it does not.
    const std::string name = nameOf(path), base = sys::home() + "/.Trash/" + name;
    for (int i = 1; i < 100; i++) {
        const std::string to = i == 1 ? base : base + " " + std::to_string(i);
        if (sys::fileInfo(to)) continue;
        return sys::move(path, to, error);
    }
    error = "too many of that name are in it";
    return false;
#else
    error = "Windows has none for SSH";
    return false;
#endif
}
std::vector<std::string> strings(const Json& j) { std::vector<std::string> v; for (auto& x : j.a) v.push_back(x.str()); return v; }

std::shared_ptr<Session> session(int id) {
    std::lock_guard g(programLock);
    auto it = shells.find(id);
    return it == shells.end() ? nullptr : it->second;
}
void startShell(const Json& q) {
    const int id = q["of"].integer();
    auto s = std::make_shared<Session>();
    auto out = [s, id](const char* p, size_t n) {
        std::unique_lock l(s->m);
        s->cv.wait(l, [&] { return s->ahead < 256 << 10 || s->over; });  // so that Ctrl+C is not behind megabytes of output
        if (s->over) return;
        s->ahead += (long long)n;
        l.unlock();
        send(Json::object({{"ev", "out"}, {"of", id}}), {p, n});
    };
    auto ended = [id] {
        lookEverywhere();
        send(Json::object({{"ev", "exit"}, {"of", id}, {"status", 0}}));
        std::lock_guard g(programLock);
        shells.erase(id);
    };
    { std::lock_guard g(programLock); shells[id] = s; }
    std::string error;
    auto shell = Shell::startHere({q["program"].str(), q["cwd"].str(), q["cols"].integer(80), q["rows"].integer(24), strings(q["variables"])}, out, ended, error);
    if (shell) { std::lock_guard g(s->m); s->shell = shell; return; }
    send(Json::object({{"ev", "exit"}, {"of", id}, {"status", -1}, {"error", error}}));
    std::lock_guard g(programLock);
    shells.erase(id);
}
std::string startProgram(const Json& q) {
    const int id = q["of"].integer();
    std::string error;
    auto out = [id](const char* p, size_t n) { send(Json::object({{"ev", "out"}, {"of", id}}), {p, n}); };
    auto exited = [id](int status) {
        lookEverywhere();
        send(Json::object({{"ev", "exit"}, {"of", id}, {"status", status}}));
    };
    auto p = Process::startHere(strings(q["argv"]), q["cwd"].str(), out, exited, error, q["errors"].boolean());
    if (!p) return error.empty() ? "it did not start" : error;
    std::lock_guard g(programLock);
    programs[id] = p;
    return "";
}

// ---------------------------------------------------------------- requests

void answer(const Json& q, Json head, std::string_view data = {}) {
    if (!q.find("id")) return;
    head.set("re", q["id"].integer());
    send(head, data);
}
void failed(const Json& q, const std::string& why) { answer(q, Json::object({{"error", why}})); }
Json stamp(const std::string& path) {
    auto f = sys::fileInfo(path);
    return Json::object({{"size", f ? std::to_string(f->size) : "0"}, {"modified", f ? std::to_string(f->modified) : "0"}});
}
// Everything about files happens in the order it was asked for
void handleFile(const Json& q, const std::string& data) {
    const std::string op = q["op"].str(), path = q["path"].str(), to = q["to"].str();
    std::string error;
    bool ok = true;
    if (op == "look") {
        std::lock_guard g(watchLock);
        Json now = describe(path);
        watched[path] = now.dump();
        now.set("path", path);
        return answer(q, std::move(now));
    }
    if (op == "forget") { std::lock_guard g(watchLock); watched.erase(path); return; }
    if (op == "real") return answer(q, Json::object({{"path", sys::realPath(path)}}));
    if (op == "read") {
        std::string text;
        Json at = stamp(path);  // before, so that a change in between is noticed later
        if (!sys::readFile(path, text, error)) return failed(q, error);
        return answer(q, std::move(at), text);
    }
    if (op == "save") ok = sys::saveFile(path, data, error);
    else if (op == "make") ok = sys::makeFolder(path, error);
    else if (op == "makeAll") sys::makeFolders(path);
    else if (op == "move") ok = sys::move(path, to, error);
    else if (op == "copy") ok = sys::duplicate(path, to, error);
    else if (op == "replace") { ok = sys::replaceFile(path, to); if (!ok) error = "it cannot be replaced"; }
    else if (op == "remove") sys::removeFile(path);
    else if (op == "removeFolder") sys::removeEmptyFolder(path);
    else if (op == "trash") ok = trash(path, error);
    else if (op == "erase") {
        std::error_code e;
        std::filesystem::remove_all(sys::native(path), e);  // links are removed, and not what they lead to
        if (e) { ok = false; error = e.message(); }
    }
    else { ok = false; error = "the helper does not know " + op; }
    if (op == "makeAll" || op == "erase" || op == "trash" || op == "move") lookEverywhere();
    else { lookAgain(dirName(path)); if (!to.empty()) lookAgain(dirName(to)); }
    if (ok) answer(q, Json::object({})); else failed(q, error);
}
std::mutex fileLock;
std::condition_variable fileCv;
std::deque<Frame> files;
void fileWorker() {
    while (true) {
        Frame f;
        {
            std::unique_lock l(fileLock);
            fileCv.wait(l, [] { return !files.empty(); });
            f = std::move(files.front());
            files.pop_front();
        }
        handleFile(f.head, f.data);
    }
}
// ---------------------------------------------------------------- the files of the open folder

struct List {
    std::string key;
    int number = 0;  // counts the lists that were sent
    std::shared_ptr<const std::vector<std::string>> files;
};
std::mutex listLock;
List listed;
std::map<int, std::shared_ptr<SearchJob>> searches;

void listFiles(const Json& q, std::function<void(std::vector<std::string>)> then) {
    indexFiles(q["path"].str(), strings(q["exclude"]), std::move(then));
}
std::string listKey(const Json& q) { return q["path"].str() + '\n' + q["exclude"].dump(); }
// Under the lock to the end, so that both sides agree on what the last list was
void sendList(const Json& q, std::vector<std::string> all) {
    std::string s;
    std::lock_guard g(listLock);
    const std::string key = listKey(q);
    const bool changes = listed.files && listed.number && listed.key == key && q["have"].integer() == listed.number;
    if (changes) {
        std::vector<std::string> gone, more;
        std::set_difference(listed.files->begin(), listed.files->end(), all.begin(), all.end(), std::back_inserter(gone));
        std::set_difference(all.begin(), all.end(), listed.files->begin(), listed.files->end(), std::back_inserter(more));
        for (auto& p : gone) { s += '-'; s += p; s += '\0'; }
        for (auto& p : more) { s += '+'; s += p; s += '\0'; }
    } else for (auto& p : all) { s += p; s += '\0'; }
    if (!changes || !s.empty()) listed = {key, listed.number + 1, std::make_shared<const std::vector<std::string>>(std::move(all))};
    answer(q, Json::object({{"changes", changes}, {"number", listed.number}}), s);
}
void searchList(const Json& q, const std::vector<std::string>& all, std::string skip) {
    const int of = q["of"].integer();
    auto out = split(skip, '\0');
    std::sort(out.begin(), out.end());
    std::vector<std::string> files;
    std::copy_if(all.begin(), all.end(), std::back_inserter(files), [&](auto& p) { return !std::binary_search(out.begin(), out.end(), p); });
    std::string error = Finder(q["query"].str(), {q["case"].boolean(), q["word"].boolean(), q["regex"].boolean()}).error;
    std::lock_guard g(listLock);
    if (!searches.count(of)) return;  // stopped in the meantime
    if (!error.empty()) { searches.erase(of); return send(Json::object({{"ev", "exit"}, {"of", of}, {"status", 1}, {"error", error}})); }
    searches[of] = searchFiles(q["path"].str(), std::move(files), q["query"].str(), {q["case"].boolean(), q["word"].boolean(), q["regex"].boolean()}, [of](std::vector<SearchHit> hits, bool done) {
        std::string s;
        for (auto& h : hits) for (auto& x : {h.path, std::to_string(h.line), std::to_string(h.start), std::to_string(h.end), std::to_string(h.offset), h.text}) { s += x; s += '\0'; }
        if (!s.empty()) send(Json::object({{"ev", "out"}, {"of", of}}), s);
        if (!done) return;
        send(Json::object({{"ev", "exit"}, {"of", of}, {"status", 0}}));
        std::lock_guard g(listLock);
        searches.erase(of);
    }, q["limit"].integer(5000));
}
void withList(const Json& q, std::function<void(const std::vector<std::string>&)> f) {
    std::shared_ptr<const std::vector<std::string>> all;
    { std::lock_guard g(listLock); if (listed.key == listKey(q)) all = listed.files; }
    if (all) return f(*all);
    listFiles(q, [f](std::vector<std::string> v) { f(v); });
}
void startSearch(const Json& q, std::string skip) {
    { std::lock_guard g(listLock); searches[q["of"].integer()] = nullptr; }
    withList(q, [q, skip](auto& all) { searchList(q, all, skip); });
}
void findLisp(const Json& q) {
    withList(q, [q](auto& all) {
        auto skip = strings(q["skip"]);
        std::vector<std::string> files;
        for (auto& f : all) if (isLispFile(f) && files.size() < 4000 && std::find(skip.begin(), skip.end(), f) == skip.end()) files.push_back(f);
        Json found = Json::array();
        for (auto& d : lispDefinitions(q["path"].str(), files, {}, q["want"].str())) found.a.push_back(Json::array({d.name, d.form, d.path, d.line, d.column}));
        answer(q, Json::object({{"found", found}}));
    });
}
void startBox(const Json& q, const std::string& data) {
    std::vector<std::pair<std::string, std::string>> files;
    size_t at = 0;
    for (auto& f : q["files"].a) if (f.a.size() == 2 && at <= data.size()) { files.push_back({f.a[0].str(), data.substr(at, std::max(0, f.a[1].integer()))}); at += files.back().second.size(); }
    auto argv = strings(q["argv"]);
    if (argv.empty()) return failed(q, "nothing to run");
    runBoxed("", argv, files, [q](int status, std::string out) { answer(q, Json::object({{"status", status}}), out); }, q["ms"].integer(20000));
}

void handle(Frame f) {
    const Json& q = f.head;
    const std::string op = q["op"].str();
    const int of = q["of"].integer();
    auto program = [&]() -> std::shared_ptr<Process> { std::lock_guard g(programLock); auto it = programs.find(of); return it == programs.end() ? nullptr : it->second; };
    if (op == "run") {
        runHere(strings(q["argv"]), q["cwd"].str(), std::move(f.data), [q](int status, std::string out) {
            lookEverywhere();
            answer(q, Json::object({{"status", status}}), out);
        }, q["ms"].integer(20000), q["errors"].boolean());
    }
    else if (op == "index") listFiles(q, [q](std::vector<std::string> all) { sendList(q, std::move(all)); });
    // These may take a while, and nothing else waits for them
    else if (op == "tool") std::thread([q] { answer(q, answerTool(q)); }).detach();
    else if (op == "lisp") std::thread([q] { findLisp(q); }).detach();
    else if (op == "box") std::thread([q, data = std::move(f.data)] { startBox(q, data); }).detach();
    else if (op == "search") startSearch(q, std::move(f.data));
    else if (op == "stop") {
        std::lock_guard g(listLock);
        if (auto it = searches.find(of); it != searches.end()) { if (it->second) it->second->stop(); searches.erase(it); }
    }
    else if (op == "start") { std::string e = startProgram(q); if (e.empty()) answer(q, Json::object({})); else failed(q, e); }
    else if (op == "in") { if (auto p = program()) p->write(std::move(f.data)); }
    else if (op == "eof") { if (auto p = program()) p->closeInput(); }
    else if (op == "kill") { if (auto p = program()) p->kill(); }
    else if (op == "close") {
        std::shared_ptr<Process> p;
        std::shared_ptr<Session> s;
        {
            std::lock_guard g(programLock);
            if (auto it = programs.find(of); it != programs.end()) { p = it->second; programs.erase(it); }
            if (auto it = shells.find(of); it != shells.end()) { s = it->second; shells.erase(it); }
        }
        if (s) { { std::lock_guard g(s->m); s->over = true; } s->cv.notify_all(); s->shell.reset(); }
    }
    else if (op == "shell") startShell(q);
    else if (op == "type") { if (auto s = session(of); s && s->shell) s->shell->write(f.data); }
    else if (op == "size") { if (auto s = session(of); s && s->shell) s->shell->resize(q["cols"].integer(80), q["rows"].integer(24)); }
    else if (op == "shown") { if (auto s = session(of)) { { std::lock_guard g(s->m); s->ahead -= q["n"].integer(); } s->cv.notify_all(); } }
    else if (op == "busy") { auto s = session(of); answer(q, Json::object({{"busy", s && s->shell && s->shell->busy()}})); }
    else { { std::lock_guard g(fileLock); files.push_back(std::move(f)); } fileCv.notify_one(); }
}

#ifndef _WIN32
// Programs are found where they are in a terminal. What sshd sets is often less.
void takePath() {
    struct Told { std::mutex m; std::condition_variable cv; std::string said; bool over = false; };
    auto t = std::make_shared<Told>();
    std::string error;
    const char* user = getenv("SHELL");
    auto p = Process::startHere({user && *user == '/' ? user : "/bin/sh", "-lc", "echo; echo \"NIB-PATH:$PATH\""}, "",
                                [t](const char* s, size_t n) { std::lock_guard g(t->m); t->said.append(s, n); }, [t](int) { { std::lock_guard g(t->m); t->over = true; } t->cv.notify_all(); }, error);
    if (!p) return;
    p->closeInput();
    std::unique_lock l(t->m);
    t->cv.wait_for(l, std::chrono::seconds(3), [&] { return t->over; });
    size_t a = t->said.rfind("\nNIB-PATH:");
    if (a == std::string::npos) return;
    a += 10;
    std::string path = t->said.substr(a, t->said.find('\n', a) - a);
    if (path.find('/') != std::string::npos) setenv("PATH", path.c_str(), 1);
}
#endif
// Helpers of versions nobody used for two months
void tidy(const std::string& self) {
    if (!sys::isAbsolute(self)) return;
    const std::string dir = dirName(self);
    auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    std::error_code e;
    std::filesystem::last_write_time(sys::native(self), std::filesystem::file_time_type::clock::now(), e);
    for (auto& x : sys::entries(dir)) {
        const std::string p = dir + "/" + x.name;
        if (x.kind != sys::Entry::File || !startsWith(x.name, "nib-") || p == self) continue;
        if (auto f = sys::fileInfo(p); f && now - f->modified > 60LL * 86400 * 1000000000) sys::removeFile(p);
    }
}
int serve(const std::string& self) {
#ifndef _WIN32
    signal(SIGPIPE, SIG_IGN);
    signal(SIGHUP, SIG_IGN);  // the end of the input says the same, and leaves time to end the programs
    takePath();
    const char* user = getenv("USER");
    std::string name = user ? user : "";
#else
    std::string name = win::variable(L"USERNAME");
#endif
    tidy(self);
    postMain = [](std::function<void()> f) { f(); };
    if (std::string hello = kWireHello; !put(hello.data(), hello.size())) return 1;
    send(Json::object({{"ev", "hello"}, {"system", sys::kSystem}, {"home", sys::home()}, {"user", name}, {"shell", shellName()}, {"loose", sys::kWindows || sys::kMac}}));
    std::thread(fileWorker).detach();
    std::thread(watch).detach();
    std::thread([] { while (true) { std::this_thread::sleep_for(std::chrono::seconds(2)); send(Json::object({{"ev", "alive"}})); } }).detach();
    FrameReader reader;
    std::vector<char> buf(1 << 16);
    std::vector<Frame> got;
    for (long n; (n = take(buf.data(), buf.size())) > 0;) {
        if (!reader.feed(buf.data(), (size_t)n, got)) break;
        for (auto& f : got) handle(std::move(f));
        got.clear();
    }
    // The connection is gone, and so are the programs that were started for it
    std::map<int, std::shared_ptr<Process>> p;
    std::map<int, std::shared_ptr<Session>> s;
    { std::lock_guard g(programLock); p.swap(programs); s.swap(shells); }
    for (auto& [id, x] : s) { { std::lock_guard g(x->m); x->over = true; } x->cv.notify_all(); x->shell.reset(); }
    p.clear();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    std::_Exit(0);
}
int run(const std::vector<std::string>& args) {
    if (args.size() == 2 && args[1] == "serve") return serve(sys::typed(args[0]));
    fputs("This program belongs to the editor Nib, which starts it over ssh. It can be deleted when no Nib uses this computer.\n", stderr);
    return 2;
}
}
#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    std::vector<std::string> args;
    for (int i = 0; i < argc; i++) args.push_back(win::utf8(argv[i]));
    return run(args);
}
#else
int main(int argc, char** argv) { return run({argv, argv + argc}); }
#endif
