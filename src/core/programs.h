#pragma once
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

// Runs a function on the main thread. Set once at startup.
extern std::function<void(std::function<void()>)> postMain;

// GUI apps start with a minimal PATH, so common tool folders are searched as well.
std::string findProgram(const std::string& name);
std::vector<std::string> toolEnvironment();

// Leading NAME=value arguments are added to the environment of the program that follows them.

// Child process with piped stdio. Output callbacks run on a reader thread.
class Process {
public:
    using Output = std::function<void(const char*, size_t)>;
    static std::shared_ptr<Process> start(const std::vector<std::string>& argv, const std::string& cwd, Output out, std::function<void(int)> exited, std::string& error, bool withErrors = false);
    ~Process();
    void write(std::string data);  // queued, never blocks the caller
    void closeInput();
    void kill();

private:
    struct State;
    std::shared_ptr<State> s_;
};
// Runs a program to completion on a worker thread, then calls done on the main thread.
// Status -1: did not start, out says why. -2: took too long. withErrors mixes its error messages into out.
void runAsync(std::vector<std::string> argv, std::string cwd, std::string input, std::function<void(int status, std::string out)> done, int timeoutMs = 20000, bool withErrors = false);
