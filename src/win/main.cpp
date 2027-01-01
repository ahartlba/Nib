#include "win.h"
#include <windowsx.h>
#include <commctrl.h>
#include <dbghelp.h>
#include <dwmapi.h>
#include <imm.h>
#include <io.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <wrl/client.h>
#include <clocale>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include "../ui/app.h"
#include "../ui/menus.h"
#include "../ui/script.h"
#include "nib_version.h"
#include "html.h"
#include "pictures.h"
#include "programs.h"
#include "renderer.h"
#include "resource.h"
#include "system.h"
#include "text.h"

using Microsoft::WRL::ComPtr;
using namespace win;

static const wchar_t kClass[] = L"NibWindow";
static const float kTitleBar = 40, kButton = 46;  // of the window buttons at the top right
static const ULONG_PTR kOpenPaths = 0x4E6962;     // from a second launch

static double clockNow() {
    static const double rate = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return (double)f.QuadPart; }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart / rate;
}

struct Options {
    std::vector<std::string> paths;
    std::string config, state, script;
    float w = 1180, h = 760;
    int dark = -1;  // -1 follows the system
    bool fresh = false;
};

// ---------------------------------------------------------------- work for the main thread

// A window nobody sees. Its messages arrive even while a dialog or a menu is open.
class Mailbox {
public:
    void open() {
        WNDCLASSW c{};
        c.lpfnWndProc = [](HWND h, UINT m, WPARAM w, LPARAM l) -> LRESULT { return box().handle(h, m, w, l); };
        c.hInstance = GetModuleHandleW(nullptr);
        c.lpszClassName = L"NibMailbox";
        RegisterClassW(&c);
        window_ = CreateWindowExW(0, c.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, c.hInstance, nullptr);
    }
    static Mailbox& box() { static Mailbox b; return b; }
    void post(std::function<void()> f) {
        std::lock_guard l(m_);
        queue_.push_back(std::move(f));
        if (!posted_) posted_ = PostMessageW(window_, WM_APP, 0, 0);
    }
    void after(int ms, std::function<void()> f) { later_.emplace(clockNow() + ms / 1000.0, std::move(f)); arm(); }
    // Windows holds timers back while there is something to draw, so drawing asks for them, too.
    void nudge() { if (!later_.empty() && later_.begin()->first <= clockNow()) PostMessageW(window_, WM_TIMER, 0, 0); }

private:
    void arm() {
        if (later_.empty()) { KillTimer(window_, 1); return; }
        SetTimer(window_, 1, (UINT)std::max(1.0, ceil((later_.begin()->first - clockNow()) * 1000)), nullptr);
    }
    LRESULT handle(HWND h, UINT m, WPARAM w, LPARAM l) {
        if (m == WM_APP) {
            size_t n;
            { std::lock_guard g(m_); posted_ = false; n = queue_.size(); }
            for (; n; n--) {
                std::function<void()> f;
                {
                    std::lock_guard g(m_);
                    if (queue_.empty()) break;  // a dialog that one of them opened did the rest
                    f = std::move(queue_.front());
                    queue_.pop_front();
                    if (!queue_.empty() && !posted_) posted_ = PostMessageW(window_, WM_APP, 0, 0);
                }
                f();
            }
            return 0;
        }
        if (m == WM_TIMER) {
            for (double now = clockNow(); !later_.empty() && later_.begin()->first <= now;) {
                auto f = std::move(later_.begin()->second);
                later_.erase(later_.begin());
                arm();  // f may open a dialog
                f();
            }
            arm();
            return 0;
        }
        return DefWindowProcW(h, m, w, l);
    }
    HWND window_ = nullptr;
    std::mutex m_;
    std::deque<std::function<void()>> queue_;
    bool posted_ = false;
    std::multimap<double, std::function<void()>> later_;
};

// ---------------------------------------------------------------- keyboard

