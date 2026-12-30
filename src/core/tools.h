#pragma once
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>
#include "json.h"

// What languages, tests and the debugger need to know about the computer a project is on. `at` is any path there. For
// another computer the helper over there finds it out, and the answers have paths like those of remote.h.
std::string systemOf(const std::string& at);       // "macos", "linux" or "windows"
std::string homeOf(const std::string& at);
std::string findTool(const std::string& at, const std::vector<std::string>& names);  // the first of these programs that is there, or ""
std::string findPython(const std::string& project, const std::string& version);      // an interpreter of that version outside the project, or ""
std::string toolHint(const std::string& at, const std::string& name);                // as sys::installHint
std::string workFolder(const std::string& at, const std::string& prefix);            // new and private, or ""
void dropFolder(const std::string& path);                                            // such a folder, with everything in it
// The settings may name a program by its place on this computer. Elsewhere it goes by its name.
std::vector<std::string> toolFor(const std::string& at, std::vector<std::string> command);
// The full path of a file that a program run in root names
std::string besides(const std::string& root, const std::string& file);

std::vector<std::string> builtPrograms(const std::string& root);  // in the build folders of a project

struct FoundTest { std::string name; int line; };
struct TestPlaces {
    struct File { std::string path; std::vector<FoundTest> tests; };
    std::vector<File> python;
    std::vector<std::string> builds;  // folders CTest knows
};
bool isTestFile(const std::string& name);
std::vector<FoundTest> pythonTests(const std::string& text);
std::optional<TestPlaces> findTests(const std::string& root, const std::vector<std::string>& skip);  // nothing without a connection

struct LispDefinition { std::string name, form, path; int line, column; };  // path: relative to root
bool isLispFile(const std::string& name);
// Those whose names match. open: texts that take the place of a file's
std::vector<LispDefinition> lispDefinitions(const std::string& root, const std::vector<std::string>& files, const std::map<std::string, std::string>& open, const std::string& want);

// Runs a program on texts nobody has looked at yet: without a network, and with nowhere to write but a folder that is
// deleted afterwards. The files are put there first. {box} in an argument stands for the folder.
// Status -1: the program is not there. -2: it took too long. -3: this system cannot keep it in. -4: there is no room for the folder.
void runBoxed(const std::string& at, std::vector<std::string> argv, std::vector<std::pair<std::string, std::string>> files, std::function<void(int status, std::string out)> done, int timeoutMs);

// The other side of these, in the helper
Json answerTool(const Json& q);
