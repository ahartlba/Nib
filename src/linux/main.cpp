#include <SDL3/SDL.h>
#include <execinfo.h>
#include <signal.h>
#include <unistd.h>
#include <algorithm>
#include <clocale>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include "../ui/app.h"
#include "../ui/menus.h"
#include "../ui/script.h"
#include "desktop.h"
#include "inbox.h"
#include "nib_version.h"
#include "overlay.h"
#include "paths.h"
#include "pictures.h"
#include "programs.h"
#include "renderer.h"
#include "system.h"
#include "text.h"

static const float kTitleBar = 40, kButton = 46;  // of the window buttons at the top right
static double clockNow() { return SDL_GetTicksNS() / 1e9; }

struct Options {
    std::vector<std::string> paths;
    std::string config, state, script;
    float w = 1180, h = 760;
    int dark = -1;  // -1 follows the desktop
    bool fresh = false;
};

// Work for the main thread, from other threads or for later
class Mailbox {
public:
    static Mailbox& box() { static Mailbox b; return b; }
    void post(std::function<void()> f) {
        { std::lock_guard l(m_); queue_.push_back(std::move(f)); }
        SDL_Event e{};
        e.type = SDL_EVENT_USER;
        SDL_PushEvent(&e);  // wakes the loop
    }
    void after(int ms, std::function<void()> f) { later_.emplace(clockNow() + ms / 1000.0, std::move(f)); }
    int wait(int most) const { return later_.empty() ? most : std::clamp((int)std::ceil((later_.begin()->first - clockNow()) * 1000), 0, most); }
    void run() {
        size_t n;
        { std::lock_guard l(m_); n = queue_.size(); }
        for (; n; n--) {
            std::function<void()> f;
            {
                std::lock_guard l(m_);
                if (queue_.empty()) break;  // a question that one of them asked did the rest
                f = std::move(queue_.front());
                queue_.pop_front();
            }
            f();
        }
        for (const double now = clockNow(); !later_.empty() && later_.begin()->first <= now;) {
            auto f = std::move(later_.begin()->second);
            later_.erase(later_.begin());
            f();
        }
    }
private:
    std::mutex m_;
    std::deque<std::function<void()>> queue_;
    std::multimap<double, std::function<void()>> later_;
};

// ---------------------------------------------------------------- keyboard

static std::string typedBy(SDL_Scancode scan, SDL_Keymod mod) {
    const SDL_Keycode k = SDL_GetKeyFromScancode(scan, mod, false);
    if (k <= 0x20 || k == 0x7F || k & (SDLK_SCANCODE_MASK | SDLK_EXTENDED_MASK)) return "";
    std::string s;
    appendUtf8(s, k);
    return s;
}
// Names of a key press in shortcut notation, most literal first. Later entries make shortcuts
// written for a US keyboard reachable on other layouts, e.g. Ctrl+/ via Ctrl+Shift+7 on German.
static std::vector<std::string> chordsFor(const SDL_KeyboardEvent& e) {
    static const std::map<SDL_Keycode, std::string> special = {
        {SDLK_RETURN, "enter"}, {SDLK_KP_ENTER, "enter"}, {SDLK_TAB, "tab"}, {SDLK_LEFT_TAB, "tab"}, {SDLK_SPACE, "space"}, {SDLK_BACKSPACE, "backspace"}, {SDLK_DELETE, "delete"}, {SDLK_INSERT, "insert"}, {SDLK_ESCAPE, "escape"},
        {SDLK_LEFT, "left"}, {SDLK_RIGHT, "right"}, {SDLK_UP, "up"}, {SDLK_DOWN, "down"}, {SDLK_HOME, "home"}, {SDLK_END, "end"}, {SDLK_PAGEUP, "pageup"}, {SDLK_PAGEDOWN, "pagedown"}};
    static const std::map<SDL_Scancode, std::string> us = {{SDL_SCANCODE_GRAVE, "`"}, {SDL_SCANCODE_LEFTBRACKET, "["}, {SDL_SCANCODE_RIGHTBRACKET, "]"}, {SDL_SCANCODE_BACKSLASH, "\\"}, {SDL_SCANCODE_SLASH, "/"}, {SDL_SCANCODE_MINUS, "-"}, {SDL_SCANCODE_EQUALS, "="},
        {SDL_SCANCODE_COMMA, ","}, {SDL_SCANCODE_PERIOD, "."}, {SDL_SCANCODE_SEMICOLON, ";"}, {SDL_SCANCODE_APOSTROPHE, "'"}, {SDL_SCANCODE_NONUSBACKSLASH, "`"}};
    const bool ctrl = e.mod & SDL_KMOD_CTRL, alt = e.mod & SDL_KMOD_ALT, shift = e.mod & SDL_KMOD_SHIFT;
    auto make = [&](const std::string& k) { return std::string(ctrl ? "ctrl+" : "") + (shift ? "shift+" : "") + (alt ? "alt+" : "") + k; };
    if (auto i = special.find(e.key); i != special.end()) return {make(i->second)};
    if (e.key >= SDLK_F1 && e.key <= SDLK_F12) return {make("f" + std::to_string(e.key - SDLK_F1 + 1))};
    if (e.key >= SDLK_F13 && e.key <= SDLK_F24) return {make("f" + std::to_string(e.key - SDLK_F13 + 13))};
    std::vector<std::string> out;
    auto add = [&](const std::string& c, bool sh) {
        if (c.empty()) return;
        const std::string v = std::string(ctrl ? "ctrl+" : "") + (sh ? "shift+" : "") + (alt ? "alt+" : "") + lower(c);
        if (std::find(out.begin(), out.end(), v) == out.end()) out.push_back(v);
    };
    static const std::string pad = "/*-+";
    if (e.scancode >= SDL_SCANCODE_KP_DIVIDE && e.scancode <= SDL_SCANCODE_KP_PLUS) { add(std::string(1, pad[e.scancode - SDL_SCANCODE_KP_DIVIDE]), shift); return out; }
    std::string plain = typedBy(e.scancode, SDL_KMOD_NONE), place;
    if (e.scancode >= SDL_SCANCODE_A && e.scancode <= SDL_SCANCODE_Z) place = std::string(1, (char)('a' + e.scancode - SDL_SCANCODE_A));
    else if (e.scancode >= SDL_SCANCODE_1 && e.scancode <= SDL_SCANCODE_0) place = std::string(1, "1234567890"[e.scancode - SDL_SCANCODE_1]);
    if ((ctrl || alt) && !place.empty() && (plain.empty() || (unsigned char)plain[0] >= 0x80)) plain = place;  // e.g. Cyrillic
    add(plain, shift);
    if (ctrl || alt) {
        if (shift) if (auto s = typedBy(e.scancode, SDL_KMOD_SHIFT); s.size() != 1 || !isalpha((unsigned char)s[0])) add(s, false);
        if (!place.empty() && isdigit((unsigned char)place[0])) add(place, shift);  // French digits need Shift
        if (auto i = us.find(e.scancode); i != us.end()) add(i->second, shift);
    }
    if (out.empty()) out.push_back(make("unidentified"));
    return out;
}