static bool held(int vk) { return GetKeyState(vk) < 0; }
// What a key types with these modifiers, without disturbing accents that wait for their letter.
static std::string typedBy(UINT vk, UINT scan, bool shift, bool altgr) {
    BYTE keys[256]{};
    if (shift) keys[VK_SHIFT] = 0x80;
    if (altgr) keys[VK_CONTROL] = keys[VK_MENU] = 0x80;
    wchar_t out[8];
    int n = ToUnicodeEx(vk, scan, keys, out, 8, 4, GetKeyboardLayout(0));
    std::string s = n ? utf8({out, (size_t)std::min(std::abs(n), 8)}) : "";
    return s.empty() || (unsigned char)s[0] < 0x21 || s[0] == 0x7F ? "" : s;
}
// Names of a key press in shortcut notation, most literal first. Later entries make shortcuts
// written for a US keyboard reachable on other layouts, e.g. Ctrl+/ via Ctrl+Shift+7 on German.
static std::vector<std::string> chordsFor(UINT vk, UINT scan, bool extended) {
    static const std::map<UINT, std::string> special = {
        {VK_RETURN, "enter"}, {VK_TAB, "tab"}, {VK_SPACE, "space"}, {VK_BACK, "backspace"}, {VK_DELETE, "delete"}, {VK_INSERT, "insert"}, {VK_ESCAPE, "escape"},
        {VK_LEFT, "left"}, {VK_RIGHT, "right"}, {VK_UP, "up"}, {VK_DOWN, "down"}, {VK_HOME, "home"}, {VK_END, "end"}, {VK_PRIOR, "pageup"}, {VK_NEXT, "pagedown"}};
    static const std::map<UINT, std::string> us = {{0x29, "`"}, {0x1A, "["}, {0x1B, "]"}, {0x2B, "\\"}, {0x35, "/"}, {0x0C, "-"}, {0x0D, "="}, {0x33, ","}, {0x34, "."}, {0x27, ";"}, {0x28, "'"}, {0x56, "`"}};  // by place
    bool ctrl = held(VK_CONTROL), alt = held(VK_MENU), shift = held(VK_SHIFT);
    auto make = [&](const std::string& k, bool sh, bool al) { return std::string(ctrl ? "ctrl+" : "") + (sh ? "shift+" : "") + (al ? "alt+" : "") + k; };
    if (auto it = special.find(vk); it != special.end()) return {make(it->second, shift, alt)};
    if (vk >= VK_F1 && vk <= VK_F24) return {make("f" + std::to_string(vk - VK_F1 + 1), shift, alt)};
    std::vector<std::string> out;
    auto addKey = [&](const std::string& c, bool sh, bool al) {
        std::string k = lower(c);
        if (k.empty()) return;
        std::string v = make(k, sh, al);
        if (std::find(out.begin(), out.end(), v) == out.end()) out.push_back(v);
    };
    if (vk >= VK_NUMPAD0 && vk <= VK_DIVIDE) {
        static const char pad[] = "0123456789*+,-./";
        addKey(std::string(1, pad[vk - VK_NUMPAD0]), shift, alt);
        return out;
    }
    std::string plain = typedBy(vk, scan, false, false);
    bool latin = (vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9');
    if ((ctrl || alt) && latin && (plain.empty() || (unsigned char)plain[0] >= 0x80)) plain = std::string(1, (char)vk);  // e.g. Cyrillic
    addKey(plain, shift, alt);
    if (ctrl || alt) {
        auto letter = [](const std::string& s) { return s.size() == 1 && isalpha((unsigned char)s[0]); };
        if (shift) if (auto s = typedBy(vk, scan, true, false); !letter(s)) addKey(s, false, alt);
        if (vk >= '0' && vk <= '9') addKey(std::string(1, (char)vk), shift, alt);  // French digits need Shift
        if (auto it = us.find(scan); it != us.end() && !extended) addKey(it->second, shift, alt);
    }
    if (out.empty()) out.push_back(make("unidentified", shift, alt));
    return out;
}

// ---------------------------------------------------------------- services

static std::vector<std::string> chosen(IShellItemArray* items) {
    std::vector<std::string> r;
    DWORD n = 0;
    if (items) items->GetCount(&n);
    for (DWORD i = 0; i < n; i++) {
        ComPtr<IShellItem> item;
        PWSTR name = nullptr;
        if (SUCCEEDED(items->GetItemAt(i, &item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &name))) { r.push_back(fromPath(name)); CoTaskMemFree(name); }
    }
    return r;
}
static std::wstring menuText(const std::string& s) {
    std::string r;
    for (char c : s) { r += c; if (c == '&') r += c; }
    return wide(r);
}

class WinPlatform final : public Platform {
public:
    HWND window = nullptr;
    App* app = nullptr;
    std::string state, resources;
    int forcedDark = -1, answer = -1;  // answer, choice: canned replies for scripted tests
    std::string choice, clip;
    bool headless = false, wantsFull = false;
    Renderer* renderer = nullptr;
    std::function<void()> onFullScreen;

    void requestFrame() override { if (window) InvalidateRect(window, nullptr, FALSE); }
    void after(int ms, std::function<void()> f) override { Mailbox::box().after(ms, std::move(f)); }
    bool openClipboard() {
        for (int i = 0; i < 8; i++) { if (OpenClipboard(window)) return true; Sleep(10); }  // another program may be using it
        return false;
    }
    std::string clipboard() override {
        if (headless) return clip;
        std::string r;
        if (!openClipboard()) return r;
        if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) if (auto* t = (const wchar_t*)GlobalLock(h)) { r = utf8({t, wcsnlen(t, GlobalSize(h) / 2)}); GlobalUnlock(h); }
        CloseClipboard();
        for (size_t i = 0; (i = r.find("\r\n", i)) != std::string::npos;) r.erase(i, 1);
        return r;
    }
    void setClipboard(const std::string& s) override {
        if (headless) { clip = s; return; }
        std::string lines;
        for (size_t i = 0; i < s.size(); i++) { if (s[i] == '\n' && (!i || s[i - 1] != '\r')) lines += '\r'; lines += s[i]; }
        std::wstring w = wide(lines);
        if (!openClipboard()) return;
        EmptyClipboard();
        if (HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (w.size() + 1) * 2)) {
            memcpy(GlobalLock(h), w.c_str(), (w.size() + 1) * 2);
            GlobalUnlock(h);
            if (!SetClipboardData(CF_UNICODETEXT, h)) GlobalFree(h);
        }
        CloseClipboard();
    }
    std::vector<std::string> openDialog(bool folder) override {
        ComPtr<IFileOpenDialog> d;
        ComPtr<IShellItemArray> items;
        if (headless || FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return {};
        FILEOPENDIALOGOPTIONS o = 0;
        d->GetOptions(&o);
        d->SetOptions(o | FOS_FORCEFILESYSTEM | (folder ? FOS_PICKFOLDERS : FOS_ALLOWMULTISELECT));
        ReleaseCapture();
        if (FAILED(d->Show(window)) || FAILED(d->GetResults(&items))) return {};
        return chosen(items.Get());
    }
    std::string saveDialog(const std::string& dir, const std::string& name) override {
        if (headless) return dir.empty() ? "" : dir + "/" + name;
        ComPtr<IFileSaveDialog> d;
        ComPtr<IShellItem> item, in;
        if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return "";
        FILEOPENDIALOGOPTIONS o = 0;
        d->GetOptions(&o);
        d->SetOptions(o | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT);
        if (!dir.empty() && SUCCEEDED(SHCreateItemFromParsingName(path(dir).c_str(), nullptr, IID_PPV_ARGS(&in)))) d->SetFolder(in.Get());
        d->SetFileName(wide(name).c_str());
        ReleaseCapture();
        PWSTR p = nullptr;
        if (FAILED(d->Show(window)) || FAILED(d->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &p))) return "";
        std::string r = fromPath(p);
        CoTaskMemFree(p);
        return r;
    }
    int popUp(HMENU m, POINT at) {
        ReleaseCapture();
        SetForegroundWindow(window);
        int id = (int)TrackPopupMenuEx(m, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, at.x, at.y, window, nullptr);
        PostMessageW(window, WM_NULL, 0, 0);
        DestroyMenu(m);
        return id - 1;
    }
    int menu(const std::vector<std::string>& items) override {
        if (headless) { for (size_t i = 0; i < items.size(); i++) if (items[i] == choice) return (int)i; return -1; }
        HMENU m = CreatePopupMenu();
        for (size_t i = 0; i < items.size(); i++) AppendMenuW(m, items[i].empty() ? MF_SEPARATOR : MF_STRING, i + 1, menuText(items[i]).c_str());
        POINT at;
        GetCursorPos(&at);
        return popUp(m, at);
    }
    std::string mainMenu() override {
        if (headless || !app) return "";
        std::vector<std::string> commands;
        HMENU m = CreatePopupMenu();
        auto add = [&](HMENU to, const std::string& label, const std::string& cmd) {
            if (label.empty()) { AppendMenuW(to, MF_SEPARATOR, 0, nullptr); return; }
            commands.push_back(cmd);
            std::string k = app->keyFor(cmd);
            AppendMenuW(to, MF_STRING, commands.size(), (menuText(label) + (k.empty() ? L"" : L"\t" + menuText(keyLabel(k)))).c_str());
        };
        for (auto& g : appMenus()) {
            HMENU sub = CreatePopupMenu();
            for (auto& [label, cmd] : g.items) {
                bool open = !strcmp(cmd, "workbench.action.files.openFileFolder");
                add(sub, open ? "Open File\u2026" : label, cmd);
                if (open) add(sub, "Open Folder\u2026", "workbench.action.files.openFolder");
            }
            AppendMenuW(m, MF_POPUP, (UINT_PTR)sub, menuText(g.title).c_str());
        }
        add(m, "", "");
        add(m, "Settings\u2026", "workbench.action.openSettings");
        add(m, "Keyboard Shortcuts\u2026", "workbench.action.openGlobalKeybindings");
        add(m, "Colour Theme\u2026", "workbench.action.selectTheme");
        add(m, "", "");
        add(m, "Exit", "workbench.action.quit");
        float k = GetDpiForWindow(window) / 96.f;
        POINT at{(LONG)(12 * k), (LONG)(36 * k)};
        ClientToScreen(window, &at);
        int i = popUp(m, at);
        return i >= 0 && i < (int)commands.size() ? commands[i] : "";
    }
    int confirm(const std::string& title, const std::string& detail, const std::vector<std::string>& buttons) override {
        if (headless) return answer < 0 ? 1 : answer;
        std::vector<std::wstring> names;
        for (auto& b : buttons) names.push_back(menuText(b));
        std::vector<TASKDIALOG_BUTTON> bs;
        int cancel = (int)buttons.size() - 1;
        for (size_t i = 0; i < names.size(); i++) { bs.push_back({100 + (int)i, names[i].c_str()}); if (buttons[i] == "Cancel") cancel = (int)i; }
        std::wstring t = wide(title), d = wide(detail);
        TASKDIALOGCONFIG c{};
        c.cbSize = sizeof c;
        c.hwndParent = window;
        c.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW | TDF_SIZE_TO_CONTENT;
        c.pszWindowTitle = L"Nib";
        c.pszMainInstruction = t.c_str();
        c.pszContent = d.c_str();
        c.cButtons = (UINT)bs.size();
        c.pButtons = bs.data();
        c.nDefaultButton = 100;
        int id = 0;
        ReleaseCapture();
        if (FAILED(TaskDialogIndirect(&c, &id, nullptr, nullptr)) || id < 100) return cancel;
        return id - 100;
    }
    bool dark() override {
        if (forcedDark >= 0) return forcedDark;
        DWORD light = 1, size = sizeof light;
        RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
        return !light;
    }
    bool reduceMotion() override {
        BOOL on = TRUE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0);
        return !on;
    }
    bool familyExists(const std::string& f) override { return renderer->familyExists(f); }
    std::string resource(const std::string& rel) override { return resources + "/" + rel; }
    std::string stateDir() override { return state; }
    void reveal(const std::string& p) override {
        if (headless) return;
        if (auto* id = ILCreateFromPathW(path(p).c_str())) { SHOpenFolderAndSelectItems(id, 0, nullptr, 0); ILFree(id); }
    }
    bool openOutside(const std::string& p) override {
        // In the folder of the file, as Explorer does it. Without a program for it, Windows asks for one.
        if (headless) return true;
        std::wstring file = path(p), dir = path(dirName(p));
        INT_PTR r = (INT_PTR)ShellExecuteW(window, nullptr, file.c_str(), nullptr, dir.c_str(), SW_SHOWNORMAL);
        if (r == SE_ERR_NOASSOC) r = (INT_PTR)ShellExecuteW(window, L"openas", file.c_str(), nullptr, dir.c_str(), SW_SHOWNORMAL);
        return r > 32;
    }
    bool browse(const std::string& file) override {  // not what opens .html files, which can be an editor
        if (headless) return true;
        wchar_t browser[1024];
        DWORD n = 1024;
        if (AssocQueryStringW(ASSOCF_NONE, ASSOCSTR_EXECUTABLE, L"https", L"open", browser, &n) != S_OK) return openOutside(file);
        return (INT_PTR)ShellExecuteW(window, L"open", browser, wide(fileAddress(file)).c_str(), nullptr, SW_SHOWNORMAL) > 32 || openOutside(file);
    }
    void openUrl(const std::string& url) override {
        if (!headless && (url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0)) ShellExecuteW(nullptr, L"open", wide(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
    bool trash(const std::string& p) override {
        ComPtr<IFileOperation> op;
        ComPtr<IShellItem> item;
        if (FAILED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&op))) || FAILED(SHCreateItemFromParsingName(path(p).c_str(), nullptr, IID_PPV_ARGS(&item)))) return false;
        // Where there is no Recycle Bin, e.g. on network drives, Windows asks before it deletes for good.
        op->SetOperationFlags(FOFX_RECYCLEONDELETE | FOF_ALLOWUNDO | FOF_NOCONFIRMATION | (headless ? FOF_SILENT | FOF_NOERRORUI : FOF_WANTNUKEWARNING));
        if (window) op->SetOwnerWindow(window);
        BOOL stopped = FALSE;
        return SUCCEEDED(op->DeleteItem(item.Get(), nullptr)) && SUCCEEDED(op->PerformOperations()) && SUCCEEDED(op->GetAnyOperationsAborted(&stopped)) && !stopped && !sys::fileInfo(p);
    }
    int loadImage(const std::string& file, float zoom, bool, float& w, float& h) override {
        if (endsWith(lower(file), ".pdf")) return 0;  // Windows cannot draw these by itself
        std::vector<uint32_t> px;
        int pw = 0, ph = 0;
        if (!readThumbnail(file, std::min(1400.f * std::max(zoom, 0.1f), 1400.f), px, pw, ph)) return 0;
        w = pw / 2.f; h = ph / 2.f;
        return renderer->addImage(px.data(), pw, ph);
    }
    void loadPicture(const PictureRequest& q, std::function<void(LoadedPicture)> done) override {
        std::thread([this, q, done] {
            LoadedPicture p;
            int w = 0, h = 0;
            auto px = std::make_shared<std::vector<uint32_t>>();
            HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            try { readPicture(q, p, *px, w, h); } catch (const std::bad_alloc&) { px->clear(); p.error = "There is not enough memory for this picture"; }
            if (SUCCEEDED(com)) CoUninitialize();
            postMain([this, p, px, w, h, done]() mutable {
                if (!px->empty() && !(p.image = renderer->addImage(px->data(), w, h, true))) p.error = "There is not enough graphics memory for this picture";
                done(p);
            });
        }).detach();
    }
    void dropImage(int id) override { renderer->dropImage(id); }
    void windowTitle(const std::string& t, const std::string&, bool edited) override { if (window) SetWindowTextW(window, wide((edited ? "\u25cf " : "") + t).c_str()); }
    void fullScreen() override { if (onFullScreen) onFullScreen(); }
    std::string commands() override { return dirName(resources) + "/bin"; }
    void comeForward() override {
        if (headless || !window) return;
        if (IsIconic(window)) ShowWindow(window, SW_RESTORE);
        SetForegroundWindow(window);
    }
    void newWindow() override {
        if (headless) return;
        wchar_t me[32768];
        GetModuleFileNameW(nullptr, me, 32768);
        std::wstring line = L"\"" + std::wstring(me) + L"\" --new";
        STARTUPINFOW s{};
        s.cb = sizeof s;
        PROCESS_INFORMATION p{};
        if (CreateProcessW(me, line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &s, &p)) { CloseHandle(p.hThread); CloseHandle(p.hProcess); }
    }
    void quit() override { if (window) PostMessageW(window, WM_CLOSE, 0, 0); else PostQuitMessage(0); }
};

