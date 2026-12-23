#pragma once
#include <string>
#include <string_view>
#include <vector>
#include <windows.h>

namespace win {
std::wstring wide(std::string_view s);
std::string utf8(std::wstring_view s);
std::wstring path(const std::string& p);     // Nib's "C:/a/b" as Windows wants it
std::string fromPath(std::wstring_view p);   // and back
std::string errorText(DWORD code);           // in the user's language
std::string variable(const wchar_t* name);   // of the environment, or ""

struct Handle {
    HANDLE h = nullptr;
    Handle() = default;
    explicit Handle(HANDLE x) : h(x == INVALID_HANDLE_VALUE ? nullptr : x) {}
    Handle(Handle&& o) noexcept : h(o.release()) {}
    Handle& operator=(Handle&& o) noexcept { if (this != &o) { close(); h = o.release(); } return *this; }
    ~Handle() { close(); }
    void close() { if (h) CloseHandle(h); h = nullptr; }
    HANDLE release() { HANDLE x = h; h = nullptr; return x; }
    explicit operator bool() const { return h != nullptr; }
};

// A command ready for CreateProcess. Leading NAME=value arguments go into its environment.
struct Launch {
    std::wstring program, line, environment;
    bool prepare(const std::vector<std::string>& argv, std::string& error, const std::vector<std::string>& extra = {});
};
}
