// The shell behind the terminal, on a Windows pseudo console.
#include "programs.h"
#include "win.h"
#include <tlhelp32.h>
#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <thread>
#include "system.h"
#include "text.h"

using namespace win;

namespace {
struct State {
    HPCON console = nullptr;
    Handle process, in, out;
    std::mutex m, consoleLock;
    std::condition_variable cv;
    std::string input;
    bool closed = false;

    void closeConsole() {  // ends the programs in it; waits until the reader has taken the last output
        HPCON c;
        { std::lock_guard g(consoleLock); c = console; console = nullptr; }
        if (c) ClosePseudoConsole(c);
    }
};
struct Running : Shell {
    std::shared_ptr<State> io_;
    ~Running() override {
        { std::lock_guard g(io_->m); io_->closed = true; }
        io_->cv.notify_all();
        std::thread([io = io_] { io->closeConsole(); }).detach();
    }
    void write(const std::string& s) override {
        { std::lock_guard g(io_->m); io_->input += s; }
        io_->cv.notify_all();
    }
    bool busy() const override {
        DWORD shell = GetProcessId(io_->process.h);
        Handle all(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
        PROCESSENTRY32W p{};
        p.dwSize = sizeof p;
        if (all) for (BOOL ok = Process32FirstW(all.h, &p); ok; ok = Process32NextW(all.h, &p)) if (p.th32ParentProcessID == shell && lower(utf8(p.szExeFile)) != "conhost.exe") return true;
        return false;
    }
    void resize(int c, int r) override {
        std::lock_guard g(io_->consoleLock);
        if (io_->console) ResizePseudoConsole(io_->console, {(SHORT)c, (SHORT)r});
    }
};
}
static std::string nameOfShell(const std::string& program) {
    std::string base = program.substr(program.rfind('/') + 1);
    return endsWith(lower(base), ".exe") ? base.substr(0, base.size() - 4) : base;
}
static std::string usualShell() {
    for (auto* s : {"pwsh", "powershell", "cmd"}) if (std::string p = findProgram(s); !p.empty()) return p;
    return "";
}
std::string shellName() { return nameOfShell(usualShell()); }
std::shared_ptr<Shell> Shell::startHere(const Options& o, Output out, std::function<void()> ended, std::string& error) {
    std::string shell = o.program.empty() ? usualShell() : findProgram(o.program);
    if (shell.empty()) { error = "Shell not found: " + o.program; return nullptr; }
    std::string base = nameOfShell(shell);
    std::vector<std::string> argv = {shell};
    if (lower(base) == "pwsh" || lower(base) == "powershell") argv.push_back("-NoLogo");
    if (lower(base) == "bash") { argv.push_back("--login"); argv.push_back("-i"); }  // Git Bash
    Launch l;
    std::vector<std::string> extra = {"TERM=xterm-256color", "COLORTERM=truecolor", "TERM_PROGRAM=Nib"};
    extra.insert(extra.end(), o.variables.begin(), o.variables.end());
    if (!o.commands.empty()) for (auto& e : toolEnvironment()) if (lower(e.substr(0, 5)) == "path=") extra.push_back("Path=" + utf8(win::path(o.commands)) + ";" + e.substr(5));
    if (!l.prepare(argv, error, extra)) return nullptr;

    auto io = std::make_shared<State>();
    Handle theirIn, theirOut;
    if (!CreatePipe(&theirIn.h, &io->in.h, nullptr, 0) || !CreatePipe(&io->out.h, &theirOut.h, nullptr, 0)) { error = errorText(GetLastError()); return nullptr; }
    if (HRESULT r = CreatePseudoConsole({(SHORT)o.cols, (SHORT)o.rows}, theirIn.h, theirOut.h, 0, &io->console); FAILED(r)) { error = errorText((DWORD)r); return nullptr; }
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<char> room(size);
    auto* attributes = (LPPROC_THREAD_ATTRIBUTE_LIST)room.data();
    InitializeProcThreadAttributeList(attributes, 1, 0, &size);
    UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE, io->console, sizeof io->console, nullptr, nullptr);
    STARTUPINFOEXW s{};
    s.StartupInfo.cb = sizeof s;
    s.StartupInfo.dwFlags = STARTF_USESTDHANDLES;  // empty ones, or a redirected Nib would pass on its own
    s.lpAttributeList = attributes;
    PROCESS_INFORMATION p{};
    std::wstring dir = path(o.cwd);
    BOOL ok = CreateProcessW(l.program.c_str(), l.line.data(), nullptr, nullptr, FALSE, CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT, l.environment.data(), o.cwd.empty() ? nullptr : dir.c_str(), &s.StartupInfo, &p);
    DWORD e = GetLastError();
    DeleteProcThreadAttributeList(attributes);
    theirIn.close();
    theirOut.close();
    if (!ok) { std::thread([io] { io->closeConsole(); }).detach(); error = errorText(e); return nullptr; }
    CloseHandle(p.hThread);
    io->process = Handle(p.hProcess);

    auto t = std::make_shared<Running>();
    t->name = base;
    t->io_ = io;
    std::thread([io, out, ended] {
        std::vector<char> buf(65536);
        DWORD k = 0;
        while (ReadFile(io->out.h, buf.data(), (DWORD)buf.size(), &k, nullptr)) if (k) out(buf.data(), k);  // the console cannot close before its output was read
        { std::lock_guard g(io->m); io->closed = true; }
        io->cv.notify_all();
        ended();
    }).detach();
    std::thread([io] {  // the console stays open when the shell ends, so it is closed here
        WaitForSingleObject(io->process.h, INFINITE);
        io->closeConsole();
    }).detach();
    std::thread([io] {  // writer, so a busy program never blocks the caller
        while (true) {
            std::string d;
            {
                std::unique_lock l(io->m);
                io->cv.wait(l, [&] { return !io->input.empty() || io->closed; });
                if (io->closed) break;
                d.swap(io->input);
            }
            for (size_t n = 0; n < d.size();) {
                DWORD k = 0;
                if (!WriteFile(io->in.h, d.data() + n, (DWORD)(d.size() - n), &k, nullptr)) break;
                n += k;
            }
        }
    }).detach();
    return t;
}
