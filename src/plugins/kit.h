// nib_plugin.h in C++, for the larger plugins that come with Nib. They may use the parts of src/core that only compute.
#pragma once
#include <chrono>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include "../core/json.h"
#include "../core/text.h"
#include "../../sdk/nib_plugin.h"

namespace kit {
template <class F> std::string filled(F f) {
    std::string s(512, 0);
    uint32_t n = f(s.data(), (uint32_t)s.size());
    if (n > s.size()) { s.resize(n); n = f(s.data(), n); }
    s.resize(std::min<size_t>(n, s.size()));
    return s;
}
inline std::string info(NibDoc d, int what) { return filled([&](char* o, uint32_t n) { return nib_info(d, what, o, n); }); }
inline std::string said() { return filled([](char* o, uint32_t n) { return nib_said(o, n); }); }
inline Json settingOf(const char* key) { return Json::parse(filled([&](char* o, uint32_t n) { return nib_setting(key, (uint32_t)strlen(key), o, n); })); }
inline bool setting(const char* key) { return settingOf(key).boolean(); }
inline void toast(const std::string& s, bool error = false) { nib_toast(s.data(), (uint32_t)s.size(), error); }
inline bool exists(const std::string& p) { return nib_stamp(p.data(), (uint32_t)p.size()) != 0; }
inline std::optional<std::string> readFile(const std::string& p) {
    std::string s(1 << 16, 0);
    int32_t n = nib_read(p.data(), (uint32_t)p.size(), s.data(), (uint32_t)s.size());
    if (n > (int32_t)s.size()) { s.resize(n); n = nib_read(p.data(), (uint32_t)p.size(), s.data(), (uint32_t)s.size()); }
    if (n < 0 || n > (int32_t)s.size()) return {};
    s.resize(n);
    return s;
}
struct Block {  // the text that goes with an array
    std::string s;
    NibText add(const std::string& t) { NibText r{(uint32_t)s.size(), (uint32_t)t.size()}; s += t; return r; }
};
struct Parts {
    Block text;
    std::vector<NibPart> v;
    NibPart& add(int kind, int id, const std::string& s, unsigned flags = 0, int colour = NIB_TEXT) { v.push_back({id, (uint16_t)kind, (uint16_t)colour, flags, text.add(s), {}, {}, {}}); return v.back(); }
};

inline std::string baseName(const std::string& p) { return p.substr(p.rfind('/') + 1); }
inline std::string plural(size_t n, const char* what) { return std::to_string(n) + " " + what + (n == 1 ? "" : "s"); }
inline double seconds() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
inline std::string textOf(NibDoc d, int line, int count = 1) { return filled([&](char* o, uint32_t n) { return nib_text(d, line, count, o, n); }); }
inline void command(const std::string& id) { nib_command(id.data(), (uint32_t)id.size()); }
inline void open(const std::string& place) { nib_open(place.data(), (uint32_t)place.size()); }
inline void status(const std::string& s) { nib_status(s.data(), (uint32_t)s.size()); }
inline void context(const std::string& name, bool on) { nib_context(name.data(), (uint32_t)name.size(), on); }
inline void store(const std::string& key, const std::string& v) { nib_store(key.data(), (uint32_t)key.size(), v.data(), (uint32_t)v.size()); }
inline std::string stored(const std::string& key) { return filled([&](char* o, uint32_t n) { return nib_stored(key.data(), (uint32_t)key.size(), o, n); }); }
inline void showPanel(const Parts& p, const std::string& title = "") { nib_panel(title.data(), (uint32_t)title.size(), p.v.data(), (uint32_t)p.v.size(), p.text.s.data(), (uint32_t)p.text.s.size()); }
inline std::string joinArgs(const std::vector<std::string>& args) { std::string all; for (auto& a : args) all += a + '\0'; return all; }
}