// ---------------------------------------------------------------- services

class LinuxPlatform final : public Platform {
public:
    SDL_Window* window = nullptr;
    App* app = nullptr;
    std::string state, resources;
    int forcedDark = -1, answer = -1;  // answer, choice: canned replies for scripted tests
    std::string choice, clip;
    bool headless = false, dirty = true;
    Renderer* renderer = nullptr;
    std::function<void()> onFullScreen, onQuit;
    std::function<int(Overlay&)> ask;             // shows it until it is done
    std::function<void(const bool&)> waitFor;     // keeps the window alive until this is true
    float mouseX = 0, mouseY = 0;

    void requestFrame() override { dirty = true; }
    void after(int ms, std::function<void()> f) override { Mailbox::box().after(ms, std::move(f)); }
    std::string clipboard() override {
        if (headless) return clip;
        char* t = SDL_GetClipboardText();
        std::string r = t ? t : "";
        SDL_free(t);
        return r;
    }
    void setClipboard(const std::string& s) override { if (headless) clip = s; else SDL_SetClipboardText(s.c_str()); }

    // The desktop's own dialogs, which run on their own and answer later, maybe on another thread
    struct Answer { bool done = false; std::vector<std::string> paths; std::string error; };
    static void SDLCALL answered(void* to, const char* const* files, int) {
        auto a = std::unique_ptr<std::shared_ptr<Answer>>((std::shared_ptr<Answer>*)to);
        std::vector<std::string> paths;
        std::string error = files ? "" : SDL_GetError();
        for (int i = 0; files && files[i]; i++) paths.push_back(files[i]);
        Mailbox::box().post([a = *a, paths, error] { a->paths = paths; a->error = error; a->done = true; });
    }
    std::vector<std::string> dialog(const std::function<void(void*)>& open) {
        auto a = std::make_shared<Answer>();
        open(new std::shared_ptr<Answer>(a));
        waitFor(a->done);
        if (!a->error.empty()) confirm("The desktop has no file dialog", "Nib uses the one of your desktop, or the program zenity. Until one of them is installed, \u201cGo to File\u201d and the command nib open files.\n\n" + a->error, {"OK"});
        return a->paths;
    }
    std::vector<std::string> openDialog(bool folder) override {
        if (headless) return {};
        return dialog([&](void* to) { if (folder) SDL_ShowOpenFolderDialog(answered, to, window, nullptr, true); else SDL_ShowOpenFileDialog(answered, to, window, nullptr, 0, nullptr, true); });
    }
    std::string saveDialog(const std::string& dir, const std::string& name) override {
        if (headless) return dir.empty() ? "" : dir + "/" + name;
        const std::string at = dir.empty() ? name : dir + "/" + name;
        auto r = dialog([&](void* to) { SDL_ShowSaveFileDialog(answered, to, window, nullptr, 0, at.c_str()); });
        return r.empty() ? "" : r[0];
    }
    int menu(const std::vector<std::string>& items) override {
        if (headless) { for (size_t i = 0; i < items.size(); i++) if (items[i] == choice) return (int)i; return -1; }
        std::vector<MenuEntry> all;
        for (size_t i = 0; i < items.size(); i++) all.push_back({items[i], "", (int)i});
        MenuOverlay o(all, mouseX, mouseY);
        return ask(o);
    }
    std::string mainMenu() override {
        if (headless || !app) return "";
        std::vector<std::string> commands;
        std::vector<MenuEntry> all;
        auto add = [&](std::vector<MenuEntry>& to, const std::string& label, const std::string& cmd) {
            if (label.empty()) { to.push_back({}); return; }
            const std::string k = app->keyFor(cmd);
            to.push_back({label, k.empty() ? "" : keyLabel(k), (int)commands.size()});
            commands.push_back(cmd);
        };
        for (auto& g : appMenus()) {
            all.push_back({g.title, "", -1});
            std::vector<MenuEntry> sub;
            for (auto& [label, cmd] : g.items) {
                const bool open = !strcmp(cmd, "workbench.action.files.openFileFolder");
                add(sub, open ? "Open File\u2026" : label, cmd);
                if (open) add(sub, "Open Folder\u2026", "workbench.action.files.openFolder");
            }
            all.back().more = std::move(sub);
        }
        add(all, "", "");
        add(all, "Settings\u2026", "workbench.action.openSettings");
        add(all, "Keyboard Shortcuts\u2026", "workbench.action.openGlobalKeybindings");
        add(all, "Colour Theme\u2026", "workbench.action.selectTheme");
        add(all, "", "");
        add(all, "Exit", "workbench.action.quit");
        MenuOverlay o(all, 12, 36);
        const int i = ask(o);
        return i >= 0 && i < (int)commands.size() ? commands[i] : "";
    }
    int confirm(const std::string& title, const std::string& detail, const std::vector<std::string>& buttons) override {
        if (headless) return answer < 0 ? 1 : answer;
        QuestionOverlay o(title, detail, buttons);
        comeForward();
        return ask(o);
    }
    bool dark() override { return forcedDark >= 0 ? forcedDark : SDL_GetSystemTheme() != SDL_SYSTEM_THEME_LIGHT; }
    bool reduceMotion() override { return false; }
    bool familyExists(const std::string& f) override { return renderer->familyExists(f); }
    std::string resource(const std::string& rel) override { return resources + "/" + rel; }
    std::string stateDir() override { return state; }
    void reveal(const std::string& p) override { if (!headless) desktop::reveal(p); }
    bool openOutside(const std::string& p) override { return headless || desktop::start({"xdg-open", p}); }
    bool browse(const std::string& file) override { return openOutside(file); }
    void openUrl(const std::string& url) override { if (!headless && (startsWith(url, "http://") || startsWith(url, "https://"))) desktop::start({"xdg-open", url}); }
    bool trash(const std::string& p) override { return desktop::trash(p); }
    int loadImage(const std::string& file, float zoom, bool, float& w, float& h) override {
        if (endsWith(lower(file), ".pdf")) return 0;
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
            try { readPicture(q, p, *px, w, h); } catch (const std::bad_alloc&) { px->clear(); p.error = "There is not enough memory for this picture"; }
            postMain([this, p, px, w, h, done]() mutable {
                if (!px->empty() && !(p.image = renderer->addImage(px->data(), w, h, true))) p.error = "There is not enough graphics memory for this picture";
                done(p);
            });
        }).detach();
    }
    void dropImage(int id) override { renderer->dropImage(id); }
    void windowTitle(const std::string& t, const std::string&, bool edited) override { if (!headless) SDL_SetWindowTitle(window, ((edited ? "\u25cf " : "") + t).c_str()); }
    void fullScreen() override { if (onFullScreen) onFullScreen(); }
    std::string commands() override { return dirName(resources) + "/bin"; }
    void comeForward() override {
        if (headless) return;
        if (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) SDL_RestoreWindow(window);
        SDL_RaiseWindow(window);
    }
    void newWindow() override { if (!headless) { const std::string image = paths::image(); desktop::start({image.empty() ? paths::self() : image, "--new"}); } }
    void quit() override { if (onQuit) onQuit(); }
};

