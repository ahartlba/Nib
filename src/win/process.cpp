#include "programs.h"
#include "win.h"
#include <algorithm>
#include <condition_variable>
#include <deque>
#include <thread>
#include "project.h"
#include "system.h"
#include "text.h"

using namespace win;
std::function<void(std::function<void()>)> postMain = [](std::function<void()> f) { f(); };

static std::vector<std::string> searchPath() {
    std::vector<std::string> r;
    auto add = [&](std::string d) {
        d = fromPath(wide(trim(d)));
        if (sys::isAbsolute(d) && std::find(r.begin(), r.end(), d) == r.end()) r.push_back(d);
    };
    for (auto& d : split(variable(L"PATH"), ';')) { std::erase(d, '"'); add(d); }
    // Installers often change the path only for programs started later.
    std::string files = variable(L"ProgramFiles"), local = variable(L"LOCALAPPDATA"), home = sys::home();
    for (auto& d : {files + "/Git/cmd", files + "/LLVM/bin", files + "/Steel Bank Common Lisp", files + "/MiKTeX/miktex/bin/x64", files + "/nodejs", files + "/Docker/Docker/resources/bin", local + "/Programs/MiKTeX/miktex/bin/x64", local + "/Microsoft/WinGet/Links", variable(L"APPDATA") + "/npm", home + "/.local/bin", home + "/.cargo/bin"})
        if (isDir(sys::typed(d))) add(d);
    return r;
}
static bool isBatch(const std::string& p) { std::string l = lower(p); return endsWith(l, ".cmd") || endsWith(l, ".bat"); }
std::string findProgram(const std::string& raw) {
    if (raw.empty()) return "";
    std::string name = sys::typed(raw);
    auto at = [](const std::string& p) -> std::string {
        auto file = [](const std::string& f) { DWORD a = GetFileAttributesW(path(f).c_str()); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY); };
        std::string l = lower(p);
        if ((endsWith(l, ".exe") || endsWith(l, ".com") || isBatch(l)) && file(p)) return p;
        for (auto* e : {".exe", ".com", ".cmd", ".bat"}) if (file(p + e)) return p + e;
        return "";
    };
    if (name.find('/') != std::string::npos) return at(name[0] == '~' ? sys::home() + name.substr(1) : name);
    for (auto& d : searchPath()) if (auto p = at(d + "/" + name); !p.empty()) return p;
    return "";
}
std::vector<std::string> toolEnvironment() {
    std::vector<std::string> env;
    if (wchar_t* all = GetEnvironmentStringsW()) {
        for (wchar_t* e = all; *e; e += wcslen(e) + 1) if (std::string s = utf8(e); lower(s.substr(0, 5)) != "path=") env.push_back(s);
        FreeEnvironmentStringsW(all);
    }
    std::string p;
    for (auto d : searchPath()) { std::replace(d.begin(), d.end(), '/', '\\'); p += (p.empty() ? "" : ";") + d; }
    env.push_back("PATH=" + p);
    return env;
}

static bool isAssignment(const std::string& s) {
    size_t eq = s.find('=');
    if (eq == std::string::npos || !eq || isdigit((unsigned char)s[0])) return false;
    return std::all_of(s.begin(), s.begin() + eq, [](unsigned char c) { return isalnum(c) || c == '_'; });
}
// The way programs take their command line apart again.
static std::string asArgument(const std::string& a) {
    if (!a.empty() && a.find_first_of(" \t\n\v\"") == std::string::npos) return a;
    std::string r = "\"";
    size_t slashes = 0;
    for (char c : a) {
        if (c == '\\') { slashes++; continue; }
        r.append(c == '"' ? slashes * 2 + 1 : slashes, '\\');
        slashes = 0;
        r += c;
    }
    r.append(slashes * 2, '\\');
    return r + "\"";
}
bool Launch::prepare(const std::vector<std::string>& given, std::string& error, const std::vector<std::string>& extra) {
    size_t vars = 0;
    while (vars < given.size() && isAssignment(given[vars])) vars++;
    std::vector<std::string> argv(given.begin() + vars, given.end());
    std::string prog = findProgram(argv.empty() ? "" : argv[0]);
    if (prog.empty()) { error = (argv.empty() ? "program" : argv[0]) + " is not installed"; return false; }
    if (isBatch(prog)) {
        // cmd.exe reads the line once more by its own rules, so what it would replace is refused.
        std::string l;
        for (size_t i = 0; i < argv.size(); i++) {
            std::string a = i ? argv[i] : utf8(path(prog));
            if (a.find_first_of("\"%\r\n") != std::string::npos) { error = "cannot pass " + a + " to " + argv[0]; return false; }
            size_t end = a.size();
            while (end && a[end - 1] == '\\') end--;
            l += (i ? " \"" : "\"") + a + std::string(a.size() - end, '\\') + "\"";
        }
        program = wide(variable(L"SystemRoot")) + L"\\System32\\cmd.exe";
        line = L"cmd.exe /d /s /c \"" + wide(l) + L"\"";
    } else {
        std::string l = asArgument(utf8(path(prog)));
        for (size_t i = 1; i < argv.size(); i++) l += " " + asArgument(argv[i]);
        program = path(prog);
        line = wide(l);
    }
    auto env = toolEnvironment();
    auto set = [&](const std::string& v) {
        std::string name = lower(v.substr(0, v.find('=') + 1));
        std::erase_if(env, [&](auto& e) { return lower(e.substr(0, name.size())) == name; });
        env.push_back(v);
    };
    // cmd.exe and others look for programs in the current folder first, which is the project. Not for the terminal, where people type.
    if (extra.empty()) set("NoDefaultCurrentDirectoryInExePath=1");
    for (auto& v : extra) set(v);
    for (size_t i = 0; i < vars; i++) set(given[i]);
    environment.clear();
    for (auto& v : env) { environment += wide(v); environment += L'\0'; }
    environment += L'\0';
    return true;
}

