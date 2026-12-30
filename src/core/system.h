#pragma once
#include <ctime>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// What Nib needs from the operating system besides a window. src/posix is for macOS and Linux, src/win for Windows.
// Paths are UTF-8 and use "/" everywhere. Functions that can fail return false and say why in plain words.
namespace sys {
#ifdef _WIN32
constexpr bool kWindows = true, kMac = false;
constexpr const char* kSystem = "windows";
#else
constexpr bool kWindows = false;
#ifdef __APPLE__
constexpr bool kMac = true;
constexpr const char* kSystem = "macos";
#else
constexpr bool kMac = false;
constexpr const char* kSystem = "linux";
#endif
#endif

// Where kMac is false, shortcuts are made with Ctrl, and the menus are behind a button in the window.
std::string home();                                   // the user's folder, or ""
std::string cacheFolder();                            // for files that can be made again
std::string tempFolder(const std::string& prefix);    // a new private folder, or ""
std::string realPath(const std::string& path);        // links resolved, or "" if it does not exist
bool isAbsolute(const std::string& path);
bool isRoot(const std::string& folder);                // nothing is above it
std::string typed(const std::string& path);            // a path as people write it here, with "/"
std::filesystem::path native(const std::string& path);  // for the standard library's file functions

struct FileInfo { bool folder = false, regular = false; long long size = 0, modified = 0; };  // modified in nanoseconds
std::optional<FileInfo> fileInfo(const std::string& path);  // follows links
struct Entry { std::string name; enum Kind { File, Folder, Link, Other } kind; };
std::vector<Entry> entries(const std::string& folder);  // in no particular order
bool matches(const std::string& pattern, const std::string& name);  // * and ? within a name

bool readFile(const std::string& path, std::string& out, std::string& error);  // regular files up to 1 GB
bool saveFile(const std::string& path, const std::string& text, std::string& error);  // all or nothing, keeps permissions and links
bool replaceFile(const std::string& from, const std::string& to);
bool makeFolder(const std::string& path, std::string& error);
void makeFolders(const std::string& path);  // with the ones above it, where missing
bool move(const std::string& from, const std::string& to, std::string& error);
bool duplicate(const std::string& from, const std::string& to, std::string& error);  // files and folders; never overwrites
void removeFile(const std::string& path);
void removeEmptyFolder(const std::string& path);

// The same for this computer only. The functions above also take paths on another one, see remote.h.
namespace here {
std::string realPath(const std::string& path);
std::optional<FileInfo> fileInfo(const std::string& path);
std::vector<Entry> entries(const std::string& folder);
bool readFile(const std::string& path, std::string& out, std::string& error);
bool saveFile(const std::string& path, const std::string& text, std::string& error);
bool replaceFile(const std::string& from, const std::string& to);
bool makeFolder(const std::string& path, std::string& error);
void makeFolders(const std::string& path);
bool move(const std::string& from, const std::string& to, std::string& error);
bool duplicate(const std::string& from, const std::string& to, std::string& error);
void removeFile(const std::string& path);
void removeEmptyFolder(const std::string& path);
bool isAbsolute(const std::string& path);
bool isRoot(const std::string& folder);
std::string typed(const std::string& path);
}

// A regular expression with the system's matcher: extended syntax plus \d \w \s \b. Not safe to share between threads.
class Regex {
public:
    Regex(const std::string& pattern, bool matchCase, std::string& error);  // error stays empty if it is valid
    ~Regex();
    Regex(const Regex&) = delete;
    Regex& operator=(const Regex&) = delete;
    // The first match at or after from, with up to nine groups as start and end; unused ones are -1.
    bool find(const std::string& line, size_t from, std::vector<std::pair<int, int>>& groups) const;
private:
    struct State;
    std::unique_ptr<State> s_;
};

// Loads a library while Nib runs. Null, and why, if that fails. It stays loaded.
void* openLibrary(const std::string& path, std::string& error);
void* symbol(void* library, const char* name);

bool localTime(std::time_t t, std::tm& out);
// Held until the last copy is gone, also when the process ends in any way. Null while somebody else has it.
std::shared_ptr<void> lockFile(const std::string& path);
// Hands a short secret from one program to another on this computer, without a file that holds it. The one who waits calls
// ready once it listens, and gives up when goOn says no.
bool hearSecret(const std::string& path, const std::function<void()>& ready, const std::function<bool()>& goOn, std::string& secret);
bool tellSecret(const std::string& path, const std::string& secret);
int processId();
bool processRuns(int id);
// Makes a program known to every terminal. Says what was done, or why not. Folders: where a link may go, for tests.
bool addCommand(const std::string& program, std::string& message, std::vector<std::string> folders = {});

// The command, set up so that it has no network and writes only inside these folders. Empty if the system cannot do that.
std::vector<std::string> confined(std::vector<std::string> argv, const std::vector<std::string>& writable);
bool canConfine();
constexpr bool kPdf = kMac;  // the window can draw PDFs, which previews of LaTeX need
std::vector<std::string> pythonPrograms(const std::string& version);  // where an interpreter of this version may be, best first
std::string installHint(const std::string& program);  // how to get it, as a sentence, or ""
}