// Control + wheel changes the text size. Touchpads send a pinch the same way, in small steps.
static void wheel(App& app, int delta, bool sideways, bool ctrl) {
    double notches = delta / (double)WHEEL_DELTA;
    if (ctrl && !sideways) return app.zoomGesture(1, notches);
    UINT lines = 3;
    SystemParametersInfoW(sideways ? SPI_GETWHEELSCROLLCHARS : SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
    if (lines > 100) lines = 20;  // a page at a time
    if (delta % WHEEL_DELTA == 0) { float d = (float)(notches * lines / 3); app.scroll(sideways ? d : 0, sideways ? 0 : -d, false); }  // a click of a wheel counts as three lines
    else { float d = (float)(notches * lines * 20); app.scroll(sideways ? d : 0, sideways ? 0 : -d, true); }
}

// ---------------------------------------------------------------- window

class Window final : public IDropTarget {
public:
    Window(App& app, WinPlatform& platform, Renderer& renderer) : app_(app), platform_(platform), renderer_(renderer) {}

    bool open(const Options& o) {
        WNDCLASSEXW c{};
        c.cbSize = sizeof c;
        c.lpfnWndProc = [](HWND h, UINT m, WPARAM w, LPARAM l) -> LRESULT {
            if (m == WM_NCCREATE) {
                auto* self = (Window*)((CREATESTRUCTW*)l)->lpCreateParams;
                self->h_ = h;
                SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)self);
            }
            auto* self = (Window*)GetWindowLongPtrW(h, GWLP_USERDATA);
            return self ? self->handle(m, w, l) : DefWindowProcW(h, m, w, l);
        };
        c.hInstance = GetModuleHandleW(nullptr);
        c.hIcon = LoadIconW(c.hInstance, MAKEINTRESOURCEW(IDI_NIB));
        c.lpszClassName = kClass;
        RegisterClassExW(&c);
        placement_ = o.fresh ? "" : platform_.state + "/window.json";
        CreateWindowExW(0, kClass, L"Nib", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, nullptr, nullptr, c.hInstance, this);
        if (!h_) return false;
        platform_.window = h_;
        platform_.onFullScreen = [this] { toggleFull(); };
        renderer_.onLost = [this] { app_.imagesLost(); };
        place(o);
        SetWindowPos(h_, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);  // drop the usual title bar
        app_.setWindowButtons(50, 3 * kButton + 12);
        RegisterDragDrop(h_, this);
        return true;
    }
    void show() {
        ShowWindow(h_, zoomed_ ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
        SetForegroundWindow(h_);
    }
    // Shortcuts are looked at before Windows turns the key into text.
    bool key(const MSG& m) {
        if (m.hwnd != h_ || (m.message != WM_KEYDOWN && m.message != WM_SYSKEYDOWN)) return false;
        UINT vk = (UINT)m.wParam, scan = (m.lParam >> 16) & 0xFF;
        if (vk == VK_PROCESSKEY || vk == VK_PACKET || vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU || vk == VK_CAPITAL || vk == VK_NUMLOCK || vk == VK_LWIN || vk == VK_RWIN || held(VK_LWIN) || held(VK_RWIN)) return false;
        if (held(VK_RMENU) && held(VK_CONTROL) && !typedBy(vk, scan, held(VK_SHIFT), true).empty()) return false;  // AltGr, for @ or { on many keyboards
        return app_.key(chordsFor(vk, scan, m.lParam & (1 << 24)));
    }

    // Files dragged in from other programs
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if (id == __uuidof(IUnknown) || id == __uuidof(IDropTarget)) { *out = this; return S_OK; }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }  // lives as long as the program
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* d, DWORD, POINTL p, DWORD* effect) override {
        FORMATETC f{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        files_ = d->QueryGetData(&f) == S_OK;
        return DragOver(0, p, effect);
    }
    HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL p, DWORD* effect) override {
        *effect = files_ ? *effect & DROPEFFECT_COPY ? DROPEFFECT_COPY : *effect & DROPEFFECT_LINK : DROPEFFECT_NONE;
        if (files_) app_.dragOver(at({p.x, p.y}, true));
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragLeave() override { if (files_) app_.dragExit(); return S_OK; }
    HRESULT STDMETHODCALLTYPE Drop(IDataObject* d, DWORD, POINTL p, DWORD* effect) override {
        FORMATETC f{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        STGMEDIUM s{};
        DragOver(0, p, effect);
        if (!files_ || FAILED(d->GetData(&f, &s))) { app_.dragExit(); return S_OK; }
        std::vector<std::string> paths;
        auto drop = (HDROP)s.hGlobal;
        for (UINT i = 0, n = DragQueryFileW(drop, ~0u, nullptr, 0); i < n; i++) {
            std::wstring w(DragQueryFileW(drop, i, nullptr, 0) + 1, L'\0');
            w.resize(DragQueryFileW(drop, i, w.data(), (UINT)w.size()));
            paths.push_back(fromPath(w));
        }
        ReleaseStgMedium(&s);
        SetForegroundWindow(h_);
        app_.dropFiles(paths, at({p.x, p.y}, true));
        return S_OK;
    }

private:
    float scale() const { return GetDpiForWindow(h_) / 96.f; }
    Mouse at(POINT p, bool onScreen) const {
        if (onScreen) ScreenToClient(h_, &p);
        Mouse m;
        m.x = p.x / scale(); m.y = p.y / scale();
        m.shift = held(VK_SHIFT); m.alt = held(VK_MENU); m.cmd = held(VK_CONTROL);
        return m;
    }
    static POINT point(LPARAM l) { return {GET_X_LPARAM(l), GET_Y_LPARAM(l)}; }

    // ---- size and place
    void place(const Options& o) {
        Json saved = placement_.empty() ? Json() : Json::parse(readTextFile(placement_));
        WINDOWPLACEMENT p{};
        p.length = sizeof p;
        GetWindowPlacement(h_, &p);
        float k = scale();
        MONITORINFO mi{};
        mi.cbSize = sizeof mi;
        if (saved["w"].num() > 100 && saved["h"].num() > 100) {
            p.rcNormalPosition = {saved["x"].integer(), saved["y"].integer(), saved["x"].integer() + saved["w"].integer(), saved["y"].integer() + saved["h"].integer()};
            zoomed_ = saved["maximized"].boolean();
        } else {
            GetMonitorInfoW(MonitorFromWindow(h_, MONITOR_DEFAULTTOPRIMARY), &mi);
            RECT& r = mi.rcWork;
            LONG w = std::min((LONG)(o.w * k), r.right - r.left), h = std::min((LONG)(o.h * k), r.bottom - r.top);
            LONG shift = o.fresh ? (LONG)((GetTickCount64() % 5 + 1) * 24 * k) : 0;  // a second window does not hide the first
            LONG x = std::min((r.right - r.left - w) / 2 + shift, r.right - r.left - w), y = std::min((r.bottom - r.top - h) / 2 + shift, r.bottom - r.top - h);
            p.rcNormalPosition = {x, y, x + w, y + h};
        }
        p.showCmd = SW_HIDE;
        SetWindowPlacement(h_, &p);  // also moves it onto a screen that is there
    }
    void savePlace() {
        if (placement_.empty()) return;
        WINDOWPLACEMENT p = before_;
        if (!full_) { p.length = sizeof p; GetWindowPlacement(h_, &p); }
        RECT& r = p.rcNormalPosition;
        char text[200];
        snprintf(text, sizeof text, "{\"x\": %ld, \"y\": %ld, \"w\": %ld, \"h\": %ld, \"maximized\": %s}\n", r.left, r.top, r.right - r.left, r.bottom - r.top, p.showCmd == SW_SHOWMAXIMIZED || (p.showCmd == SW_SHOWMINIMIZED && (p.flags & WPF_RESTORETOMAXIMIZED)) ? "true" : "false");
        writeTextFile(placement_, text);
    }
    void toggleFull() {
        full_ = !full_;
        if (full_) {
            before_.length = sizeof before_;
            GetWindowPlacement(h_, &before_);
            MONITORINFO mi{};
            mi.cbSize = sizeof mi;
            GetMonitorInfoW(MonitorFromWindow(h_, MONITOR_DEFAULTTONEAREST), &mi);
            RECT& r = mi.rcMonitor;
            SetWindowLongPtrW(h_, GWL_STYLE, (GetWindowLongPtrW(h_, GWL_STYLE) & ~WS_OVERLAPPEDWINDOW) | WS_POPUP);
            SetWindowPos(h_, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
        } else {
            SetWindowLongPtrW(h_, GWL_STYLE, (GetWindowLongPtrW(h_, GWL_STYLE) & ~WS_POPUP) | WS_OVERLAPPEDWINDOW);
            SetWindowPlacement(h_, &before_);
            SetWindowPos(h_, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER);
        }
        app_.setFullScreen(full_);
    }

    // ---- title bar
    int edge() const { UINT d = GetDpiForWindow(h_); return GetSystemMetricsForDpi(SM_CYFRAME, d) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, d); }
    LRESULT hitTest(LPARAM l) {
        LRESULT r = DefWindowProcW(h_, WM_NCHITTEST, 0, l);
        if (r != HTCLIENT) return r;  // the borders left, right and below
        POINT p = point(l);
        ScreenToClient(h_, &p);
        RECT c;
        GetClientRect(h_, &c);
        float k = scale(), x = p.x / k, y = p.y / k, w = c.right / k;
        if (full_) return HTCLIENT;
        bool top = !IsZoomed(h_) && p.y < edge();
        if (y < kTitleBar && x >= w - 3 * kButton && !(top && p.y < 2)) return x >= w - kButton ? HTCLOSE : x >= w - 2 * kButton ? HTMAXBUTTON : HTMINBUTTON;
        if (top) return p.x < edge() ? HTTOPLEFT : HTTOP;
        return app_.inTitleBar(x, y) ? HTCAPTION : HTCLIENT;
    }
    void drawButtons(Canvas& c) {
        if (full_) return;
        bool dark = app_.isDark();
        Color ink = dark ? Color{1, 1, 1, active_ ? 0.85f : 0.4f} : Color{0, 0, 0, active_ ? 0.8f : 0.4f};
        for (int i = 0; i < 3; i++) {
            int id = i == 0 ? HTMINBUTTON : i == 1 ? HTMAXBUTTON : HTCLOSE;
            Box b{c.width - (3 - i) * kButton, 0, kButton, kTitleBar - 8};
            Color col = ink;
            if (over_ == id && (!pressed_ || pressed_ == id)) {
                float a = pressed_ == id ? 0.6f : 1;
                if (id == HTCLOSE) { c.rect(b, Color{0.77f, 0.17f, 0.11f, a}); col = {1, 1, 1, 1}; }
                else c.rect(b, dark ? Color{1, 1, 1, 0.1f * a} : Color{0, 0, 0, 0.08f * a});
            }
            float x = std::round(b.x + b.w / 2 - 5), y = std::round(b.y + b.h / 2 - 5), px = 1 / c.scale;
            if (id == HTMINBUTTON) c.rect({x, y + 5, 10, std::max(1.f, px)}, col);
            else if (id == HTCLOSE) { c.line(x + 0.5f, y + 0.5f, x + 9.5f, y + 9.5f, col, 1); c.line(x + 9.5f, y + 0.5f, x + 0.5f, y + 9.5f, col, 1); }
            else if (!IsZoomed(h_)) c.frame({x, y, 10, 10}, col, 0);
            else {
                c.frame({x, y + 2, 8, 8}, col, 0);
                c.rect({x + 2, y, 8, 1}, col);
                c.rect({x + 9, y, 1, 8}, col);
            }
        }
    }
    void overButton(int id) { if (id != over_) { over_ = id; platform_.requestFrame(); } }

    // ---- drawing
    void draw() {
        RECT c;
        GetClientRect(h_, &c);
        if (!IsWindowVisible(h_) || IsIconic(h_) || c.right < 1 || c.bottom < 1 || drawing_) return;
        drawing_ = true;
        if (int dark = app_.isDark(); dark != dark_) {
            dark_ = dark;
            BOOL on = dark;
            if (FAILED(DwmSetWindowAttribute(h_, 20, &on, sizeof on))) DwmSetWindowAttribute(h_, 19, &on, sizeof on);  // the number before Windows 10 2004
        }
        bool more = false;
        float k = scale();
        bool seen = renderer_.present(h_, c.right / k, c.bottom / k, k, app_.background(), [&](Canvas& cv) { more = app_.frame(cv, clockNow()); drawButtons(cv); });
        drawing_ = false;
        if (inside_) updateCursor();
        if (!seen) platform_.after(100, [this] { platform_.requestFrame(); });  // covered or locked; without the wait this would run flat out
        else if (more) platform_.requestFrame();
        Mailbox::box().nudge();
    }
    void updateCursor() {
        LPCWSTR id = app_.resizing() == 1 ? IDC_SIZEWE : app_.resizing() == 2 ? IDC_SIZENS : app_.wantsHand() ? IDC_HAND : app_.overText() ? IDC_IBEAM : IDC_ARROW;
        SetCursor(LoadCursorW(nullptr, id));
    }

    // ---- input
    void press(LPARAM l) {
        POINT p = point(l);
        DWORD now = GetMessageTime();
        bool again = now - lastPress_ <= GetDoubleClickTime() && std::abs(p.x - lastAt_.x) <= GetSystemMetrics(SM_CXDOUBLECLK) && std::abs(p.y - lastAt_.y) <= GetSystemMetrics(SM_CYDOUBLECLK);
        clicks_ = again ? clicks_ + 1 : 1;
        lastPress_ = now;
        lastAt_ = p;
        Mouse m = at(p, false);
        m.clicks = clicks_;
        SetCapture(h_);
        down_ = true;
        app_.mouseDown(m);
    }
    void release(LPARAM l) {
        if (!down_) return;
        down_ = false;
        if (GetCapture() == h_) ReleaseCapture();
        app_.mouseUp(at(point(l), false));
    }
    void move(WPARAM w, LPARAM l) {
        overButton(0);
        if (!inside_) {
            TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h_, 0};
            TrackMouseEvent(&t);
            inside_ = true;
        } else if (l == lastMove_) return;  // Windows repeats these after every change on screen
        lastMove_ = l;
        if (down_ && !(w & MK_LBUTTON)) return release(l);  // let go where nobody told us
        Mouse m = at(point(l), false);
        if (down_) app_.mouseDrag(m); else app_.mouseMove(m);
    }
    void composition(LPARAM what) {
        HIMC c = ImmGetContext(h_);
        if (!c) return;
        auto text = [&](DWORD kind) {
            std::wstring s(std::max(0L, ImmGetCompositionStringW(c, kind, nullptr, 0)) / 2, L'\0');
            if (!s.empty()) ImmGetCompositionStringW(c, kind, s.data(), (DWORD)s.size() * 2);
            return utf8(s);
        };
        if (what & GCS_RESULTSTR) { app_.setMarked(""); if (auto s = text(GCS_RESULTSTR); !s.empty()) app_.insertText(s); }
        if (what & GCS_COMPSTR) app_.setMarked(text(GCS_COMPSTR));
        Box b = app_.caretBox();
        float k = scale();
        CANDIDATEFORM f{0, CFS_EXCLUDE, {(LONG)(b.x * k), (LONG)(b.bottom() * k)}, {(LONG)(b.x * k), (LONG)(b.y * k), (LONG)(b.right() * k) + 1, (LONG)(b.bottom() * k)}};
        ImmSetCandidateWindow(c, &f);
        ImmReleaseContext(h_, c);
    }

    LRESULT handle(UINT m, WPARAM w, LPARAM l) {
        switch (m) {
            case WM_NCCALCSIZE: {
                if (!w) break;
                if (full_) return 0;
                RECT& r = ((NCCALCSIZE_PARAMS*)l)->rgrc[0];
                LONG top = r.top;
                LRESULT q = DefWindowProcW(h_, m, w, l);
                if (q) return q;
                r.top = top + (IsZoomed(h_) ? edge() : 0);  // no title bar; a maximised window reaches over the edge of the screen
                return 0;
            }
            case WM_NCHITTEST: return hitTest(l);
            case WM_NCMOUSEMOVE: {
                overButton(w == HTMINBUTTON || w == HTMAXBUTTON || w == HTCLOSE ? (int)w : 0);
                TRACKMOUSEEVENT t{sizeof t, TME_LEAVE | TME_NONCLIENT, h_, 0};
                TrackMouseEvent(&t);
                if (inside_) { inside_ = false; app_.mouseLeave(); }
                break;
            }
            case WM_NCMOUSELEAVE: pressed_ = 0; overButton(0); break;
            case WM_NCLBUTTONDOWN: case WM_NCLBUTTONDBLCLK:
                if (w != HTMINBUTTON && w != HTMAXBUTTON && w != HTCLOSE) break;
                pressed_ = (int)w;
                platform_.requestFrame();
                return 0;
            case WM_NCLBUTTONUP: {
                int was = pressed_;
                pressed_ = 0;
                platform_.requestFrame();
                if (!was) break;
                if (was == (int)w) PostMessageW(h_, WM_SYSCOMMAND, w == HTMINBUTTON ? SC_MINIMIZE : w == HTCLOSE ? SC_CLOSE : IsZoomed(h_) ? SC_RESTORE : SC_MAXIMIZE, 0);
                return 0;
            }
            case WM_SYSCOMMAND:
                if ((w & 0xFFF0) == SC_KEYMENU && l != ' ') return 0;  // Alt alone would wait for a menu that is not there
                break;
            case WM_SYSCHAR: if (w == ' ') break; return 0;
            case WM_CHAR: case WM_UNICHAR: {
                if (m == WM_UNICHAR) return w == UNICODE_NOCHAR;
                if (IS_HIGH_SURROGATE(w)) { high_ = (wchar_t)w; return 0; }
                std::wstring s = IS_LOW_SURROGATE(w) ? std::wstring{high_, (wchar_t)w} : std::wstring(1, (wchar_t)w);
                if (w >= 0x20 && w != 0x7F) app_.insertText(utf8(s));
                return 0;
            }
            case WM_IME_SETCONTEXT: return DefWindowProcW(h_, m, w, l & ~(LPARAM)ISC_SHOWUICOMPOSITIONWINDOW);  // shown in the text itself
            case WM_IME_STARTCOMPOSITION: composition(0); return 0;
            case WM_IME_COMPOSITION: composition(l); return 0;
            case WM_IME_ENDCOMPOSITION: app_.setMarked(""); return 0;

            case WM_KEYDOWN: case WM_SYSKEYDOWN:
                if (w == VK_CONTROL) app_.modifiers(true);
                break;
            case WM_KEYUP: case WM_SYSKEYUP:
                if (w == VK_CONTROL) app_.modifiers(false);
                break;
            case WM_MOUSEMOVE: move(w, l); return 0;
            case WM_MOUSELEAVE: inside_ = false; if (!down_) app_.mouseLeave(); return 0;
            case WM_LBUTTONDOWN: press(l); return 0;
            case WM_LBUTTONUP: release(l); return 0;
            case WM_RBUTTONUP: { Mouse q = at(point(l), false); q.right = true; app_.mouseDown(q); return 0; }
            case WM_XBUTTONUP: app_.run(GET_XBUTTON_WPARAM(w) == XBUTTON1 ? "workbench.action.navigateBack" : "workbench.action.navigateForward"); return TRUE;
            case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL: wheel(app_, GET_WHEEL_DELTA_WPARAM(w), m == WM_MOUSEHWHEEL, GET_KEYSTATE_WPARAM(w) & MK_CONTROL); return 0;
            case WM_SETCURSOR:
                if (LOWORD(l) != HTCLIENT) break;
                updateCursor();
                return TRUE;

            case WM_ERASEBKGND: return 1;
            case WM_PAINT: ValidateRect(h_, nullptr); draw(); return 0;
            case WM_SIZE: if (w != SIZE_MINIMIZED) { ValidateRect(h_, nullptr); draw(); } return 0;
            case WM_DPICHANGED: {
                RECT& r = *(RECT*)l;
                SetWindowPos(h_, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
                platform_.requestFrame();
                return 0;
            }
            case WM_GETMINMAXINFO: {
                float k = scale();
                ((MINMAXINFO*)l)->ptMinTrackSize = {(LONG)(480 * k), (LONG)(320 * k)};
                return 0;
            }
            case WM_ACTIVATE:
                active_ = LOWORD(w) != WA_INACTIVE;
                app_.setActive(active_);
                platform_.requestFrame();
                break;
            case WM_SETTINGCHANGE: app_.appearanceChanged(); break;
            case WM_COPYDATA: {
                auto& d = *(COPYDATASTRUCT*)l;
                if (d.dwData != kOpenPaths) break;
                std::string all((const char*)d.lpData, d.cbData);
                if (IsIconic(h_)) ShowWindow(h_, SW_RESTORE);
                // Later, because the other program waits for this to return.
                postMain([this, all] { for (auto& p : split(all, '\n')) if (!p.empty()) app_.openPath(p); });
                return TRUE;
            }
            case WM_QUERYENDSESSION: return app_.prepareQuit();
            case WM_ENDSESSION: if (w) savePlace(); return 0;
            case WM_CLOSE:
                if (closing_) return 0;
                closing_ = true;
                if (app_.prepareQuit()) { savePlace(); DestroyWindow(h_); }
                closing_ = false;
                return 0;
            case WM_DESTROY:
                RevokeDragDrop(h_);
                platform_.window = nullptr;
                PostQuitMessage(0);
                return 0;
        }
        return DefWindowProcW(h_, m, w, l);
    }

    HWND h_ = nullptr;
    App& app_;
    WinPlatform& platform_;
    Renderer& renderer_;
    std::string placement_;
    WINDOWPLACEMENT before_{};
    bool zoomed_ = false, full_ = false, active_ = true, inside_ = false, down_ = false, drawing_ = false, closing_ = false, files_ = false;
    int over_ = 0, pressed_ = 0, dark_ = -1, clicks_ = 0;
    DWORD lastPress_ = 0;
    POINT lastAt_{};
    LPARAM lastMove_ = -1;
    wchar_t high_ = 0;
};

// ---------------------------------------------------------------- application

// Clicking Nib again, or opening a file with it, goes to the window that is there.
static bool handOver(const std::vector<std::string>& paths) {
    HWND other = FindWindowW(kClass, nullptr);
    if (!other) return false;
    std::string all;
    for (auto& p : paths) all += p + "\n";
    COPYDATASTRUCT d{kOpenPaths, (DWORD)all.size(), all.data()};
    DWORD_PTR took = 0;
    if (!SendMessageTimeoutW(other, WM_COPYDATA, 0, (LPARAM)&d, SMTO_ABORTIFHUNG, 3000, &took) || !took) return false;
    SetForegroundWindow(other);
    return true;
}
static void say(const char* text) {  // to the console it was started from, unless the output goes elsewhere
    if (_get_osfhandle(_fileno(stdout)) < 0 && AttachConsole(ATTACH_PARENT_PROCESS)) { FILE* f; freopen_s(&f, "CONOUT$", "w", stdout); }
    fputs(text, stdout);
    fflush(stdout);
}
static int runScript(App& app, WinPlatform& p, Renderer& r, const Options& o) {
    Script script(app, ScriptHost{o.w, o.h, p.forcedDark, p.answer, p.choice, p.clip,
        [&r](float w, float h, const Renderer::Draw& d) { r.rehearse(w, h, 2, d); },
        [&](const std::string& f, float w, float h, const Renderer::Draw& d) { return r.snapshot(f, w, h, 2, app.background(), d); },
        [&app](int n, bool ctrl, bool precise) { wheel(app, precise ? n * WHEEL_DELTA / 20 : n * WHEEL_DELTA, false, ctrl); }});
    if (!script.load(o.script)) return 2;
    int code = -1;
    std::function<void()> step = [&] { code = script.step(clockNow()); if (code >= 0) PostQuitMessage(0); else p.after(8, step); };
    step();
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) DispatchMessageW(&m);
    return std::max(code, 0);
}