namespace {
struct Child { Handle process, job, in, out; };
}
static bool spawn(const std::vector<std::string>& argv, const std::string& cwd, Child& c, std::string& error, bool withErrors = false) {
    Launch l;
    if (!l.prepare(argv, error)) return false;
    auto fail = [&] { error = errorText(GetLastError()); return false; };
    SECURITY_ATTRIBUTES pass{sizeof pass, nullptr, TRUE};
    Handle theirIn, theirOut, nothing;
    if (!CreatePipe(&theirIn.h, &c.in.h, &pass, 1 << 16) || !CreatePipe(&c.out.h, &theirOut.h, &pass, 1 << 16)) return fail();
    SetHandleInformation(c.in.h, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(c.out.h, HANDLE_FLAG_INHERIT, 0);
    if (!withErrors) nothing = Handle(CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &pass, OPEN_EXISTING, 0, nullptr));
    // Only these handles go to the program, not every one that happens to be open.
    HANDLE list[3] = {theirIn.h, theirOut.h, nothing.h};
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<char> room(size);
    auto* attributes = (LPPROC_THREAD_ATTRIBUTE_LIST)room.data();
    if (!InitializeProcThreadAttributeList(attributes, 1, 0, &size)) return fail();
    UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, list, (nothing ? 3 : 2) * sizeof(HANDLE), nullptr, nullptr);
    STARTUPINFOEXW s{};
    s.StartupInfo.cb = sizeof s;
    s.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    s.StartupInfo.hStdInput = theirIn.h;
    s.StartupInfo.hStdOutput = theirOut.h;
    s.StartupInfo.hStdError = nothing ? nothing.h : theirOut.h;
    s.lpAttributeList = attributes;
    PROCESS_INFORMATION p{};
    std::wstring dir = path(cwd);
    BOOL ok = CreateProcessW(l.program.c_str(), l.line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT, l.environment.data(), cwd.empty() ? nullptr : dir.c_str(), &s.StartupInfo, &p);
    DWORD e = GetLastError();
    DeleteProcThreadAttributeList(attributes);
    if (!ok) { error = errorText(e); return false; }
    c.process = Handle(p.hProcess);
    c.job = Handle(CreateJobObjectW(nullptr, nullptr));  // to stop it together with everything it started
    AssignProcessToJobObject(c.job.h, p.hProcess);
    ResumeThread(p.hThread);
    CloseHandle(p.hThread);
    return true;
}
static bool writeAll(HANDLE h, const std::string& d) {
    for (size_t n = 0; n < d.size();) {
        DWORD k = 0;
        if (!WriteFile(h, d.data() + n, (DWORD)std::min<size_t>(d.size() - n, 1 << 16), &k, nullptr)) return false;
        n += k;
    }
    return true;
}
static int exitCode(HANDLE process) {
    DWORD code = 0;
    WaitForSingleObject(process, INFINITE);
    GetExitCodeProcess(process, &code);
    return (int)code;
}

namespace {
struct State {
    Child child;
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
std::shared_ptr<Process> Process::startHere(const std::vector<std::string>& argv, const std::string& cwd, Output out, std::function<void(int)> exited, std::string& error, bool withErrors) {
    auto s = std::make_shared<State>();
    if (!spawn(argv, cwd, s->child, error, withErrors)) return nullptr;
    std::thread([s, out, exited] {
        std::vector<char> buf(65536);
        DWORD k = 0;
        while (ReadFile(s->child.out.h, buf.data(), (DWORD)buf.size(), &k, nullptr)) if (k) out(buf.data(), k);
        int code = exitCode(s->child.process.h);
        { std::lock_guard l(s->m); s->dead = true; }
        s->cv.notify_all();
        if (exited) exited(code);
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
            if (!writeAll(s->child.in.h, d)) break;
        }
        s->child.in.close();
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
    if (!s_->dead) TerminateJobObject(s_->child.job.h, 1);
}

void runHere(std::vector<std::string> argv, std::string cwd, std::string input, std::function<void(int, std::string)> done, int timeoutMs, bool withErrors) {
    std::thread([=] {
        Child c;
        std::string err;
        if (!spawn(argv, cwd, c, err, withErrors)) { postMain([=] { done(-1, err); }); return; }
        std::string result;
        std::mutex m;
        std::condition_variable cv;
        bool over = false;
        std::thread writer([&] { writeAll(c.in.h, input); c.in.close(); });
        std::thread reader([&] {
            std::vector<char> buf(65536);
            DWORD k = 0;
            while (ReadFile(c.out.h, buf.data(), (DWORD)buf.size(), &k, nullptr)) if (result.size() < 64 << 20) result.append(buf.data(), k);
            { std::lock_guard l(m); over = true; }
            cv.notify_all();
        });
        bool timedOut;
        {
            std::unique_lock l(m);
            timedOut = !cv.wait_for(l, std::chrono::milliseconds(timeoutMs), [&] { return over; });
        }
        if (timedOut) {
            TerminateJobObject(c.job.h, 1);
            std::unique_lock l(m);
            if (!cv.wait_for(l, std::chrono::seconds(2), [&] { return over; })) CancelSynchronousIo(reader.native_handle());  // something left the job and keeps the pipe
        }
        reader.join();
        CancelSynchronousIo(writer.native_handle());
        c.out.close();
        writer.join();
        int code = exitCode(c.process.h);
        if (timedOut) code = -2;
        postMain([=] { done(code, result); });
    }).detach();
}
