#pragma once
#include <string>
#include <utility>
#include <vector>

// How the nib command hands files to a window that is open. Every window has a folder named after its process, and takes
// the requests that appear in it. While someone waits for the files to be closed, the request stays there as "*.open".
struct Request {
    std::vector<std::string> paths;  // as openPath takes them
    bool wait = false;
    bool front = false;  // comes from outside of the window, which should come to the front
};
class Inbox {
public:
    explicit Inbox(const std::string& stateDir);
    ~Inbox();
    Inbox(const Inbox&) = delete;
    Inbox& operator=(const Inbox&) = delete;
    const std::string& folder() const { return folder_; }
    void used();  // this window was used last
    std::vector<std::pair<std::string, Request>> take();  // with a name for done()
    void done(const std::string& name);

    // For the command
    static std::vector<std::string> all(const std::string& stateDir);  // of the open windows, the one used last first
    static bool alive(const std::string& folder);
    static std::string post(const std::string& folder, const Request& q, std::string& error);  // the file without its ending, or ""
private:
    void remove(const std::string& file);
    std::string folder_;
    std::vector<std::string> gone_;  // files that could not be removed yet
};
