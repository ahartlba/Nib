#include "programs.h"
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <thread>
#include "text.h"

extern char** environ;
std::function<void(std::function<void()>)> postMain = [](std::function<void()> f) { f(); };

static std::string searchPath() {
    const char* p = getenv("PATH");
    const char* h = getenv("HOME");
    std::string home = h ? h : "", r = p ? p : "/usr/bin:/bin";
#ifdef __APPLE__
    for (std::string d : {std::string("/opt/homebrew/bin"), std::string("/usr/local/bin"), std::string("/Library/TeX/texbin"), home + "/.local/bin", home + "/.cargo/bin", std::string("/opt/homebrew/opt/llvm/bin"), std::string("/usr/local/opt/llvm/bin"),
                          std::string("/Library/Developer/CommandLineTools/usr/bin"), std::string("/Applications/Xcode.app/Contents/Developer/Toolchains/XcodeDefault.xctoolchain/usr/bin"),
                          home + "/.docker/bin", std::string("/Applications/Docker.app/Contents/Resources/bin"), home + "/.orbstack/bin", home + "/.rd/bin", std::string("/opt/podman/bin")})
#else
    for (std::string d : {home + "/.local/bin", home + "/.cargo/bin", home + "/.npm-global/bin", std::string("/usr/local/bin"), std::string("/usr/bin"), std::string("/bin"), std::string("/snap/bin"), home + "/.docker/bin", home + "/.rd/bin"})
#endif
        if ((":" + r + ":").find(":" + d + ":") == std::string::npos) r += ":" + d;
    return r;
}
std::string findProgram(const std::string& name) {
    if (name.empty()) return "";
    auto ok = [](const std::string& p) { struct stat st; return !stat(p.c_str(), &st) && S_ISREG(st.st_mode) && !access(p.c_str(), X_OK); };
    if (name.find('/') != std::string::npos) {
        std::string p = name;
        if (p[0] == '~' && getenv("HOME")) p = getenv("HOME") + p.substr(1);
        return ok(p) ? p : "";
    }
    for (auto& d : split(searchPath(), ':')) if (!d.empty() && d[0] == '/' && ok(d + "/" + name)) return d + "/" + name;
    return "";
}
std::vector<std::string> toolEnvironment() {
    std::vector<std::string> env;
    auto ours = [](const char* e) {  // what an AppImage tells the program inside of it
#ifndef __APPLE__
        for (auto* n : {"APPDIR=", "APPIMAGE=", "ARGV0=", "OWD="}) if (!strncmp(e, n, strlen(n))) return true;
#endif
        return !strncmp(e, "PATH=", 5);
    };
    for (char** e = environ; *e; e++) if (!ours(*e)) env.push_back(*e);
    env.push_back("PATH=" + searchPath());
    return env;
}

namespace {
struct State {
    pid_t pid = -1;
    int in = -1, out = -1;
    std::mutex m;
    std::condition_variable cv;
    std::deque<std::string> queue;
    bool closing = false, dead = false;
};
struct Running : Process {
    std::shared_ptr<State> s_;
    ~Running() override { if (s_) { closeInput(); kill(); } }
    void write(std::string data) override;
    void closeInput() override;
    void kill() override;
};
}
static bool isAssignment(const std::string& s) {
    size_t eq = s.find('=');
    if (eq == std::string::npos || !eq || isdigit((unsigned char)s[0])) return false;
    return std::all_of(s.begin(), s.begin() + eq, [](unsigned char c) { return isalnum(c) || c == '_'; });
}
static bool spawn(const std::vector<std::string>& argvIn, const std::string& cwd, pid_t& pid, int& in, int& out, std::string& error, bool withErrors = false) {
    size_t vars = 0;
    while (vars < argvIn.size() && isAssignment(argvIn[vars])) vars++;
    std::vector<std::string> argv(argvIn.begin() + vars, argvIn.end());
    std::string prog = findProgram(argv.empty() ? "" : argv[0]);
    if (prog.empty()) { error = (argv.empty() ? "program" : argv[0]) + " is not installed"; return false; }
    int a[2], b[2];
    if (pipe(a)) { error = strerror(errno); return false; }
    if (pipe(b)) { error = strerror(errno); close(a[0]); close(a[1]); return false; }
    for (int fd : {a[0], a[1], b[0], b[1]}) fcntl(fd, F_SETFD, FD_CLOEXEC);
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, a[0], 0);
    posix_spawn_file_actions_adddup2(&fa, b[1], 1);
    if (withErrors) posix_spawn_file_actions_adddup2(&fa, b[1], 2);
    else posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    if (!cwd.empty()) posix_spawn_file_actions_addchdir_np(&fa, cwd.c_str());
    posix_spawnattr_t at;
    posix_spawnattr_init(&at);
    sigset_t def, none;
    sigemptyset(&none); sigemptyset(&def);
    sigaddset(&def, SIGPIPE);
    posix_spawnattr_setsigdefault(&at, &def);
    posix_spawnattr_setsigmask(&at, &none);
    posix_spawnattr_setpgroup(&at, 0);