// Control + wheel changes the text size. Touchpads scroll in parts of a step.
static void wheel(App& app, float dx, float dy, bool ctrl) {
    if (ctrl) { if (dy != 0) app.zoomGesture(1, dy); return; }
    if (dx == std::round(dx) && dy == std::round(dy)) app.scroll(dx, -dy, false);
    else app.scroll(dx * 60, -dy * 60, true);
}

// ---------------------------------------------------------------- window

class Window {
    enum { None, Minimise, Maximise, Close };
public:
    Window(App& app, LinuxPlatform& platform, Renderer& renderer) : app_(app), platform_(platform), renderer_(renderer), w_(platform.window) {}

    void open(const Options& o) {
        placement_ = o.fresh ? "" : platform_.state + "/window.json";
        platform_.onFullScreen = [this] { SDL_SetWindowFullscreen(w_, !full_); };
        platform_.onQuit = [this] { close(); };
        platform_.ask = [this](Overlay& q) { return ask(q); };
        platform_.waitFor = [this](const bool& done) { waiting_++; while (!done && !gone_) turn(); waiting_--; };
        app_.setWindowButtons(50, 3 * kButton + 12);
        SDL_SetWindowMinimumSize(w_, 480, 320);
        SDL_SetWindowHitTest(w_, [](SDL_Window*, const SDL_Point* p, void* self) { return ((Window*)self)->hitTest(*p); }, this);
        Json saved = placement_.empty() ? Json() : Json::parse(readTextFile(placement_));
        if (saved["w"].num() > 100 && saved["h"].num() > 100) {
            SDL_SetWindowSize(w_, saved["w"].integer(), saved["h"].integer());
            if (saved.find("x")) SDL_SetWindowPosition(w_, saved["x"].integer(), saved["y"].integer());
            SDL_Rect r{saved["x"].integer(), saved["y"].integer(), saved["w"].integer(), saved["h"].integer()};
            if (!SDL_GetDisplayForRect(&r)) SDL_SetWindowPosition(w_, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
            if (saved["maximized"].boolean()) SDL_MaximizeWindow(w_);
        }
    }
    void show() { SDL_ShowWindow(w_); SDL_RaiseWindow(w_); SDL_StartTextInput(w_); }
    bool gone() const { return gone_; }

    // Waits for something to happen, and deals with it
    void turn() {
        const bool draws = platform_.dirty && visible_ && !drawing_;
        SDL_Event e;
        if (SDL_WaitEventTimeout(&e, draws ? 0 : Mailbox::box().wait(250))) do handle(e); while (!gone_ && SDL_PollEvent(&e));
        if (gone_) return;
        Mailbox::box().run();
        if (platform_.dirty && visible_ && !gone_) draw();
    }

private:
    // ---- size and place. SDL counts in units that are pixels on X11 and points on Wayland.
    float scale() const { const float s = SDL_GetWindowDisplayScale(w_); return s > 0 ? s : 1; }
    float unit() const { const float d = SDL_GetWindowPixelDensity(w_); return (d > 0 ? d : 1) / scale(); }
    float width() const { int w = 0; SDL_GetWindowSize(w_, &w, nullptr); return w * unit(); }
    float height() const { int h = 0; SDL_GetWindowSize(w_, nullptr, &h); return h * unit(); }
    bool maximised() const { return SDL_GetWindowFlags(w_) & SDL_WINDOW_MAXIMIZED; }
    void remember() {  // the size it has when it is neither maximised nor full screen
        if (full_ || maximised()) return;
        SDL_GetWindowSize(w_, &place_.w, &place_.h);
        SDL_GetWindowPosition(w_, &place_.x, &place_.y);
    }
    void savePlace() {
        if (placement_.empty()) return;
        remember();
        if (place_.w < 100) return;
        Json j = Json::object({{"w", place_.w}, {"h", place_.h}, {"maximized", maximised()}});
        if (const char* d = SDL_GetCurrentVideoDriver(); d && !strcmp(d, "x11")) { j.set("x", place_.x); j.set("y", place_.y); }  // Wayland does not tell
        writeTextFile(placement_, j.dump() + "\n");
    }
    void close() {
        if (closing_) return;
        closing_ = true;
        if (app_.prepareQuit()) { savePlace(); gone_ = true; }
        closing_ = false;
    }

    // ---- title bar
    int buttonAt(float x, float y) const {
        const float w = width();
        return full_ || y < 0 || y >= kTitleBar - 8 || x < w - 3 * kButton || x >= w ? None : x >= w - kButton ? Close : x >= w - 2 * kButton ? Maximise : Minimise;
    }
    SDL_HitTestResult hitTest(const SDL_Point& p) const {
        const float x = p.x * unit(), y = p.y * unit(), w = width(), h = height(), e = 5;
        if (full_) return SDL_HITTEST_NORMAL;
        if (!maximised()) {
            const bool l = x < e, r = x >= w - e, t = y < e, b = y >= h - e;
            if (t) return l ? SDL_HITTEST_RESIZE_TOPLEFT : r ? SDL_HITTEST_RESIZE_TOPRIGHT : SDL_HITTEST_RESIZE_TOP;
            if (b) return l ? SDL_HITTEST_RESIZE_BOTTOMLEFT : r ? SDL_HITTEST_RESIZE_BOTTOMRIGHT : SDL_HITTEST_RESIZE_BOTTOM;
            if (l || r) return l ? SDL_HITTEST_RESIZE_LEFT : SDL_HITTEST_RESIZE_RIGHT;
        }
        return !buttonAt(x, y) && over_.empty() && app_.inTitleBar(x, y) ? SDL_HITTEST_DRAGGABLE : SDL_HITTEST_NORMAL;
    }
    void drawButtons(Canvas& c) {
        if (full_) return;
        const Theme& t = app_.look();
        for (int id : {Minimise, Maximise, Close}) {
            Box b{c.width - (4 - id) * kButton, 0, kButton, kTitleBar - 8};
            Color col = t.text.alpha(active_ ? 0.85f : 0.4f);
            if (hovered_ == id && (!pressed_ || pressed_ == id)) {
                const float a = pressed_ == id ? 0.6f : 1;
                if (id == Close) { c.rect(b, Color{0.77f, 0.17f, 0.11f, a}); col = {1, 1, 1, 1}; }
                else c.rect(b, t.dark ? Color{1, 1, 1, 0.1f * a} : Color{0, 0, 0, 0.08f * a});
            }
            const float x = std::round(b.x + b.w / 2 - 5), y = std::round(b.y + b.h / 2 - 5);
            if (id == Minimise) c.rect({x, y + 5, 10, 1}, col);
            else if (id == Close) { c.line(x + 0.5f, y + 0.5f, x + 9.5f, y + 9.5f, col, 1); c.line(x + 9.5f, y + 0.5f, x + 0.5f, y + 9.5f, col, 1); }
            else if (!maximised()) c.frame({x, y, 10, 10}, col, 0);
            else { c.frame({x, y + 2, 8, 8}, col, 0); c.rect({x + 2, y, 8, 1}, col); c.rect({x + 9, y, 1, 8}, col); }
        }
        if (!maximised()) c.frame({0, 0, c.width, c.height}, t.border, 0);  // the desktop draws no edge around it
    }

    // ---- drawing
    void draw() {
        int pw = 0, ph = 0;
        SDL_GetWindowSizeInPixels(w_, &pw, &ph);
        if (pw < 1 || ph < 1 || drawing_) return;
        drawing_ = true;
        platform_.dirty = false;
        bool more = false;
        const double began = clockNow();
        renderer_.present(pw, ph, scale(), app_.background(), [&](Canvas& c) {
            more = app_.frame(c, clockNow());
            drawButtons(c);
            for (auto* o : over_) o->draw(c, app_.look());
        });
        drawing_ = false;
        if (more) platform_.dirty = true;
        if (clockNow() - began < 0.004) SDL_Delay(4);  // where the driver does not wait for the screen
        updateCursor();
        Box b = app_.caretBox();
        const float k = 1 / unit();
        SDL_Rect r{(int)(b.x * k), (int)(b.y * k), std::max(1, (int)(b.w * k)), std::max(1, (int)(b.h * k))};
        if (memcmp(&r, &input_, sizeof r)) { input_ = r; SDL_SetTextInputArea(w_, &r, 0); }
    }
    void updateCursor() {
        const int id = !over_.empty() || hovered_ ? SDL_SYSTEM_CURSOR_DEFAULT : app_.resizing() == 1 ? SDL_SYSTEM_CURSOR_EW_RESIZE : app_.resizing() == 2 ? SDL_SYSTEM_CURSOR_NS_RESIZE : app_.wantsHand() ? SDL_SYSTEM_CURSOR_POINTER : app_.overText() ? SDL_SYSTEM_CURSOR_TEXT : SDL_SYSTEM_CURSOR_DEFAULT;
        if (id == cursor_) return;
        cursor_ = id;
        auto& c = cursors_[id];
        if (!c) c = SDL_CreateSystemCursor((SDL_SystemCursor)id);
        SDL_SetCursor(c);
    }

    // ---- questions
    int ask(Overlay& o) {
        over_.push_back(&o);
        app_.setMarked("");
        platform_.dirty = true;
        while (!o.done && !gone_) turn();
        std::erase(over_, &o);
        platform_.dirty = true;
        app_.mouseMove(mouse());
        return o.result;
    }

    // ---- input
    Mouse mouse() const {
        Mouse m;
        const SDL_Keymod k = SDL_GetModState();
        m.x = platform_.mouseX; m.y = platform_.mouseY;
        m.shift = k & SDL_KMOD_SHIFT; m.alt = k & SDL_KMOD_ALT; m.cmd = k & SDL_KMOD_CTRL;
        return m;
    }
    Mouse at(float x, float y) { platform_.mouseX = x * unit(); platform_.mouseY = y * unit(); return mouse(); }
    void hover(int id) { if (id != hovered_) { hovered_ = id; platform_.dirty = true; } }

    bool toOverlay(const SDL_Event& e) {  // input while a menu or a question is open
        if (over_.empty() && !waiting_) return false;
        Overlay* o = over_.empty() ? nullptr : over_.back();
        switch (e.type) {
            case SDL_EVENT_KEY_DOWN: if (o) o->key(chordsFor(e.key)[0]); break;
            case SDL_EVENT_MOUSE_MOTION: { Mouse m = at(e.motion.x, e.motion.y); if (o) o->move(m.x, m.y); break; }
            case SDL_EVENT_MOUSE_BUTTON_DOWN: { Mouse m = at(e.button.x, e.button.y); if (o) { o->move(m.x, m.y); o->press(m.x, m.y); } break; }
            case SDL_EVENT_MOUSE_BUTTON_UP: { down_ = false; Mouse m = at(e.button.x, e.button.y); if (o) o->release(m.x, m.y); break; }
            case SDL_EVENT_TEXT_INPUT: case SDL_EVENT_TEXT_EDITING: case SDL_EVENT_MOUSE_WHEEL: case SDL_EVENT_KEY_UP: case SDL_EVENT_DROP_FILE: case SDL_EVENT_DROP_COMPLETE: case SDL_EVENT_DROP_POSITION: break;
            default: return false;
        }
        platform_.dirty = true;
        return true;
    }
    void handle(const SDL_Event& e) {
        if (toOverlay(e)) return;
        switch (e.type) {
            case SDL_EVENT_KEY_DOWN: {
                swallow_ = false;
                if (e.key.key == SDLK_LCTRL || e.key.key == SDLK_RCTRL) { app_.modifiers(true); break; }
                if (e.key.scancode >= SDL_SCANCODE_LCTRL && e.key.scancode <= SDL_SCANCODE_RGUI) break;
                if (e.key.key == SDLK_CAPSLOCK || e.key.key == SDLK_NUMLOCKCLEAR || e.key.key == SDLK_MODE || e.key.mod & SDL_KMOD_GUI) break;
                if (e.key.mod & (SDL_KMOD_MODE | SDL_KMOD_LEVEL5) && !typedBy(e.key.scancode, e.key.mod).empty()) break;  // AltGr, for @ or { on many keyboards
                swallow_ = app_.key(chordsFor(e.key));
                break;
            }
            case SDL_EVENT_KEY_UP: if (e.key.key == SDLK_LCTRL || e.key.key == SDLK_RCTRL) app_.modifiers(false); break;
            case SDL_EVENT_TEXT_INPUT: {
                app_.setMarked("");
                const SDL_Keymod k = SDL_GetModState();
                if (swallow_ || k & SDL_KMOD_CTRL || (k & SDL_KMOD_LALT && !(k & SDL_KMOD_MODE)) || !e.text.text || !*e.text.text) break;
                app_.insertText(e.text.text);
                break;
            }
            case SDL_EVENT_TEXT_EDITING: app_.setMarked(e.edit.text ? e.edit.text : ""); break;

            case SDL_EVENT_MOUSE_MOTION: {
                Mouse m = at(e.motion.x, e.motion.y);
                if (pressed_ || (!down_ && buttonAt(m.x, m.y))) { hover(buttonAt(m.x, m.y)); if (!pressed_) app_.mouseLeave(); updateCursor(); break; }
                hover(None);
                if (down_) app_.mouseDrag(m); else app_.mouseMove(m);
                break;
            }
            case SDL_EVENT_MOUSE_BUTTON_DOWN: {
                Mouse m = at(e.button.x, e.button.y);
                m.clicks = e.button.clicks;
                if (e.button.button == SDL_BUTTON_LEFT) {
                    if (int b = buttonAt(m.x, m.y)) { pressed_ = b; hover(b); platform_.dirty = true; break; }
                    down_ = true;
                    app_.mouseDown(m);
                } else if (e.button.button == SDL_BUTTON_RIGHT) { m.right = true; app_.mouseDown(m); }
                break;
            }
            case SDL_EVENT_MOUSE_BUTTON_UP: {
                Mouse m = at(e.button.x, e.button.y);
                if (e.button.button == SDL_BUTTON_X1) app_.run("workbench.action.navigateBack");
                else if (e.button.button == SDL_BUTTON_X2) app_.run("workbench.action.navigateForward");
                if (e.button.button != SDL_BUTTON_LEFT) break;
                if (int was = pressed_) {
                    pressed_ = None;
                    platform_.dirty = true;
                    if (buttonAt(m.x, m.y) != was) break;
                    if (was == Minimise) SDL_MinimizeWindow(w_); else if (was == Close) close(); else if (maximised()) SDL_RestoreWindow(w_); else { remember(); SDL_MaximizeWindow(w_); }
                } else if (down_) { down_ = false; app_.mouseUp(m); }
                break;
            }
            case SDL_EVENT_MOUSE_WHEEL: {
                const float turn = e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1 : 1;
                at(e.wheel.mouse_x, e.wheel.mouse_y);
                wheel(app_, e.wheel.x * turn, e.wheel.y * turn, SDL_GetModState() & SDL_KMOD_CTRL);
                break;
            }
            case SDL_EVENT_WINDOW_MOUSE_LEAVE: hover(None); if (!down_) app_.mouseLeave(); break;

            case SDL_EVENT_DROP_BEGIN: dropped_.clear(); break;
            case SDL_EVENT_DROP_POSITION: app_.dragOver(at(e.drop.x, e.drop.y)); break;
            case SDL_EVENT_DROP_FILE: if (e.drop.data) dropped_.push_back(e.drop.data); break;
            case SDL_EVENT_DROP_COMPLETE:
                if (dropped_.empty()) app_.dragExit(); else { if (e.drop.x > 0 || e.drop.y > 0) at(e.drop.x, e.drop.y); app_.dropFiles(std::exchange(dropped_, {}), mouse()); }
                break;

            case SDL_EVENT_WINDOW_FOCUS_GAINED: case SDL_EVENT_WINDOW_FOCUS_LOST:
                active_ = e.type == SDL_EVENT_WINDOW_FOCUS_GAINED;
                app_.setActive(active_);
                if (!active_) app_.modifiers(false);
                break;
            case SDL_EVENT_WINDOW_ENTER_FULLSCREEN: case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN: full_ = e.type == SDL_EVENT_WINDOW_ENTER_FULLSCREEN; app_.setFullScreen(full_); break;
            case SDL_EVENT_WINDOW_MINIMIZED: case SDL_EVENT_WINDOW_HIDDEN: case SDL_EVENT_WINDOW_OCCLUDED: visible_ = false; break;
            case SDL_EVENT_WINDOW_RESTORED: case SDL_EVENT_WINDOW_SHOWN: case SDL_EVENT_WINDOW_EXPOSED: case SDL_EVENT_WINDOW_MAXIMIZED: visible_ = true; break;
            case SDL_EVENT_WINDOW_RESIZED: case SDL_EVENT_WINDOW_MOVED: remember(); break;
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED: break;
            case SDL_EVENT_SYSTEM_THEME_CHANGED: app_.appearanceChanged(); break;
            case SDL_EVENT_WINDOW_CLOSE_REQUESTED: close(); return;
            case SDL_EVENT_QUIT: close(); return;
            default: return;  // nothing to draw
        }
        platform_.dirty = true;
    }

    App& app_;
    LinuxPlatform& platform_;
    Renderer& renderer_;
    SDL_Window* w_;
    std::string placement_;
    SDL_Rect place_{}, input_{};
    std::vector<Overlay*> over_;
    std::vector<std::string> dropped_;
    std::map<int, SDL_Cursor*> cursors_;
    bool full_ = false, active_ = true, visible_ = true, down_ = false, drawing_ = false, closing_ = false, gone_ = false, swallow_ = false;
    int hovered_ = None, pressed_ = None, cursor_ = -1, waiting_ = 0;
};

// ---------------------------------------------------------------- application

static int runScript(App& app, LinuxPlatform& p, Renderer& r, const Options& o) {
    Script script(app, ScriptHost{o.w, o.h, p.forcedDark, p.answer, p.choice, p.clip,
        [&r](float w, float h, const Renderer::Draw& d) { r.rehearse(w, h, 2, d); },
        [&](const std::string& f, float w, float h, const Renderer::Draw& d) { return r.snapshot(f, w, h, 2, app.background(), d); },
        [&app](int n, bool ctrl, bool precise) { wheel(app, 0, precise ? n / 20.f + 1e-4f : (float)n, ctrl); }});
    if (!script.load(o.script)) return 2;
    int code = -1;
    std::function<void()> step = [&] { code = script.step(clockNow()); if (code < 0) p.after(8, step); };
    step();
    SDL_Event e;
    while (code < 0) {
        if (SDL_WaitEventTimeout(&e, Mailbox::box().wait(100))) while (SDL_PollEvent(&e)) {}
        Mailbox::box().run();
    }
    return code;
}
// Tests only: says where it crashed, which nobody could see otherwise.
static void reportCrash(int s) {
    void* at[60];
    dprintf(2, "CRASH signal %d\n", s);
    backtrace_symbols_fd(at, backtrace(at, 60), 2);
    _exit(99);
}
static int failed(const std::string& why) {
    fprintf(stderr, "Nib: %s\n", why.c_str());
    if (!getenv("DISPLAY") && !getenv("WAYLAND_DISPLAY")) return 1;
    SDL_Init(SDL_INIT_VIDEO);
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Nib", why.c_str(), nullptr);
    return 1;
}

int main(int argc, char** argv) {
    signal(SIGPIPE, SIG_IGN);
    setlocale(LC_CTYPE, "C.UTF-8");
    const std::string folder = dirName(paths::self()), image = paths::image(), called = paths::variable("ARGV0");
    if (!image.empty()) {
        if (called.substr(called.rfind('/') + 1) == "nib") execv((folder + "/bin/nib").c_str(), argv);  // a link to the AppImage is the command
        setenv("NIB_IMAGE", image.c_str(), 1);
    }
    Options o;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&] { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
        if (a == "--new") o.fresh = true;
        else if (a == "--config") o.config = absolutePath(next());
        else if (a == "--state") o.state = absolutePath(next());
        else if (a == "--script") o.script = next();
        else if (a == "--light") o.dark = 0;
        else if (a == "--dark") o.dark = 1;
        else if (a == "--size") { std::string s = next(); sscanf(s.c_str(), "%fx%f", &o.w, &o.h); }
        else if (a == "--version") { puts("Nib " NIB_VERSION); return 0; }
        else if (a == "--help") { puts("Usage: Nib [--new] [--light|--dark] [--config DIR] [file[:line[:col]] | folder]..."); return 0; }
        else if (!a.empty() && a[0] != '-') o.paths.push_back(absolutePath(a));
    }
    const bool headless = !o.script.empty();
    const std::string state = o.state.empty() ? paths::state() : o.state;
    // Clicking Nib again, or opening a file with it, goes to the window that is there.
    if (!o.fresh && !headless) for (auto& w : Inbox::all(state)) {
        std::string error;
        Request q;
        q.paths = o.paths;
        q.front = true;
        if (!Inbox::post(w, q, error).empty()) return 0;
    }
    if (headless) for (int s : {SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL}) signal(s, reportCrash);

