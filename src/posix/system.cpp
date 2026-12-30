#include "system.h"
#ifdef __APPLE__
#include <copyfile.h>
#endif
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <limits.h>
#include <poll.h>
#include <regex.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <mutex>
#include "text.h"

namespace sys {
std::string home() { const char* h = getenv("HOME"); return h ? h : ""; }
std::string cacheFolder() {
#ifndef __APPLE__
    if (const char* c = getenv("XDG_CACHE_HOME"); c && *c == '/') return std::string(c) + "/nib";
    return home().empty() ? "" : home() + "/.cache/nib";
#else
    return home().empty() ? "" : home() + "/Library/Caches/dev.nib.editor";
#endif
}
std::string here::realPath(const std::string& p) { char r[PATH_MAX]; return realpath(p.c_str(), r) ? r : ""; }
std::string tempFolder(const std::string& prefix) {
    const char* t = getenv("TMPDIR");
    std::string dir = std::string(t ? t : "/tmp") + "/" + prefix + "-XXXXXX";
    if (!mkdtemp(dir.data())) return "";
    std::string real = realPath(dir);
    return real.empty() ? dir : real;
}
bool here::isAbsolute(const std::string& p) { return !p.empty() && p[0] == '/'; }
bool here::isRoot(const std::string& p) { return p.size() <= 1; }
std::string here::typed(const std::string& p) { return p; }
std::filesystem::path native(const std::string& p) { return p; }

std::optional<FileInfo> here::fileInfo(const std::string& p) {
    struct stat st;
    if (stat(p.c_str(), &st)) return {};
#ifdef __APPLE__
    const timespec& t = st.st_mtimespec;
#else
    const timespec& t = st.st_mtim;
#endif
    return FileInfo{S_ISDIR(st.st_mode), S_ISREG(st.st_mode), (long long)st.st_size, t.tv_sec * 1000000000LL + t.tv_nsec};
}
void* openLibrary(const std::string& path, std::string& error) {
    void* l = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!l) error = fileInfo(path) ? "the system refuses it" : "it is not there";
    return l;
}
void* symbol(void* library, const char* name) { return dlsym(library, name); }
std::vector<Entry> here::entries(const std::string& folder) {
    std::vector<Entry> r;
    if (DIR* d = opendir(folder.c_str())) {
        while (auto* e = readdir(d)) {
            std::string n = e->d_name;
            if (n == "." || n == "..") continue;
            if (struct stat st; e->d_type == DT_UNKNOWN && !lstat((folder + "/" + n).c_str(), &st)) {  // some file systems do not say
                r.push_back({n, S_ISDIR(st.st_mode) ? Entry::Folder : S_ISREG(st.st_mode) ? Entry::File : S_ISLNK(st.st_mode) ? Entry::Link : Entry::Other});
                continue;
            }
            r.push_back({n, e->d_type == DT_DIR ? Entry::Folder : e->d_type == DT_REG ? Entry::File : e->d_type == DT_LNK ? Entry::Link : Entry::Other});
        }
        closedir(d);
    }
    return r;
}
bool matches(const std::string& pattern, const std::string& name) { return !fnmatch(pattern.c_str(), name.c_str(), 0); }

