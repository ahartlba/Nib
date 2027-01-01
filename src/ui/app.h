#pragma once
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>
#include "canvas.h"
#include "config.h"
#include "devbox.h"
#include "editor.h"
#include "grid.h"
#include "inbox.h"
#include "lsp.h"
#include "plugins.h"
#include "project.h"
#include "remote.h"
#include "formula.h"
#include "terminal.h"
#include "texlint.h"
#include "texpreview.h"
#include "unsaved.h"

struct PictureRequest {
    std::string path;
    std::shared_ptr<std::string> svg;  // the text to draw instead of reading the file
    float pixels = 2;                  // per unit of an SVG
    std::shared_ptr<std::string> data = nullptr;  // a picture that is not in a file
};
struct LoadedPicture {
    int image = 0;  // 0 on failure
    float w = 0, h = 0;
    bool opaque = true, pale = false;  // pale: mostly light, where it is not see-through
    int frames = 1;
    long long bytes = 0;
    std::string kind, error;
    void judge(const std::vector<uint32_t>& pixels);  // sets opaque and pale
};
bool isSvg(const std::string& path);

struct VideoRequest {
    std::string path, type;             // type: such as video/mp4, may be missing
    std::shared_ptr<std::string> data;  // instead of the path
    bool loop = false;
};
// A video that is open. Everything happens on the main thread, and nothing waits.
class VideoPlayer {
public:
    virtual ~VideoPlayer() = default;
    bool ready = false, sound = false;
    float w = 0, h = 0;  // known once it is ready, as the length in seconds
    double length = 0;
    std::string error;
    virtual bool update() = 0;  // once for each frame: fetches the newest picture. False if nothing will change by itself
    virtual void play(bool on) = 0;
    virtual bool playing() const = 0;  // or about to
    virtual void seek(double seconds) = 0;
    virtual double at() const = 0;
    virtual int image() const = 0;  // for Canvas::image, 0 as long as there is none
};

// Services the operating system provides.
class Platform {
public:
    virtual ~Platform() = default;
    virtual void requestFrame() = 0;
    virtual void after(int ms, std::function<void()> f) = 0;
    virtual std::string clipboard() = 0;
    virtual void setClipboard(const std::string& s) = 0;
    virtual std::vector<std::string> openDialog(bool folder) = 0;         // files, or folders where the system asks for them separately
    virtual std::string saveDialog(const std::string& dir, const std::string& name) = 0;
    virtual int confirm(const std::string& title, const std::string& detail, const std::vector<std::string>& buttons) = 0;
    virtual int menu(const std::vector<std::string>& items) = 0;  // context menu at the pointer; "" is a separator, -1 means dismissed
    virtual bool dark() = 0;
    virtual bool reduceMotion() = 0;
    virtual bool familyExists(const std::string& family) = 0;
    virtual std::string resource(const std::string& rel) = 0;
    virtual std::string stateDir() = 0;
    virtual void reveal(const std::string& path) = 0;
    virtual bool openOutside(const std::string& path) = 0;  // in the program the system has for this kind of file
    virtual void openUrl(const std::string& url) = 0;  // http and https only
    virtual bool browse(const std::string& file) = 0;  // a page on this computer, in the browser
    virtual bool playsVideos() { return false; }
    virtual std::unique_ptr<VideoPlayer> openVideo(const VideoRequest& q) { return nullptr; }
    virtual bool trash(const std::string& path) = 0;
    virtual void windowTitle(const std::string& title, const std::string& path, bool edited) = 0;
    virtual void fullScreen() = 0;
    // Loads a PDF page or picture for Canvas::image. Empty margins are cut off when trim is set. Returns 0 on failure.
    // Draws a page of a PDF in memory: scale in pixels per point, black turned into ink. Only asked for where programs can be confined.
    virtual int loadFormula(const std::string& pdf, int page, float scale, Color ink, int& w, int& h) { return 0; }
    virtual int loadImage(const std::string& path, float zoom, bool trim, float& w, float& h) = 0;
    // Reads a picture without holding up the window, then calls back on the main thread.
    virtual void loadPicture(const PictureRequest& q, std::function<void(LoadedPicture)> done) = 0;
    virtual void dropImage(int id) = 0;
    virtual std::string commands() = 0;    // the folder with the nib command
    virtual void comeForward() = 0;
    virtual void newWindow() = 0;
    virtual void quit() = 0;
    virtual std::string mainMenu() { return ""; }  // where the menus are not part of the screen: shows them, returns the command
};

constexpr float kNoteBar = 32;  // the row of buttons above a notebook
struct Mouse {
    float x = 0, y = 0;
    int clicks = 1;
    bool right = false, shift = false, alt = false, cmd = false, ctrl = false;
};

