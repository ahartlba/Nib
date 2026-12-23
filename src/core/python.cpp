#include "python.h"
#include <dirent.h>
#include <stdlib.h>
#include <algorithm>
#include "config.h"
#include "process.h"
#include "project.h"
#include "text.h"

std::string PythonEnv::signature() const {
    std::string s = version + "|" + interpreter;
    for (auto& p : packages) s += "|" + p;
    return s;
}
std::string pythonVersionIn(const std::string& t) {
    for (size_t i = 0; i + 2 < t.size(); i++) {
        if ((t[i] != '3' && t[i] != '2') || t[i + 1] != '.' || !isdigit((unsigned char)t[i + 2]) || (i && (isdigit((unsigned char)t[i - 1]) || t[i - 1] == '.'))) continue;
        size_t e = i + 2;
        while (e < t.size() && isdigit((unsigned char)t[e])) e++;
        return t.substr(i, e - i);
    }
    return "";
}
static std::vector<std::string> names(const std::string& dir) {
    std::vector<std::string> r;
    if (DIR* d = opendir(dir.c_str())) {
        while (auto* e = readdir(d)) r.push_back(e->d_name);
        closedir(d);
    }
    std::sort(r.begin(), r.end());
    return r;
}
std::string pythonRoot(const std::string& file, const std::string& workspace) {
    std::string top = !workspace.empty() && startsWith(file, workspace + "/") ? workspace : dirName(file);
    for (std::string d = dirName(file); d.size() >= top.size(); d = dirName(d)) {
        for (auto* m : {"/pyrightconfig.json", "/pyproject.toml", "/.venv/pyvenv.cfg", "/venv/pyvenv.cfg", "/.python-version", "/setup.py", "/setup.cfg"}) if (fileExists(d + m)) return d;
        if (d.size() <= 1) break;
    }
    return top;
}
// `key = value` from a small ini or toml file.
static std::string value(const std::string& text, const std::string& key) {
    for (auto& l : split(text, '\n')) {
        size_t eq = l.find('=');
        if (eq != std::string::npos && trim(l.substr(0, eq)) == key) return trim(l.substr(eq + 1));
    }
    return "";
}
static std::string interpreterFor(const std::string& v, const std::string& project) {
    std::string home = getenv("HOME") ? getenv("HOME") : "", exe = "python" + v;
    std::vector<std::string> dirs = {"/opt/homebrew/opt/python@" + v + "/bin", "/usr/local/opt/python@" + v + "/bin", "/Library/Frameworks/Python.framework/Versions/" + v + "/bin"};
    for (auto& [base, prefix] : std::vector<std::pair<std::string, std::string>>{{home + "/.local/share/uv/python", "cpython-" + v}, {home + "/.pyenv/versions", v}})
        for (auto& n : names(base)) if (startsWith(n, prefix) && (n.size() == prefix.size() || !isdigit((unsigned char)n[prefix.size()]))) dirs.push_back(base + "/" + n + "/bin");
    for (auto& d : dirs) if (!findProgram(d + "/" + exe).empty()) return d + "/" + exe;
    std::string p = findProgram(exe);
    // Not one from the project itself, nor a shim that decides by the current folder.
    return p.empty() || startsWith(p, project + "/") || p.find("/shims/") != std::string::npos || p.find("/.venv/") != std::string::npos || p.find("/venv/") != std::string::npos ? "" : p;
}
PythonEnv pythonEnv(const std::string& root) {
    PythonEnv e;
    std::string pin, pinFile, need, needFile, home = getenv("HOME") ? getenv("HOME") : "";
    for (std::string d = root; d.size() > 1 && d != home; d = dirName(d)) {
        if (e.packages.empty()) for (auto* v : {"/.venv", "/venv"}) {
            if (!fileExists(d + v + "/pyvenv.cfg")) continue;
            std::string cfg = readTextFile(d + v + "/pyvenv.cfg"), ver = value(cfg, "version_info");
            if (ver.empty()) ver = value(cfg, "version");
            for (auto& n : names(d + v + "/lib")) if (startsWith(n, "python")) { e.packages.push_back(d + v + "/lib/" + n + "/site-packages"); if (ver.empty()) ver = n; }
            e.version = pythonVersionIn(ver);
            e.source = d + v + "/pyvenv.cfg";
            break;
        }
        if (pin.empty()) if (pin = pythonVersionIn(readTextFile(d + "/.python-version")); !pin.empty()) pinFile = d + "/.python-version";
        if (need.empty()) if (need = pythonVersionIn(value(readTextFile(d + "/pyproject.toml"), "requires-python")); !need.empty()) needFile = d + "/pyproject.toml";
        if (fileExists(d + "/.git")) break;
    }
    if (e.version.empty()) { e.version = pin; e.source = pinFile; }
    if (e.version.empty()) { e.version = need; e.source = needFile; }
    if (!e.version.empty()) e.interpreter = interpreterFor(e.version, root);
    return e;
}