#ifdef __APPLE__
    const short alone = POSIX_SPAWN_CLOEXEC_DEFAULT;
#else
    const short alone = 0;
#ifdef __GLIBC__
    posix_spawn_file_actions_addclosefrom_np(&fa, 3);
#endif  // elsewhere every file is opened so that it closes by itself
#endif
    posix_spawnattr_setflags(&at, alone | POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK);
    std::vector<char*> av, ev;
    for (auto& s : argv) av.push_back((char*)s.c_str());
    av.push_back(nullptr);
    auto env = toolEnvironment();
    for (size_t i = 0; i < vars; i++) {
        std::string name = argvIn[i].substr(0, argvIn[i].find('=') + 1);
        env.erase(std::remove_if(env.begin(), env.end(), [&](auto& e) { return startsWith(e, name); }), env.end());
        env.push_back(argvIn[i]);
    }
    for (auto& s : env) ev.push_back((char*)s.c_str());
    ev.push_back(nullptr);
    int rc = posix_spawn(&pid, prog.c_str(), &fa, &at, av.data(), ev.data());
    posix_spawn_file_actions_destroy(&fa);
    posix_spawnattr_destroy(&at);
    close(a[0]); close(b[1]);
    if (rc) { close(a[1]); close(b[0]); error = strerror(rc); return false; }
    in = a[1]; out = b[0];
    return true;
}
static bool writeAll(int fd, const std::string& d) {
    for (size_t n = 0; n < d.size();) {
        ssize_t k = ::write(fd, d.data() + n, d.size() - n);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) return false;
        n += k;
    }
    return true;
}
std::shared_ptr<Process> Process::startHere(const std::vector<std::string>& argv, const std::string& cwd, Output out, std::function<void(int)> exited, std::string& error, bool withErrors) {
    auto s = std::make_shared<State>();
    if (!spawn(argv, cwd, s->pid, s->in, s->out, error, withErrors)) return nullptr;
    std::thread([s, out, exited] {
        char buf[65536];
        while (true) {
            ssize_t k = read(s->out, buf, sizeof buf);
            if (k < 0 && errno == EINTR) continue;
            if (k <= 0) break;
            out(buf, k);
        }
        close(s->out);
        int st = 0;
        while (waitpid(s->pid, &st, 0) < 0 && errno == EINTR) {}
        { std::lock_guard l(s->m); s->dead = true; }
        s->cv.notify_all();
        if (exited) exited(st);
    }).detach();
    std::thread([s] {
        while (true) {
            std::string d;
            {
                std::unique_lock l(s->m);
                s->cv.wait(l, [&] { return !s->queue.empty() || s->closing || s->dead; });
                if (s->dead || s->queue.empty()) break;
                d = std::move(s->queue.front());
                s->queue.pop_front();
            }
            if (!writeAll(s->in, d)) break;
        }
        close(s->in);
    }).detach();
    auto p = std::make_shared<Running>();
    p->s_ = s;
    return p;
}
void Running::write(std::string d) {
    { std::lock_guard l(s_->m); s_->queue.push_back(std::move(d)); }
    s_->cv.notify_all();
}
void Running::closeInput() {
    { std::lock_guard l(s_->m); s_->closing = true; }
    s_->cv.notify_all();
}
void Running::kill() {
    std::lock_guard l(s_->m);
    if (!s_->dead) ::killpg(s_->pid, SIGTERM);
}

void runHere(std::vector<std::string> argv, std::string cwd, std::string input, std::function<void(int, std::string)> done, int timeoutMs, bool withErrors) {
    std::thread([=] {
        pid_t pid; int in, out; std::string err, result;
        if (!spawn(argv, cwd, pid, in, out, err, withErrors)) { postMain([=] { done(-1, err); }); return; }
        fcntl(in, F_SETFL, O_NONBLOCK);
        size_t sent = 0;
        if (input.empty()) { close(in); in = -1; }
        auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        char buf[65536];
        bool timedOut = false;
        while (true) {
            int left = (int)std::chrono::duration_cast<std::chrono::milliseconds>(end - std::chrono::steady_clock::now()).count();
            if (left <= 0) { timedOut = true; killpg(pid, SIGKILL); break; }
            pollfd p[2] = {{out, POLLIN, 0}, {in, POLLOUT, 0}};
            if (poll(p, in < 0 ? 1 : 2, left) < 0) { if (errno == EINTR) continue; break; }
            if (in >= 0 && p[1].revents) {
                ssize_t k = ::write(in, input.data() + sent, input.size() - sent);
                if (k > 0) sent += k;
                if ((k < 0 && errno != EAGAIN && errno != EINTR) || sent == input.size()) { close(in); in = -1; }
            }
            if (p[0].revents) {
                ssize_t k = read(out, buf, sizeof buf);
                if (k < 0 && errno == EINTR) continue;
                if (k <= 0) break;
                if (result.size() < 64 << 20) result.append(buf, k);
            }
        }
        if (in >= 0) close(in);
        close(out);
        int st = 0;
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
        int code = timedOut ? -2 : WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
        postMain([=] { done(code, result); });
    }).detach();
}
