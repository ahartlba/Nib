#include "desktop.h"
#include <fcntl.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <thread>
#include "paths.h"
#include "programs.h"
#include "text.h"

static std::string escaped(const std::string& p) {
    std::string r;
    char b[4];
    for (unsigned char c : p) if (isalnum(c) || strchr("/-_.~", c)) r += (char)c; else { snprintf(b, sizeof b, "%%%02X", c); r += b; }
    return r;
}

namespace desktop {
bool start(const std::vector<std::string>& args) {
    if (args.empty()) return false;
    std::string program = findProgram(args[0]);
    if (program.empty()) return false;
    std::vector<char*> argv, env;
    for (auto& a : args) argv.push_back((char*)a.c_str());
    argv.push_back(nullptr);
    auto all = toolEnvironment();
    for (auto& e : all) env.push_back(e.data());
    env.push_back(nullptr);
    posix_spawn_file_actions_t f;
    posix_spawn_file_actions_init(&f);
    posix_spawn_file_actions_addopen(&f, 0, "/dev/null", O_RDONLY, 0);
    for (int i : {1, 2}) posix_spawn_file_actions_addopen(&f, i, "/dev/null", O_WRONLY, 0);
#ifdef __GLIBC__
    posix_spawn_file_actions_addclosefrom_np(&f, 3);
#endif
    posix_spawnattr_t at;
    posix_spawnattr_init(&at);
    posix_spawnattr_setflags(&at, POSIX_SPAWN_SETSID);
    pid_t pid = 0;
    const bool ok = !posix_spawn(&pid, program.c_str(), &f, &at, argv.data(), env.data());
    posix_spawn_file_actions_destroy(&f);
    posix_spawnattr_destroy(&at);
    if (ok) std::thread([pid] { int s; while (waitpid(pid, &s, 0) < 0 && errno == EINTR) {} }).detach();
    return ok;
}
void reveal(const std::string& path) {
    const std::string dir = path.substr(0, std::max<size_t>(1, path.rfind('/')));
    runAsync({"dbus-send", "--session", "--print-reply", "--dest=org.freedesktop.FileManager1", "--type=method_call", "/org/freedesktop/FileManager1", "org.freedesktop.FileManager1.ShowItems", "array:string:file://" + escaped(path), "string:"},
             "", "", [dir](int code, std::string) { if (code) start({"xdg-open", dir}); }, 5000);
}
bool trash(const std::string& path) {
    struct stat file, home;
    if (lstat(path.c_str(), &file)) return false;
    std::string base = paths::under("XDG_DATA_HOME", "/.local/share"), can = base + "/Trash", listed = path;
    sys::makeFolders(can);
    if (stat(can.c_str(), &home) || home.st_dev != file.st_dev) {
        // Another disk has a trash can of its own, at its top
        std::string top = path.substr(0, path.rfind('/'));
        struct stat above;
        while (top.size() > 1) {
            std::string up = top.substr(0, std::max<size_t>(1, top.rfind('/')));
            if (stat(up.c_str(), &above) || above.st_dev != file.st_dev) break;
            top = up;
        }
        const std::string id = std::to_string(getuid());
        struct stat shared;
        const bool safe = !lstat((top + "/.Trash").c_str(), &shared) && S_ISDIR(shared.st_mode) && (shared.st_mode & S_ISVTX);
        can = safe ? top + "/.Trash/" + id : top + "/.Trash-" + id;
        if (mkdir(can.c_str(), 0700) && errno != EEXIST) return false;
        if (startsWith(path, top + "/")) listed = path.substr(top.size() + 1);
    }
    for (auto* d : {"/files", "/info"}) if (mkdir((can + d).c_str(), 0700) && errno != EEXIST) return false;
    const std::string name = path.substr(path.rfind('/') + 1);
    char when[40];
    std::tm now{};
    sys::localTime(std::time(nullptr), now);
    strftime(when, sizeof when, "%Y-%m-%dT%H:%M:%S", &now);
    const std::string note = "[Trash Info]\nPath=" + escaped(listed) + "\nDeletionDate=" + when + "\n";
    for (int n = 1; n < 10000; n++) {
        const std::string as = n == 1 ? name : name + "." + std::to_string(n), info = can + "/info/" + as + ".trashinfo", to = can + "/files/" + as;
        int fd = open(info.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);  // takes the name for this file
        if (fd < 0) { if (errno == EEXIST) continue; return false; }
        const bool wrote = write(fd, note.data(), note.size()) == (ssize_t)note.size();
        struct stat there;
        const bool taken = !lstat(to.c_str(), &there), ok = !close(fd) && wrote && !taken && !rename(path.c_str(), to.c_str());
        if (ok) return true;
        unlink(info.c_str());
        if (!taken) return false;
    }
    return false;
}
}