struct Pane {
    std::vector<std::shared_ptr<Editor>> tabs;
    int active = -1;
    Box box, code;        // whole pane, and the scrollable text area
    float textX = 0;      // x of column zero before scrolling
    Box extra = {};       // what stands beside or above that, see graph.cpp
    float cellEnd = 0;    // right edge of the cells of a notebook
    float tabScroll = 0;
    std::vector<Box> tabBoxes;  // as last drawn, for drops
    Editor* front() const { return active >= 0 && active < (int)tabs.size() ? tabs[active].get() : nullptr; }
    Editor* current() const { auto* e = front(); return e && !e->term ? e : nullptr; }  // not for a terminal, which has no text to work on
    Terminal* terminal() const { auto* e = front(); return e ? e->term.get() : nullptr; }
};

std::shared_ptr<Editor> makeField(const std::string& text = "");  // for one line of text
std::string keyLabel(const std::string& chord);  // a shortcut as it is shown
bool suggestByte(const Document& d, unsigned char c);  // part of a name that completion can finish

class App {
public:
    App(Platform& platform, std::string configDir);
    ~App();
    void start(const std::vector<std::string>& paths, bool restore);

    // Input. key() receives candidate spellings of one key press, best first.
    bool key(const std::vector<std::string>& chords) { settleFocus(); bool r = press(chords); settleFocus(); return r; }
    void insertText(const std::string& text);
    void setMarked(const std::string& text) { marked_ = text; touch(); }
    Box caretBox() const { return caret_; }
    bool wantsHand() const { return hand_; }
    bool shellsBusy() const;  // a program runs in some terminal
    bool overText() const { return overText_ || (overPart_ && !resize_ && !dnd_.on); }
    void mouseDown(const Mouse& m);
    void mouseDrag(const Mouse& m);
    void mouseUp(const Mouse& m);
    void mouseMove(const Mouse& m);
    void mouseLeave();
    Box nameBox(const std::string& text) const { for (auto& b : nameBoxes_) if (b.text == text) return b.box; return {}; }  // for tests
    void modifiers(bool cmd);
    std::string asked_;  // the last question of a plugin or about a container, for tests  // the key for links was pressed or released
    // Files dragged in from other apps
    bool dragOver(const Mouse& m);
    void dragExit();
    void dropFiles(const std::vector<std::string>& paths, const Mouse& m);
    int resizing() const { return resize_; }  // over a pane border: 1 moves sideways, 2 up and down
    void scroll(float dx, float dy, bool precise);
    void setFullScreen(bool on) { fullScreen_ = on; touch(); }
    void setWindowButtons(float left, float right) { leftButtons_ = left; rightButtons_ = right; touch(); }  // room the window's own buttons take in the title area
    void imagesLost();  // the graphics card was reset
    bool inTitleBar(float x, float y) const;  // empty title area that should drag the window

    bool frame(Canvas& c, double now);  // returns true while something is animating
    void tick(double now);              // called a few times per second
    Color background() const { return theme().background; }
    bool isDark() const { return theme().dark; }
    const Theme& look() const { return theme(); }  // for what the platform draws itself
    void appearanceChanged() { touch(); }
    void setActive(bool active);
    bool prepareQuit();
    Editor* openPath(const std::string& path, bool ready = false);  // file[:line[:column]] or a folder, which gives nothing
    void zoomGesture(double factor, double points);  // pinch or Control + wheel
    void run(const std::string& command);
    std::string keyFor(const std::string& command) const;  // e.g. "cmd+shift+p"
    std::string debugState() const;                         // for scripted UI tests

private:
    enum class Dock { Bottom, Left, Right, None, Pane };  // Pane: a tab among the files
    struct Command { std::string title; std::function<void()> fn; };
    struct DocInfo {
        std::vector<std::shared_ptr<LspClient>> clients;
        int syncGen = 0, lintGen = 0, saveGen = 0, attached = 0;
        bool conflict = false;
        int keptAs = 0, keptRev = 0, keptOutputs = 0;  // how its unsaved changes are kept, 0 for not at all
        double keepAfter = 0;
        int sentRev = -1;  // of a notebook, whose code is sent whole
        std::string python, pythonKey;  // version the servers check against, and what it was derived from
    };
    enum class Focus { Editor, Terminal, Palette, Find, Replace, Search, SearchReplace, Tree, Problems, Side, SideText };
    struct Hot { Box box; int layer; std::function<void(const Mouse&)> down; std::function<void(float, float)> wheel; bool hand; std::function<void()> menu = nullptr; Terminal* shell = nullptr; };

    // ---- app.cpp: state, files, commands, input
    void registerCommands();
    void add(const std::string& id, const std::string& title, std::function<void()> fn) { commands_[id] = {title, std::move(fn)}; }
    const Theme& theme() const;
    void touch() { platform_.requestFrame(); }
    void toast(const std::string& text, bool error = false);
    void reloadConfig(bool first = false);
    void applyOptions(Editor& e);
    std::set<std::string> contexts() const;
    bool press(const std::vector<std::string>& chords);
    bool runBinding(const std::string& chord);
    bool listKey(const std::string& chord);
    bool terminalKey(const std::string& chord);
    void afterCommand(bool reveal);
    void withEditor(const std::function<void(Editor&)>& f);
    void guarded(Editor& e, const std::function<void(Editor&)>& f);  // pages of changes cannot be edited
    Editor* target() const;  // the text field or editor that has focus
    Editor* field() const;

