#include "system.h"
#include <copyfile.h>
#include <dirent.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <limits.h>
#include <regex.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include "text.h"

namespace sys {
std::string home() { const char* h = getenv("HOME"); return h ? h : ""; }
std::string cacheFolder() { return home().empty() ? "" : home() + "/Library/Caches/dev.nib.editor"; }
std::string realPath(const std::string& p) { char r[PATH_MAX]; return realpath(p.c_str(), r) ? r : ""; }
std::string tempFolder(const std::string& prefix) {
    const char* t = getenv("TMPDIR");
    std::string dir = std::string(t ? t : "/tmp") + "/" + prefix + "-XXXXXX";
    if (!mkdtemp(dir.data())) return "";
    std::string real = realPath(dir);
    return real.empty() ? dir : real;
}
bool isAbsolute(const std::string& p) { return !p.empty() && p[0] == '/'; }
bool isRoot(const std::string& p) { return p.size() <= 1; }
std::string typed(const std::string& p) { return p; }
std::filesystem::path native(const std::string& p) { return p; }

std::optional<FileInfo> fileInfo(const std::string& p) {
    struct stat st;
    if (stat(p.c_str(), &st)) return {};
    return FileInfo{S_ISDIR(st.st_mode), S_ISREG(st.st_mode), (long long)st.st_size, st.st_mtimespec.tv_sec * 1000000000LL + st.st_mtimespec.tv_nsec};
}
std::vector<Entry> entries(const std::string& folder) {
    std::vector<Entry> r;
    if (DIR* d = opendir(folder.c_str())) {
        while (auto* e = readdir(d)) {
            std::string n = e->d_name;
            if (n != "." && n != "..") r.push_back({n, e->d_type == DT_DIR ? Entry::Folder : e->d_type == DT_REG ? Entry::File : e->d_type == DT_LNK ? Entry::Link : Entry::Other});
        }
        closedir(d);
    }
    return r;
}
bool matches(const std::string& pattern, const std::string& name) { return !fnmatch(pattern.c_str(), name.c_str(), 0); }

bool readFile(const std::string& path, std::string& out, std::string& error) {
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
bool saveFile(const std::string& path, const std::string& out, std::string& error) {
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
bool replaceFile(const std::string& from, const std::string& to) { return !rename(from.c_str(), to.c_str()); }
bool makeFolder(const std::string& p, std::string& error) { return done(mkdir(p.c_str(), 0755), error); }
void makeFolders(const std::string& p) { std::error_code ignored; std::filesystem::create_directories(native(p), ignored); }
bool move(const std::string& from, const std::string& to, std::string& error) { return done(rename(from.c_str(), to.c_str()), error); }
bool duplicate(const std::string& from, const std::string& to, std::string& error) {
    return done(copyfile(from.c_str(), to.c_str(), nullptr, COPYFILE_ALL | COPYFILE_RECURSIVE | COPYFILE_EXCL | COPYFILE_CLONE), error);
}
void removeFile(const std::string& p) { unlink(p.c_str()); }
void removeEmptyFolder(const std::string& p) { rmdir(p.c_str()); }

struct Regex::State { regex_t re; };
Regex::Regex(const std::string& pattern, bool matchCase, std::string& error) : s_(std::make_unique<State>()) {
    if (int rc = regcomp(&s_->re, pattern.c_str(), REG_EXTENDED | REG_ENHANCED | (matchCase ? 0 : REG_ICASE))) {
        char b[200];
        regerror(rc, &s_->re, b, sizeof b);
        error = b;
        s_.reset();
    }
}
Regex::~Regex() { if (s_) regfree(&s_->re); }
bool Regex::find(const std::string& line, size_t from, std::vector<std::pair<int, int>>& groups) const {
    regmatch_t m[10];
    m[0].rm_so = (regoff_t)from;
    m[0].rm_eo = (regoff_t)line.size();
    if (!s_ || regexec(&s_->re, line.c_str(), 10, m, REG_STARTEND | (from ? REG_NOTBOL : 0))) return false;
    groups.clear();
    for (auto& g : m) groups.push_back({(int)g.rm_so, (int)g.rm_eo});
    return true;
}

bool localTime(std::time_t t, std::tm& out) { return localtime_r(&t, &out); }
int processId() { return (int)getpid(); }
bool processRuns(int id) { return id > 0 && (!kill(id, 0) || errno == EPERM); }
bool addCommand(const std::string& program, std::string& message, std::vector<std::string> folders) {
    if (program.find("/AppTranslocation/") != std::string::npos || startsWith(program, "/Volumes/")) { message = "Move Nib to the Applications folder first"; return false; }
    if (folders.empty()) {
        folders = {"/opt/homebrew/bin", "/usr/local/bin", home() + "/.local/bin"};
        if (access(folders[0].c_str(), W_OK) && access(folders[1].c_str(), W_OK)) makeFolders(folders[2]);
    }
    const std::string name = program.substr(program.rfind('/') + 1);
    for (auto& dir : folders) {
        if (access(dir.c_str(), W_OK)) continue;
        const std::string link = dir + "/" + name;
        std::error_code e;
        if (auto s = std::filesystem::symlink_status(link, e); std::filesystem::exists(s)) {
            // Only a link to a Nib is replaced
            if (!std::filesystem::is_symlink(s) || std::filesystem::read_symlink(link, e).string().find("Nib.app/Contents/") == std::string::npos) { message = link + " is another program, and stays"; return false; }
            std::filesystem::remove(link, e);
        }
        std::filesystem::create_symlink(program, link, e);
        if (e) { message = "Cannot write " + link + ": " + e.message(); return false; }
        message = "Installed " + link;
        if (dir == home() + "/.local/bin") message += ". That folder must be on your PATH.";
        return true;
    }
    message = "No folder for programs can be written to";
    return false;
}

std::vector<std::string> confined(std::vector<std::string> argv, const std::vector<std::string>& writable) {
    auto quoted = [](std::string p) { for (size_t i = 0; (i = p.find_first_of("\"\\", i)) != p.npos; i += 2) p.insert(i, "\\"); return "\"" + p + "\""; };
    std::string profile = "(version 1)(allow default)(deny network*)(deny appleevent-send)(deny file-write*)(allow file-write*";
    for (auto& w : writable) profile += " (subpath " + quoted(w) + ")";
    profile += " (literal \"/dev/null\"))";
    argv.insert(argv.begin(), {"/usr/bin/sandbox-exec", "-p", profile, "/usr/bin/env"});
    return argv;
}
bool canConfine() { return true; }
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
    if (p == "clangd") return "Run: brew install llvm";
    if (p == "pyright-langserver") return "Run: brew install pyright";
    if (p == "digestif") return "Run: sudo tlmgr install digestif";
    if (p == "ruff" || p == "sbcl" || startsWith(p, "python@")) return "Run: brew install " + p;
    if (p == "latex") return "It comes with MacTeX: brew install --cask mactex-no-gui";
    return "";
}
}