bool here::readFile(const std::string& path, std::string& out, std::string& error) {
    struct stat st;
    int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK);
    if (fd < 0 || fstat(fd, &st)) { error = strerror(errno); if (fd >= 0) close(fd); return false; }
    if (!S_ISREG(st.st_mode)) { close(fd); error = "not a regular file"; return false; }
    if (st.st_size > 1LL << 30) { close(fd); error = "larger than 1 GB"; return false; }
    out.resize(st.st_size);
    size_t n = 0;
    while (n < out.size()) {
        ssize_t k = read(fd, out.data() + n, out.size() - n);
        if (k < 0 && errno == EINTR) continue;
        if (k < 0) { error = strerror(errno); close(fd); return false; }
        if (!k) break;
        n += k;
    }
    out.resize(n);
    close(fd);
    return true;
}
bool here::saveFile(const std::string& path, const std::string& out, std::string& error) {
    std::string real = realPath(path), target = real.empty() ? path : real;
    struct stat st;
    bool existed = !stat(target.c_str(), &st);
    mode_t mode = existed ? st.st_mode & 07777 : 0644;
    if (existed && access(target.c_str(), W_OK)) { error = strerror(errno); return false; }
    auto writeAll = [&](int fd) {
        for (size_t n = 0; n < out.size();) {
            ssize_t k = write(fd, out.data() + n, out.size() - n);
            if (k < 0 && errno == EINTR) continue;
            if (k <= 0) return false;
            n += k;
        }
        return true;
    };
    // Write next to the target and rename, so a crash never leaves half a file.
    // Hard links and unwritable folders fall back to writing in place.
    std::string tmp = target + ".nib-XXXXXX";
    int fd = existed && st.st_nlink > 1 ? -1 : mkstemp(tmp.data());
    if (fd >= 0) {
        fchmod(fd, mode);
        bool ok = writeAll(fd) && !fsync(fd);
        int e = errno;
        ok = !close(fd) && ok;
        if (!ok || rename(tmp.c_str(), target.c_str())) { error = strerror(ok ? errno : e); unlink(tmp.c_str()); return false; }
        return true;
    }
    fd = ::open(target.c_str(), O_WRONLY | O_CREAT | O_TRUNC, mode);
    if (fd < 0) { error = strerror(errno); return false; }
    bool ok = writeAll(fd);
    if (!ok) error = strerror(errno);
    return !close(fd) && ok;
}
static bool done(int failed, std::string& error) { if (failed) error = strerror(errno); return !failed; }
bool here::replaceFile(const std::string& from, const std::string& to) { return !rename(from.c_str(), to.c_str()); }
bool here::makeFolder(const std::string& p, std::string& error) { return done(mkdir(p.c_str(), 0755), error); }
void here::makeFolders(const std::string& p) { std::error_code ignored; std::filesystem::create_directories(native(p), ignored); }
bool here::move(const std::string& from, const std::string& to, std::string& error) { return done(rename(from.c_str(), to.c_str()), error); }
bool here::duplicate(const std::string& from, const std::string& to, std::string& error) {
#ifndef __APPLE__
    namespace fs = std::filesystem;
    std::error_code e;
    if (fs::exists(fs::symlink_status(to, e))) { error = strerror(EEXIST); return false; }
    fs::copy(from, to, fs::copy_options::recursive | fs::copy_options::copy_symlinks, e);
    if (e) error = e.message();
    return !e;
#else
    return done(copyfile(from.c_str(), to.c_str(), nullptr, COPYFILE_ALL | COPYFILE_RECURSIVE | COPYFILE_EXCL | COPYFILE_CLONE), error);
#endif
}
void here::removeFile(const std::string& p) { unlink(p.c_str()); }
void here::removeEmptyFolder(const std::string& p) { rmdir(p.c_str()); }

struct Regex::State { regex_t re; };
// The matcher of macOS now and then misses a match while another thread uses it too, even for another pattern.
#ifdef __APPLE__
static std::mutex matcherLock;
#define ONE_AT_A_TIME std::lock_guard oneAtATime(matcherLock)
#else
#define ONE_AT_A_TIME (void)0
#endif
#ifndef REG_ENHANCED
#define REG_ENHANCED 0
#endif
// The matcher of Linux knows \w, \s and \b, but not \d, not \t, and none of them within [ ]. That of macOS knows them all,
// but there \ does not protect ], ^ and -.
static std::string plain(const std::string& p) {
    std::string r;
    for (size_t i = 0; i < p.size(); i++) {
        if (p[i] == '\\' && i + 1 < p.size()) {
            const char n = p[++i];
            if (n == 't') r += '\t'; else if (n == 'd') r += "[0-9]"; else if (n == 'D') r += "[^0-9]"; else { r += '\\'; r += n; }
            continue;
        }
        if (p[i] != '[') { r += p[i]; continue; }
        // There ] has to come first, - last, and ^ anywhere but first
        size_t k = i + 1;
        const bool no = k < p.size() && p[k] == '^';
        if (no) k++;
        std::string all;
        bool close = false, hat = false, dash = false, done = false;
        for (const size_t first = k; k < p.size(); k++) {
            const char c = p[k], n = k + 1 < p.size() ? p[k + 1] : 0;
            if (c == ']' && k > first) { done = true; break; }
            if (c == ']') close = true;
            else if (c == '[' && (n == ':' || n == '.' || n == '=')) {
                size_t e = p.find(std::string(1, n) + "]", k + 2);
                if (e == p.npos) break;
                all += p.substr(k, e + 2 - k);
                k = e + 1;
            }
            else if (c == '\\' && n) {
                if (n == 'D' || n == 'W' || n == 'S') return p;  // cannot be said in another way
                k++;
                if (n == 'd') all += "0-9"; else if (n == 'w') all += "[:alnum:]_"; else if (n == 's') all += "[:space:]"; else if (n == 't') all += '\t'; else if (n == 'n') all += '\n'; else if (n == 'r') all += '\r';
                else if (n == ']') close = true; else if (n == '^') hat = true; else if (n == '-') dash = true; else all += n;
            }
            else if (c == '^' && all.empty()) hat = true;
            else if (c == '-' && (all.empty() || n == ']')) dash = true;
            else all += c;
        }
        if (!done) return p;  // the matcher says what is wrong
        if (hat && !no && !close && all.empty()) r += dash ? "[-^]" : "\\^";
        else r += std::string(no ? "[^" : "[") + (close ? "]" : "") + all + (hat ? "^" : "") + (dash ? "-" : "") + "]";
        i = k;
    }
    return r;
}
Regex::Regex(const std::string& pattern, bool matchCase, std::string& error) : s_(std::make_unique<State>()) {
    ONE_AT_A_TIME;
    if (int rc = regcomp(&s_->re, plain(pattern).c_str(), REG_EXTENDED | REG_ENHANCED | (matchCase ? 0 : REG_ICASE))) {
        char b[200];
        regerror(rc, &s_->re, b, sizeof b);
        error = b;
        s_.reset();
    }
}
Regex::~Regex() { ONE_AT_A_TIME; if (s_) regfree(&s_->re); }
bool Regex::find(const std::string& line, size_t from, std::vector<std::pair<int, int>>& groups) const {
    regmatch_t m[10];
    ONE_AT_A_TIME;
#ifdef REG_STARTEND
    m[0].rm_so = (regoff_t)from;
    m[0].rm_eo = (regoff_t)line.size();
    const int base = 0;
    if (!s_ || regexec(&s_->re, line.c_str(), 10, m, REG_STARTEND | (from ? REG_NOTBOL : 0))) return false;
#else  // the C library of the helper for Linux. It cannot see what stands before from
    const int base = (int)from;
    if (!s_ || regexec(&s_->re, line.c_str() + from, 10, m, from ? REG_NOTBOL : 0)) return false;
#endif
    groups.clear();
    for (auto& g : m) groups.push_back({g.rm_so < 0 ? -1 : base + (int)g.rm_so, g.rm_eo < 0 ? -1 : base + (int)g.rm_eo});
    return true;
}