    Pane& pane() { return panes_[activePane_]; }
    Editor* editor() const { return panes_[activePane_].current(); }
    std::shared_ptr<Document> findDoc(const std::string& path) const;
    std::vector<std::shared_ptr<Document>> docs() const;
    void adopt(const std::shared_ptr<Document>& d);
    void release(const std::shared_ptr<Document>& d);
    Editor* show(std::shared_ptr<Document> d, bool activate = true);
    // On another computer both take a moment the first time: they return at once, and come back with ready
    Editor* openFile(const std::string& path, std::optional<Range> at = {}, bool activate = true, bool ready = false);
    void openFolder(const std::string& path, bool ready = false);
    void newFile(const std::string& lang = "plaintext");
    bool save(Editor& e, bool as = false, const std::string& to = "");  // to: the path that was chosen
    bool confirmClose(Document& d);
    void closeTab(int pane, int tab, bool ask = true);
    void selectTab(int pane, int tab);
    void split(Side side = Side::Right);
    int addPane(int at, Side side);  // -1 when there is no room
    void removePane(int i);
    void placePanes();
    void takeTab(int pane, int tab);  // removes it, and the pane with its last tab
    std::shared_ptr<Editor> copyOf(const Editor& e) const;
    struct Drop { int pane = -1; Side side = Side::Center; int tab = -1; Box mark; };
    Drop dropAt(float x, float y) const;
    void drop(const Drop& to, const std::shared_ptr<Editor>& tab, const std::vector<std::string>& paths, bool copy);
    void focusSide(Side side);
    void moveTab(int dir);
    void openBeside(const std::string& path);
    void grab(const Mouse& m, const std::string& label, std::shared_ptr<Editor> tab, const std::string& path, std::function<void()> click = nullptr);
    void drawDrag(Canvas& c);
    void reindex();
    void saveSession();
    void restoreSession(const Json& session);
    Json layout() const;
    void applyLayout(const Json& layout);
    Editor* reopen(const Json& tab);
    void jumpTo(Pos p);
    void pushPlace();
    void navigate(int dir);
    void revealCaret(Editor& e, bool center = false);
    void updateTitle();
    void zoom(double delta);
    void saveZoom();
    double zoomSize_ = 0;       // exact size during a gesture, before rounding
    bool zoomPending_ = false, zoomAnchored_ = false;
    int zoomGen_ = 0;
    float zoomHeld_ = 0;        // how far down the line is that a zoom keeps in place
    std::string relative(const std::string& path) const;

    // ---- lang.cpp: language servers, linting, git, completion
    std::vector<std::shared_ptr<LspClient>> clientsFor(Document& d);
    void attach(const std::shared_ptr<Document>& d);  // to its servers. For a file on another computer this may take a moment
    void attachNow(const std::shared_ptr<Document>& d);
    void detach(Document& d);
    void docChanged(Document* d, const Change& c);
    void flush(Document& d);
    void scheduleLint(Document& d);
    std::shared_ptr<LspClient> provider(Document& d, const std::string& capability);
    Json docPosition(Document& d, Pos p) const;
    void suggest(bool manual, const std::string& trigger = "");
    void askSuggestions(int attempt, int waited = 0);
    bool starting(Document& d);
    bool waitForServer(const std::string& cap, std::function<void()> again, int left = 125);
    void filterSuggestions();
    void acceptSuggestion();
    void closeSuggest() { sug_.open = false; sug_.seq++; }
    void definition(Pos p);
    void references();
    void rename();
    struct TexHit { std::string path; TexName name; };
    std::vector<TexHit> texHits(TexArg kind);  // labels or citation keys of the project, unsaved edits included
    bool applyWorkspaceEdit(const Json& edit, bool quiet = false);  // quiet: says nothing if only the open file changed
    void format(Editor& e, std::function<void()> then);
    void symbols();
    void requestHover(Pos p, bool withServer);
    void nextProblem(int dir);

    // ---- assist.cpp: parameters, fixes, snippets, symbols of the project
    void registerAssist();
    struct Hint { std::string label, note; std::pair<int, int> span{0, 0}; };  // span: the parameter being written
    struct { bool open = false, picked = false; std::vector<Hint> all; int sel = 0, seq = 0, rev = 0; Pos at; Document* doc = nullptr; } hint_;
    void typedForHint(const std::string& raw);
    void askHint(bool manual);
    void followHint();
    void nextHint(int dir);
    void closeHint() { hint_.open = false; hint_.seq++; touch(); }
    void drawHint(Canvas& c);
    struct CodeAction { std::shared_ptr<LspClient> client; Json action; };
    void askActions(Range at, const std::string& only, std::function<void(std::vector<CodeAction>)> done);
    void quickFix(int left = 40);
    void organizeImports();
    void perform(const CodeAction& action);
    std::map<std::string, std::vector<SnippetEntry>> snippets_;  // by language, read when first needed
    const std::vector<SnippetEntry>& snippetsFor(const Lang& lang);
    SnippetVars snippetVars(Editor& e);
    void addSnippets(Document& d, int line);
    void putSnippet(Editor& e, int before, const std::string& body);
    void moveStop(int dir);
    void offerChoices();
    void insertSnippet();
    void configureSnippets();
    struct { int seq = 0; bool fresh = false, shown = false; std::string asked; } everywhere_;
    void findSymbols(const std::string& query);

