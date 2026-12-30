#include "system.h"
#include "win.h"
#include <shlobj.h>
#include <algorithm>
#include <regex>
#include "text.h"

namespace win {
std::wstring wide(std::string_view s) {
    if (s.empty()) return L"";
    std::wstring r(MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), r.data(), (int)r.size());
    return r;
}
std::string utf8(std::wstring_view s) {
    if (s.empty()) return "";
    std::string r(WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), r.data(), (int)r.size(), nullptr, nullptr);
    return r;
}
std::wstring path(const std::string& p) {
    std::wstring w = wide(p);
    std::replace(w.begin(), w.end(), L'/', L'\\');
    // Longer paths work only in this form, which takes the path literally.
    if (w.size() >= 240 && w.size() > 2 && w[1] == L':' && w.find(L"\\..") == w.npos && w.find(L"\\\\") == w.npos) w = L"\\\\?\\" + w;
    return w;
}
std::string fromPath(std::wstring_view p) {
    std::string r;
    if (p.substr(0, 8) == L"\\\\?\\UNC\\") r = "//" + utf8(p.substr(8));
    else r = utf8(p.substr(0, 4) == L"\\\\?\\" ? p.substr(4) : p);
    std::replace(r.begin(), r.end(), '\\', '/');
    if (r.size() > 1 && r[1] == ':') r[0] = (char)toupper((unsigned char)r[0]);
    while (r.size() > 3 && r.back() == '/') r.pop_back();
    return r;
}
std::string errorText(DWORD code) {
    wchar_t* text = nullptr;
    DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0, (wchar_t*)&text, 0, nullptr);
    std::string r = n ? trim(utf8({text, n})) : "error " + std::to_string(code);
    if (text) LocalFree(text);
    while (!r.empty() && r.back() == '.') r.pop_back();
    return r;
}
std::string variable(const wchar_t* name) {
    DWORD n = GetEnvironmentVariableW(name, nullptr, 0);
    if (!n) return "";
    std::wstring r(n, L'\0');
    r.resize(GetEnvironmentVariableW(name, r.data(), n));
    return utf8(r);
}
}
using namespace win;