bool localTime(std::time_t t, std::tm& out) { return localtime_r(&t, &out); }
bool hearSecret(const std::string& path, const std::function<void()>& ready, const std::function<bool()>& goOn, std::string& secret) {
    if (mkfifo(path.c_str(), 0600)) return false;
    int fd = open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);  // both ends, or it would seem closed until somebody writes
    if (fd < 0) return false;
    ready();
    bool all = false;
    secret.clear();
    while (!all && goOn()) {
        pollfd p{fd, POLLIN, 0};
        if (poll(&p, 1, 300) <= 0) continue;
        char b[4096];
        ssize_t k = read(fd, b, sizeof b);
        if (k > 0) secret.append(b, k);
        all = !secret.empty() && secret.back() == '\0';
    }
    close(fd);
    unlink(path.c_str());
    if (all) secret.pop_back();
    return all;
}
bool tellSecret(const std::string& path, const std::string& secret) {
    int fd = open(path.c_str(), O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st;
    const bool ok = !fstat(fd, &st) && S_ISFIFO(st.st_mode) && write(fd, secret.c_str(), secret.size() + 1) == (ssize_t)secret.size() + 1;
    close(fd);
    return ok;
}
int processId() { return (int)getpid(); }
std::shared_ptr<void> lockFile(const std::string& path) {
    int fd = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) return nullptr;
    if (flock(fd, LOCK_EX | LOCK_NB)) { close(fd); return nullptr; }
    return std::shared_ptr<void>(new int(fd), [](void* p) { close(*(int*)p); delete (int*)p; });
}
bool processRuns(int id) { return id > 0 && (!kill(id, 0) || errno == EPERM); }
bool addCommand(const std::string& program, std::string& message, std::vector<std::string> folders) {
    const std::string name = program.substr(program.rfind('/') + 1);
#ifndef __APPLE__
    // An AppImage is one file, and its insides are gone when it ends. It acts as the command when it is called by its name.
    const char* image = getenv("NIB_IMAGE");
    const std::string target = image && *image ? image : program;
    if (folders.empty()) { folders = {home() + "/.local/bin"}; makeFolders(folders[0]); }
#else
    const std::string target = program;
#endif
    if (program.find("/AppTranslocation/") != std::string::npos || startsWith(program, "/Volumes/")) { message = "Move Nib to the Applications folder first"; return false; }
    if (folders.empty()) {
        folders = {"/opt/homebrew/bin", "/usr/local/bin", home() + "/.local/bin"};
        if (access(folders[0].c_str(), W_OK) && access(folders[1].c_str(), W_OK)) makeFolders(folders[2]);
    }
    for (auto& dir : folders) {
        if (access(dir.c_str(), W_OK)) continue;
        const std::string link = dir + "/" + name;
        std::error_code e;
        if (auto s = std::filesystem::symlink_status(link, e); std::filesystem::exists(s)) {
            // Only a link to a Nib is replaced
            const std::string to = std::filesystem::is_symlink(s) ? std::filesystem::read_symlink(link, e).string() : "";
            const bool ours = sys::kMac ? to.find("Nib.app/Contents/") != std::string::npos : startsWith(lower(to.substr(to.rfind('/') + 1)), "nib");
            if (!ours) { message = link + " is another program, and stays"; return false; }
            std::filesystem::remove(link, e);
        }
        std::filesystem::create_symlink(target, link, e);
        if (e) { message = "Cannot write " + link + ": " + e.message(); return false; }
        message = "Installed " + link;
        if (dir == home() + "/.local/bin") message += ". That folder must be on your PATH.";
        return true;
    }
    message = "No folder for programs can be written to";
    return false;
}