    SDL_SetAppMetadata("Nib", NIB_VERSION, "dev.nib.editor");
    SDL_SetHint(SDL_HINT_KEYCODE_OPTIONS, "hide_numpad");
    SDL_SetHint(SDL_HINT_IME_IMPLEMENTED_UI, "composition");
    SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1");
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
    // Without a window the tests need no desktop, only a driver that can do without
    SDL_Window* window = nullptr;
    std::unique_ptr<Renderer> renderer;
    std::string error;
    for (int attempt = headless && !getenv("SDL_VIDEO_DRIVER") ? 0 : 1; attempt < 2 && !renderer; attempt++) {
        if (!attempt) SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen"); else SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
        error.clear();
        if (!SDL_Init(SDL_INIT_VIDEO)) { error = std::string("No window can be opened: ") + SDL_GetError(); continue; }
        // SDL_Init forgets these
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
        const char* driver = SDL_GetCurrentVideoDriver();
        float size = 1;
        if (driver && !strcmp(driver, "x11")) if (float s = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay()); s > 0) size = s;
        window = SDL_CreateWindow("Nib", headless ? 64 : (int)(o.w * size), headless ? 64 : (int)(o.h * size), SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN | SDL_WINDOW_HIGH_PIXEL_DENSITY | (headless ? 0 : SDL_WINDOW_RESIZABLE | SDL_WINDOW_BORDERLESS));
        if (window) renderer = Renderer::create(window, folder + "/resources/fonts", error); else error = std::string("No window can be opened: ") + SDL_GetError();
        if (!renderer) SDL_Quit();
    }
    if (!renderer) return failed(error);
    postMain = [](std::function<void()> f) { Mailbox::box().post(std::move(f)); };

    LinuxPlatform platform;
    platform.window = window;
    platform.renderer = renderer.get();
    platform.resources = folder + "/resources";
    platform.forcedDark = o.dark;
    platform.headless = headless;
    platform.state = state;
    sys::makeFolders(state);
    int code = 0;
    {
        App app(platform, o.config.empty() ? paths::config() : o.config);
        platform.app = &app;
        if (headless) {
            app.start(o.paths, !o.fresh);
            code = runScript(app, platform, *renderer, o);
        } else {
            Window w(app, platform, *renderer);
            w.open(o);
            app.start(o.paths, !o.fresh);
            w.show();
            std::function<void()> tick = [&] { app.tick(clockNow()); platform.after(250, tick); };
            platform.after(250, tick);
            while (!w.gone()) w.turn();
            SDL_HideWindow(window);
        }
        platform.app = nullptr;
    }
    fflush(stdout);
    // Threads may still wait for programs that are ending, so nothing is taken apart under them.
    _exit(code);
}
