#pragma once
#include <array>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>
#include "../../sdk/nib_plugin.h"
#include "document.h"
#include "json.h"
#include "page.h"
#include "programs.h"

// Runs plugins on a thread of their own. The window tells the host what happens and draws the newest marks it has;
// it never waits for a plugin. All functions here are for the main thread.
struct PluginInfo {
    struct Command { std::string id, title; };
    struct Key { std::string key, windows, command, when; };
    std::string name, title, description;
    std::vector<std::string> start;  // command, file, language:python or always
    std::vector<Command> commands;
    std::vector<Key> keys;
    Json settings;                   // names with their default values
    bool readFolder = false;
    std::vector<std::string> names;  // of files it may read beside and above an open file
    std::string code;                // the WebAssembly file, for plugins from others
    bool edit = false;               // plugins from others: may change open files,
    std::vector<std::string> runs;   // and run these commands of Nib
    std::vector<std::string> programs;  // that it may start
    bool trash = false, readKeys = false;
    std::string gutter;              // what a click beside the line numbers does, told with NIB_TOUCH
    struct Side { std::string title, icon, command; } panel;  // in the sidebar, if it has a title. The command shows it
    struct FileItem { std::string title, command, when; };
    std::vector<FileItem> fileMenu;  // for files in the tree
    std::vector<std::string> permissions() const;             // short, to compare them with what was allowed
    static std::string describe(const std::string& permission);  // for people
    static bool parse(const Json& j, PluginInfo& out, std::string& error, bool ours = false);  // ours: may use any name for commands
};
struct PluginMark { int line, from, to; int kind, colour; std::string text = {}; };
struct PluginItem { std::string label, detail, tag; };
struct PluginFile { std::string path, tag; int colour; };

class PluginHost {
public:
    // What plugins ask of the window. Called on the main thread.
    struct Window {
        std::function<void(const std::string& text, bool error)> toast;
        std::function<void(const std::string& id)> command;
        std::function<void(const std::string& place)> open;
        std::function<void(Document&, const std::vector<Edit>&)> edit;
        std::function<void(Document&, Range)> select;
        std::function<void(Document&)> options;  // they changed, see option()
        std::function<void(const std::string& title, const std::vector<PluginItem>& items, std::function<void(int)> chosen)> pick;
        std::function<void(const std::vector<PluginItem>& items, std::function<void(int)> chosen)> menu;
        std::function<void(const std::string& question, const std::string& detail, const std::vector<std::string>& buttons, std::function<void(int)> chosen)> ask;
        std::function<void(const std::string& title, const std::string& text, std::function<void(std::string)> said)> prompt;
        std::function<void(const std::string& text)> copy;
        std::function<void()> redraw;
        // What they show, by the name of the plugin
        std::function<void(const std::string& plugin, const std::string& title, std::vector<PluginPart> parts)> panel;
        std::function<void(const std::string& plugin, const std::string& text)> field, status;
        std::function<void(const std::string& plugin, int ticket, std::vector<PluginPart> parts)> card;
        std::function<void(std::shared_ptr<Page> page, const std::string& title, const std::string& text, int at)> page;  // without rows: only go there
        std::function<void(std::shared_ptr<Page> page, const std::string& title, const std::string& text, bool open, int go)> graph;
        std::function<void(const std::string& plugin, int where, std::vector<PluginPart> parts)> about;
        std::function<void(Document&, std::shared_ptr<Sides>)> sides;  // null: gone
        std::function<void(const std::string& plugin, std::vector<PluginFile> files)> files;
        std::function<void(const std::string& name, bool on)> context;
        std::function<void(const std::string& plugin)> gone;  // it stopped, and with it all of the above
        std::function<void(const std::string& path)> trash;
        std::function<void(const std::string& plugin, int style)> caret;
        std::function<void()> keyAgain;  // send an empty key
        std::function<void()> keyDone;  // the next key can come
        std::function<void(Document*)> reload;  // null: look which files changed
        std::function<void(const std::string& key, const Json& value)> set;
    };
    // For plugins from others. They get a host, and so a thread, of their own.
    struct Confined {
        std::string library;    // Wasmtime
        std::string settings;   // Nib's own folder, whose files they never change
        int limitMs = 5000;     // for one event
    };
    PluginHost(Window w, std::string stateDir, Confined confined);
    PluginHost(Window w, std::string stateDir) : PluginHost(std::move(w), std::move(stateDir), Confined()) {}
    ~PluginHost();
    PluginHost(const PluginHost&) = delete;
    PluginHost& operator=(const PluginHost&) = delete;

