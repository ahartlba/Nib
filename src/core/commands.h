#pragma once
#include <map>
#include <string>
#include <utility>
#include <vector>

// Commands of the user, typed as /name in the palette. What they do depends on the file:
// each has lines for patterns such as "*.test.py", for languages, and "*" for everything.
struct SlashLine {
    std::string key, line;
    std::vector<std::pair<std::string, std::string>> flags = {};  // suggested while typing, each with a note. Any other can be typed too
};
using SlashLines = std::vector<SlashLine>;
std::map<std::string, SlashLines> defaultSlashCommands();
bool isFilePattern(const std::string& key);  // otherwise it names a language
// The line for a file, or null. The longest pattern wins, then the language, then "*".
const SlashLine* slashLine(const SlashLines& lines, const std::string& path, const std::string& relative, const std::string& language);

enum class ShellKind { Posix, Fish, PowerShell, Cmd };
ShellKind shellKind(const std::string& program);
// Puts values in place of ${name}, quoted so that the shell takes each one as plain text, also inside quotes.
// Unknown names stay, they may be variables of the shell. ${args} is put in as typed, or added at the end.
// Empty when a value cannot be typed into a terminal.
std::string expandLine(const std::string& line, const std::map<std::string, std::string>& values, const std::string& args, ShellKind shell);
bool usesFile(const std::string& line);
