// The shell behind the terminal, on a Windows pseudo console.
#include "terminal.h"
#include "win.h"
#include <tlhelp32.h>
#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <thread>
#include "programs.h"
#include "system.h"
#include "text.h"

using namespace win;

struct Terminal::Shared {
    HPCON console = nullptr;
    Handle process, in, out;
    std::mutex m, consoleLock;
    std::condition_variable cv;
    std::string pending, input;
    bool scheduled = false, closed = false;
    Terminal* owner = nullptr;  // main thread only

    void closeConsole() {  // ends the programs in it; waits until the reader has taken the last output
        HPCON c;
        { std::lock_guard g(consoleLock); c = console; console = nullptr; }
        if (c) ClosePseudoConsole(c);
    }
};

std::shared_ptr<Terminal> Terminal::start(const std::string& shellIn, const std::string& cwd, int cols, int rows, std::string& error, const std::vector<std::string>& variables, const std::string& commands) {
    std::string shell;
    if (!shellIn.empty()) shell = findProgram(shellIn);
    else for (auto* s : {"pwsh", "powershell", "cmd"}) if (shell = findProgram(s); !shell.empty()) break;
    if (shell.empty()) { error = "Shell not found: " + shellIn; return nullptr; }
    std::string base = shell.substr(shell.rfind('/') + 1);
    if (endsWith(lower(base), ".exe")) base.resize(base.size() - 4);
    std::vector<std::string> argv = {shell};
    if (lower(base) == "pwsh" || lower(base) == "powershell") argv.push_back("-NoLogo");
    if (lower(base) == "bash") { argv.push_back("--login"); argv.push_back("-i"); }  // Git Bash
    Launch l;
    std::vector<std::string> extra = {"TERM=xterm-256color", "COLORTERM=truecolor", "TERM_PROGRAM=Nib"};
    extra.insert(extra.end(), variables.begin(), variables.end());
    if (!commands.empty()) for (auto& e : toolEnvironment()) if (lower(e.substr(0, 5)) == "path=") extra.push_back("Path=" + utf8(win::path(commands)) + ";" + e.substr(5));
    if (!l.prepare(argv, error, extra)) return nullptr;

    auto io = std::make_shared<Shared>();
    Handle theirIn, theirOut;
    if (!CreatePipe(&theirIn.h, &io->in.h, nullptr, 0) || !CreatePipe(&io->out.h, &theirOut.h, nullptr, 0)) { error = errorText(GetLastError()); return nullptr; }
    if (HRESULT r = CreatePseudoConsole({(SHORT)cols, (SHORT)rows}, theirIn.h, theirOut.h, 0, &io->console); FAILED(r)) { error = errorText((DWORD)r); return nullptr; }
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
    std::wstring dir = path(cwd);
    BOOL ok = CreateProcessW(l.program.c_str(), l.line.data(), nullptr, nullptr, FALSE, CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT, l.environment.data(), cwd.empty() ? nullptr : dir.c_str(), &s.StartupInfo, &p);
    DWORD e = GetLastError();
    DeleteProcThreadAttributeList(attributes);
    theirIn.close();
    theirOut.close();
    if (!ok) { std::thread([io] { io->closeConsole(); }).detach(); error = errorText(e); return nullptr; }
    CloseHandle(p.hThread);
    io->process = Handle(p.hProcess);

    auto t = std::make_shared<Terminal>();
    t->name = base;
    t->screen.resize(cols, rows);
    t->io_ = io;
    io->owner = t.get();
    std::thread([io] {
        std::vector<char> buf(65536);
        DWORD k = 0;
        while (ReadFile(io->out.h, buf.data(), (DWORD)buf.size(), &k, nullptr)) {
            std::unique_lock l(io->m);
            io->cv.wait(l, [&] { return io->pending.size() < 4 << 20 || io->closed; });  // slow down floods
            if (io->closed) continue;  // the console cannot close before its output was read
            io->pending.append(buf.data(), k);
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
        { std::lock_guard g(io->m); io->closed = true; }
        io->cv.notify_all();
        postMain([io] { if (io->owner) { io->owner->exited = true; if (io->owner->onExit) io->owner->onExit(); } });
    }).detach();
    std::thread([io] {  // the console stays open when the shell ends, so it is closed here
        WaitForSingleObject(io->process.h, INFINITE);
        io->closeConsole();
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
                DWORD k = 0;
                if (!WriteFile(io->in.h, d.data() + n, (DWORD)(d.size() - n), &k, nullptr)) break;
                n += k;
            }
        }
    }).detach();
    return t;
}
Terminal::~Terminal() {
    if (!io_) return;
    io_->owner = nullptr;
    { std::lock_guard g(io_->m); io_->closed = true; }
    io_->cv.notify_all();
    std::thread([io = io_] { io->closeConsole(); }).detach();
}
void Terminal::write(const std::string& s) {
    { std::lock_guard g(io_->m); io_->input += s; }
    io_->cv.notify_all();
}
bool Terminal::busy() const {
    DWORD shell = GetProcessId(io_->process.h);
    Handle all(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    PROCESSENTRY32W p{};
    p.dwSize = sizeof p;
    if (all) for (BOOL ok = Process32FirstW(all.h, &p); ok; ok = Process32NextW(all.h, &p)) if (p.th32ParentProcessID == shell && lower(utf8(p.szExeFile)) != "conhost.exe") return true;
    return false;
}
void Terminal::resize(int c, int r) {
    if (c == screen.cols && r == screen.rows) return;
    screen.resize(c, r);
    std::lock_guard g(io_->consoleLock);
    if (io_->console) ResizePseudoConsole(io_->console, {(SHORT)screen.cols, (SHORT)screen.rows});
}
