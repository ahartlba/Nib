#include "commands.h"
#include <algorithm>
#include <cctype>
#include <cstring>
#include "system.h"
#include "text.h"

std::map<std::string, SlashLines> defaultSlashCommands() {
    return {
        {"run", {{"python", "${python} ${file}"}, {"*.ipynb", ">notebook.execute"}, {"commonlisp", "sbcl --script ${file}"}, {"shellscript", "bash ${file}"}, {"javascript", "node ${file}"}, {"go", "go run ${file}"}, {"latex", "latexmk -pdf -cd ${file}"}}},
        {"lint", {{"python", "ruff check ${file}", {{"--fix", "Repair what is safe to repair"}, {"--unsafe-fixes", "With --fix, also repairs that can change what the code does"}, {"--diff", "Show the repairs without making them"}, {"--select=", "Only these rules, such as E,F"}, {"--ignore=", "Without these rules"}, {"--watch", "Check again after every change"}}}, {"latex", "chktex ${file}"}}},
        {"format", {{"python", "ruff format ${file}", {{"--diff", "Show the changes without making them"}, {"--check", "Only say whether something would change"}, {"--line-length=", "The longest line, such as 100"}}}}},
    };
}
bool isFilePattern(const std::string& k) { return k.find_first_of("*?./[") != std::string::npos; }
const SlashLine* slashLine(const SlashLines& lines, const std::string& path, const std::string& relative, const std::string& language) {
    const SlashLine *best = nullptr, *byLanguage = nullptr, *any = nullptr;
    size_t length = 0;
    std::string name = path.substr(path.rfind('/') + 1);
    for (auto& line : lines) {
        auto& key = line.key;
        if (key == "*") any = &line;
        else if (!isFilePattern(key)) { if (!language.empty() && key == language) byLanguage = &line; }
        else if (!path.empty() && key.size() > length && sys::matches(key, key.find('/') == std::string::npos ? name : relative)) { best = &line; length = key.size(); }
    }
    return best ? best : byLanguage ? byLanguage : any;
}

ShellKind shellKind(const std::string& program) {
    std::string n = lower(program.substr(program.find_last_of("/\\") + 1));
    if (endsWith(n, ".exe")) n.resize(n.size() - 4);
    return n == "fish" ? ShellKind::Fish : n == "pwsh" || n == "powershell" ? ShellKind::PowerShell : n == "cmd" ? ShellKind::Cmd : ShellKind::Posix;
}
static bool plain(const std::string& s) {
    return !s.empty() && s[0] != '-' && std::all_of(s.begin(), s.end(), [](unsigned char c) { return c < 0x80 && (isalnum(c) || strchr("_/.-:", c)); });
}
// PowerShell also ends a string at typographic quotes: U+2018 to U+201B, and U+201C to U+201E.
static std::string powerEscaped(const std::string& s, char quote) {
    std::string r;
    for (size_t i = 0; i < s.size(); i++) {
        unsigned char last = i + 2 < s.size() && s[i] == '\xE2' && s[i + 1] == '\x80' ? s[i + 2] : 0;
        bool wide = quote == '\'' ? last >= 0x98 && last <= 0x9B : last >= 0x9C && last <= 0x9E;
        std::string c = wide ? s.substr(i, 3) : s.substr(i, 1);
        if (quote == '\'') r += wide || c == "'" ? c + c : c;
        else r += wide || c == "\"" || c == "$" || c == "`" ? "`" + c : c;
        i += c.size() - 1;
    }
    return r;
}
static std::string quoted(const std::string& s, ShellKind shell) {
    if (shell == ShellKind::PowerShell) return "'" + powerEscaped(s, '\'') + "'";
    if (shell == ShellKind::Cmd) return "\"" + s + "\"";
    std::string r = "'";
    for (char c : s) r += c == '\'' ? std::string("'\\''") : c == '\\' && shell == ShellKind::Fish ? std::string("\\\\") : std::string(1, c);
    return r + "'";
}
std::string expandLine(const std::string& line, const std::map<std::string, std::string>& values, const std::string& args, ShellKind shell) {
    std::string r;
    char in = 0;           // the quote we are in
    bool command = true;   // the next word names a program
    bool placed = false;
    for (size_t i = 0; i < line.size(); i++) {
        char c = line[i];
        size_t end = c == '$' && i + 1 < line.size() && line[i + 1] == '{' ? line.find('}', i) : std::string::npos;
        if (end != std::string::npos) {
            std::string name = line.substr(i + 2, end - i - 2);
            auto it = values.find(name);
            if (name == "args") { r += args; placed = true; i = end; command = false; continue; }
            if (it != values.end()) {
                std::string v = it->second;
                for (unsigned char x : v) if (x < 0x20 || x == 0x7F) return "";
                if (shell == ShellKind::Cmd) std::replace(v.begin(), v.end(), '/', '\\');
                if (plain(shell == ShellKind::Cmd ? it->second : v)) r += v;
                else if (shell == ShellKind::PowerShell) r += in ? powerEscaped(v, in) : (command ? "& " : "") + quoted(v, shell);
                else if (shell == ShellKind::Cmd) r += in ? v : quoted(v, shell);
                else r += in ? in + quoted(v, shell) + in : quoted(v, shell);  // out of the quotes and in again
                i = end;
                command = false;
                continue;
            }
        }
        r += c;
        char escape = shell == ShellKind::PowerShell ? '`' : shell == ShellKind::Cmd ? '^' : '\\';
        if (c == escape && in != '\'' && i + 1 < line.size()) { r += line[++i]; command = false; continue; }
        if (in) { if (c == in) in = 0; }
        else if (c == '"' || (c == '\'' && shell != ShellKind::Cmd)) { in = c; command = false; }
        else if (strchr(";|&\n(", c)) command = true;
        else if (c != ' ' && c != '\t') command = false;
    }
    if (!placed && !args.empty()) r += " " + args;
    return r;
}
bool usesFile(const std::string& line) { return line.find("${file") != std::string::npos || line.find("${relativeFile") != std::string::npos; }
