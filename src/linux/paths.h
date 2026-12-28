#pragma once
#include <cstdlib>
#include <string>
#include "system.h"

// Where Nib keeps its things on Linux, and how it is started again.
namespace paths {
inline std::string variable(const char* name) { const char* v = getenv(name); return v ? v : ""; }
inline std::string under(const char* name, const std::string& usual) { std::string v = variable(name); return !v.empty() && v[0] == '/' ? v : sys::home() + usual; }
inline std::string config() { return under("XDG_CONFIG_HOME", "/.config") + "/nib"; }
inline std::string state() { return under("XDG_STATE_HOME", "/.local/state") + "/nib"; }
inline std::string self() { return sys::realPath("/proc/self/exe"); }
// The AppImage this program is in, or "". Programs started by Nib find it in NIB_IMAGE.
inline std::string image() {
    std::string dir = sys::realPath(variable("APPDIR"));
    return !dir.empty() && self().rfind(dir + "/", 0) == 0 ? variable("APPIMAGE") : variable("NIB_IMAGE");
}
}