#ifndef __APPLE__
static std::string findBubblewrap() { for (auto* p : {"/usr/bin/bwrap", "/usr/local/bin/bwrap"}) if (!access(p, X_OK)) return p; return ""; }
std::vector<std::string> confined(std::vector<std::string> argv, const std::vector<std::string>& writable) {
    if (!canConfine()) return {};
    std::vector<std::string> with = {findBubblewrap(), "--ro-bind", "/", "/", "--dev", "/dev", "--proc", "/proc", "--unshare-net", "--unshare-pid", "--unshare-ipc", "--die-with-parent"};
    for (auto& w : writable) with.insert(with.end(), {"--bind", w, w});
    with.insert(with.end(), {"--", "/usr/bin/env"});
    argv.insert(argv.begin(), with.begin(), with.end());
    return argv;
}
bool canConfine() {  // Bubblewrap may be there and still not be allowed to do it, so it is tried once
    static const bool can = [] {
        std::string b = findBubblewrap();
        return !b.empty() && !system((b + " --ro-bind / / --dev /dev --proc /proc --unshare-net --unshare-pid /bin/true >/dev/null 2>&1").c_str());
    }();
    return can;
}
#else
std::vector<std::string> confined(std::vector<std::string> argv, const std::vector<std::string>& writable) {
    auto quoted = [](std::string p) { for (size_t i = 0; (i = p.find_first_of("\"\\", i)) != p.npos; i += 2) p.insert(i, "\\"); return "\"" + p + "\""; };
    std::string profile = "(version 1)(allow default)(deny network*)(deny appleevent-send)(deny file-write*)(allow file-write*";
    for (auto& w : writable) profile += " (subpath " + quoted(w) + ")";
    profile += " (literal \"/dev/null\"))";
    argv.insert(argv.begin(), {"/usr/bin/sandbox-exec", "-p", profile, "/usr/bin/env"});
    return argv;
}
bool canConfine() { return true; }
#endif
std::vector<std::string> pythonPrograms(const std::string& v) {
    std::vector<std::string> dirs = {"/opt/homebrew/opt/python@" + v + "/bin", "/usr/local/opt/python@" + v + "/bin", "/Library/Frameworks/Python.framework/Versions/" + v + "/bin"};
    for (auto& [base, prefix] : std::vector<std::pair<std::string, std::string>>{{home() + "/.local/share/uv/python", "cpython-" + v}, {home() + "/.pyenv/versions", v}}) {
        std::vector<std::string> found;
        for (auto& e : entries(base)) if (startsWith(e.name, prefix) && (e.name.size() == prefix.size() || !isdigit((unsigned char)e.name[prefix.size()]))) found.push_back(base + "/" + e.name + "/bin");
        std::sort(found.begin(), found.end());
        dirs.insert(dirs.end(), found.begin(), found.end());
    }
    for (auto& d : dirs) d += "/python" + v;
    dirs.push_back("python" + v);
    return dirs;
}
std::string installHint(const std::string& p) {
#ifndef __APPLE__
    if (p == "clangd" || p == "sbcl") return "Install the package " + p + ", for example: sudo apt install " + p;
    if (p == "llvm") return "Install the package lldb, for example: sudo apt install lldb";
    if (p == "pyright-langserver") return "Run: npm install --global pyright";
    if (p == "ruff") return "Run: pipx install ruff";
    if (p == "digestif") return "Run: tlmgr install digestif";
    if (startsWith(p, "python@")) return "Run: uv python install " + p.substr(7);
    if (p == "latex") return "It comes with TeX Live, for example: sudo apt install texlive-latex-extra";
    return "";
#endif
    if (p == "clangd") return "Run: brew install llvm";
    if (p == "pyright-langserver") return "Run: brew install pyright";
    if (p == "digestif") return "Run: sudo tlmgr install digestif";
    if (p == "ruff" || p == "sbcl" || p == "llvm" || startsWith(p, "python@")) return "Run: brew install " + p;
    if (p == "latex") return "It comes with MacTeX: brew install --cask mactex-no-gui";
    return "";
}
}
