// Decides whether a path is on this computer or on another one.
#include "programs.h"
#include "remote.h"
#include "system.h"
#include "text.h"

namespace sys {
std::string realPath(const std::string& p) { return remote::is(p) ? remote::realPath(p) : here::realPath(p); }
std::optional<FileInfo> fileInfo(const std::string& p) { return remote::is(p) ? remote::fileInfo(p) : here::fileInfo(p); }
std::vector<Entry> entries(const std::string& p) { return remote::is(p) ? remote::entries(p) : here::entries(p); }
bool readFile(const std::string& p, std::string& out, std::string& error) { return remote::is(p) ? remote::readFile(p, out, error) : here::readFile(p, out, error); }
bool saveFile(const std::string& p, const std::string& text, std::string& error) { return remote::is(p) ? remote::saveFile(p, text, error) : here::saveFile(p, text, error); }
bool makeFolder(const std::string& p, std::string& error) { return remote::is(p) ? remote::change("make", p, "", error) : here::makeFolder(p, error); }
void makeFolders(const std::string& p) { std::string ignored; if (remote::is(p)) remote::change("makeAll", p, "", ignored); else here::makeFolders(p); }
void removeFile(const std::string& p) { std::string ignored; if (remote::is(p)) remote::change("remove", p, "", ignored); else here::removeFile(p); }
void removeEmptyFolder(const std::string& p) { std::string ignored; if (remote::is(p)) remote::change("removeFolder", p, "", ignored); else here::removeEmptyFolder(p); }
bool isAbsolute(const std::string& p) { return remote::is(p) || here::isAbsolute(p); }
bool isRoot(const std::string& p) {
    if (!remote::is(p)) return here::isRoot(p);
    const std::string in = remote::inner(p);
    return in.size() <= 1 || (in.size() <= 3 && in[1] == ':');
}
std::string typed(const std::string& p) { return remote::is(p) ? p : here::typed(p); }

static bool together(const std::string& a, const std::string& b) { return remote::is(a) == remote::is(b) && remote::host(a) == remote::host(b); }
bool replaceFile(const std::string& from, const std::string& to) {
    std::string ignored;
    return together(from, to) && (remote::is(from) ? remote::change("replace", from, to, ignored) : here::replaceFile(from, to));
}
// From one computer to another, piece by piece. The caller waits for it, so it must not be much.
static bool carry(const std::string& from, const std::string& to, int& files, long long& bytes, std::string& error) {
    auto f = fileInfo(from);
    if (!f) { error = "it is not there"; return false; }
    if (f->folder) {
        if (!makeFolder(to, error)) return false;
        for (auto& e : entries(from)) if (e.kind != Entry::Other && !carry(from + "/" + e.name, to + "/" + e.name, files, bytes, error)) return false;
        return true;
    }
    std::string text;
    if (++files > 500 || (bytes += f->size) > 200 << 20) { error = "that is too much to copy between computers at once"; return false; }
    return readFile(from, text, error) && saveFile(to, text, error);
}
bool duplicate(const std::string& from, const std::string& to, std::string& error) {
    if (together(from, to)) return remote::is(from) ? remote::change("copy", from, to, error) : here::duplicate(from, to, error);
    if (fileInfo(to)) { error = "it is there already"; return false; }
    int files = 0;
    long long bytes = 0;
    return carry(from, to, files, bytes, error);
}
bool move(const std::string& from, const std::string& to, std::string& error) {
    if (!together(from, to)) { error = "it is on another computer. Copy it instead"; return false; }
    return remote::is(from) ? remote::change("move", from, to, error) : here::move(from, to, error);
}
}

std::shared_ptr<Process> Process::start(const std::vector<std::string>& argv, const std::string& cwd, Output out, std::function<void(int)> exited, std::string& error, bool withErrors) {
    return remote::is(cwd) ? remote::start(argv, cwd, std::move(out), std::move(exited), error, withErrors) : startHere(argv, cwd, std::move(out), std::move(exited), error, withErrors);
}
std::shared_ptr<Shell> Shell::start(const Options& o, Output out, std::function<void()> ended, std::string& error) {
    return remote::is(o.cwd) ? remote::shell(o, std::move(out), std::move(ended), error) : startHere(o, std::move(out), std::move(ended), error);
}
void runAsync(std::vector<std::string> argv, std::string cwd, std::string input, std::function<void(int, std::string)> done, int timeoutMs, bool withErrors) {
    if (remote::is(cwd)) remote::run(std::move(argv), std::move(cwd), std::move(input), std::move(done), timeoutMs, withErrors);
    else runHere(std::move(argv), std::move(cwd), std::move(input), std::move(done), timeoutMs, withErrors);
}
