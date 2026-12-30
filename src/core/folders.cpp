// Folders and what is in them: the part of project.h that the helper for other computers needs too.
#include <algorithm>
#include <thread>
#include "programs.h"
#include "project.h"
#include "remote.h"
#include "system.h"
#include "text.h"

bool isDir(const std::string& p) { auto f = sys::fileInfo(p); return f && f->folder; }
bool fileExists(const std::string& p) { return sys::fileInfo(p).has_value(); }
std::string nameOf(const std::string& p) { return p.substr(p.rfind('/') + 1); }
bool dirExists(const std::string& p) { return isDir(p); }
std::string dirName(const std::string& p) {
    if (remote::is(p) && sys::isRoot(p)) return p;
    size_t s = p.rfind('/');
    if (s == std::string::npos) return ".";
    return s && p[s - 1] != ':' ? p.substr(0, s) : p.substr(0, s + 1);  // the top is "/" or "C:/"
}
std::string absolutePath(const std::string& p) {
    if (auto r = sys::realPath(p); !r.empty()) return r;
    if (auto r = sys::realPath(dirName(p)); !r.empty()) return r + (r.back() == '/' ? "" : "/") + p.substr(p.rfind('/') + 1);
    return p;
}
bool excluded(const std::string& name, const std::vector<std::string>& patterns) {
    for (auto& p : patterns) if (sys::matches(p, name)) return true;
    return false;
}
std::vector<FileEntry> listDir(const std::string& path) {
    std::vector<FileEntry> v;
    for (auto& e : sys::entries(path)) {
        if (e.name == ".git" || e.name == ".DS_Store" || (sys::kWindows && lower(e.name) == "desktop.ini")) continue;
        v.push_back({e.name, e.kind == sys::Entry::Folder || (e.kind == sys::Entry::Link && isDir(path + "/" + e.name))});
    }
    std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.dir != b.dir ? a.dir : lower(a.name) < lower(b.name); });
    return v;
}
static void walk(const std::string& root, const std::string& rel, const std::vector<std::string>& ex, std::vector<std::string>& out, int depth) {
    if (depth > 24 || out.size() > 200000) return;
    std::vector<std::string> dirs;
    for (auto& e : sys::entries(root + "/" + rel)) {
        if (excluded(e.name, ex)) continue;
        std::string r = rel.empty() ? e.name : rel + "/" + e.name;
        if (e.kind == sys::Entry::Folder) dirs.push_back(r);  // links to folders are skipped, which also avoids cycles
        else if (e.kind == sys::Entry::File) out.push_back(r);
    }
    for (auto& r : dirs) walk(root, r, ex, out, depth + 1);
}
void indexFiles(const std::string& root, std::vector<std::string> ex, std::function<void(std::vector<std::string>)> done) {
    if (remote::is(root)) return remote::index(root, std::move(ex), std::move(done));
    auto finish = [done](std::vector<std::string> f) { std::sort(f.begin(), f.end()); done(std::move(f)); };
    auto plain = [=] {
        std::thread([=] {
            std::vector<std::string> f;
            walk(root, "", ex, f, 0);
            postMain([f = std::move(f), finish]() mutable { finish(std::move(f)); });
        }).detach();
    };
    runAsync({"git", "-c", "core.fsmonitor=false", "ls-files", "-z", "-c", "-o", "--exclude-standard"}, root, "", [=](int st, std::string out) {
        if (st) return plain();
        std::vector<std::string> f;
        for (auto& p : split(out, '\0')) {
            if (p.empty()) continue;
            bool skip = false;
            for (auto& part : split(p, '/')) skip |= excluded(part, ex);
            if (!skip && !isDir(root + "/" + p)) f.push_back(p);
        }
        f.erase(std::unique(f.begin(), f.end()), f.end());
        finish(std::move(f));
    });
}
