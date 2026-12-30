#include "python.h"
#include <algorithm>
#include "config.h"
#include "programs.h"
#include "remote.h"
#include "project.h"
#include "system.h"
#include "text.h"
#include "tools.h"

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
    for (auto& e : sys::entries(dir)) r.push_back(e.name);
    std::sort(r.begin(), r.end());
    return r;
}
std::string pythonRoot(const std::string& file, const std::string& workspace) {
    std::string top = !workspace.empty() && startsWith(file, workspace + "/") ? workspace : dirName(file);
    for (std::string d = dirName(file); d.size() >= top.size(); d = dirName(d)) {
        for (auto* m : {"/pyrightconfig.json", "/pyproject.toml", "/.venv/pyvenv.cfg", "/venv/pyvenv.cfg", "/.python-version", "/setup.py", "/setup.cfg"}) if (fileExists(d + m)) return d;
        if (sys::isRoot(d)) break;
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
PythonEnv pythonEnv(const std::string& root) {
    PythonEnv e;
    std::string pin, pinFile, need, needFile, home = homeOf(root);
    for (std::string d = root; !sys::isRoot(d) && d != home; d = dirName(d)) {
        if (e.packages.empty()) for (auto* v : {"/.venv", "/venv"}) {
            if (!fileExists(d + v + "/pyvenv.cfg")) continue;
            std::string cfg = readTextFile(d + v + "/pyvenv.cfg"), ver = value(cfg, "version_info");
            if (ver.empty()) ver = value(cfg, "version");
            for (auto& n : names(d + v + "/lib")) if (startsWith(n, "python")) { e.packages.push_back(d + v + "/lib/" + n + "/site-packages"); if (ver.empty()) ver = n; }
            if (e.packages.empty() && dirExists(d + v + "/Lib/site-packages")) e.packages.push_back(d + v + "/Lib/site-packages");  // Windows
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
    if (!e.version.empty()) e.interpreter = findPython(root, e.version);
    return e;
}
std::string projectPython(const std::string& path, const std::string& workspace) {
    if (const std::string at = path.empty() ? workspace : path; remote::is(at)) {  // the interpreters over there are looked for over there
        const PythonEnv env = pythonEnv(path.empty() ? workspace : pythonRoot(path, workspace));
        const std::string& source = env.source;
        const bool windows = systemOf(at) == "windows";
        if (std::string p = dirName(source) + (windows ? "/Scripts/python.exe" : "/bin/python"); endsWith(source, "/pyvenv.cfg") && fileExists(p)) return p;
        if (!env.interpreter.empty()) return env.interpreter;
        return windows ? "python" : "python3";
    }
    PythonEnv env = pythonEnv(path.empty() ? workspace : pythonRoot(path, workspace));
    if (endsWith(env.source, "/pyvenv.cfg")) {
        std::string p = dirName(env.source) + (sys::kWindows ? "/Scripts/python.exe" : "/bin/python");
        if (fileExists(p)) return p;
    }
    if (!env.interpreter.empty()) return env.interpreter;
    std::string any = findProgram(sys::kWindows ? "python" : "python3");
    // On Windows the program of that name may only open the store.
    if (any.empty() || any.find("/WindowsApps/") != std::string::npos)
        for (auto* v : {"3.14", "3.13", "3.12", "3.11", "3.10"}) for (auto& p : sys::pythonPrograms(v)) if (std::string f = findProgram(p); !f.empty()) return f;
    return any;
}
