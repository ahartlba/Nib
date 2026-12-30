// The nib command: opens files and folders in a window that is there, or starts Nib.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>
#ifdef _WIN32
#include "../win/win.h"
#elif !defined(__APPLE__)
#include "../linux/desktop.h"
#include "../linux/paths.h"
#else
#include <mach-o/dyld.h>
#include <spawn.h>
#include <sys/wait.h>
extern char** environ;
#endif
#include "inbox.h"
#include "json.h"
#include "nib_version.h"
#include "project.h"
#include "remote.h"
#include "system.h"
#include "text.h"

static const char* kHelp =
    "Usage: nib [options] [file[:line[:column]] | folder]...\n"
    "       nib [options] ssh [user@]host[:port][:folder | :file]...\n"
    "\n"
    "Opens files and folders in Nib. In Nib's own terminal they open in the same window,\n"
    "elsewhere in the window that was used last. A file that does not exist is a new one.\n"
    "With ssh they are on another computer. A folder that does not start with / is in your home folder there.\n"
    "\n"
    "  -n, --new      open a new window\n"
    "  -w, --wait     return when the files are closed, for example as Git's editor\n"
    "  -v, --version  show the version\n"
    "  -h, --help     show this\n";

#ifdef _WIN32
static std::string variable(const char* name) { return win::variable(win::wide(name).c_str()); }
static std::string self() {
    wchar_t me[32768];
    GetModuleFileNameW(nullptr, me, 32768);
    return win::fromPath(me);
}
static std::string stateFolder() { return sys::typed(variable("LOCALAPPDATA")) + "/Nib"; }
static void allowFront(const std::string& window) { AllowSetForegroundWindow((DWORD)atoi(nameOf(window).c_str())); }
static bool start(const std::vector<std::string>& args, std::string& error) {
    std::vector<std::string> argv = {dirName(dirName(self())) + "/Nib.exe"};
    argv.insert(argv.end(), args.begin(), args.end());
    win::Launch l;
    if (!l.prepare(argv, error, {"NIB_WINDOW="})) return false;
    STARTUPINFOW s{};
    s.cb = sizeof s;
    PROCESS_INFORMATION p{};
    if (!CreateProcessW(l.program.c_str(), l.line.data(), nullptr, nullptr, FALSE, CREATE_UNICODE_ENVIRONMENT | DETACHED_PROCESS, l.environment.data(), nullptr, &s, &p)) { error = win::errorText(GetLastError()); return false; }
    AllowSetForegroundWindow(p.dwProcessId);
    CloseHandle(p.hThread);
    CloseHandle(p.hProcess);
    return true;
}
#elif !defined(__APPLE__)
using paths::variable;
static std::string stateFolder() { return paths::state(); }
static void allowFront(const std::string&) {}
static bool start(const std::vector<std::string>& args, std::string& error) {
    unsetenv("NIB_WINDOW");
    const std::string image = paths::image();
    std::vector<std::string> argv = {image.empty() ? dirName(dirName(paths::self())) + "/Nib" : image};
    argv.insert(argv.end(), args.begin(), args.end());
    if (desktop::start(argv)) return true;
    error = "cannot start " + argv[0];
    return false;
}
#else
static std::string variable(const char* name) { const char* v = getenv(name); return v ? v : ""; }
static std::string self() {
    char me[4096];
    uint32_t n = sizeof me;
    return _NSGetExecutablePath(me, &n) ? "" : sys::realPath(me);
}
static std::string stateFolder() { return sys::home() + "/Library/Application Support/Nib"; }
static bool open(std::vector<std::string> args) {
    args.insert(args.begin(), {"/usr/bin/open", "-a", dirName(dirName(dirName(self())))});  // Nib.app/Contents/Helpers/nib
    std::vector<char*> argv;
    for (auto& a : args) argv.push_back(a.data());
    argv.push_back(nullptr);
    pid_t pid;
    int status = 1;
    return !posix_spawn(&pid, argv[0], nullptr, nullptr, argv.data(), environ) && waitpid(pid, &status, 0) == pid && !status;
}
static void allowFront(const std::string&) { open({}); }  // macOS lets the program in front decide who is next
static bool start(const std::vector<std::string>& args, std::string& error) {
    unsetenv("NIB_WINDOW");
    std::vector<std::string> all = {"-n", "--args"};
    all.insert(all.end(), args.begin(), args.end());
    if (open(all)) return true;
    error = "cannot start Nib";
    return false;
}
#endif