namespace sys {
static std::string folder(const wchar_t* variableName) { return fromPath(wide(variable(variableName))); }
std::string home() { return folder(L"USERPROFILE"); }
std::string cacheFolder() { auto f = folder(L"LOCALAPPDATA"); return f.empty() ? "" : f + "/Nib/Cache"; }

static std::string finalPath(HANDLE h) {
    std::wstring w(32768, L'\0');
    DWORD n = GetFinalPathNameByHandleW(h, w.data(), (DWORD)w.size(), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    return n && n < w.size() ? fromPath({w.data(), n}) : "";
}
static Handle look(const std::string& p) {
    return Handle(CreateFileW(path(p).c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
}
std::string here::realPath(const std::string& p) {
    Handle h = look(p);
    if (!h) return "";
    std::string r = finalPath(h.h);
    std::wstring full(32768, L'\0');
    DWORD n = GetFullPathNameW(path(p).c_str(), (DWORD)full.size(), full.data(), nullptr);
    std::string plain = n && n < full.size() ? fromPath({full.data(), n}) : p;
    // A network drive keeps its letter.
    return r.empty() || (startsWith(r, "//") && !startsWith(plain, "//")) ? plain : r;
}
std::string tempFolder(const std::string& prefix) {
    wchar_t t[MAX_PATH + 2];
    if (!GetTempPathW(MAX_PATH + 1, t)) return "";
    for (int i = 0; i < 8; i++) {
        GUID id;
        wchar_t name[64];
        if (CoCreateGuid(&id) != S_OK || !StringFromGUID2(id, name, 64)) return "";
        std::string dir = fromPath(t) + "/" + prefix + "-" + utf8(std::wstring_view(name).substr(1, 36));
        if (!CreateDirectoryW(path(dir).c_str(), nullptr)) continue;
        std::string real = realPath(dir);
        return real.empty() ? dir : real;
    }
    return "";
}
bool here::isAbsolute(const std::string& p) { return (p.size() > 2 && isalpha((unsigned char)p[0]) && p[1] == ':' && (p[2] == '/' || p[2] == '\\')) || startsWith(p, "//") || startsWith(p, "\\\\"); }
bool here::isRoot(const std::string& p) {
    if (startsWith(p, "//")) { size_t s = p.find('/', 2); return s == p.npos || p.find('/', s + 1) == p.npos; }
    return p.size() <= 1 || (p.size() <= 3 && p[1] == ':');
}
std::string here::typed(const std::string& p) { std::string r = p; std::replace(r.begin(), r.end(), '\\', '/'); return r; }
std::filesystem::path native(const std::string& p) { return path(p); }

static long long nanos(FILETIME t) { return (((long long)t.dwHighDateTime << 32 | t.dwLowDateTime) - 116444736000000000LL) * 100; }
std::optional<FileInfo> here::fileInfo(const std::string& p) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(path(p).c_str(), GetFileExInfoStandard, &a)) return {};
    if (a.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {  // the file behind a link
        BY_HANDLE_FILE_INFORMATION b;
        Handle h = look(p);
        if (h && GetFileInformationByHandle(h.h, &b)) { a.dwFileAttributes = b.dwFileAttributes; a.ftLastWriteTime = b.ftLastWriteTime; a.nFileSizeHigh = b.nFileSizeHigh; a.nFileSizeLow = b.nFileSizeLow; }
        else if (GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND) return {};
    }
    bool dir = a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
    return FileInfo{dir, !dir && !(a.dwFileAttributes & FILE_ATTRIBUTE_DEVICE), dir ? 0 : (long long)a.nFileSizeHigh << 32 | a.nFileSizeLow, nanos(a.ftLastWriteTime)};
}
std::vector<Entry> here::entries(const std::string& dir) {
    std::vector<Entry> r;
    WIN32_FIND_DATAW d;
    HANDLE h = FindFirstFileExW(path(dir + "/*").c_str(), FindExInfoBasic, &d, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return r;
    do {
        std::string n = utf8(d.cFileName);
        if (n == "." || n == "..") continue;
        bool link = (d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && IsReparseTagNameSurrogate(d.dwReserved0);
        r.push_back({n, link ? Entry::Link : d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ? Entry::Folder : d.dwFileAttributes & FILE_ATTRIBUTE_DEVICE ? Entry::Other : Entry::File});
    } while (FindNextFileW(h, &d));
    FindClose(h);
    return r;
}
static bool glob(const char* p, const char* s) {
    for (; *p; p++) {
        if (*p == '*') {
            while (*p == '*') p++;
            for (;; s++) { if (glob(p, s)) return true; if (!*s) return false; }
        }
        if (!*s) return false;
        if (*p == '[') {
            const char* e = strchr(p + 2, ']');
            if (e) {
                bool no = p[1] == '!' || p[1] == '^', hit = false;
                for (const char* c = p + 1 + no; c < e; c++) {
                    if (c + 2 < e && c[1] == '-') { hit |= *s >= c[0] && *s <= c[2]; c += 2; } else hit |= *c == *s;
                }
                if (hit == no) return false;
                p = e; s++;
                continue;
            }
        }
        if (*p != '?' && *p != *s) return false;
        if (*p == '?') while (((unsigned char)s[1] & 0xC0) == 0x80) s++;  // one character may be several bytes
        s++;
    }
    return !*s;
}
bool matches(const std::string& pattern, const std::string& name) { return glob(lower(pattern).c_str(), lower(name).c_str()); }

bool here::readFile(const std::string& p, std::string& out, std::string& error) {
    auto fail = [&](const std::string& why) { error = why; return false; };
    Handle h(CreateFileW(path(p).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    if (!h) { DWORD e = GetLastError(); return fail(isRoot(p) || (fileInfo(p) && fileInfo(p)->folder) ? "not a regular file" : errorText(e)); }
    LARGE_INTEGER size;
    if (GetFileType(h.h) != FILE_TYPE_DISK || !GetFileSizeEx(h.h, &size)) return fail("not a regular file");
    if (size.QuadPart > 1LL << 30) return fail("larger than 1 GB");
    out.resize((size_t)size.QuadPart);
    size_t n = 0;
    while (n < out.size()) {
        DWORD k = 0;
        if (!ReadFile(h.h, out.data() + n, (DWORD)std::min<size_t>(out.size() - n, 1 << 26), &k, nullptr)) return fail(errorText(GetLastError()));
        if (!k) break;
        n += k;
    }
    out.resize(n);
    return true;
}
bool here::saveFile(const std::string& p, const std::string& text, std::string& error) {
    std::string real = realPath(p), target = real.empty() ? p : real;
    std::wstring to = path(target);
    auto writeAll = [&](HANDLE h) {
        for (size_t n = 0; n < text.size();) {
            DWORD k = 0;
            if (!WriteFile(h, text.data() + n, (DWORD)std::min<size_t>(text.size() - n, 1 << 26), &k, nullptr) || !k) return false;
            n += k;
        }
        return true;
    };
    DWORD attributes = GetFileAttributesW(to.c_str());
    bool existed = attributes != INVALID_FILE_ATTRIBUTES, linked = false;
    if (existed && (attributes & FILE_ATTRIBUTE_READONLY)) { error = "the file is read-only"; return false; }
    if (existed) {
        BY_HANDLE_FILE_INFORMATION b;
        Handle h = look(target);
        linked = h && GetFileInformationByHandle(h.h, &b) && b.nNumberOfLinks > 1;
    }
    // Write next to the target and swap, so a crash never leaves half a file. ReplaceFile keeps permissions and
    // attributes. Hard links, unwritable folders and files another program holds fall back to writing in place.
    if (!linked) {
        std::wstring tmp = path(target + ".nib-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()));
        Handle h(CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (h) {
            bool ok = writeAll(h.h) && FlushFileBuffers(h.h);
            DWORD e = GetLastError();
            h.close();
            if (!ok) { DeleteFileW(tmp.c_str()); error = errorText(e); return false; }
            if (existed && ReplaceFileW(to.c_str(), tmp.c_str(), nullptr, REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr, nullptr)) return true;
            if (GetFileAttributesW(to.c_str()) == INVALID_FILE_ATTRIBUTES) {  // new, or lost its name half way
                if (MoveFileExW(tmp.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH)) return true;
                error = errorText(GetLastError());
                if (existed) error += "; the text is in " + fromPath(tmp); else DeleteFileW(tmp.c_str());
                return false;
            }
            DeleteFileW(tmp.c_str());
        }
    }
    Handle h(CreateFileW(to.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!h || !writeAll(h.h) || !SetEndOfFile(h.h)) { error = errorText(GetLastError()); return false; }
    return true;
}
static bool done(BOOL ok, std::string& error) { if (!ok) error = errorText(GetLastError()); return ok; }
bool here::replaceFile(const std::string& from, const std::string& to) {
    for (int i = 0; i < 5; i++) {  // a virus scanner may hold a new file for a moment
        if (MoveFileExW(path(from).c_str(), path(to).c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
        if (GetLastError() != ERROR_ACCESS_DENIED && GetLastError() != ERROR_SHARING_VIOLATION) break;
        Sleep(10 << i);
    }
    return false;
}
bool here::makeFolder(const std::string& p, std::string& error) { return done(CreateDirectoryW(path(p).c_str(), nullptr), error); }
void here::makeFolders(const std::string& p) { std::error_code ignored; std::filesystem::create_directories(native(p), ignored); }
bool here::move(const std::string& from, const std::string& to, std::string& error) { return done(MoveFileExW(path(from).c_str(), path(to).c_str(), 0), error); }
// By hand, because the standard library gives up on paths longer than 260 characters.
static bool copyTree(const std::string& from, const std::string& to, std::string& error) {
    if (!done(CreateDirectoryW(path(to).c_str(), nullptr), error)) return false;
    for (auto& e : entries(from)) {
        std::string a = from + "/" + e.name, b = to + "/" + e.name;
        if (e.kind == Entry::Folder) { if (!copyTree(a, b, error)) return false; }
        else if (e.kind == Entry::Link) {
            std::error_code c;
            std::filesystem::copy_symlink(native(a), native(b), c);
            if (c) { error = errorText((DWORD)c.value()); return false; }
        } else if (!done(CopyFileW(path(a).c_str(), path(b).c_str(), TRUE), error)) return false;
    }
    return true;
}
bool here::duplicate(const std::string& from, const std::string& to, std::string& error) {
    if (GetFileAttributesW(path(to).c_str()) != INVALID_FILE_ATTRIBUTES) { error = errorText(ERROR_ALREADY_EXISTS); return false; }
    auto f = fileInfo(from);
    return f && f->folder ? copyTree(from, to, error) : done(CopyFileW(path(from).c_str(), path(to).c_str(), TRUE), error);
}
void here::removeFile(const std::string& p) { DeleteFileW(path(p).c_str()); }
void here::removeEmptyFolder(const std::string& p) { RemoveDirectoryW(path(p).c_str()); }

struct Regex::State { std::regex re; };
Regex::Regex(const std::string& pattern, bool matchCase, std::string& error) {
    try {
        auto s = std::make_unique<State>();
        s->re.assign(pattern, matchCase ? std::regex::ECMAScript : std::regex::ECMAScript | std::regex::icase);
        s_ = std::move(s);
    } catch (const std::regex_error& e) {
        auto c = e.code();
        error = c == std::regex_constants::error_paren ? "parentheses not balanced" : c == std::regex_constants::error_brack ? "brackets ([ ]) not balanced" : c == std::regex_constants::error_brace || c == std::regex_constants::error_badbrace ? "invalid repetition count(s)"
              : c == std::regex_constants::error_badrepeat ? "repetition-operator operand invalid" : c == std::regex_constants::error_escape ? "invalid escape" : c == std::regex_constants::error_range ? "invalid character range" : "invalid expression";
    }
}
Regex::~Regex() = default;
bool Regex::find(const std::string& line, size_t from, std::vector<std::pair<int, int>>& groups) const {
    if (!s_) return false;
    std::smatch m;
    try {
        if (!std::regex_search(line.begin() + from, line.end(), m, s_->re, from ? std::regex_constants::match_prev_avail | std::regex_constants::match_not_bol : std::regex_constants::match_default)) return false;
    } catch (const std::regex_error&) { return false; }  // too deep for this line
    groups.clear();
    for (size_t i = 0; i < 10; i++) {
        if (i < m.size() && m[i].matched) groups.push_back({(int)(m[i].first - line.begin()), (int)(m[i].second - line.begin())});
        else groups.push_back({-1, -1});
    }
    return true;
}

bool localTime(std::time_t t, std::tm& out) { return !localtime_s(&out, &t); }
static std::wstring pipeName(const std::string& path) {
    std::string n = path;
    for (auto& c : n) if (!isalnum((unsigned char)c)) c = '-';
    return L"\\\\.\\pipe\\nib-" + wide(n);
}
bool hearSecret(const std::string& p, const std::function<void()>& ready, const std::function<bool()>& goOn, std::string& secret) {
    Handle pipe(CreateNamedPipeW(pipeName(p).c_str(), PIPE_ACCESS_INBOUND | FILE_FLAG_FIRST_PIPE_INSTANCE | FILE_FLAG_OVERLAPPED, PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 0, 4096, 0, nullptr));
    Handle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!pipe || !event) return false;
    OVERLAPPED o{};
    o.hEvent = event.h;
    auto finish = [&](BOOL now, DWORD& n) {  // waits for what was begun, or takes it back
        if (!now && GetLastError() == ERROR_PIPE_CONNECTED) return true;
        if (!now && GetLastError() != ERROR_IO_PENDING) return false;
        while (WaitForSingleObject(event.h, 300) == WAIT_TIMEOUT) if (!goOn()) { CancelIo(pipe.h); GetOverlappedResult(pipe.h, &o, &n, TRUE); return false; }
        return GetOverlappedResult(pipe.h, &o, &n, FALSE) != 0;
    };
    DWORD n = 0;
    BOOL now = ConnectNamedPipe(pipe.h, &o);
    DWORD why = GetLastError();
    ready();
    SetLastError(why);
    if (!finish(now, n)) return false;
    secret.clear();
    while (secret.empty() || secret.back()) {
        char b[4096];
        ResetEvent(event.h);
        n = 0;
        if (!finish(ReadFile(pipe.h, b, sizeof b, &n, &o), n) || !n) return false;
        secret.append(b, n);
    }
    secret.pop_back();
    return true;
}
bool tellSecret(const std::string& p, const std::string& secret) {
    Handle pipe(CreateFileW(pipeName(p).c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr));
    DWORD n = 0;
    return pipe && WriteFile(pipe.h, secret.c_str(), (DWORD)secret.size() + 1, &n, nullptr) && n == secret.size() + 1;
}
int processId() { return (int)GetCurrentProcessId(); }
std::shared_ptr<void> lockFile(const std::string& p) {
    HANDLE h = CreateFileW(path(p).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);  // shared with nobody
    if (h == INVALID_HANDLE_VALUE) return nullptr;
    return std::shared_ptr<void>(h, [](void* x) { CloseHandle(x); });
}
bool processRuns(int id) {
    if (id <= 0) return false;
    Handle p(OpenProcess(SYNCHRONIZE, FALSE, (DWORD)id));
    return p ? WaitForSingleObject(p.h, 0) == WAIT_TIMEOUT : GetLastError() == ERROR_ACCESS_DENIED;
}
bool addCommand(const std::string& program, std::string& message, std::vector<std::string>) {
    // The user's own PATH, as it is written there: with %NAMES% and their kind of value.
    const std::wstring dir = path(program.substr(0, program.rfind('/')));
    HKEY key;
    if (LSTATUS e = RegOpenKeyExW(HKEY_CURRENT_USER, L"Environment", 0, KEY_READ | KEY_WRITE, &key); e) { message = errorText((DWORD)e); return false; }
    DWORD kind = REG_EXPAND_SZ, size = 0;
    std::wstring all;
    LSTATUS e = RegQueryValueExW(key, L"Path", nullptr, &kind, nullptr, &size);
    if (!e && size) {
        all.resize(size / sizeof(wchar_t));
        e = RegQueryValueExW(key, L"Path", nullptr, &kind, (BYTE*)all.data(), &size);
        all.resize(size / sizeof(wchar_t));
        while (!all.empty() && !all.back()) all.pop_back();
    }
    const bool readable = e == ERROR_FILE_NOT_FOUND || (!e && (kind == REG_SZ || kind == REG_EXPAND_SZ));
    if (!readable) { RegCloseKey(key); message = "Cannot read the PATH"; return false; }
    if (e) kind = REG_EXPAND_SZ;
    if ((L";" + all + L";").find(L";" + dir + L";") == std::wstring::npos) {
        if (!all.empty() && all.back() != L';') all += L';';
        all += dir;
        if (LSTATUS w = RegSetValueExW(key, L"Path", 0, kind, (const BYTE*)all.c_str(), (DWORD)((all.size() + 1) * sizeof(wchar_t))); w) { RegCloseKey(key); message = errorText((DWORD)w); return false; }
        DWORD_PTR took;
        SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"Environment", SMTO_ABORTIFHUNG, 1000, &took);
    }
    RegCloseKey(key);
    message = "Terminals opened from now on know nib";
    return true;
}

// Windows has no ready-made counterpart to the sandbox used on macOS.
bool canConfine() { return false; }
std::vector<std::string> confined(std::vector<std::string>, const std::vector<std::string>&) { return {}; }

void* openLibrary(const std::string& path, std::string& error) {
    HMODULE l = LoadLibraryExW(native(path).make_preferred().c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!l) error = fileInfo(path) ? "Windows refuses it (error " + std::to_string(GetLastError()) + ")" : "it is not there";
    return (void*)l;
}
void* symbol(void* library, const char* name) { return (void*)GetProcAddress((HMODULE)library, name); }

std::vector<std::string> pythonPrograms(const std::string& v) {
    std::string flat = v, local = folder(L"LOCALAPPDATA"), files = folder(L"ProgramFiles");
    std::erase(flat, '.');
    std::vector<std::string> r;
    for (HKEY top : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {  // where installers write it down
        wchar_t exe[1024];
        DWORD size = sizeof exe;
        if (!RegGetValueW(top, wide("Software\\Python\\PythonCore\\" + v + "\\InstallPath").c_str(), L"ExecutablePath", RRF_RT_REG_SZ, nullptr, exe, &size)) r.push_back(fromPath(exe));
    }
    for (auto& p : {local + "/Programs/Python/Python" + flat + "/python.exe", files + "/Python" + flat + "/python.exe", "C:/Python" + flat + "/python.exe"}) r.push_back(p);
    for (auto& [base, prefix] : std::vector<std::pair<std::string, std::string>>{{folder(L"APPDATA") + "/uv/python", "cpython-" + v}, {home() + "/.pyenv/pyenv-win/versions", v}}) {
        std::vector<std::string> found;
        for (auto& e : entries(base)) if (startsWith(e.name, prefix) && (e.name.size() == prefix.size() || !isdigit((unsigned char)e.name[prefix.size()]))) found.push_back(base + "/" + e.name + "/python.exe");
        std::sort(found.begin(), found.end());
        r.insert(r.end(), found.begin(), found.end());
    }
    r.push_back("python" + v);
    return r;
}
std::string installHint(const std::string& p) {
    if (p == "clangd") return "Run: winget install LLVM.LLVM";
    if (p == "pyright-langserver") return "Run: npm install -g pyright";
    if (p == "ruff") return "Run: winget install astral-sh.ruff";
    if (p == "sbcl") return "Get it from sbcl.org";
    if (p == "latex") return "It comes with MiKTeX: winget install MiKTeX.MiKTeX";
    if (startsWith(p, "python@")) return "Run: winget install Python.Python." + p.substr(7);
    return "";
}
}