    void add(const PluginInfo& info, NibPluginFn fn);  // fn is null if it has code
    void configure(const std::set<std::string>& off, const std::map<std::string, Json>& settings);
    struct Listed { PluginInfo info; bool on, running; std::string stopped; };  // stopped: why, if it broke a rule
    std::vector<Listed> list() const;

    void folder(const std::string& root);
    void opened(const std::shared_ptr<Document>& d);
    void closed(const Document& d);
    void changed(const Document& d, const Change& c);
    void saved(const Document& d);
    void view(const Document& d, int first, int last);  // lines, last not included; cheap if nothing changed
    void front(const Document* d, Range selection);
    void command(const std::string& id, const std::string& about = "");  // about: the path it is for
    void hover(const Document& d, Pos at, int ticket, bool bar);
    void tell(const std::string& plugin, int kind, int id, int a, const std::string& said = "", const Document* d = nullptr, Pos at = {});  // an event for one of them
    void touched(const Document& d, const PluginMark& m, int button);
    void active(bool front, bool sidebar);
    bool hasKeys() const { return keys_.plugin >= 0; }
    bool readsKeys(const Document& d) const;  // it can have those pressed in this file
    bool wantsText() const { return keys_.plugin >= 0 && keys_.text; }
    bool wantsKey(const std::string& name) const { return keys_.plugin >= 0 && keys_.names.count(name); }
    bool key(const std::string& k, bool typed, const Document& d, Pos anchor, Pos head);  // false: it cannot have this one
    bool keyBusy() const { return keyBusy_ > 0; }  // hold back further keys until keyDone
    std::string gutter() const;                // what a click there does, if anything
    void gutterClicked(const Document& d, int line);

    std::vector<PluginMark> marks(const Document& d, int first, int last) const;  // sorted by line and place, last not included
    void bars(const Document& d, const std::function<void(int line, int colour)>& f) const;  // of the whole file
    bool beside(const Document& d) const;                                                    // there is a column before the numbers
    int option(const Document& d, int which) const;  // -1: none
    bool idle() const;  // nothing is waiting, for tests

private:
    struct Shared;
    struct Plugin;
    struct Open;
    struct Task;
    void post(Task t);
    void start(int plugin, int id, std::vector<std::string> args, std::string folder, bool withErrors);
    void run(int plugin, int id, std::vector<std::string> args, std::string folder, std::string input, int ms, bool errors);
    void activate(int plugin);
    void deactivate(int plugin);
    void failed(int plugin, const std::string& why);
    void clear(int plugin);  // what it has put on the screen
    void wake(const Document* d);
    void send(Open& o, int plugin);
    Open* find(const Document& d);
    const Open* find(const Document& d) const;
    Open* byId(NibDoc id);
    void place(NibDoc id, int plugin, int revision, int first, int last, std::vector<PluginMark> marks);
    friend struct PluginCalls;

    Window window_;
    std::vector<std::unique_ptr<Plugin>> plugins_;
    std::vector<std::unique_ptr<Open>> docs_;
    std::map<std::string, Json> settings_;
    std::string root_;
    NibDoc next_ = 1, front_ = 0;
    Range selection_;
    std::string page_;  // the key of the page in front
    int active_ = 0;
    struct { int plugin = -1; bool text = false; std::set<std::string> names; } keys_;
    int keyBusy_ = 0;  // how many the plugin has not finished yet
    std::map<int, std::pair<int, std::shared_ptr<Process>>> live_;  // by id, with the plugin
    std::map<int, std::pair<NibDoc, long>> joined_;                 // by plugin: where the step for undo begins
    std::shared_ptr<Shared> shared_;
};
