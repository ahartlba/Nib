#pragma once
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include "json.h"
#include "programs.h"
#include "system.h"

// Files and programs on other computers, reached with ssh. Everything that takes a path takes these as well:
//     nib-ssh://host/home/me/project/main.py
// The functions of sys:: and those that start programs look at the path and ask the helper over there, a small program
// Nib brings along and talks to. What folders contain is remembered here, and the helper tells when that changes, so
// looking at files that were seen before does not wait for the network.
struct SearchHit;
struct SearchJob;
struct FindOptions;

namespace remote {
bool is(const std::string& path);
std::string host(const std::string& path);                             // as given to ssh: [user@]name[:port]
std::string inner(const std::string& path);                            // what the other computer calls it; others stay as they are
std::string outer(const std::string& host, const std::string& path);   // and back
// Containers of Docker are hosts as well, called container=name and reached with "docker exec" in place of ssh.
std::string container(const std::string& host);                        // its name, or "" for a computer
std::string ofContainer(const std::string& name);                      // and back
std::string shown(const std::string& host);                            // what to call it in front of people
bool validHost(const std::string& host);                               // nothing ssh could take for an option
// What people write, [user@]name[:port][:folder] or ssh://name/folder, as a path, or "" if it is none. The home folder over
// there is not known before there is a connection: such a path starts with /~, and is /? where no folder was given.
std::string typedAddress(const std::string& text);

struct About { std::string system, home, user, shell; };  // system as sys::kSystem. shell: the name of the usual one
enum class State { Off, Connecting, On, Lost };  // Lost: it was there, and what is known of its folders stays
State state(const std::string& host);
About about(const std::string& host);

struct Question {
    enum Kind { Install, Secret, Confirm } kind;  // Install: whether the helper may be put there
    std::string text;
};
struct Options {
    std::string program = "ssh";
    std::vector<std::string> arguments = {};
    std::string user;                          // containers only: who to be there, and what to add to the environment
    std::vector<std::string> variables = {};
    std::string helpers;                       // the folder with the helpers
    std::string ask;                           // the nib command, which hands on what ssh asks for
    bool windows = false;                      // it was Windows the last time
    bool quiet = false;                        // nobody asked for this attempt, so ssh asks nothing and fails instead
    std::function<void(const Question&, std::function<void(std::optional<std::string>)>)> question;  // nothing: no
    std::function<void()> lost;                // a connection that was there has ended
};
// All of these call back on the main thread. Why is empty if it worked, or if the person called it off. After a connection
// was lost, what is known of the folders stays until there is a new one. A quiet attempt makes way for another.
void connect(const std::string& host, Options o, std::function<void(bool ok, std::string why)> done);
void disconnect(const std::string& host);
bool refused(const std::string& why);  // ssh was let in nowhere, which trying again does not change

// Reads files, and what folders contain, without holding up the caller. After that the same is at hand.
void warm(std::vector<std::string> paths, std::function<void()> done);
bool known(const std::string& path);              // looking at this folder or file does not wait
bool look(const std::string& folder, std::string& error);  // again, now
void onChange(std::function<void()> f);           // something in a folder that was looked at is different. On the main thread
bool erase(const std::string& path, std::string& error);  // also folders. There is no trash
bool answers(const std::string& host, std::string& error);  // false, and why, if it is of no use to ask

// For tools.cpp: a question to the helper, which waits for the answer, and programs that must do no harm
bool question(const std::string& at, Json q, Json& answer, std::string& error);
void box(const std::string& at, std::vector<std::string> argv, const std::vector<std::pair<std::string, std::string>>& files, std::function<void(int, std::string)> done, int timeoutMs);
std::vector<std::string> innerArguments(const std::string& host, std::vector<std::string> argv);  // paths among them, as the program over there knows them

// Behind sys::, Process, Shell, runAsync and indexFiles
std::optional<sys::FileInfo> fileInfo(const std::string& path);
std::vector<sys::Entry> entries(const std::string& folder);
std::string realPath(const std::string& path);
bool readFile(const std::string& path, std::string& out, std::string& error);
bool saveFile(const std::string& path, const std::string& text, std::string& error);
bool change(const char* op, const std::string& path, const std::string& to, std::string& error);  // "make", "makeAll", "move", "copy", "replace", "remove", "removeFolder"
std::shared_ptr<Process> start(const std::vector<std::string>& argv, const std::string& cwd, Output out, std::function<void(int)> exited, std::string& error, bool withErrors);
std::shared_ptr<Shell> shell(const Shell::Options& o, Output out, std::function<void()> ended, std::string& error);
void run(std::vector<std::string> argv, std::string cwd, std::string input, std::function<void(int, std::string)> done, int timeoutMs, bool withErrors);
// In the files over there that index told of last. Those in open are searched here, if they are among files.
std::shared_ptr<SearchJob> search(const std::string& root, const std::vector<std::string>& files, const std::string& query, const FindOptions& opt,
                                  std::function<void(std::vector<SearchHit>, bool)> batch, int limit, const std::map<std::string, std::string>& open);
void index(const std::string& root, std::vector<std::string> exclude, std::function<void(std::vector<std::string>)> done);  // only what is new comes over
}