    // ---- side.cpp: what plugins show
    struct Panel {  // a panel in the sidebar
        std::string plugin, title, icon, command, shown;  // shown: its title at the moment
        std::vector<PluginPart> top, rows, signs;
        std::shared_ptr<Editor> text;  // its field
        std::string told;              // what the plugin knows of that
        int field = 0, sel = 0;
        float scroll = 0;
        bool on = true, guest = false;
    };
    std::vector<std::unique_ptr<Panel>> sides_;
    std::string sideOn_;  // the plugin whose panel the sidebar shows instead of the files
    std::map<std::string, std::string> statuses_;
    std::map<std::string, std::vector<PluginFile>> fileMarks_;
    std::map<std::string, std::pair<int, std::string>> fileMark_;  // all of them, and the folders above
    std::set<std::string> pluginContexts_;
    Panel* side();  // the one that shows
    const Panel* side() const;
    void connectSides(PluginHost::Window& w);
    void addSide(const PluginInfo& info);
    void tellSide(Panel& s, int id, int what);
    void tellFront();  // where the person is
    void markFiles();
    Color plugColour(int colour) const;
    std::shared_ptr<Document> findView(const std::string& key) const;
    void showPage(std::shared_ptr<Page> p, const std::string& title, const std::string& text, int at);
    void openFromView(int line);
    void resetHover();
    bool sideKey(const std::string& chord);
    void sideIcon(Canvas& c, const std::string& icon, Box b, Color col);
    float sideIcons(Canvas& c, float right, float y, bool files);
    void drawSide(Canvas& c);
    void closeTabsOf(const std::string& path);
    void drawList(Canvas& c, Box area, Panel& s, bool keys, std::function<Panel*()> find, std::function<void(int id, int what)> tell);

    // ---- remote.cpp: folders on other computers
    void registerRemote();
    void chooseHost();
    void chooseFolder(const std::string& host, const std::string& folder);  // empty: the home folder
    void answerRemote(const std::string& host, const remote::Question& q, std::function<void(std::optional<std::string>)> reply);
    void reachHost(const std::string& host, std::function<void()> then, std::function<void()> otherwise, bool quiet);  // a container has to be running
    void connectHost(const std::string& host, std::function<void()> then, std::function<void()> otherwise = nullptr, bool quiet = false);
    std::vector<std::string> openOn(const std::string& host);  // files and folders that are shown
    void connectAgain(const std::string& host, bool quiet);
    void openAddress(const std::string& path);                 // of a file or folder, once there is a connection
    void openRemote(const std::string& path, std::function<void()> then = nullptr, std::function<void()> otherwise = nullptr);
    void resumeRemote(const Json& session, std::vector<Unsaved::Item> items);
    void leaveFolder();
    bool trash(const std::string& path);
    struct Again { double at; int tries = 0; };
    std::map<std::string, Again> again_;  // hosts whose connection was lost, and when to try the next time
    int remoteTurn_ = 0;                // only the last folder that was asked for opens
    std::set<std::string> treeAsked_;   // folders of the tree that are being read
    std::string heldRoot_;              // the folder of the last time, while there is no connection yet
    std::vector<Unsaved::Item> heldItems_;   // and what was not saved in it

    // ---- container.cpp: folders in containers
    struct BoxStep { std::string title; std::vector<std::string> argv; std::string cwd; };
    struct Making { std::shared_ptr<Process> now; bool stopped = false; };
    struct BoxUser { std::string user, folder; std::vector<std::string> variables; };
    void registerContainers();
    Json boxNotes();
    void noteBox(const std::string& kind, const std::string& key, Json v);
    std::vector<std::string> docker(const std::vector<std::string>& arguments) const;
    std::string dockerTrouble(int status, const std::string& said) const;
    std::string boxFolder();
    void runSteps(std::vector<BoxStep> steps, std::function<void(bool)> done);
    void lookAtBox(const std::string& name, std::function<void(int status, std::string said, std::string state, Json config)> then);
    void chooseContainer();
    void startContainer(const std::string& name, std::function<void(bool)> then);
    void offerContainer();
    void chooseImage(const std::string& folder);
    void reopenInContainer(bool again, const std::string& file = "");
    void makeContainer(std::shared_ptr<devbox::Config> c, bool old);
    void finishContainer(std::shared_ptr<devbox::Config> c);
    std::shared_ptr<Making> making_;            // the steps that are being taken
    std::string boxLog_;                        // and what they said
    std::map<std::string, BoxUser> boxes_;      // by the name of the container: who to be there

