// The shell behind the terminal, on a pseudo terminal.
#include "programs.h"
#include <fcntl.h>
#include <pwd.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__APPLE__) && !__has_include(<util.h>)  // Zig brings no header for it
extern "C" pid_t forkpty(int*, char*, struct termios*, struct winsize*);
#elif defined(__APPLE__)
#include <util.h>
#else
#include <pty.h>
#endif
#include <algorithm>
#include <cerrno>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include "system.h"
#include "text.h"

namespace {
struct State {
    int fd = -1;
    pid_t pid = -1;
    std::mutex m;
    std::condition_variable cv;
    std::string input;
    bool closed = false, ended = false;  // ended: nobody wants it any more
};
struct Running : Shell {
    std::shared_ptr<State> io_;
    ~Running() override {
        std::lock_guard g(io_->m);
        if (!io_->closed) killpg(io_->pid, SIGHUP);
        io_->ended = true;
        io_->cv.notify_all();
    }
    void write(const std::string& s) override {
        { std::lock_guard g(io_->m); io_->input += s; }
        io_->cv.notify_all();
    }
    bool busy() const override {
        std::lock_guard g(io_->m);
        pid_t front = io_->closed ? -1 : tcgetpgrp(io_->fd);
        return front > 0 && front != io_->pid;
    }
    void resize(int c, int r) override {
        winsize ws{(unsigned short)r, (unsigned short)c, 0, 0};
        std::lock_guard g(io_->m);
        if (!io_->closed) ioctl(io_->fd, TIOCSWINSZ, &ws);
    }
};
}
static std::string usualShell() {
    if (auto* pw = getpwuid(getuid()); pw && pw->pw_shell && *pw->pw_shell) return pw->pw_shell;
    if (const char* s = getenv("SHELL"); s && *s == '/') return s;  // users that are not in the system's own list
    return sys::kMac ? "/bin/zsh" : "/bin/bash";
}
std::string shellName() { std::string s = usualShell(); return s.substr(s.rfind('/') + 1); }
std::shared_ptr<Shell> Shell::startHere(const Options& o, Output out, std::function<void()> ended, std::string& error) {
    std::string shell = findProgram(o.program.empty() ? usualShell() : o.program);
    if (shell.empty() && o.program.empty()) shell = findProgram("sh");
    if (shell.empty()) { error = "Shell not found: " + o.program; return nullptr; }
    winsize ws{(unsigned short)o.rows, (unsigned short)o.cols, 0, 0};
    std::string base = shell.substr(shell.rfind('/') + 1), arg0 = "-" + base;
    std::vector<std::string> env;
    for (auto& e : toolEnvironment()) if (!startsWith(e, "TERM=") && !startsWith(e, "TERM_PROGRAM") && !startsWith(e, "COLORTERM=")) env.push_back(e);
    env.push_back("TERM=xterm-256color"); env.push_back("COLORTERM=truecolor"); env.push_back("TERM_PROGRAM=Nib");
    for (auto& v : o.variables) {
        std::erase_if(env, [&](auto& e) { return startsWith(e, v.substr(0, v.find('=') + 1)); });
        env.push_back(v);
    }
    if (!o.commands.empty()) for (auto& e : env) if (startsWith(e, "PATH=")) e = "PATH=" + o.commands + ":" + e.substr(5);
    if (!getenv("LANG")) env.push_back("LANG=en_US.UTF-8");
    std::vector<char*> ev;
    for (auto& e : env) ev.push_back(e.data());
    ev.push_back(nullptr);
    char* av[] = {arg0.data(), nullptr};
    int fd, maxFd = getdtablesize();
    pid_t pid = forkpty(&fd, nullptr, nullptr, &ws);
    if (pid < 0) { error = strerror(errno); return nullptr; }
    if (!pid) {
        if (!o.cwd.empty()) (void)!chdir(o.cwd.c_str());
        for (int i = 3; i < std::min(maxFd, 1024); i++) close(i);
        for (int s = 1; s < 32; s++) signal(s, SIG_DFL);
        execve(shell.c_str(), av, ev.data());
        _exit(127);
    }
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    auto t = std::make_shared<Running>();
    t->name = base;
    auto io = t->io_ = std::make_shared<State>();
    io->fd = fd;
    io->pid = pid;
    std::thread([io, pid, out, ended] {
        char buf[65536];
        while (true) {
            ssize_t k = read(io->fd, buf, sizeof buf);
            if (k < 0 && errno == EINTR) continue;
            if (k <= 0) break;
            out(buf, k);
            std::lock_guard g(io->m);
            if (io->ended) break;
        }
        int st;
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
        { std::lock_guard g(io->m); io->closed = true; close(io->fd); }
        io->cv.notify_all();
        ended();
    }).detach();
    std::thread([io] {  // writer, so a busy program never blocks the caller
        while (true) {
            std::string d;
            {
                std::unique_lock l(io->m);
                io->cv.wait(l, [&] { return !io->input.empty() || io->closed || io->ended; });
                if (io->closed || io->ended) break;
                d.swap(io->input);
            }
            for (size_t n = 0; n < d.size();) {
                ssize_t k = ::write(io->fd, d.data() + n, d.size() - n);
                if (k < 0 && errno == EINTR) continue;
                if (k <= 0) break;
                n += k;
            }
        }
    }).detach();
    return t;
}
