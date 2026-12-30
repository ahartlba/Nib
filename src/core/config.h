#pragma once
#include <optional>
#include <array>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>
#include "commands.h"
#include "system.h"
#include "json.h"
#include "syntax.h"

struct Color {
    float r = 0, g = 0, b = 0, a = 1;
    Color alpha(float k) const { return {r, g, b, a * k}; }
    static Color mix(Color x, Color y, float t) { return {x.r + (y.r - x.r) * t, x.g + (y.g - x.g) * t, x.b + (y.b - x.b) * t, x.a + (y.a - x.a) * t}; }
    static bool parse(const std::string& s, Color& out);  // #rgb, #rrggbb, #rrggbbaa
};

struct Theme {
    std::string name;
    bool dark = false;
    Color background, panel, border, text, muted, faint, accent, selection, currentLine, match, shadow;
    Color error, warning, info, added, modified, deleted;
    std::array<Color, (size_t)Tok::Count> syntax;
    std::array<bool, (size_t)Tok::Count> italic{}, bold{};
    std::array<Color, 16> ansi;
    std::optional<Color> cursor;   // the accent colour if unset
    std::vector<Color> brackets;   // cycled by nesting depth; empty: all brackets look alike
    void apply(const Json& j, std::vector<std::string>& problems);
};
Theme builtinTheme(bool dark);       // the default of each kind
std::vector<Theme> builtinThemes();  // every theme that ships with the app

struct LangSettings {
    int tabSize = 0;            // 0: use editor.tabSize
    int insertSpaces = -1;      // -1: use editor.insertSpaces
    int formatOnSave = -1;
    std::string wordWrap;       // empty: use editor.wordWrap
    std::vector<std::vector<std::string>> servers;
};

struct Settings {
    std::string fontFamily = sys::kMac ? "SF Mono" : "JetBrains Mono", uiFontFamily = "System", terminalFontFamily;
    double fontSize = 13, lineHeight = 1.65, uiFontSize = 13, terminalFontSize = 12;
    bool ligatures = true, insertSpaces = true, detectIndentation = true, centered = true, smoothScrolling = true;
    bool tabOut = true, autoClose = true, autoIndent = true, currentLine = true, indentGuides = true, folding = true, cursorBlink = true, wordCompletion = true, quickSuggestions = true, parameterHints = true;
    int tabSize = 4, centeredColumns = 110, wordWrapColumn = 80;
    std::string wordWrap = "off";  // "on" at the edge of the text, "wordWrapColumn", or "bounded" by both
    std::string lineNumbers = "on", cursorStyle = "line", whitespace = "all", foldingControls = "mouseover";
    std::vector<int> rulers;
    bool trimTrailing = false, finalNewline = false, formatOnSave = false;
    std::string autoSave = "off";
    int autoSaveDelay = 1000;
    std::vector<std::string> exclude;
    std::string themeMode = "system", lightTheme = "Lichen", darkTheme = "Spruce";
    bool lintEnabled = true;
    int lintDelay = 500;
    std::string sbcl = "sbcl", chktex = "chktex";
    bool texPreview = true;
    bool markdownMath = true, terminalMouse = true;
    bool confirmDrop = true;  // before a drag in the file tree moves something
    std::string shell, notebookPython, sshProgram = "ssh", dockerProgram = "docker";
    std::vector<std::string> sshArguments, dockerArguments;
    std::map<std::string, LangSettings> languages;
    std::map<std::string, SlashLines> commands = defaultSlashCommands();  // typed as /name in the palette
    std::set<std::string> pluginsOff;
    std::map<std::string, Json> plugins;  // the settings of plugins
    LangSettings forLang(const std::string& id) const;
};

struct Binding {
    std::vector<std::string> chords;  // one or two, e.g. {"cmd+k", "cmd+c"}
    std::string command, when;
};
std::string normalizeChord(const std::string& s);
bool evalWhen(const std::string& expr, const std::set<std::string>& ctx);
Binding keyBinding(const std::string& keys, const std::string& command, const std::string& when = "");
std::vector<Binding> defaultBindings(bool windows = !sys::kMac);

class Config {
public:
    explicit Config(std::string dir);
    std::string dir() const { return dir_; }
    std::string settingsPath() const { return dir_ + "/settings.json"; }
    std::string keysPath() const { return dir_ + "/keybindings.json"; }
    void createDefaults();                       // writes commented starter files if missing
    void load(const std::string& projectRoot);
    bool filesChanged();                         // true when any watched file has a new timestamp
    bool setValue(const std::string& key, const Json& value, std::string& error);  // edits settings.json in place

    Settings settings;
    Theme light, dark;
    std::vector<Theme> themes;
    std::vector<Binding> bindings;
    std::vector<std::string> problems;

    // From the plugins, set before loading: their settings with default values, and keys that yours come after
    std::map<std::string, Json> pluginDefaults;
    std::vector<Binding> pluginBindings;

private:
    std::string signature() const;
    std::string dir_, project_, signature_;
};
std::string readTextFile(const std::string& path, bool* ok = nullptr);
bool writeTextFile(const std::string& path, const std::string& text);