    // ---- graph.cpp: points on lanes, and the sides of a merge
    struct GraphView { Panel side; int rev = -1, font = 0; float wide = 0; std::string told; };
    std::map<std::string, GraphView> graphs_;  // by the key of the page
    struct NameBox { Box box; std::string id, text; std::weak_ptr<Graph> graph; };
    std::vector<NameBox> nameBoxes_;  // as last drawn, for drops
    const NameBox* nameAt(float x, float y) const;
    void connectGraphs(PluginHost::Window& w);
    void goToBlock(Document& d, int block);
    void placeExtra(Pane& p);
    std::vector<std::string> breakLines(Canvas& c, int font, const std::string& text, float w);
    std::vector<Color> laneColours() const;
    void drawGraph(Canvas& c, int pane);
    void drawSides(Canvas& c, int pane);
    void graphState(Json& j) const;
    void glide(Editor& e, double maxY);  // scrolls a bit further towards where it is going

    // ---- picture.cpp
    struct Picture : LoadedPicture { int rev = -1; float pixels = 0; bool busy = false; double used = 0; };
    std::map<Document*, Picture> pictures_;
    float panX_ = 0, panY_ = 0;
    void registerPictures();
    void wantPicture(const std::shared_ptr<Document>& d, float pixels);
    void dropPicture(Document* d);
    void trimPictures();
    void zoomPicture(int pane, double factor, float x, float y);
    int pictureAt(float x, float y) const;
    void drawPicture(Canvas& c, int pane);
    std::string pictureNote(const Document& d) const;

    // ---- notebook.cpp: cells, their outputs and formatted Markdown
    struct Note;
    std::map<Document*, std::shared_ptr<Note>> notes_;
    void registerNotebooks();
    double lineTop(const Editor& e, int line) const;   // from the top of the text; also for other files
    std::pair<int, int> rowAtY(const Editor& e, double y) const;  // the line and which of its rows
    int lineAtY(const Editor& e, double y) const { return rowAtY(e, y).first; }
    std::pair<float, double> spotOf(const Editor& e, Pos p) const;  // from the left and the top of the text
    double textHeight(const Editor& e) const;
    double mostScroll(const Editor& e, float view) const;
    bool lineShown(const Editor& e, int line) const;
    std::string placeName(const Document& d, int line) const;
    int cellIndex(const Editor& e) const;
    Note& noteOf(Document& d);
    void dropNote(Document* d);
    void trimNotes(bool lost);
    // Formulas in Markdown. They are compiled together after a frame that asked for new ones.
    struct Formula {
        struct Shot { int id = 0, w = 0, h = 0; float scale = 0; Color ink; double used = 0; };
        std::shared_ptr<std::string> pdf;
        FormulaPage at;
        bool done = false;
        std::vector<Shot> shots;  // for the sizes and colours it is seen in
        double used = 0;
    };
    std::map<std::string, Formula> formulas_;  // by commands and source
    std::vector<std::pair<std::string, std::string>> wanted_;
    std::vector<std::vector<std::pair<std::string, std::string>>> formulaRuns_;
    bool formulaBusy_ = false;
    int formulaRev_ = 0;
    const Formula* formula(const std::string& commands, const std::string& source);  // null until it can be shown
    void startFormulas();
    void drawFormula(Canvas& c, const std::string& key, float x, float baseline, float k);
    struct Drawn* drawnMarkdown(Canvas& c, Document& d, const std::string& key, const std::string& source, const std::string& folder, const Json& attached, float width);
    void drawPreview(Canvas& c, int pane);
    void layoutCells(Canvas& c, Pane& p, Editor& e);
    void drawCells(Canvas& c, int pane, double scroll);
    void drawParts(Canvas& c, Document& d, const std::string& key, bool output, float x, float y, const Box& clip);
    void selectCell(Editor& e, int cell, bool edit);
    void cellMenu(bool output = false);
    void drawNoteBar(Canvas& c, int pane);
    // Selected text in an output or a formatted cell, as offsets into what it says
    struct { Document* doc = nullptr; std::string key; bool output = false; int clicks = 1; size_t from = 0, to = 0, a = 0, b = 0; } part_;
    bool overPart_ = false;
    std::pair<size_t, size_t> partSpan(const Mouse& m);
    void partDown(int pane, const std::string& key, bool output, const Mouse& m);
    void partDrag(const Mouse& m);
    std::string partText() const;
    std::string outputText(Document& d, const std::string& key) const;
    Json notebookState(const Editor& e) const;
    int plotsShown(const Editor& e) const;

    // ---- kernel.cpp: running cells
    struct Kernel;
    std::map<Document*, std::shared_ptr<Kernel>> kernels_;
    std::string notebookPython(const Document& d) const;
    std::string projectPython(const std::string& path) const;  // the interpreter a file belongs to
    Kernel& kernel(Document& d);
    const Kernel* kernelOf(const Document& d) const;
    std::string kernelState(const Document& d) const;
    char cellState(const Document& d, const std::string& key, double* took = nullptr) const;
    void startKernel(Document& d);
    void stopKernel(Document* d);
    void kernelEnded(Document& d);
    void kernelEvent(Document& d, const Json& event);
    void runCells(Document& d, int from, int to);
    void runNext(Document& d);
    void interruptKernel(Document& d);
    bool ranNow(const Document& d, const std::string& key) const;  // the cell runs, or did since the kernel started
    std::string videoState(const Editor& e) const;
    void drawVideo(Canvas& c, Document& d, const std::string& key, size_t id, Box b, const Box& clip);
    void pauseUnseen();
    void browseOutput(Document& d, const std::string& key, int output);  // -1: all of the cell
    std::string browsed_;  // the last page that went to the browser, for tests
    struct { Document* doc = nullptr; size_t id = 0; Box track; bool played = false; } slide_;  // the slider of a video that is held
    void slideVideo(float x);
    void listOutputs(Document& d, const std::string& key);
    void outputsChanged(Document& d, const std::string& key);
    void clearOutputs(Document& d, const std::string& key);