// Tests only: says where it crashed, which nobody could see otherwise.
static LONG WINAPI reportCrash(EXCEPTION_POINTERS* x) {
    static LONG once = 0;
    if (InterlockedExchange(&once, 1)) return EXCEPTION_CONTINUE_SEARCH;
    printf("CRASH %08lx in thread %lu\n", x ? x->ExceptionRecord->ExceptionCode : 0, GetCurrentThreadId());
    HANDLE p = GetCurrentProcess();
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME);
    wchar_t folder[32768];
    GetModuleFileNameW(nullptr, folder, 32768);
    if (wchar_t* cut = wcsrchr(folder, L'\\')) *cut = 0;
    SymInitializeW(p, folder, TRUE);
    CONTEXT c;
    if (x) c = *x->ContextRecord; else RtlCaptureContext(&c);
    STACKFRAME64 f{};
    f.AddrPC = {c.Rip, 0, AddrModeFlat}; f.AddrFrame = {c.Rbp, 0, AddrModeFlat}; f.AddrStack = {c.Rsp, 0, AddrModeFlat};
    for (int i = 0; i < 40 && StackWalk64(IMAGE_FILE_MACHINE_AMD64, p, GetCurrentThread(), &f, &c, nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr) && f.AddrPC.Offset; i++) {
        alignas(SYMBOL_INFO) char room[sizeof(SYMBOL_INFO) + 500]{};
        auto* n = (SYMBOL_INFO*)room;
        n->SizeOfStruct = sizeof(SYMBOL_INFO); n->MaxNameLen = 500;
        DWORD64 off = 0; DWORD col = 0;
        IMAGEHLP_LINE64 l{sizeof l};
        bool named = SymFromAddr(p, f.AddrPC.Offset, &off, n), placed = SymGetLineFromAddr64(p, f.AddrPC.Offset, &col, &l);
        printf("  %s +%llx %s:%lu\n", named ? n->Name : "?", named ? off : f.AddrPC.Offset - SymGetModuleBase64(p, f.AddrPC.Offset), placed ? l.FileName : "", placed ? l.LineNumber : 0);
    }
    fflush(stdout);
    return EXCEPTION_CONTINUE_SEARCH;
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    SetDllDirectoryW(L"");  // never from the current folder
    int argc = 0;
    PWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    Options o;
    for (int i = 1; i < argc; i++) {
        std::string a = utf8(argv[i]);
        auto next = [&] { return i + 1 < argc ? utf8(argv[++i]) : std::string(); };
        if (a == "--new") o.fresh = true;
        else if (a == "--config") o.config = absolutePath(sys::typed(next()));
        else if (a == "--state") o.state = absolutePath(sys::typed(next()));
        else if (a == "--script") o.script = sys::typed(next());
        else if (a == "--light") o.dark = 0;
        else if (a == "--dark") o.dark = 1;
        else if (a == "--size") { std::string s = next(); sscanf_s(s.c_str(), "%fx%f", &o.w, &o.h); }
        else if (a == "--version") { say("Nib " NIB_VERSION "\n"); return 0; }
        else if (a == "--help") { say("Usage: Nib [--new] [--light|--dark] [--config DIR] [file[:line[:col]] | folder]...\n"); return 0; }
        else if (!a.empty() && a[0] != '-') o.paths.push_back(absolutePath(sys::typed(a)));
    }
    if (!o.fresh && o.script.empty() && o.config.empty() && o.state.empty() && handOver(o.paths)) return 0;
    if (!o.script.empty()) {
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
        SetUnhandledExceptionFilter(reportCrash);
        std::set_terminate([] { reportCrash(nullptr); TerminateProcess(GetCurrentProcess(), 99); });
    }
    if (FAILED(OleInitialize(nullptr))) return 1;
    Mailbox::box().open();
    postMain = [](std::function<void()> f) { Mailbox::box().post(std::move(f)); };

    wchar_t me[32768];
    GetModuleFileNameW(nullptr, me, 32768);
    std::string res = dirName(fromPath(me)) + "/resources";
    auto renderer = Renderer::create(res + "/fonts");
    if (!renderer) { if (o.script.empty()) MessageBoxW(nullptr, L"Nib needs Windows 10 version 1809 or later, with Direct3D 11.", L"Nib", MB_ICONERROR); return 1; }
    WinPlatform platform;
    platform.renderer = renderer.get();
    platform.resources = res;
    platform.forcedDark = o.dark;
    platform.headless = !o.script.empty();
    platform.state = o.state.empty() ? sys::typed(variable(L"LOCALAPPDATA")) + "/Nib" : o.state;
    sys::makeFolders(platform.state);
    int code = 0;
    {
        App app(platform, o.config.empty() ? sys::typed(variable(L"APPDATA")) + "/Nib" : o.config);
        platform.app = &app;
        if (platform.headless) {
            app.start(o.paths, !o.fresh);
            code = runScript(app, platform, *renderer, o);
        } else {
            Window window(app, platform, *renderer);
            if (!window.open(o)) return 1;
            app.start(o.paths, !o.fresh);
            window.show();
            std::function<void()> tick = [&] { app.tick(clockNow()); platform.after(250, tick); };
            platform.after(250, tick);
            MSG m;
            while (GetMessageW(&m, nullptr, 0, 0) > 0) {
                if (window.key(m)) continue;
                TranslateMessage(&m);
                DispatchMessageW(&m);
            }
        }
        platform.app = nullptr;
    }
    fflush(stdout);
    // Threads may still wait for programs that are ending, so nothing is taken apart under them.
    TerminateProcess(GetCurrentProcess(), (UINT)code);
    return code;
}