static int fail(const std::string& why, int code = 1) { fprintf(stderr, "nib: %s\n", why.c_str()); return code; }
static void pause(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

// ssh starts this command to ask for a password, or whether a host is the right one. The window that connects shows the
// question, see remote.cpp. The answer goes to ssh and is written down nowhere.
static int askFor(const std::string& folder, const std::string& text) {
    const std::string file = folder + "/" + std::to_string(sys::processId());
    std::string answer, error;
    const bool confirm = variable("SSH_ASKPASS_PROMPT") == "confirm" || text.find("(yes/no") != text.npos;
    auto ready = [&] { sys::saveFile(file + ".new", Json::object({{"text", text}, {"confirm", confirm}}).dump(), error); sys::replaceFile(file + ".new", file + ".ask"); };
    if (!sys::hearSecret(file, ready, [&] { return isDir(folder); }, answer) || answer.empty() || answer[0] != '+') return 1;
    fwrite(answer.data() + 1, 1, answer.size() - 1, stdout);
    putchar('\n');
    return 0;
}

static int run(const std::vector<std::string>& args) {
    if (std::string ask = variable("NIB_ASK"); !ask.empty()) return askFor(ask, args.empty() ? "" : args[0]);
    Request q;
    bool fresh = false, options = true, elsewhere = false, ssh = false;
    std::string state = stateFolder(), error;
    for (size_t i = 0; i < args.size(); i++) {
        auto& a = args[i];
        if (a.empty()) continue;
        if (options && !ssh && a == "ssh" && q.paths.empty() && (i + 1 < args.size() || !sys::fileInfo("ssh"))) ssh = true;
        else if (ssh && (!options || a[0] != '-')) {
            q.paths.push_back(remote::typedAddress(a));
            if (q.paths.back().empty()) return fail(a + " is not the address of a folder, such as me@host:/folder", 2);
        }
        else if (!options || a[0] != '-') {
            std::string p = absolutePath(sys::typed(a));
            if (!isDir(dirName(p))) return fail("there is no folder " + dirName(p));
            q.paths.push_back(p);
        }
        else if (a == "--") options = false;
        else if (a == "-n" || a == "--new" || a == "--new-window") fresh = true;
        else if (a == "-w" || a == "--wait") q.wait = true;
        else if (a == "-g" || a == "--goto" || a == "-r" || a == "--reuse-window") {}  // VS Code's, and what Nib does anyway
        else if (a == "--state" && i + 1 < args.size()) { state = absolutePath(sys::typed(args[++i])); elsewhere = true; }  // for tests
        else if (a == "-v" || a == "--version") { puts("Nib " NIB_VERSION); return 0; }
        else if (a == "-h" || a == "--help") { fputs(kHelp, stdout); return 0; }
        else return fail("unknown option " + a + ". nib --help lists them.", 2);
    }
    if (ssh && q.paths.empty()) return fail("nib ssh needs a host, such as nib ssh me@host:/folder. For a file with this name: nib ./ssh", 2);
    if (ssh && q.wait) return fail("--wait works with files on this computer only", 2);
    if (q.wait && q.paths.empty()) return fail("--wait needs a file", 2);
    if (q.wait) for (auto& p : q.paths) if (isDir(p)) return fail("--wait works with files, and " + p + " is a folder", 2);

    std::string window = fresh ? "" : variable("NIB_WINDOW");
    if (!window.empty() && !Inbox::alive(window)) window.clear();  // for example in tmux, which outlives the window
    if (!window.empty() && q.paths.empty()) { fputs(kHelp, stdout); return 0; }
    q.front = window.empty();
    auto before = Inbox::all(state);
    if (window.empty() && !fresh && !before.empty()) window = before[0];
    if (window.empty()) {
        std::vector<std::string> with;
        if (fresh) with.push_back("--new");
        if (elsewhere) with.insert(with.end(), {"--state", state});
        if (!q.wait) with.insert(with.end(), q.paths.begin(), q.paths.end());
        if (!start(with, error)) return fail(error);
        if (!q.wait) return 0;
        for (int i = 0; i < 200 && window.empty(); i++) {
            pause(100);
            for (auto& w : Inbox::all(state)) if (std::find(before.begin(), before.end(), w) == before.end()) window = w;
        }
        if (window.empty()) return fail("Nib did not start");
    }
    else if (q.front) allowFront(window);

    std::string file = Inbox::post(window, q, error);
    if (file.empty()) return fail(error);
    for (int i = 0; fileExists(file + ".json"); i++) {
        if (i < 500 && Inbox::alive(window)) { pause(20); continue; }
        sys::removeFile(file + ".json");
        return fail("Nib does not answer. Maybe its window asks something.");
    }
    while (q.wait && fileExists(file + ".open")) {
        if (!Inbox::alive(window)) return fail("Nib ended before the file was closed");
        pause(100);
    }
    return 0;
}
#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    std::vector<std::string> args;
    for (int i = 1; i < argc; i++) args.push_back(win::utf8(argv[i]));
    return run(args);
}
#else
int main(int argc, char** argv) { return run({argv + 1, argv + argc}); }
#endif