    // ---- palette and panels
    enum class PMode { Files, Commands, Slash, Symbols, Everywhere, Line, Themes, Language, Places, Prompt };
    struct PItem { std::string label, detail, right; std::vector<int> hits; std::function<void()> run, preview; int score = 0; std::string fill = {}; };  // fill: what Tab puts into the box
    void openPalette(PMode m, const std::string& text = "");
    std::string fileTarget() const;       // what file commands act on: the right-clicked item, the tree's selection or the open file
    void fileMenu(const std::string& path);
    std::vector<std::string> fileTargets() const;  // the same for commands that take several; none lies in another
    void selectInTree(const std::string& path);
    void pickRange(int to);
    void clickTree(const std::string& path, const Mouse& m, bool had);  // had: the tree had the keys before
    std::string treeFolderAt(float x, float y) const;  // where something dropped there goes, or "" beside the tree
    enum class Transfer { Move, Copy, Paste };         // Paste copies too, but takes a free name instead of asking
    bool canTransfer(const std::vector<std::string>& from, const std::string& dir, Transfer how) const;  // at least one of them
    bool canTransfer(const std::string& from, const std::string& dir, Transfer how) const;
    void transfer(const std::vector<std::string>& from, const std::string& dir, Transfer how, bool ask);
    void drawTreeDrop(Canvas& c);
    void moved(const std::string& from, const std::string& to);
    void prompt(const std::string& title, const std::string& value, std::function<void(const std::string&)> done);
    void refreshPalette();
    const SlashLine* slashFor(const std::string& name);  // what /name does for the open file
    void listSlash(const std::string& typed);
    void fillPalette(const std::string& text);
    void runSlash(const std::string& name, const std::string& args);
    void closePalette(bool cancelled);
    void openFind(bool replace);
    void updateFind(bool jump);
    void startSearch(bool again = false);  // again: after a replacement
    void toggleTerminal();
    int startTerminal(Dock dock);  // -1 when it did not start
    void readInbox();
    void startPlugins();
    void loadGuests();     // plugins from others, from the folder beside the settings
    void switchPlugin(const std::string& name, bool on);
    void introduce(const PluginInfo& info);  // its commands, keys and settings
    template <class F> void eachHost(F f) { if (plugins_) f(*plugins_); if (guests_) f(*guests_); }
    std::string guestFolder() const { return config_.dir() + "/plugins"; }
    void applyPlugins();  // after settings were read
    void commandPlugin(PluginHost& h, const std::string& id);
    std::deque<std::pair<std::vector<std::string>, std::string>> keyLine_;  // keys, or else text
    bool handing_ = false;  // one of them is being handled
    int pluginCaret_ = 0;  // NIB_CARET_
    std::string caretOf_;
    PluginHost* keyReader() const;
    bool offerText(const std::string& text);
    void nextKeys();
    std::unique_ptr<PluginHost> plugins_, guests_;  // those that come with Nib, and all others
    struct Guest { std::string folder; PluginInfo info; std::string error; };
    std::vector<Guest> guestList_;
    PluginHost::Window pluginWindow_;
    std::vector<std::string> guestCommands_;
    size_t ownBindings_ = 0;  // of the plugins that come with Nib
    std::map<std::string, Json> ownDefaults_;
    std::map<const Document*, std::pair<int, int>> seen_;  // the lines drawn in this frame
    std::unique_ptr<Inbox> inbox_;
    std::unique_ptr<Unsaved> unsaved_;
    int keptCount_ = 0;
    double keepNext_ = 0, takenAt_ = 0;
    std::string keptSession_;
    void keepUnsaved();
    void restoreUnsaved(std::vector<Unsaved::Item> items);
    Json sessionNow() const;
    struct Waiting { std::string name; std::vector<std::string> paths; bool terminal; };
    std::vector<Waiting> waiting_;  // nib --wait, until its files are closed
    bool newTerminal();
    void paneTerminal(Side side);  // a new one as a tab in the active pane, or in a new pane beside it
    void closeTerminal(int i);
    int terminalIndex(const Terminal* t) const;
    bool findTab(const Terminal* t, int& pane, int& tab) const;
    void toPane(int i, int pane, int slot);  // makes a terminal a tab
    void dropTerminal(const Drop& to, int i, bool all);
    void settleFocus();  // focus on a pane that shows a terminal is focus on that terminal
    void focusEditor() { if (!pal_.open) focus_ = Focus::Editor; }  // for what arrives late: an open palette keeps the keys
    void tabMenu(int pane, int tab);
    std::string tabName(const Editor& e) const;
    std::string terminalName(int i) const;
    void followTerminal();
    void refreshTree();
    void activateTree(int row);

