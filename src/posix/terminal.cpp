// The shell behind the terminal, on a pseudo terminal.
#include "terminal.h"
#include <fcntl.h>
#include <pwd.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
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
#include "programs.h"
#include "system.h"
#include "text.h"

struct Terminal::Shared {
    int fd = -1;
    pid_t pid = -1;
    std::mutex m;
    std::condition_variable cv;
    std::string pending, input;
    bool scheduled = false, closed = false;
    Terminal* owner = nullptr;  // main thread only
};

std::shared_ptr<Terminal> Terminal::start(const std::string& shellIn, const std::string& cwd, int cols, int rows, std::string& error, const std::vector<std::string>& variables, const std::string& commands) {
    std::string shell = shellIn;
    if (shell.empty()) { auto* pw = getpwuid(getuid()); shell = pw && pw->pw_shell && *pw->pw_shell ? pw->pw_shell : sys::kMac ? "/bin/zsh" : "/bin/bash"; }
    shell = findProgram(shell);
    if (shell.empty()) { error = "Shell not found: " + shellIn; return nullptr; }
    winsize ws{(unsigned short)rows, (unsigned short)cols, 0, 0};
    std::string base = shell.substr(shell.rfind('/') + 1), arg0 = "-" + base;
    std::vector<std::string> env;
    for (auto& e : toolEnvironment()) if (!startsWith(e, "TERM=") && !startsWith(e, "TERM_PROGRAM") && !startsWith(e, "COLORTERM=")) env.push_back(e);
    env.push_back("TERM=xterm-256color"); env.push_back("COLORTERM=truecolor"); env.push_back("TERM_PROGRAM=Nib");
    for (auto& v : variables) {
        std::erase_if(env, [&](auto& e) { return startsWith(e, v.substr(0, v.find('=') + 1)); });
        env.push_back(v);
    }
    if (!commands.empty()) for (auto& e : env) if (startsWith(e, "PATH=")) e = "PATH=" + commands + ":" + e.substr(5);
    if (!getenv("LANG")) env.push_back("LANG=en_US.UTF-8");
    std::vector<char*> ev;
    for (auto& e : env) ev.push_back(e.data());
    ev.push_back(nullptr);
    char* av[] = {arg0.data(), nullptr};
    int fd, maxFd = getdtablesize();
    pid_t pid = forkpty(&fd, nullptr, nullptr, &ws);
    if (pid < 0) { error = strerror(errno); return nullptr; }
    if (!pid) {
        if (!cwd.empty()) (void)!chdir(cwd.c_str());
        for (int i = 3; i < std::min(maxFd, 1024); i++) close(i);
        for (int s = 1; s < 32; s++) signal(s, SIG_DFL);
        execve(shell.c_str(), av, ev.data());
        _exit(127);
    }
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    auto t = std::make_shared<Terminal>();
    t->name = base;
    t->screen.resize(cols, rows);
    auto io = t->io_ = std::make_shared<Shared>();
    io->fd = fd;
    io->pid = pid;
    io->owner = t.get();
    std::thread([io, pid] {
        char buf[65536];
        while (true) {
            ssize_t k = read(io->fd, buf, sizeof buf);
            if (k < 0 && errno == EINTR) continue;
            if (k <= 0) break;
            std::unique_lock l(io->m);
            io->cv.wait(l, [&] { return io->pending.size() < 4 << 20 || io->closed; });  // slow down floods
            if (io->closed) break;
            io->pending.append(buf, k);
            if (!io->scheduled) {
                io->scheduled = true;
                postMain([io] {
                    std::string d;
                    { std::lock_guard g(io->m); d.swap(io->pending); io->scheduled = false; }
                    io->cv.notify_all();
                    if (!io->owner) return;
                    io->owner->screen.feed(d.data(), d.size());
                    std::string r;
                    r.swap(io->owner->screen.reply);
                    if (!r.empty()) io->owner->write(r);
                    if (io->owner->onUpdate) io->owner->onUpdate();
                });
            }
        }
        int st;
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
        { std::lock_guard g(io->m); io->closed = true; }
        io->cv.notify_all();
        close(io->fd);
        postMain([io] { if (io->owner) { io->owner->exited = true; if (io->owner->onExit) io->owner->onExit(); } });
    }).detach();
    std::thread([io] {  // writer, so a busy program never blocks the UI
        while (true) {
            std::string d;
            {
                std::unique_lock l(io->m);
                io->cv.wait(l, [&] { return !io->input.empty() || io->closed; });
                if (io->closed) break;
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
Terminal::~Terminal() {
    if (!io_) return;
    io_->owner = nullptr;
    if (!exited) killpg(io_->pid, SIGHUP);
    { std::lock_guard g(io_->m); io_->closed = true; }
    io_->cv.notify_all();
}
void Terminal::write(const std::string& s) {
    { std::lock_guard g(io_->m); io_->input += s; }
    io_->cv.notify_all();
}
bool Terminal::busy() const {
    std::lock_guard g(io_->m);
    pid_t front = io_->closed ? -1 : tcgetpgrp(io_->fd);
    return front > 0 && front != io_->pid;
}
void Terminal::resize(int c, int r) {
    if (c == screen.cols && r == screen.rows) return;
    screen.resize(c, r);
    winsize ws{(unsigned short)screen.rows, (unsigned short)screen.cols, 0, 0};
    std::lock_guard g(io_->m);
    if (!io_->closed) ioctl(io_->fd, TIOCSWINSZ, &ws);
}
