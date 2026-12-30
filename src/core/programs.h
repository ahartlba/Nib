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

// All programs run on the computer that cwd is on, see remote.h. The functions with Here in their name know this one only.
using Output = std::function<void(const char*, size_t)>;

// Child process with piped stdio. Output callbacks run on a reader thread. It is killed with the last pointer to it.
class Process {
public:
    virtual ~Process() = default;
    virtual void write(std::string data) = 0;  // queued, never blocks the caller
    virtual void closeInput() = 0;
    virtual void kill() = 0;
    static std::shared_ptr<Process> start(const std::vector<std::string>& argv, const std::string& cwd, Output out, std::function<void(int)> exited, std::string& error, bool withErrors = false);
    static std::shared_ptr<Process> startHere(const std::vector<std::string>& argv, const std::string& cwd, Output out, std::function<void(int)> exited, std::string& error, bool withErrors = false);
};

// A shell on a pseudo terminal, ended with the last pointer to it. The callbacks run on a reader thread. While out waits,
// the programs in the shell do too.
class Shell {
public:
    virtual ~Shell() = default;
    virtual void write(const std::string& text) = 0;
    virtual void resize(int cols, int rows) = 0;
    virtual bool busy() const = 0;  // a program runs in it
    std::string name;
    struct Options {
        std::string program, cwd;  // program: empty for the usual one
        int cols = 80, rows = 24;
        std::vector<std::string> variables = {};  // NAME=value
        std::string commands = {};                // a folder for the front of the PATH
    };
    static std::shared_ptr<Shell> start(const Options& o, Output out, std::function<void()> ended, std::string& error);
    static std::shared_ptr<Shell> startHere(const Options& o, Output out, std::function<void()> ended, std::string& error);
};
std::string shellName();  // of the usual one here
// Runs a program to completion on a worker thread, then calls done on the main thread.
// Status -1: did not start, out says why. -2: took too long. withErrors mixes its error messages into out.
void runAsync(std::vector<std::string> argv, std::string cwd, std::string input, std::function<void(int status, std::string out)> done, int timeoutMs = 20000, bool withErrors = false);
void runHere(std::vector<std::string> argv, std::string cwd, std::string input, std::function<void(int status, std::string out)> done, int timeoutMs = 20000, bool withErrors = false);