    // ---- view.cpp: drawing
    void layout(Canvas& c);
    void drawPane(Canvas& c, int index);
    void drawTabs(Canvas& c, int index);
    void drawWelcome(Canvas& c, Box b);
    void drawTree(Canvas& c);
    void drawTerminal(Canvas& c, Dock d);
    void drawScreen(Canvas& c, int i, Box g, Color back);
    void scrollTerminal(int i, float dy);
    struct { std::weak_ptr<Terminal> shell; int button = 3; Pos cell{-1, -1}; } report_;  // the mouse as told to a program
    Screen::Link terminalLink(int i, const Mouse& m) const;  // under the mouse, if any
    void openLink(const std::string& url, const std::string& host = "");  // host: where the terminal runs that shows it
    std::string opened_;  // the last one
    bool reports(int i) const;  // the program in it wants the mouse
    bool reportMouse(int i, Screen::MouseEvent e, int button, const Mouse& m);
    void drawProblems(Canvas& c);
    void drawPalette(Canvas& c);
    void drawFind(Canvas& c);
    void drawSearch(Canvas& c);
    void drawSuggest(Canvas& c);
    void drawHover(Canvas& c);
    void drawPill(Canvas& c);
    void drawToast(Canvas& c);
    void card(Canvas& c, Box b, float radius, std::function<void(float, float)> wheel = {});
    void drawField(Canvas& c, Editor& e, Box b, const std::string& placeholder, bool focused, Focus focus);
    void toggle(Canvas& c, Box b, const std::string& label, bool on, std::function<void()> f);
    bool hot(Box b, std::function<void(const Mouse&)> down, bool hand = true);  // registers a click target, returns hover
    void closeIcon(Canvas& c, Box b, Color col);
    std::string fit(Canvas& c, int font, const std::string& s, float w);
    void drawHits(Canvas& c, int font, float x, float base, const std::string& s, const std::vector<int>& hits, Color normal, Color strong, float maxW);
    Pos posAt(const Pane& p, float x, float y) const;
    double cellAt(const Pane& p, float x) const;
    int codeFont(Tok kind) const;

    Platform& platform_;
    Config config_;
    std::map<std::string, Command> commands_;
    std::string root_;
    std::vector<Pane> panes_{1};  // in the reading order of the grid
    Grid grid_;
    int resize_ = 0, divider_ = 0;
    float held_ = 0;  // from the edge of a panel to where it was taken
    struct { bool on = false, outside = false; float x = 0, y = 0; std::string label, path, name; std::weak_ptr<Editor> tab; std::weak_ptr<Terminal> term; bool all = false; std::function<void()> click; Box mark; std::vector<std::string> items; std::string into; } dnd_;  // items: of the tree, also folders; into: the folder it would go to
    int dragGen_ = 0;
    int activePane_ = 0, untitled_ = 0;
    bool fullScreen_ = false;  // no window buttons to keep clear of
    float leftButtons_ = 84, rightButtons_ = 0;
    std::map<Document*, DocInfo> infos_;
    std::vector<std::pair<std::string, Pos>> closed_;
    std::vector<std::string> files_, recent_, folders_;
    std::map<std::string, Json> layouts_;  // of the folders opened before
    bool indexing_ = false, indexAgain_ = false;  // again: something changed while the folder was read

    struct Place { std::string path; std::weak_ptr<Document> doc; Pos pos; };
    std::vector<Place> back_, forward_;

    Focus focus_ = Focus::Editor;
    std::string pending_;  // first half of a two part shortcut
    std::string marked_;

    std::map<std::string, std::shared_ptr<LspClient>> servers_;
    std::map<std::string, int> crashes_;
    std::set<std::string> hinted_;

    struct {
        bool open = false, manual = false;
        PMode mode = PMode::Files;
        std::shared_ptr<Editor> input;
        std::string title;
        std::vector<PItem> all, shown;
        int sel = 0;
        float scroll = 0;
        std::function<void(const std::string&)> done;
        std::function<void()> dismissed;                               // nothing was entered
        std::function<std::optional<PItem>(const std::string&)> other;  // what the text itself stands for, if it is not in the list
        std::string themeBefore;
        bool secret = false;  // a password, drawn as stars
        bool loading = false, enter = false;  // Enter pressed before the list arrived
    } pal_;
    struct { bool open = false, replace = false, regexError = false; FindOptions opt; std::shared_ptr<Editor> query, with; std::vector<Range> hits; int rev = -1; Document* doc = nullptr; std::string key; } find_;
    struct { bool open = false, running = false, stale = false; FindOptions opt; std::shared_ptr<Editor> query, with; std::vector<SearchHit> hits; std::shared_ptr<SearchJob> job; int sel = 0; float scroll = 0; int gen = 0; std::string title;
        bool replace = false, busy = false;       // busy: files are being changed
        std::string asked; FindOptions askedOpt;  // what the hits are for
        std::string note;                         // what was replaced
        std::vector<SearchHit> dropped;           // taken off the list by hand
    } search_;
    // Before and after the last replacement in files, to take it back
    struct Replaced { std::string path, before, after; bool saved = true; };
    std::vector<Replaced> replaced_;
    void replaceFound(std::vector<SearchHit> hits, bool all);
    void undoReplaced();
    void refreshHits(const FileReplaced& r);
    bool dropped(const SearchHit& h) const;
    void openSearch(bool replace);
    void afterSave(Document& d);
    struct SItem { std::string label, insert, detail, filter, sort; int kind = 0, score = 0; std::optional<Range> range; std::vector<Json> extra; std::vector<int> hits; bool word = false, snippet = false, own = false; };  // own: a snippet from a file
    struct { bool open = false, manual = false, moved = false; std::vector<SItem> all; std::vector<int> shown; int sel = 0, seq = 0, ask = 0; float scroll = 0; Pos start; bool incomplete = false; std::string trigger; } sug_;
    struct { bool open = false; std::string text; std::vector<Diagnostic> diags; Pos at; int seq = 0; Box box; TexShot shot; std::string preview; float x = -1; std::map<std::string, std::vector<PluginPart>> cards; } hover_;  // cards: of plugins
    struct Preview { int image = 0; float w = 0, h = 0; bool paper = false, busy = true; std::string error; unsigned used = 0; };
    std::map<std::string, Preview> previews_;  // by what was compiled
    unsigned previewClock_ = 0;
    bool compiling_ = false;
    std::string compilingKey_;
    std::function<void()> nextCompile_;        // only the latest request waits
    bool requestPreview(Pos p);
    void compilePreview(const std::string& key, const TexShot& shot, TexSetup setup, const std::string& colour, bool plain);
    TexSetup texSetupFor(Document& d);
    struct TreeRow { std::string path, name; int depth; bool dir, open; };
    struct { bool open = false, automatic = false; std::vector<TreeRow> rows; std::set<std::string> expanded, picked; std::string target, anchor; int sel = 0; float scroll = 0, anim = 0; Box card, area; } tree_;
    // picked: several rows at once, empty while there is only sel. anchor: where a range starts
    struct { std::vector<std::string> paths; bool cut = false; } fileClip_;  // copied or cut in the tree
    struct { bool open = false; int sel = 0; float scroll = 0, anim = 0; } problems_;
    // Terminals start at the bottom. Each can be dragged to a side of the window or into a pane, by its name.
    // One in a pane whose folder is not open now goes on without a tab until the folder comes back.
    struct TermView { std::shared_ptr<Terminal> t; Dock dock = Dock::Bottom; float scroll = 0; std::optional<std::pair<Pos, Pos>> sel = {}; bool commands = false, waiting = false; Box grid = {}; std::string id = "", host = ""; };  // commands: for /run and the like, waiting: for its prompt
    struct TermPanel { float size = 0, anim = 0; Box grid, box; const Terminal* front = nullptr; };  // size: 0 is the usual one
    struct { bool open = false; std::vector<TermView> tabs; int active = 0; TermPanel panels[3]; float cell = 8, line = 16; } term_;
    TermPanel& panel(Dock d) { return term_.panels[(int)d]; }
    TermView* term();                          // the one keys and commands are for, or null
    const TermView* term() const { return const_cast<App*>(this)->term(); }
    int docked() const;                        // how many are not in panes
    int frontTerminal(Dock d) const;           // the one a side shows, or -1
    float panelSize(Dock d) const;
    Dock dockAt(float x, float y) const;       // the side a dragged terminal goes to, or None over the panes
    Drop dropSpot() const;
    void moveTerminal(int i, Dock to, bool all);  // all: with those next to it
    struct { std::string text; bool error = false; double until = 0; float anim = 0; } toast_;

    // Frame state
    std::vector<Hot> hots_, lastHots_;
    int layer_ = 0;
    Mouse mouse_;
    bool mouseIn_ = false, hand_ = false, overText_ = false, active_ = true;
    enum class Drag { None, Text, Word, Line, Column, Scrollbar, Terminal, Field, Item, Divider, Picture, Panel, Part, Report, Video } drag_ = Drag::None;
    Pos dragAnchor_;
    Range dragRange_;
    double dragCell_ = 0;
    int dragPane_ = 0;
    int hoverGen_ = 0;
    double now_ = 0, last_ = 0, blinkFrom_ = 0, lastFileCheck_ = 0;
    float dt_ = 0;
    bool moving_ = false, blinkOn_ = true;
    bool follow_ = false;  // a list scrolls to its selection, after a key
    Box caret_, work_;
    float width_ = 1000, height_ = 700, cell_ = 8, columnCell_ = 0, lineH_ = 21, uiScale_ = 1;
    struct { Document* doc = nullptr; int rev = -1; Pos at; std::optional<Pos> a, b; } bracket_;
    int fontUi_ = 0, fontUiBold_ = 0, fontSmall_ = 0, fontTitle_ = 0, fontCode_[4] = {}, fontTerm_[4] = {};
    std::weak_ptr<bool> alive() const { return alive_; }
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
    float approach(float value, float goal, float speed = 16);
};
