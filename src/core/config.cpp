#include "config.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include "remote.h"
#include "system.h"
#include "text.h"

std::string readTextFile(const std::string& path, bool* ok) {
    if (remote::is(path)) {
        std::string text, error;
        const bool y = sys::readFile(path, text, error);
        if (ok) *ok = y;
        return y ? text : "";
    }
    std::ifstream f(sys::native(path), std::ios::binary);
    if (ok) *ok = (bool)f;
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}
bool writeTextFile(const std::string& path, const std::string& text) {
    if (std::string error; remote::is(path)) return sys::saveFile(path, text, error);
    std::string tmp = path + ".tmp";
    {
        std::ofstream f(sys::native(tmp), std::ios::binary | std::ios::trunc);
        f << text;
        if (!f.flush()) return false;
    }
    return sys::replaceFile(tmp, path);
}

bool Color::parse(const std::string& s, Color& out) {
    if (s.size() < 4 || s[0] != '#') return false;
    std::string h = s.substr(1);
    if (h.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) return false;
    if (h.size() == 3) h = {h[0], h[0], h[1], h[1], h[2], h[2]};
    if (h.size() == 6) h += "ff";
    if (h.size() != 8) return false;
    unsigned long v = strtoul(h.c_str(), nullptr, 16);
    out = {(v >> 24 & 255) / 255.f, (v >> 16 & 255) / 255.f, (v >> 8 & 255) / 255.f, (v & 255) / 255.f};
    return true;
}
static Color hex(const char* s) { Color c; Color::parse(s, c); return c; }

static const char* kTokNames[] = {"plain", "keyword", "type", "function", "string", "number", "comment", "constant", "preprocessor", "operator", "bracket", "key", "builtin"};

Theme builtinTheme(bool dark) {
    Theme t;
    t.dark = dark;
    auto syn = [&](std::initializer_list<const char*> c) { size_t i = 0; for (auto* s : c) t.syntax[i++] = hex(s); };
    auto ansi = [&](std::initializer_list<const char*> c) { size_t i = 0; for (auto* s : c) t.ansi[i++] = hex(s); };
    if (dark) {
        t.name = "Spruce";
        t.background = hex("#16211f"); t.panel = hex("#1d2b28"); t.border = hex("#2d3f3a");
        t.text = hex("#d5dfda"); t.muted = hex("#8ba099"); t.faint = hex("#50645d"); t.accent = hex("#f0a868");
        t.selection = hex("#2f4d47"); t.currentLine = hex("#1b2825"); t.match = hex("#5a4a2a"); t.shadow = hex("#00000080");
        t.error = hex("#f0776c"); t.warning = hex("#e8bd5c"); t.info = hex("#79b8d9");
        t.added = hex("#7fbf8a"); t.modified = hex("#79b8d9"); t.deleted = hex("#f0776c");
        syn({"#d5dfda", "#f0a868", "#83cbbf", "#ecd79a", "#a9cc8c", "#d9a6cf", "#71877f", "#d9a6cf", "#8fb4d6", "#a3b5ae", "#8ba099", "#83cbbf"});
        ansi({"#2d3f3a", "#f0776c", "#8fc48f", "#e8bd5c", "#79b8d9", "#d9a6cf", "#83cbbf", "#d5dfda", "#61766f", "#ff958b", "#abdba4", "#f5d380", "#9bcfeb", "#ecc0e3", "#a4e0d6", "#f2f7f4"});
    } else {
        t.name = "Lichen";
        t.background = hex("#f4f6f2"); t.panel = hex("#fdfefc"); t.border = hex("#d8dfd8");
        t.text = hex("#22302c"); t.muted = hex("#5f716b"); t.faint = hex("#a4b2ac"); t.accent = hex("#b4540f");
        t.selection = hex("#cfe3dc"); t.currentLine = hex("#ebefe9"); t.match = hex("#f6e0b0"); t.shadow = hex("#1d302a2e");
        t.error = hex("#c23a30"); t.warning = hex("#a06a00"); t.info = hex("#1f6f9c");
        t.added = hex("#4f9a5c"); t.modified = hex("#3c8bb5"); t.deleted = hex("#c23a30");
        syn({"#22302c", "#b4540f", "#11746a", "#76590a", "#467322", "#8c3f86", "#6e7f78", "#8c3f86", "#2f6397", "#51635c", "#5f716b", "#11746a"});
        ansi({"#22302c", "#c23a30", "#467322", "#8a6200", "#1f6f9c", "#8c3f86", "#11746a", "#8a9993", "#5f716b", "#d9534a", "#5b8f31", "#a87a0c", "#3385b3", "#a758a0", "#2a9084", "#3a4a45"});
    }
    t.syntax[(size_t)Tok::Builtin] = t.syntax[(size_t)Tok::Type];
    t.italic[(size_t)Tok::Comment] = true;
    return t;
}
std::vector<Theme> builtinThemes() {
    std::vector<Theme> all = {builtinTheme(false), builtinTheme(true)};
    // Colours in the order of `to` below; syntax and terminal colours follow kTokNames and the ANSI numbers.
    auto add = [&](bool dark, const char* name, std::initializer_list<const char*> ui, std::initializer_list<const char*> syntax, std::initializer_list<const char*> ansi) -> Theme& {
        Theme t = all[dark];
        t.name = name;
        Color* to[] = {&t.background, &t.panel, &t.border, &t.text, &t.muted, &t.faint, &t.accent, &t.selection, &t.currentLine, &t.match, &t.error, &t.warning, &t.info, &t.added, &t.modified, &t.deleted};
        size_t i = 0;
        for (auto* c : ui) *to[i++] = hex(c);
        i = 0;
        for (auto* c : syntax) t.syntax[i++] = hex(c);
        if (i <= (size_t)Tok::Builtin) t.syntax[(size_t)Tok::Builtin] = t.syntax[(size_t)Tok::Type];
        i = 0;
        for (auto* c : ansi) t.ansi[i++] = hex(c);
        all.push_back(t);
        return all.back();
    };
    // Neutral near-black with a single lime accent.
    add(true, "Soot", {"#111112", "#1a1a1c", "#2e2e32", "#dddddb", "#98989d", "#5c5c63", "#c8d96f", "#3a3d2c", "#19191b", "#54491f", "#f27a72", "#e5bb5a", "#86b6e0", "#86bf7f", "#86b6e0", "#f27a72"},
        {"#dddddb", "#c8d96f", "#86cbc2", "#efe3bd", "#9dbbe0", "#e79db3", "#7f7f86", "#e79db3", "#b7a5e6", "#a9a9ae", "#98989d", "#86cbc2"},
        {"#2e2e32", "#f27a72", "#8fc487", "#e5bb5a", "#86b6e0", "#c9a2e0", "#86cbc2", "#dddddb", "#6c6c74", "#ff9a92", "#add9a5", "#f3d284", "#a9cdf0", "#dfc0f0", "#a8e0d8", "#f7f7f5"});
    // Deep sea blue, cool keywords and warm literals.
    add(true, "Fjord", {"#101a2c", "#17243b", "#2a3b5a", "#d6dfee", "#8fa0bf", "#52648a", "#7cc4ff", "#264872", "#152138", "#574a2a", "#ff8080", "#f0c266", "#7cc4ff", "#7fcf9b", "#7cb4f0", "#ff8080"},
        {"#d6dfee", "#7cc4ff", "#84dcc6", "#f3d58f", "#b4d98f", "#f7a88b", "#7489ad", "#f7a88b", "#c4a9f5", "#a7b6d3", "#8fa0bf", "#84dcc6"},
        {"#2a3b5a", "#ff8080", "#8fd69a", "#f0c266", "#7cb4f0", "#c4a9f5", "#84dcc6", "#d6dfee", "#667a9f", "#ffa3a3", "#b1e8b4", "#fad892", "#a3d0ff", "#dac8ff", "#abeedd", "#f3f7ff"});
    // Warm brown, brick keywords and ochre names.
    add(true, "Peat", {"#201914", "#2b221b", "#45372b", "#e9ddcc", "#b19e88", "#726151", "#e8b45f", "#54402d", "#281f19", "#5f4a1c", "#f27d66", "#e8b45f", "#8fb6c4", "#a3b566", "#8fb6c4", "#f27d66"},
        {"#e9ddcc", "#ee8c70", "#90c2a8", "#e8b45f", "#b6c26c", "#dc9fba", "#978570", "#dc9fba", "#8fb6c4", "#c0ad97", "#b19e88", "#90c2a8"},
        {"#45372b", "#f27d66", "#a9b862", "#e8b45f", "#8fb6c4", "#dc9fba", "#90c2a8", "#e9ddcc", "#857361", "#ff9f8a", "#c6d485", "#f5cb85", "#b0d2de", "#efbdd2", "#b0dcc4", "#faf3e8"});
    // The look of VS Code's default themes of 2026, with the colour values of its MIT licensed theme files.
    auto vscode = [&](Theme& t, const char* cursor, std::initializer_list<const char*> brackets) {
        t.cursor = hex(cursor);
        for (auto* c : brackets) t.brackets.push_back(hex(c));
        t.italic[(size_t)Tok::Comment] = false;
    };
    vscode(add(true, "Dark 2026", {"#121314", "#191a1b", "#2a2b2c", "#bfbfbf", "#8c8c8c", "#6e7173", "#3994bc", "#205368", "#242526", "#1d3d4b", "#f48771", "#cca700", "#59a4f9", "#72c892", "#0078d4", "#f28772"},
        {"#c9d1d9", "#ff7b72", "#ffa657", "#d2a8ff", "#a5d6ff", "#79c0ff", "#8b949e", "#79c0ff", "#ff7b72", "#ff7b72", "#bbbebf", "#7ee787", "#ff7b72"},
        {"#000000", "#cd3131", "#0dbc79", "#e5e510", "#2472c8", "#bc3fbc", "#11a8cd", "#e5e5e5", "#666666", "#f14c4c", "#23d18b", "#f5f543", "#3b8eea", "#d670d6", "#29b8db", "#e5e5e5"}),
        "#bbbebf", {"#ffd700", "#da70d6", "#179fff"});
    vscode(add(false, "Light 2026", {"#ffffff", "#fafafd", "#e4e5e6", "#202020", "#606060", "#8e8e90", "#0069cc", "#bfdaf2", "#f5f5f5", "#d9e9f7", "#ad0707", "#895503", "#0069cc", "#587c0c", "#005fb8", "#ad0707"},
        {"#1f2328", "#cf222e", "#953800", "#8250df", "#0a3069", "#0550ae", "#6e7781", "#0550ae", "#cf222e", "#cf222e", "#202020", "#116329", "#cf222e"},
        {"#000000", "#cd3131", "#107c10", "#949800", "#0451a5", "#bc05bc", "#0598bc", "#555555", "#666666", "#cd3131", "#14ce14", "#b5ba00", "#0451a5", "#bc05bc", "#0598bc", "#a5a5a5"}),
        "#202020", {"#0431fa", "#319331", "#7b3814"});
    return all;
}
void Theme::apply(const Json& j, std::vector<std::string>& problems) {
    const std::pair<const char*, Color*> keys[] = {{"background", &background}, {"panel", &panel}, {"border", &border}, {"text", &text}, {"muted", &muted}, {"faint", &faint}, {"accent", &accent}, {"selection", &selection}, {"currentLine", &currentLine}, {"match", &match}, {"shadow", &shadow}, {"error", &error}, {"warning", &warning}, {"info", &info}, {"added", &added}, {"modified", &modified}, {"deleted", &deleted}};
    for (auto& [k, v] : j.o) {
        if (k == "name" || k == "type") continue;
        bool known = false;
        for (auto& [n, c] : keys) if (k == n) { known = true; if (!Color::parse(v.str(), *c)) problems.push_back("Theme " + name + ": \"" + k + "\" is not a colour"); }
        if (k == "syntax") {
            known = true;
            for (auto& [sk, sv] : v.o) {
                size_t i = 0;
                while (i < (size_t)Tok::Count && sk != kTokNames[i]) i++;
                if (i == (size_t)Tok::Count) { problems.push_back("Theme " + name + ": unknown syntax kind \"" + sk + "\""); continue; }
                const Json& c = sv.isObject() ? sv["color"] : sv;
                if (!c.isNull() && !Color::parse(c.str(), syntax[i])) problems.push_back("Theme " + name + ": \"" + sk + "\" is not a colour");
                if (sv.isObject()) { italic[i] = sv["italic"].boolean(italic[i]); bold[i] = sv["bold"].boolean(bold[i]); }
            }
        }
        if (k == "syntax" && !v.find("builtin") && v.find("type")) syntax[(size_t)Tok::Builtin] = syntax[(size_t)Tok::Type];
        if (k == "cursor") { known = true; Color c; if (Color::parse(v.str(), c)) cursor = c; else problems.push_back("Theme " + name + ": \"cursor\" is not a colour"); }
        if (k == "brackets") { known = true; brackets.clear(); for (auto& x : v.a) { Color c; if (Color::parse(x.str(), c)) brackets.push_back(c); else problems.push_back("Theme " + name + ": \"brackets\" must be a list of colours"); } }
        if (k == "terminal") { known = true; for (size_t i = 0; i < 16 && i < v.a.size(); i++) Color::parse(v.a[i].str(), ansi[i]); }
        if (!known) problems.push_back("Theme " + name + ": unknown key \"" + k + "\"");
    }
}

LangSettings Settings::forLang(const std::string& id) const {
    auto it = languages.find(id);
    return it == languages.end() ? LangSettings{} : it->second;
}

// ---------------------------------------------------------------- key bindings

std::string normalizeChord(const std::string& in) {
    std::string s = lower(trim(in)), key;
    bool cmd = false, ctrl = false, alt = false, shift = false;
    while (true) {
        size_t p = s.find('+');
        if (p == std::string::npos || p == 0 || p + 1 >= s.size()) { key = s; break; }
        std::string m = s.substr(0, p);
        if (m == "cmd" || m == "meta") cmd = true;
        else if (m == "ctrl") ctrl = true;
        else if (m == "alt" || m == "option") alt = true;
        else if (m == "shift") shift = true;
        else { key = s; break; }
        s = s.substr(p + 1);
    }
    if (key == "esc") key = "escape";
    if (key == "return") key = "enter";
    return std::string(ctrl ? "ctrl+" : "") + (shift ? "shift+" : "") + (alt ? "alt+" : "") + (cmd ? "cmd+" : "") + key;
}
bool evalWhen(const std::string& expr, const std::set<std::string>& ctx) {
    if (trim(expr).empty()) return true;
    std::string rest = expr;
    while (true) {
        size_t p = rest.find("||");
        std::string term = rest.substr(0, p);
        bool ok = true;
        while (true) {
            size_t q = term.find("&&");
            std::string a = trim(std::string_view(term).substr(0, q));
            bool neg = false;
            while (!a.empty() && a[0] == '!') { neg = !neg; a = trim(a.substr(1)); }
            ok &= (ctx.count(a) > 0) != neg;
            if (q == std::string::npos) break;
            term = term.substr(q + 2);
        }
        if (ok) return true;
        if (p == std::string::npos) return false;
        rest = rest.substr(p + 2);
    }
}
Binding keyBinding(const std::string& keys, const std::string& cmd, const std::string& when) {
    Binding b{{}, cmd, when};
    for (auto& k : split(trim(keys), ' ')) if (!k.empty()) b.chords.push_back(normalizeChord(k));
    return b;
}
static std::vector<Binding> macBindings() {
    const char *E = "editorTextFocus", *I = "inputFocus && !editorTextFocus", *T = "terminalFocus", *N = "notebookEditorFocused", *C = "notebookCommandMode", *X = "filesExplorerFocus";
    return {
        // General
        keyBinding("cmd+shift+p", "workbench.action.showCommands"), keyBinding("f1", "workbench.action.showCommands"),
        keyBinding("cmd+p", "workbench.action.quickOpen"), keyBinding("cmd+shift+o", "workbench.action.gotoSymbol"),
        keyBinding("ctrl+g", "workbench.action.gotoLine"), keyBinding("cmd+,", "workbench.action.openSettings"),
        keyBinding("cmd+k cmd+s", "workbench.action.openGlobalKeybindings"), keyBinding("cmd+k cmd+t", "workbench.action.selectTheme"),
        keyBinding("cmd+k m", "workbench.action.editor.changeLanguageMode"),
        keyBinding("cmd+shift+n", "workbench.action.newWindow"), keyBinding("cmd+shift+w", "workbench.action.closeWindow"), keyBinding("cmd+q", "workbench.action.quit"),
        keyBinding("ctrl+cmd+f", "workbench.action.toggleFullScreen"),
        keyBinding("cmd+=", "workbench.action.zoomIn"), keyBinding("cmd++", "workbench.action.zoomIn"), keyBinding("cmd+shift+=", "workbench.action.zoomIn"), keyBinding("cmd+-", "workbench.action.zoomOut"), keyBinding("cmd+0", "workbench.action.zoomReset"),
        // Files
        keyBinding("cmd+n", "workbench.action.files.newUntitledFile"), keyBinding("cmd+o", "workbench.action.files.openFileFolder"),
        keyBinding("cmd+s", "workbench.action.files.save"), keyBinding("cmd+shift+s", "workbench.action.files.saveAs"), keyBinding("alt+cmd+s", "workbench.action.files.saveAll"),
        keyBinding("cmd+w", "workbench.action.closeActiveEditor"), keyBinding("cmd+k cmd+w", "workbench.action.closeAllEditors"), keyBinding("cmd+shift+t", "workbench.action.reopenClosedEditor"),
        keyBinding("cmd+k p", "copyFilePath"), keyBinding("cmd+shift+v", "picture.toggleSource", "svgIsOpen"), keyBinding("cmd+k v", "picture.showBeside", "svgIsOpen"), keyBinding("cmd+k r", "revealFileInOS"),
        // Tabs and splits
        keyBinding("ctrl+tab", "workbench.action.nextEditor"), keyBinding("ctrl+shift+tab", "workbench.action.previousEditor"),
        keyBinding("shift+cmd+]", "workbench.action.nextEditor"), keyBinding("shift+cmd+[", "workbench.action.previousEditor"),
        keyBinding("alt+cmd+right", "workbench.action.nextEditor"), keyBinding("alt+cmd+left", "workbench.action.previousEditor"),
        keyBinding("cmd+\\", "workbench.action.splitEditor"), keyBinding("cmd+k cmd+\\", "workbench.action.splitEditorDown"),
        keyBinding("cmd+4", "workbench.action.focusGroup4"), keyBinding("cmd+5", "workbench.action.focusGroup5"), keyBinding("cmd+6", "workbench.action.focusGroup6"), keyBinding("cmd+7", "workbench.action.focusGroup7"), keyBinding("cmd+8", "workbench.action.focusGroup8"),
        keyBinding("ctrl+cmd+right", "workbench.action.moveEditorToNextGroup"), keyBinding("ctrl+cmd+left", "workbench.action.moveEditorToPreviousGroup"),
        keyBinding("cmd+k cmd+up", "workbench.action.focusAboveGroup"), keyBinding("cmd+k cmd+down", "workbench.action.focusBelowGroup"),
        keyBinding("cmd+1", "workbench.action.focusGroup1"), keyBinding("cmd+2", "workbench.action.focusGroup2"), keyBinding("cmd+3", "workbench.action.focusGroup3"),
        keyBinding("cmd+k cmd+left", "workbench.action.focusLeftGroup"), keyBinding("cmd+k cmd+right", "workbench.action.focusRightGroup"),
        keyBinding("ctrl+1", "workbench.action.openEditorAtIndex1"), keyBinding("ctrl+2", "workbench.action.openEditorAtIndex2"), keyBinding("ctrl+3", "workbench.action.openEditorAtIndex3"), keyBinding("ctrl+4", "workbench.action.openEditorAtIndex4"), keyBinding("ctrl+5", "workbench.action.openEditorAtIndex5"), keyBinding("ctrl+6", "workbench.action.openEditorAtIndex6"), keyBinding("ctrl+7", "workbench.action.openEditorAtIndex7"), keyBinding("ctrl+8", "workbench.action.openEditorAtIndex8"), keyBinding("ctrl+9", "workbench.action.openEditorAtIndex9"),
        // Panels
        keyBinding("cmd+b", "workbench.action.toggleSidebarVisibility"), keyBinding("cmd+shift+e", "workbench.view.explorer"),
        keyBinding("cmd+shift+f", "workbench.action.findInFiles"), keyBinding("cmd+shift+h", "workbench.action.replaceInFiles"), keyBinding("cmd+enter", "search.action.replaceAll", "searchViewletFocus && replaceActive"), keyBinding("alt+cmd+enter", "search.action.replaceAll", "searchViewletFocus && replaceActive"), keyBinding("cmd+shift+1", "search.action.replace", "searchViewletFocus && replaceActive"), keyBinding("cmd+shift+enter", "search.action.replaceAllInFile", "searchViewletFocus && replaceActive"), keyBinding("cmd+shift+m", "workbench.actions.view.problems"),
        keyBinding("ctrl+`", "workbench.action.terminal.toggleTerminal"), keyBinding("cmd+j", "workbench.action.terminal.toggleTerminal"), keyBinding("ctrl+shift+`", "workbench.action.terminal.new"),
        keyBinding("cmd+k", "workbench.action.terminal.clear", T), keyBinding("cmd+c", "workbench.action.terminal.copySelection", T), keyBinding("cmd+v", "workbench.action.terminal.paste", T),
        keyBinding("cmd+w", "workbench.action.terminal.kill", T), keyBinding("shift+cmd+]", "workbench.action.terminal.focusNext", T), keyBinding("shift+cmd+[", "workbench.action.terminal.focusPrevious", T),
        // Cursor movement
        keyBinding("left", "cursorLeft", E), keyBinding("right", "cursorRight", E), keyBinding("up", "cursorUp", E), keyBinding("down", "cursorDown", E),
        keyBinding("shift+left", "cursorLeftSelect", E), keyBinding("shift+right", "cursorRightSelect", E), keyBinding("shift+up", "cursorUpSelect", E), keyBinding("shift+down", "cursorDownSelect", E),
        keyBinding("ctrl+b", "cursorLeft", E), keyBinding("ctrl+f", "cursorRight", E), keyBinding("ctrl+p", "cursorUp", E), keyBinding("ctrl+n", "cursorDown", E),
        keyBinding("alt+left", "cursorWordLeft", E), keyBinding("alt+right", "cursorWordRight", E), keyBinding("shift+alt+left", "cursorWordLeftSelect", E), keyBinding("shift+alt+right", "cursorWordRightSelect", E),
        keyBinding("ctrl+alt+left", "cursorWordPartLeft", E), keyBinding("ctrl+alt+right", "cursorWordPartRight", E), keyBinding("ctrl+shift+alt+left", "cursorWordPartLeftSelect", E), keyBinding("ctrl+shift+alt+right", "cursorWordPartRightSelect", E),
        keyBinding("cmd+left", "cursorHome", E), keyBinding("cmd+right", "cursorEnd", E), keyBinding("shift+cmd+left", "cursorHomeSelect", E), keyBinding("shift+cmd+right", "cursorEndSelect", E),
        keyBinding("home", "cursorHome", E), keyBinding("end", "cursorEnd", E), keyBinding("shift+home", "cursorHomeSelect", E), keyBinding("shift+end", "cursorEndSelect", E),
        keyBinding("ctrl+a", "cursorHome", E), keyBinding("ctrl+e", "cursorEnd", E),
        keyBinding("cmd+up", "cursorTop", E), keyBinding("cmd+down", "cursorBottom", E), keyBinding("shift+cmd+up", "cursorTopSelect", E), keyBinding("shift+cmd+down", "cursorBottomSelect", E),
        keyBinding("cmd+home", "cursorTop", E), keyBinding("cmd+end", "cursorBottom", E),
        keyBinding("pageup", "cursorPageUp", E), keyBinding("pagedown", "cursorPageDown", E), keyBinding("shift+pageup", "cursorPageUpSelect", E), keyBinding("shift+pagedown", "cursorPageDownSelect", E),
        keyBinding("ctrl+pageup", "scrollLineUp", E), keyBinding("ctrl+pagedown", "scrollLineDown", E), keyBinding("cmd+pageup", "scrollPageUp", E), keyBinding("cmd+pagedown", "scrollPageDown", E),
        // Editing
        keyBinding("cmd+z", "undo", E), keyBinding("shift+cmd+z", "redo", E), keyBinding("cmd+x", "editor.action.clipboardCutAction", E), keyBinding("cmd+c", "editor.action.clipboardCopyAction", E), keyBinding("cmd+v", "editor.action.clipboardPasteAction", E),
        keyBinding("cmd+a", "editor.action.selectAll", E), keyBinding("enter", "lineBreakInsert", E), keyBinding("shift+enter", "lineBreakInsert", E), keyBinding("tab", "tab", E), keyBinding("shift+tab", "outdent", E),
        keyBinding("backspace", "deleteLeft", E), keyBinding("shift+backspace", "deleteLeft", E), keyBinding("ctrl+h", "deleteLeft", E), keyBinding("delete", "deleteRight", E), keyBinding("ctrl+d", "deleteRight", E),
        keyBinding("alt+backspace", "deleteWordLeft", E), keyBinding("alt+delete", "deleteWordRight", E), keyBinding("cmd+backspace", "deleteAllLeft", E), keyBinding("cmd+delete", "deleteAllRight", E), keyBinding("ctrl+k", "deleteAllRight", E),
        keyBinding("cmd+enter", "editor.action.insertLineAfter", E), keyBinding("shift+cmd+enter", "editor.action.insertLineBefore", E),
        keyBinding("shift+cmd+k", "editor.action.deleteLines", E), keyBinding("ctrl+j", "editor.action.joinLines", E),
        keyBinding("alt+up", "editor.action.moveLinesUpAction", E), keyBinding("alt+down", "editor.action.moveLinesDownAction", E), keyBinding("shift+alt+up", "editor.action.copyLinesUpAction", E), keyBinding("shift+alt+down", "editor.action.copyLinesDownAction", E),
        keyBinding("cmd+]", "editor.action.indentLines", E), keyBinding("cmd+[", "editor.action.outdentLines", E),
        keyBinding("cmd+/", "editor.action.commentLine", E), keyBinding("shift+alt+a", "editor.action.blockComment", E), keyBinding("cmd+k cmd+c", "editor.action.addCommentLine", E), keyBinding("cmd+k cmd+u", "editor.action.removeCommentLine", E),
        keyBinding("alt+cmd+[", "editor.fold", E), keyBinding("alt+cmd+]", "editor.unfold", E), keyBinding("cmd+k cmd+l", "editor.toggleFold", E), keyBinding("cmd+k cmd+[", "editor.foldRecursively", E), keyBinding("cmd+k cmd+]", "editor.unfoldRecursively", E), keyBinding("cmd+k cmd+0", "editor.foldAll", E), keyBinding("cmd+k cmd+j", "editor.unfoldAll", E), keyBinding("cmd+k cmd+/", "editor.foldAllBlockComments", E), keyBinding("cmd+k cmd+,", "editor.createFoldingRangeFromSelection", E), keyBinding("cmd+k cmd+1", "editor.foldLevel1", E), keyBinding("cmd+k cmd+2", "editor.foldLevel2", E), keyBinding("cmd+k cmd+3", "editor.foldLevel3", E), keyBinding("cmd+k cmd+4", "editor.foldLevel4", E), keyBinding("cmd+k cmd+5", "editor.foldLevel5", E), keyBinding("cmd+k cmd+6", "editor.foldLevel6", E), keyBinding("cmd+k cmd+7", "editor.foldLevel7", E),
        keyBinding("cmd+k cmd+x", "editor.action.trimTrailingWhitespace", E), keyBinding("alt+z", "editor.action.toggleWordWrap"),
        // Selections and multiple cursors
        keyBinding("cmd+d", "editor.action.addSelectionToNextFindMatch", E), keyBinding("shift+cmd+l", "editor.action.selectHighlights", E), keyBinding("cmd+f2", "editor.action.changeAll", E), keyBinding("cmd+l", "expandLineSelection", E), keyBinding("cmd+u", "cursorUndo", E),
        keyBinding("alt+cmd+up", "editor.action.insertCursorAbove", E), keyBinding("alt+cmd+down", "editor.action.insertCursorBelow", E), keyBinding("shift+alt+i", "editor.action.insertCursorAtEndOfEachLineSelected", E),
        keyBinding("ctrl+shift+cmd+right", "editor.action.smartSelect.expand", E), keyBinding("ctrl+shift+cmd+left", "editor.action.smartSelect.shrink", E),
        keyBinding("shift+cmd+\\", "editor.action.jumpToBracket", E), keyBinding("escape", "cancelSelection", E),
        // Find
        keyBinding("cmd+f", "actions.find"), keyBinding("alt+cmd+f", "editor.action.startFindReplaceAction"), keyBinding("cmd+g", "editor.action.nextMatchFindAction"), keyBinding("shift+cmd+g", "editor.action.previousMatchFindAction"), keyBinding("cmd+e", "editor.action.findWithSelection", E),
        keyBinding("f3", "editor.action.nextMatchFindAction"), keyBinding("shift+f3", "editor.action.previousMatchFindAction"),
        keyBinding("enter", "editor.action.nextMatchFindAction", "findInputFocus"), keyBinding("shift+enter", "editor.action.previousMatchFindAction", "findInputFocus"), keyBinding("enter", "editor.action.replaceOne", "replaceInputFocus"), keyBinding("cmd+enter", "editor.action.replaceAll", "replaceInputFocus || findInputFocus"),
        keyBinding("alt+enter", "editor.action.selectAllMatches", "findInputFocus"), keyBinding("alt+cmd+c", "toggleFindCaseSensitive", I), keyBinding("alt+cmd+w", "toggleFindWholeWord", I), keyBinding("alt+cmd+r", "toggleFindRegex", I),
        // Language features
        keyBinding("ctrl+space", "editor.action.triggerSuggest", E), keyBinding("alt+escape", "editor.action.triggerSuggest", E), keyBinding("cmd+i", "editor.action.triggerSuggest", E),
        keyBinding("f12", "editor.action.revealDefinition", E), keyBinding("shift+f12", "editor.action.goToReferences", E), keyBinding("cmd+k cmd+i", "editor.action.showHover", E), keyBinding("f2", "editor.action.rename", E),
        keyBinding("shift+cmd+space", "editor.action.triggerParameterHints", E), keyBinding("cmd+.", "editor.action.quickFix", E), keyBinding("shift+alt+o", "editor.action.organizeImports", E), keyBinding("cmd+t", "workbench.action.showAllSymbols"),
        keyBinding("shift+alt+f", "editor.action.formatDocument", E), keyBinding("f8", "editor.action.marker.nextInFiles"), keyBinding("shift+f8", "editor.action.marker.prevInFiles"),
        keyBinding("ctrl+-", "workbench.action.navigateBack"), keyBinding("ctrl+shift+-", "workbench.action.navigateForward"),
       
       
        // Notebooks: with the caret in a cell, and with whole cells selected
        keyBinding("shift+enter", "notebook.cell.executeAndSelectBelow", N), keyBinding("ctrl+enter", "notebook.cell.execute", N), keyBinding("alt+enter", "notebook.cell.executeAndInsertBelow", N),
        keyBinding("escape", "notebook.cell.quitEdit", "notebookEditorFocused && editorTextFocus && !editorHasSelection && !editorHasMultipleSelections"),
        keyBinding("cmd+k shift+cmd+\\", "notebook.cell.split", N), keyBinding("enter", "notebook.cell.edit", C),
        keyBinding("up", "notebook.focusPreviousEditor", C), keyBinding("k", "notebook.focusPreviousEditor", C), keyBinding("down", "notebook.focusNextEditor", C), keyBinding("j", "notebook.focusNextEditor", C),
        keyBinding("cmd+up", "notebook.focusTop", C), keyBinding("cmd+down", "notebook.focusBottom", C), keyBinding("pageup", "scrollPageUp", C), keyBinding("pagedown", "scrollPageDown", C),
        keyBinding("a", "notebook.cell.insertCodeCellAbove", C), keyBinding("b", "notebook.cell.insertCodeCellBelow", C), keyBinding("d d", "notebook.cell.delete", C),
        keyBinding("m", "notebook.cell.changeToMarkdown", C), keyBinding("y", "notebook.cell.changeToCode", C), keyBinding("r", "notebook.cell.changeToRaw", C), keyBinding("o", "notebook.cell.toggleOutputs", C),
        keyBinding("x", "notebook.cell.cut", C), keyBinding("c", "notebook.cell.copy", C), keyBinding("v", "notebook.cell.pasteBelow", C), keyBinding("shift+v", "notebook.cell.pasteAbove", C),
        keyBinding("cmd+x", "notebook.cell.cut", C), keyBinding("cmd+c", "notebook.cell.copy", C), keyBinding("cmd+c", "notebook.cellOutput.copySelection", "notebookCommandMode && notebookOutputSelected"), keyBinding("cmd+v", "notebook.cell.pasteBelow", C),
        keyBinding("z", "undo", C), keyBinding("shift+z", "redo", C), keyBinding("cmd+z", "undo", C), keyBinding("shift+cmd+z", "redo", C),
        keyBinding("alt+up", "notebook.cell.moveUp", C), keyBinding("alt+down", "notebook.cell.moveDown", C), keyBinding("shift+m", "notebook.cell.joinBelow", C),
        keyBinding("shift+alt+f", "editor.action.formatDocument", C), keyBinding("i i", "notebook.cancelExecution", C), keyBinding("0 0", "jupyter.restartkernel", C),
        keyBinding("1", "notebook.cell.changeToHeading1", C), keyBinding("2", "notebook.cell.changeToHeading2", C), keyBinding("3", "notebook.cell.changeToHeading3", C), keyBinding("4", "notebook.cell.changeToHeading4", C), keyBinding("5", "notebook.cell.changeToHeading5", C), keyBinding("6", "notebook.cell.changeToHeading6", C),
        keyBinding("s", "workbench.action.files.save", C), keyBinding("f", "actions.find", C), keyBinding("p", "workbench.action.showCommands", C), keyBinding("space", "scrollPageDown", C), keyBinding("shift+space", "scrollPageUp", C),
        // The file tree
        keyBinding("f2", "renameFile", X), keyBinding("cmd+backspace", "deleteFile", X), keyBinding("delete", "deleteFile", X), keyBinding("alt+cmd+c", "copyFilePath", X), keyBinding("shift+alt+cmd+c", "copyRelativeFilePath", X), keyBinding("alt+cmd+r", "revealFileInOS", X), keyBinding("cmd+down", "filesExplorer.open", X),
        keyBinding("cmd+c", "filesExplorer.copy", X), keyBinding("cmd+x", "filesExplorer.cut", X), keyBinding("cmd+v", "filesExplorer.paste", X), keyBinding("ctrl+enter", "explorer.openToSide", X),
        keyBinding("shift+up", "list.expandSelectionUp", X), keyBinding("shift+down", "list.expandSelectionDown", X), keyBinding("cmd+a", "list.selectAll", X),
        // Popups
        keyBinding("escape", "closeOverlay", "overlayVisible"),
        keyBinding("tab", "jumpToNextSnippetPlaceholder", "editorTextFocus && inSnippetMode"), keyBinding("shift+tab", "jumpToPrevSnippetPlaceholder", "editorTextFocus && inSnippetMode"), keyBinding("escape", "leaveSnippet", "editorTextFocus && inSnippetMode"),
        keyBinding("escape", "closeParameterHints", "editorTextFocus && parameterHintsVisible"), keyBinding("down", "showNextParameterHint", "editorTextFocus && parameterHintsVisible && parameterHintsMultipleSignatures"), keyBinding("up", "showPrevParameterHint", "editorTextFocus && parameterHintsVisible && parameterHintsMultipleSignatures"),
        keyBinding("tab", "acceptSelectedSuggestion", "suggestWidgetVisible && editorTextFocus && !inSnippetMode"), keyBinding("tab", "acceptSelectedSuggestion", "suggestWidgetVisible && editorTextFocus && suggestWidgetHasFocusedSuggestion"), keyBinding("enter", "acceptSelectedSuggestion", "suggestWidgetVisible && editorTextFocus"),
        keyBinding("down", "selectNextSuggestion", "suggestWidgetVisible && editorTextFocus"), keyBinding("up", "selectPrevSuggestion", "suggestWidgetVisible && editorTextFocus"), keyBinding("ctrl+n", "selectNextSuggestion", "suggestWidgetVisible && editorTextFocus"), keyBinding("ctrl+p", "selectPrevSuggestion", "suggestWidgetVisible && editorTextFocus"),
        keyBinding("pagedown", "selectNextPageSuggestion", "suggestWidgetVisible && editorTextFocus"), keyBinding("pageup", "selectPrevPageSuggestion", "suggestWidgetVisible && editorTextFocus"),
        keyBinding("escape", "hideSuggestWidget", "suggestWidgetVisible && editorTextFocus"),
    };
}

// VS Code's own shortcuts for Windows.
static std::vector<Binding> windowsBindings() {
    const char *E = "editorTextFocus", *I = "inputFocus && !editorTextFocus", *T = "terminalFocus", *N = "notebookEditorFocused", *C = "notebookCommandMode", *X = "filesExplorerFocus";
    std::vector<Binding> b = {
        // General
        keyBinding("ctrl+shift+p", "workbench.action.showCommands"), keyBinding("f1", "workbench.action.showCommands"),
        keyBinding("ctrl+p", "workbench.action.quickOpen"), keyBinding("ctrl+shift+o", "workbench.action.gotoSymbol"),
        keyBinding("ctrl+g", "workbench.action.gotoLine"), keyBinding("ctrl+,", "workbench.action.openSettings"),
        keyBinding("ctrl+k ctrl+s", "workbench.action.openGlobalKeybindings"), keyBinding("ctrl+k ctrl+t", "workbench.action.selectTheme"),
        keyBinding("ctrl+k m", "workbench.action.editor.changeLanguageMode"),
        keyBinding("ctrl+shift+n", "workbench.action.newWindow"), keyBinding("ctrl+shift+w", "workbench.action.closeWindow"), keyBinding("alt+f4", "workbench.action.closeWindow"),
        keyBinding("f11", "workbench.action.toggleFullScreen"), keyBinding("f10", "workbench.action.showMenu"),
        keyBinding("ctrl+=", "workbench.action.zoomIn"), keyBinding("ctrl++", "workbench.action.zoomIn"), keyBinding("ctrl+shift+=", "workbench.action.zoomIn"), keyBinding("ctrl+-", "workbench.action.zoomOut"), keyBinding("ctrl+0", "workbench.action.zoomReset"),
        // Files
        keyBinding("ctrl+n", "workbench.action.files.newUntitledFile"), keyBinding("ctrl+o", "workbench.action.files.openFileFolder"), keyBinding("ctrl+k ctrl+o", "workbench.action.files.openFolder"),
        keyBinding("ctrl+s", "workbench.action.files.save"), keyBinding("ctrl+shift+s", "workbench.action.files.saveAs"), keyBinding("ctrl+k s", "workbench.action.files.saveAll"),
        keyBinding("ctrl+w", "workbench.action.closeActiveEditor"), keyBinding("ctrl+f4", "workbench.action.closeActiveEditor"), keyBinding("ctrl+k ctrl+w", "workbench.action.closeAllEditors"), keyBinding("ctrl+shift+t", "workbench.action.reopenClosedEditor"),
        keyBinding("ctrl+k p", "copyFilePath"), keyBinding("shift+alt+c", "copyFilePath"), keyBinding("ctrl+shift+v", "picture.toggleSource", "svgIsOpen"), keyBinding("ctrl+k v", "picture.showBeside", "svgIsOpen"), keyBinding("ctrl+k r", "revealFileInOS"), keyBinding("shift+alt+r", "revealFileInOS"),
        // Tabs and splits
        keyBinding("ctrl+tab", "workbench.action.nextEditor"), keyBinding("ctrl+shift+tab", "workbench.action.previousEditor"),
        keyBinding("ctrl+pagedown", "workbench.action.nextEditor"), keyBinding("ctrl+pageup", "workbench.action.previousEditor"),
        keyBinding("ctrl+\\", "workbench.action.splitEditor"), keyBinding("ctrl+k ctrl+\\", "workbench.action.splitEditorDown"),
        keyBinding("ctrl+alt+right", "workbench.action.moveEditorToNextGroup"), keyBinding("ctrl+alt+left", "workbench.action.moveEditorToPreviousGroup"),
        keyBinding("ctrl+k ctrl+up", "workbench.action.focusAboveGroup"), keyBinding("ctrl+k ctrl+down", "workbench.action.focusBelowGroup"),
        keyBinding("ctrl+k ctrl+left", "workbench.action.focusLeftGroup"), keyBinding("ctrl+k ctrl+right", "workbench.action.focusRightGroup"),
        // Panels
        keyBinding("ctrl+b", "workbench.action.toggleSidebarVisibility"), keyBinding("ctrl+shift+e", "workbench.view.explorer"),
        keyBinding("ctrl+shift+f", "workbench.action.findInFiles"), keyBinding("ctrl+shift+h", "workbench.action.replaceInFiles"), keyBinding("ctrl+enter", "search.action.replaceAll", "searchViewletFocus && replaceActive"), keyBinding("ctrl+alt+enter", "search.action.replaceAll", "searchViewletFocus && replaceActive"), keyBinding("ctrl+shift+1", "search.action.replace", "searchViewletFocus && replaceActive"), keyBinding("ctrl+shift+enter", "search.action.replaceAllInFile", "searchViewletFocus && replaceActive"), keyBinding("ctrl+shift+m", "workbench.actions.view.problems"),
        keyBinding("ctrl+`", "workbench.action.terminal.toggleTerminal"), keyBinding("ctrl+j", "workbench.action.terminal.toggleTerminal"), keyBinding("ctrl+shift+`", "workbench.action.terminal.new"),
        // Without a selection Ctrl+C goes to the shell and interrupts.
        keyBinding("ctrl+c", "workbench.action.terminal.copySelection", "terminalFocus && terminalTextSelected"), keyBinding("ctrl+shift+c", "workbench.action.terminal.copySelection", T), keyBinding("ctrl+insert", "workbench.action.terminal.copySelection", T),
        keyBinding("ctrl+v", "workbench.action.terminal.paste", T), keyBinding("ctrl+shift+v", "workbench.action.terminal.paste", T), keyBinding("shift+insert", "workbench.action.terminal.paste", T),
        keyBinding("ctrl+pagedown", "workbench.action.terminal.focusNext", T), keyBinding("ctrl+pageup", "workbench.action.terminal.focusPrevious", T),
        // Cursor movement
        keyBinding("left", "cursorLeft", E), keyBinding("right", "cursorRight", E), keyBinding("up", "cursorUp", E), keyBinding("down", "cursorDown", E),
        keyBinding("shift+left", "cursorLeftSelect", E), keyBinding("shift+right", "cursorRightSelect", E), keyBinding("shift+up", "cursorUpSelect", E), keyBinding("shift+down", "cursorDownSelect", E),
        keyBinding("ctrl+left", "cursorWordLeft", E), keyBinding("ctrl+right", "cursorWordRight", E), keyBinding("ctrl+shift+left", "cursorWordLeftSelect", E), keyBinding("ctrl+shift+right", "cursorWordRightSelect", E),
        keyBinding("home", "cursorHome", E), keyBinding("end", "cursorEnd", E), keyBinding("shift+home", "cursorHomeSelect", E), keyBinding("shift+end", "cursorEndSelect", E),
        keyBinding("ctrl+home", "cursorTop", E), keyBinding("ctrl+end", "cursorBottom", E), keyBinding("ctrl+shift+home", "cursorTopSelect", E), keyBinding("ctrl+shift+end", "cursorBottomSelect", E),
        keyBinding("pageup", "cursorPageUp", E), keyBinding("pagedown", "cursorPageDown", E), keyBinding("shift+pageup", "cursorPageUpSelect", E), keyBinding("shift+pagedown", "cursorPageDownSelect", E),
        keyBinding("ctrl+up", "scrollLineUp", E), keyBinding("ctrl+down", "scrollLineDown", E), keyBinding("alt+pageup", "scrollPageUp", E), keyBinding("alt+pagedown", "scrollPageDown", E),
        // Editing
        keyBinding("ctrl+z", "undo", E), keyBinding("ctrl+y", "redo", E), keyBinding("ctrl+shift+z", "redo", E),
        keyBinding("ctrl+x", "editor.action.clipboardCutAction", E), keyBinding("shift+delete", "editor.action.clipboardCutAction", E), keyBinding("ctrl+c", "editor.action.clipboardCopyAction", E), keyBinding("ctrl+insert", "editor.action.clipboardCopyAction", E), keyBinding("ctrl+v", "editor.action.clipboardPasteAction", E), keyBinding("shift+insert", "editor.action.clipboardPasteAction", E),
        keyBinding("ctrl+a", "editor.action.selectAll", E), keyBinding("enter", "lineBreakInsert", E), keyBinding("shift+enter", "lineBreakInsert", E), keyBinding("tab", "tab", E), keyBinding("shift+tab", "outdent", E),
        keyBinding("backspace", "deleteLeft", E), keyBinding("shift+backspace", "deleteLeft", E), keyBinding("delete", "deleteRight", E), keyBinding("ctrl+backspace", "deleteWordLeft", E), keyBinding("ctrl+delete", "deleteWordRight", E),
        keyBinding("ctrl+enter", "editor.action.insertLineAfter", E), keyBinding("ctrl+shift+enter", "editor.action.insertLineBefore", E), keyBinding("ctrl+shift+k", "editor.action.deleteLines", E),
        keyBinding("alt+up", "editor.action.moveLinesUpAction", E), keyBinding("alt+down", "editor.action.moveLinesDownAction", E), keyBinding("shift+alt+up", "editor.action.copyLinesUpAction", E), keyBinding("shift+alt+down", "editor.action.copyLinesDownAction", E),
        keyBinding("ctrl+]", "editor.action.indentLines", E), keyBinding("ctrl+[", "editor.action.outdentLines", E),
        keyBinding("ctrl+/", "editor.action.commentLine", E), keyBinding("shift+alt+a", "editor.action.blockComment", E), keyBinding("ctrl+k ctrl+c", "editor.action.addCommentLine", E), keyBinding("ctrl+k ctrl+u", "editor.action.removeCommentLine", E),
        keyBinding("ctrl+k ctrl+x", "editor.action.trimTrailingWhitespace", E),
        // Selections and multiple cursors
        keyBinding("ctrl+d", "editor.action.addSelectionToNextFindMatch", E), keyBinding("ctrl+shift+l", "editor.action.selectHighlights", E), keyBinding("ctrl+f2", "editor.action.changeAll", E), keyBinding("ctrl+l", "expandLineSelection", E), keyBinding("ctrl+u", "cursorUndo", E),
        keyBinding("ctrl+alt+up", "editor.action.insertCursorAbove", E), keyBinding("ctrl+alt+down", "editor.action.insertCursorBelow", E), keyBinding("shift+alt+i", "editor.action.insertCursorAtEndOfEachLineSelected", E),
        keyBinding("shift+alt+right", "editor.action.smartSelect.expand", E), keyBinding("shift+alt+left", "editor.action.smartSelect.shrink", E),
        keyBinding("ctrl+shift+\\", "editor.action.jumpToBracket", E), keyBinding("escape", "cancelSelection", E),
        // Find
        keyBinding("ctrl+f", "actions.find"), keyBinding("ctrl+h", "editor.action.startFindReplaceAction"), keyBinding("f3", "editor.action.nextMatchFindAction"), keyBinding("shift+f3", "editor.action.previousMatchFindAction"), keyBinding("ctrl+f3", "editor.action.findWithSelection", E),
        keyBinding("enter", "editor.action.nextMatchFindAction", "findInputFocus"), keyBinding("shift+enter", "editor.action.previousMatchFindAction", "findInputFocus"), keyBinding("enter", "editor.action.replaceOne", "replaceInputFocus"), keyBinding("ctrl+alt+enter", "editor.action.replaceAll", "replaceInputFocus || findInputFocus"), keyBinding("ctrl+enter", "editor.action.replaceAll", "replaceInputFocus"),
        keyBinding("alt+enter", "editor.action.selectAllMatches", "findInputFocus"), keyBinding("shift+ctrl+[", "editor.fold", E), keyBinding("shift+ctrl+]", "editor.unfold", E), keyBinding("ctrl+k ctrl+l", "editor.toggleFold", E), keyBinding("ctrl+k ctrl+[", "editor.foldRecursively", E), keyBinding("ctrl+k ctrl+]", "editor.unfoldRecursively", E), keyBinding("ctrl+k ctrl+0", "editor.foldAll", E), keyBinding("ctrl+k ctrl+j", "editor.unfoldAll", E), keyBinding("ctrl+k ctrl+/", "editor.foldAllBlockComments", E), keyBinding("ctrl+k ctrl+,", "editor.createFoldingRangeFromSelection", E), keyBinding("ctrl+k ctrl+1", "editor.foldLevel1", E), keyBinding("ctrl+k ctrl+2", "editor.foldLevel2", E), keyBinding("ctrl+k ctrl+3", "editor.foldLevel3", E), keyBinding("ctrl+k ctrl+4", "editor.foldLevel4", E), keyBinding("ctrl+k ctrl+5", "editor.foldLevel5", E), keyBinding("ctrl+k ctrl+6", "editor.foldLevel6", E), keyBinding("ctrl+k ctrl+7", "editor.foldLevel7", E),
        keyBinding("alt+z", "editor.action.toggleWordWrap"), keyBinding("alt+c", "toggleFindCaseSensitive", I), keyBinding("alt+w", "toggleFindWholeWord", I), keyBinding("alt+r", "toggleFindRegex", I),
        // Language features
        keyBinding("ctrl+space", "editor.action.triggerSuggest", E), keyBinding("ctrl+i", "editor.action.triggerSuggest", E),
        keyBinding("f12", "editor.action.revealDefinition", E), keyBinding("shift+f12", "editor.action.goToReferences", E), keyBinding("ctrl+k ctrl+i", "editor.action.showHover", E), keyBinding("f2", "editor.action.rename", E),
        keyBinding("shift+ctrl+space", "editor.action.triggerParameterHints", E), keyBinding("ctrl+.", "editor.action.quickFix", E), keyBinding("shift+alt+o", "editor.action.organizeImports", E), keyBinding("ctrl+t", "workbench.action.showAllSymbols"),
        keyBinding("shift+alt+f", "editor.action.formatDocument", E), keyBinding("f8", "editor.action.marker.nextInFiles"), keyBinding("shift+f8", "editor.action.marker.prevInFiles"),
        keyBinding("alt+left", "workbench.action.navigateBack"), keyBinding("alt+right", "workbench.action.navigateForward"),
       
       
        // Notebooks: with the caret in a cell, and with whole cells selected
        keyBinding("shift+enter", "notebook.cell.executeAndSelectBelow", N), keyBinding("ctrl+enter", "notebook.cell.execute", N), keyBinding("alt+enter", "notebook.cell.executeAndInsertBelow", N),
        keyBinding("escape", "notebook.cell.quitEdit", "notebookEditorFocused && editorTextFocus && !editorHasSelection && !editorHasMultipleSelections"),
        keyBinding("ctrl+k shift+ctrl+\\", "notebook.cell.split", N), keyBinding("enter", "notebook.cell.edit", C),
        keyBinding("up", "notebook.focusPreviousEditor", C), keyBinding("k", "notebook.focusPreviousEditor", C), keyBinding("down", "notebook.focusNextEditor", C), keyBinding("j", "notebook.focusNextEditor", C),
        keyBinding("ctrl+home", "notebook.focusTop", C), keyBinding("ctrl+end", "notebook.focusBottom", C), keyBinding("pageup", "scrollPageUp", C), keyBinding("pagedown", "scrollPageDown", C),
        keyBinding("a", "notebook.cell.insertCodeCellAbove", C), keyBinding("b", "notebook.cell.insertCodeCellBelow", C), keyBinding("d d", "notebook.cell.delete", C),
        keyBinding("m", "notebook.cell.changeToMarkdown", C), keyBinding("y", "notebook.cell.changeToCode", C), keyBinding("r", "notebook.cell.changeToRaw", C), keyBinding("o", "notebook.cell.toggleOutputs", C),
        keyBinding("x", "notebook.cell.cut", C), keyBinding("c", "notebook.cell.copy", C), keyBinding("v", "notebook.cell.pasteBelow", C), keyBinding("shift+v", "notebook.cell.pasteAbove", C),
        keyBinding("ctrl+x", "notebook.cell.cut", C), keyBinding("ctrl+c", "notebook.cell.copy", C), keyBinding("ctrl+c", "notebook.cellOutput.copySelection", "notebookCommandMode && notebookOutputSelected"), keyBinding("ctrl+v", "notebook.cell.pasteBelow", C),
        keyBinding("z", "undo", C), keyBinding("shift+z", "redo", C), keyBinding("ctrl+z", "undo", C), keyBinding("ctrl+y", "redo", C),
        keyBinding("alt+up", "notebook.cell.moveUp", C), keyBinding("alt+down", "notebook.cell.moveDown", C), keyBinding("shift+m", "notebook.cell.joinBelow", C),
        keyBinding("shift+alt+f", "editor.action.formatDocument", C), keyBinding("i i", "notebook.cancelExecution", C), keyBinding("0 0", "jupyter.restartkernel", C),
        keyBinding("1", "notebook.cell.changeToHeading1", C), keyBinding("2", "notebook.cell.changeToHeading2", C), keyBinding("3", "notebook.cell.changeToHeading3", C), keyBinding("4", "notebook.cell.changeToHeading4", C), keyBinding("5", "notebook.cell.changeToHeading5", C), keyBinding("6", "notebook.cell.changeToHeading6", C),
        keyBinding("s", "workbench.action.files.save", C), keyBinding("f", "actions.find", C), keyBinding("p", "workbench.action.showCommands", C), keyBinding("space", "scrollPageDown", C), keyBinding("shift+space", "scrollPageUp", C),
        // The file tree
        keyBinding("f2", "renameFile", X), keyBinding("delete", "deleteFile", X), keyBinding("ctrl+shift+alt+c", "copyRelativeFilePath", X), keyBinding("shift+alt+r", "revealFileInOS", X), keyBinding("ctrl+down", "filesExplorer.open", X),
        keyBinding("ctrl+c", "filesExplorer.copy", X), keyBinding("ctrl+x", "filesExplorer.cut", X), keyBinding("ctrl+v", "filesExplorer.paste", X), keyBinding("ctrl+enter", "explorer.openToSide", X),
        keyBinding("shift+up", "list.expandSelectionUp", X), keyBinding("shift+down", "list.expandSelectionDown", X), keyBinding("ctrl+a", "list.selectAll", X),
        // Popups
        keyBinding("escape", "closeOverlay", "overlayVisible"),
        keyBinding("tab", "jumpToNextSnippetPlaceholder", "editorTextFocus && inSnippetMode"), keyBinding("shift+tab", "jumpToPrevSnippetPlaceholder", "editorTextFocus && inSnippetMode"), keyBinding("escape", "leaveSnippet", "editorTextFocus && inSnippetMode"),
        keyBinding("escape", "closeParameterHints", "editorTextFocus && parameterHintsVisible"), keyBinding("down", "showNextParameterHint", "editorTextFocus && parameterHintsVisible && parameterHintsMultipleSignatures"), keyBinding("up", "showPrevParameterHint", "editorTextFocus && parameterHintsVisible && parameterHintsMultipleSignatures"),
        keyBinding("tab", "acceptSelectedSuggestion", "suggestWidgetVisible && editorTextFocus && !inSnippetMode"), keyBinding("tab", "acceptSelectedSuggestion", "suggestWidgetVisible && editorTextFocus && suggestWidgetHasFocusedSuggestion"), keyBinding("enter", "acceptSelectedSuggestion", "suggestWidgetVisible && editorTextFocus"),
        keyBinding("down", "selectNextSuggestion", "suggestWidgetVisible && editorTextFocus"), keyBinding("up", "selectPrevSuggestion", "suggestWidgetVisible && editorTextFocus"),
        keyBinding("pagedown", "selectNextPageSuggestion", "suggestWidgetVisible && editorTextFocus"), keyBinding("pageup", "selectPrevPageSuggestion", "suggestWidgetVisible && editorTextFocus"),
        keyBinding("escape", "hideSuggestWidget", "suggestWidgetVisible && editorTextFocus"),
    };
    for (int i = 1; i <= 9; i++) {
        std::string n = std::to_string(i);
        if (i < 9) b.push_back(keyBinding("ctrl+" + n, "workbench.action.focusGroup" + n));
        b.push_back(keyBinding("alt+" + n, "workbench.action.openEditorAtIndex" + n));
    }
    return b;
}
std::vector<Binding> defaultBindings(bool windows) { return windows ? windowsBindings() : macBindings(); }

// ---------------------------------------------------------------- loading

Config::Config(std::string dir) : dir_(std::move(dir)) {}

static const char* kSettingsTemplate = R"J(// Nib settings. Saved changes apply immediately.
// Delete a line to go back to its default. See README.md for every option.
{
  // Bundled fonts: "JetBrains Mono", "Commit Mono", "IBM Plex Mono", "Geist Mono".
  // Any font installed on this Mac works too.
  "editor.fontFamily": "SF Mono",
  "editor.fontSize": 13,
  "editor.lineHeight": 1.65,
  "editor.fontLigatures": true,

  "editor.tabOut": true,             // Tab moves past a closing bracket or quote
  "editor.tabSize": 4,
  "editor.insertSpaces": true,
  "editor.detectIndentation": true,
  "editor.formatOnSave": false,

  // Keep the code column centred when the window is wide.
  "editor.centeredLayout": true,
  "editor.lineNumbers": "on",        // "on", "relative" or "off"
  "editor.wordWrap": "off",          // "on" breaks long lines at the edge, "wordWrapColumn" after a number of columns, "bounded" at whichever comes first. Alt+Z switches it for one file
  "editor.showFoldingControls": "mouseover",  // the arrows beside the text that fold it: "always", "mouseover" or "never". "editor.folding": false turns folding off
  "editor.wordWrapColumn": 80,
  "editor.rulers": [],
  "editor.renderWhitespace": true,   // true, false or "selection"

  // "system" follows the macOS appearance. "light" and "dark" pin one theme.
  "theme.mode": "system",
  "theme.light": "Lichen",
  "theme.dark": "Spruce",            // or "Dark 2026", "Soot", "Fjord", "Peat"; preview them with Cmd+K Cmd+T
  // Example: { "Spruce": { "accent": "#7cc4ff", "syntax": { "comment": "#7c918a" } } }
  "theme.overrides": {},

  "files.autoSave": "off",           // "off", "afterDelay" or "onFocusChange"
  "files.trimTrailingWhitespace": false,

  "lint.enabled": true,
  "latex.hoverPreview": true,        // equations, TikZ drawings, tables and images
  "markdown.math.enabled": true,     // typeset formulas in notebooks and Markdown, needs LaTeX

  // The Python that runs the cells of notebooks. Empty: the one of the project.
  "notebook.python": "",

  "git.blameLine": true,             // who changed the line, as a note after it
  "git.blameHover": true,            // the same with the full message on hover

  "plugins.disabled": [],            // names, or use "Plugins: Turn On or Off" in the palette

  // Your own commands: type /run, /lint or /format in the palette. What happens depends on the open file.
  // Keys are languages or patterns, "*" is for every other file. See README.md for every ${...}.
  "commands": {
    "run": {
      "python": "${python} ${file}"
      // "cpp": "cmake --build build && ./build/app",
      // "*.test.py": "pytest ${file}"
    },
    "lint": {
      // "flags" are suggested when you type /lint and a space. You can type any other flag too.
      "python": {
        "run": "ruff check ${file}",
        "flags": {
          "--fix": "Repair what is safe to repair",
          "--unsafe-fixes": "With --fix, also repairs that can change what the code does",
          "--diff": "Show the repairs without making them",
          "--select=": "Only these rules, such as E,F",
          "--ignore=": "Without these rules",
          "--watch": "Check again after every change"
        }
      }
    },
    "format": {
      "python": {
        "run": "ruff format ${file}",
        "flags": {
          "--diff": "Show the changes without making them",
          "--check": "Only say whether something would change",
          "--line-length=": "The longest line, such as 100"
        }
      }
    }
    // "build": "make"                // the same for every file
  },

  // Per language overrides. "servers" lists the language servers to start.
  "languages": {
    "python": {
      "tabSize": 4,
      "servers": [["pyright-langserver", "--stdio"], ["ruff", "server"]]
    }
  }
}
)J";
static const char* kKeysTemplate = R"J(// Your own shortcuts, in the same format as VS Code. They win over the defaults.
// Prefix a command with "-" to remove a default shortcut.
[
  // { "key": "cmd+k cmd+d", "command": "editor.action.deleteLines", "when": "editorTextFocus" },
  // { "key": "cmd+e", "command": "-editor.action.findWithSelection" }
]
)J";

// The templates are written for macOS.
static std::string local(std::string t) {
    if (sys::kMac) return t;
    for (auto& [from, to] : std::vector<std::pair<std::string, std::string>>{{"on this Mac", "on this computer"}, {Settings().fontFamily == "SF Mono" ? "" : "SF Mono", Settings().fontFamily}, {"the macOS appearance", sys::kWindows ? "the Windows colour mode" : "the desktop's colour mode"}, {"Cmd+", "Ctrl+"}, {"\"cmd+e\"", "\"ctrl+f3\""}, {"cmd+", "ctrl+"}})
        for (size_t i = 0; !from.empty() && (i = t.find(from, i)) != std::string::npos; i += to.size()) t.replace(i, from.size(), to);
    return t;
}
void Config::createDefaults() {
    sys::makeFolders(dir_ + "/themes");
    if (!sys::fileInfo(settingsPath())) writeTextFile(settingsPath(), local(kSettingsTemplate));
    if (!sys::fileInfo(keysPath())) writeTextFile(keysPath(), local(kKeysTemplate));
}
static std::vector<std::string> themeFiles(const std::string& dir) {
    std::vector<std::string> r;
    for (auto& e : sys::entries(dir + "/themes")) if (endsWith(e.name, ".json")) r.push_back(dir + "/themes/" + e.name);
    std::sort(r.begin(), r.end());
    return r;
}
std::string Config::signature() const {
    std::string s;
    auto files = themeFiles(dir_);
    files.push_back(settingsPath());
    files.push_back(keysPath());
    if (!project_.empty()) files.push_back(project_ + "/.nib/settings.json");
    for (auto& f : files) {
        if (auto x = sys::fileInfo(f)) s += f + ":" + std::to_string(x->modified) + ":" + std::to_string(x->size) + ";";
    }
    return s;
}
bool Config::filesChanged() { return signature() != signature_; }

namespace {
const std::vector<std::string> kWraps = {"off", "on", "wordWrapColumn", "bounded"};
struct Reader {
    Settings& s;
    std::vector<std::string>& problems;
    std::string file;
    bool trusted;
    const std::map<std::string, Json>& plugins;
    void bad(const std::string& k, const char* want) { problems.push_back(file + ": \"" + k + "\" should be " + want); }
    void b(const std::string& k, const Json& v, bool& o) { v.type == Json::Bool ? void(o = v.b) : bad(k, "true or false"); }
    void i(const std::string& k, const Json& v, int& o, int lo, int hi) { v.isNumber() && v.n >= lo && v.n <= hi ? void(o = (int)v.n) : bad(k, ("a number from " + std::to_string(lo) + " to " + std::to_string(hi)).c_str()); }
    void d(const std::string& k, const Json& v, double& o, double lo, double hi) { v.isNumber() && v.n >= lo && v.n <= hi ? void(o = v.n) : bad(k, ("a number from " + Json(lo).dump() + " to " + Json(hi).dump()).c_str()); }
    void t(const std::string& k, const Json& v, std::string& o) { v.isString() ? void(o = v.s) : bad(k, "text"); }
    void e(const std::string& k, const Json& v, std::string& o, std::vector<std::string> ok) {
        if (std::find(ok.begin(), ok.end(), v.str()) != ok.end()) { o = v.s; return; }
        std::string w = "one of";
        for (auto& x : ok) w += " \"" + x + "\"";
        bad(k, w.c_str());
    }
    // Settings that start programs or turn plugins on are only honoured from the user's own file, so
    // opening somebody else's folder can never run a command it chose.
    bool allow(const std::string& k) {
        if (!trusted) problems.push_back(file + ": \"" + k + "\" is only allowed in your user settings");
        return trusted;
    }
    void read(const Json& j) {
        for (auto& [k, v] : j.o) {
            if (k == "editor.fontFamily") t(k, v, s.fontFamily);
            else if (k == "editor.fontSize") d(k, v, s.fontSize, 6, 72);
            else if (k == "editor.lineHeight") d(k, v, s.lineHeight, 1, 3);
            else if (k == "editor.fontLigatures") b(k, v, s.ligatures);
            else if (k == "editor.tabSize") i(k, v, s.tabSize, 1, 16);
            else if (k == "editor.insertSpaces") b(k, v, s.insertSpaces);
            else if (k == "editor.detectIndentation") b(k, v, s.detectIndentation);
            else if (k == "editor.formatOnSave") b(k, v, s.formatOnSave);
            else if (k == "editor.centeredLayout") b(k, v, s.centered);
            else if (k == "editor.centeredColumns") i(k, v, s.centeredColumns, 40, 400);
            else if (k == "editor.lineNumbers") e(k, v, s.lineNumbers, {"on", "relative", "off"});
            else if (k == "editor.rulers") { s.rulers.clear(); for (auto& r : v.a) s.rulers.push_back(std::clamp(r.integer(), 0, 10000)); }
            else if (k == "editor.cursorStyle") e(k, v, s.cursorStyle, {"line", "block", "underline"});
            else if (k == "editor.cursorBlinking") b(k, v, s.cursorBlink);
            else if (k == "editor.wordWrap") e(k, v, s.wordWrap, kWraps);
            else if (k == "editor.wordWrapColumn") i(k, v, s.wordWrapColumn, 20, 1000);
            else if (k == "editor.renderWhitespace" && v.type == Json::Bool) s.whitespace = v.boolean() ? "all" : "none";
            else if (k == "editor.renderWhitespace") e(k, v, s.whitespace, {"none", "selection", "all"});
            else if (k == "editor.renderLineHighlight") b(k, v, s.currentLine);
            else if (k == "editor.indentGuides") b(k, v, s.indentGuides);
            else if (k == "editor.folding") b(k, v, s.folding);
            else if (k == "editor.showFoldingControls") e(k, v, s.foldingControls, {"always", "mouseover", "never"});
            else if (k == "editor.smoothScrolling") b(k, v, s.smoothScrolling);
            else if (k == "editor.autoClosingBrackets") b(k, v, s.autoClose);
            else if (k == "editor.tabOut") b(k, v, s.tabOut);
            else if (k == "editor.autoIndent") b(k, v, s.autoIndent);
            else if (k == "editor.quickSuggestions") b(k, v, s.quickSuggestions);
            else if (k == "editor.parameterHints.enabled") b(k, v, s.parameterHints);
            else if (k == "editor.wordBasedSuggestions") b(k, v, s.wordCompletion);
            else if (k == "ui.fontFamily") t(k, v, s.uiFontFamily);
            else if (k == "ui.fontSize") d(k, v, s.uiFontSize, 9, 24);
            else if (k == "files.autoSave") e(k, v, s.autoSave, {"off", "afterDelay", "onFocusChange"});
            else if (k == "files.autoSaveDelay") i(k, v, s.autoSaveDelay, 100, 600000);
            else if (k == "files.trimTrailingWhitespace") b(k, v, s.trimTrailing);
            else if (k == "files.insertFinalNewline") b(k, v, s.finalNewline);
            else if (k == "files.exclude") { s.exclude.clear(); for (auto& x : v.a) s.exclude.push_back(x.str()); for (auto& [p, on] : v.o) if (on.boolean()) s.exclude.push_back(startsWith(p, "**/") ? p.substr(3) : p); }
            else if (k == "theme.mode") e(k, v, s.themeMode, {"system", "light", "dark"});
            else if (k == "theme.light") t(k, v, s.lightTheme);
            else if (k == "theme.dark") t(k, v, s.darkTheme);
            else if (k == "theme.overrides") {}
            else if (k == "lint.enabled") b(k, v, s.lintEnabled);
            else if (k == "lint.delay") i(k, v, s.lintDelay, 50, 10000);
            else if (k == "lint.sbclPath") { if (allow(k)) t(k, v, s.sbcl); }
            else if (k == "latex.hoverPreview") b(k, v, s.texPreview);
            else if (k == "markdown.math.enabled") b(k, v, s.markdownMath);
            else if (k == "lint.chktexPath") { if (allow(k)) t(k, v, s.chktex); }
            else if (k == "notebook.python") { if (allow(k)) t(k, v, s.notebookPython); }
            else if (k == "ssh.program") { if (allow(k)) t(k, v, s.sshProgram); }
            else if (k == "containers.program") { if (allow(k)) t(k, v, s.dockerProgram); }
            else if (k == "ssh.arguments" || k == "containers.arguments") {
                if (!allow(k)) continue;
                auto& to = k[0] == 's' ? s.sshArguments : s.dockerArguments;
                to.clear();
                for (auto& x : v.a) if (x.isString()) to.push_back(x.s);
                if (!v.isArray() || to.size() != v.a.size()) bad(k, "a list of texts");
            }
            else if (k == "terminal.shell") { if (allow(k)) t(k, v, s.shell); }
            else if (k == "terminal.fontFamily") t(k, v, s.terminalFontFamily);
            else if (k == "terminal.mouseReporting") b(k, v, s.terminalMouse);
            else if (k == "explorer.confirmDragAndDrop") b(k, v, s.confirmDrop);
            else if (k == "terminal.fontSize") d(k, v, s.terminalFontSize, 6, 72);
            else if (k == "plugins.disabled") {
                if (v.type != Json::Array) bad(k, "a list of names");
                else if (allow(k)) { s.pluginsOff.clear(); for (auto& x : v.a) s.pluginsOff.insert(x.str()); }
            }
            else if (auto p = plugins.find(k); p != plugins.end()) { v.type == p->second.type ? void(s.plugins[k] = v) : bad(k, ("like " + p->second.dump()).c_str()); }
            else if (k == "commands") {
                if (!allow(k)) continue;
                if (!v.isObject()) { bad(k, "an object such as { \"run\": { \"python\": \"python3 ${file}\" } }"); continue; }
                for (auto& [typed, c] : v.o) {
                    std::string name = startsWith(typed, "/") ? typed.substr(1) : typed, full = "commands." + name;
                    if (name.empty() || !std::all_of(name.begin(), name.end(), [](unsigned char x) { return isalnum(x) || x == '-' || x == '_'; })) { problems.push_back(file + ": \"" + typed + "\" cannot be a command, use letters, digits, - and _"); continue; }
                    auto& lines = s.commands[name];
                    if (c.isString()) lines = {{"*", c.s, {}}};  // the same for every file
                    else if (c.isObject()) for (auto& [key, line] : c.o) {
                        if (!isFilePattern(key) && !langById(key)) { problems.push_back(file + ": \"" + key + "\" in \"" + full + "\" is neither a language nor a pattern such as \"*.py\""); continue; }
                        if (!line.isString() && !line.isNull() && !line.isObject()) { bad(full + "." + key, "text, or an object with \"run\" and \"flags\""); continue; }
                        SlashLine now{key, "", {}};
                        for (auto& x : lines) if (x.key == key) now = x;
                        // The flags stay as long as the line does
                        auto change = [&](const std::string& to) { if (to != now.line) now.flags.clear(); now.line = to; };
                        if (!line.isObject()) change(line.str());
                        else {
                            if (auto* r = line.find("run")) { if (r->isString()) change(r->s); else bad(full + "." + key + ".run", "text"); }
                            for (auto& [part, value] : line.o) {
                                if (part == "run") continue;
                                if (part != "flags") { problems.push_back(file + ": unknown setting \"" + full + "." + key + "." + part + "\""); continue; }
                                now.flags.clear();
                                auto add = [&](const std::string& flag, const Json& note) {
                                    if (flag.empty() || std::any_of(flag.begin(), flag.end(), [](unsigned char x) { return x <= ' ' || x == 0x7F; })) bad(full + "." + key + ".flags", "flags without spaces, such as \"--fix\"");
                                    else now.flags.push_back({flag, note.str()});
                                };
                                if (value.isArray()) for (auto& f : value.a) add(f.str(), Json());
                                else if (value.isObject()) for (auto& [f, note] : value.o) add(f, note);
                                else if (!value.isNull()) bad(full + "." + key + ".flags", "a list such as [\"--fix\"], or an object with a note for each flag");
                            }
                            if (trim(now.line).empty()) bad(full + "." + key, "an object with \"run\", the line to run");
                        }
                        std::erase_if(lines, [&, k = key](auto& x) { return x.key == k; });
                        lines.push_back(std::move(now));
                    } else if (!c.isNull()) bad(full, "text, or an object with a line for each kind of file");
                    else lines.clear();
                    std::erase_if(lines, [](auto& x) { return trim(x.line).empty(); });  // "" takes one away
                    if (lines.empty()) s.commands.erase(name);
                }
            }
            else if (k == "languages") {
                for (auto& [id, l] : v.o) {
                    if (!langById(id)) { problems.push_back(file + ": unknown language \"" + id + "\""); continue; }
                    auto& o = s.languages[id];
                    for (auto& [lk, lv] : l.o) {
                        bool flag = false;
                        std::string full = id + "." + lk;
                        if (lk == "tabSize") i(full, lv, o.tabSize, 1, 16);
                        else if (lk == "insertSpaces") { b(full, lv, flag); o.insertSpaces = flag; }
                        else if (lk == "formatOnSave") { b(full, lv, flag); o.formatOnSave = flag; }
                        else if (lk == "wordWrap") e(full, lv, o.wordWrap, kWraps);
                        else if (lk == "servers") {
                            if (!allow(full)) continue;
                            o.servers.clear();
                            for (auto& sv : lv.a) {
                                std::vector<std::string> cmd;
                                for (auto& w : sv.a) cmd.push_back(w.str());
                                if (cmd.empty() || cmd[0].empty()) bad(full, "a list of commands such as [[\"clangd\"]]");
                                else o.servers.push_back(cmd);
                            }
                        } else problems.push_back(file + ": unknown setting \"" + full + "\"");
                    }
                }
            } else problems.push_back(file + ": unknown setting \"" + k + "\"");
        }
    }
};
}  // namespace

void Config::load(const std::string& root) {
    project_ = root;
    signature_ = signature();
    problems.clear();
    auto parse = [&](const std::string& path, const char* label) {
        bool ok;
        std::string text = readTextFile(path, &ok), err;
        if (!ok || trim(text).empty()) return Json();
        Json j = Json::parse(text, &err);
        if (!err.empty()) problems.push_back(std::string(label) + ", " + err);
        return j;
    };
    Settings s;
    s.plugins = pluginDefaults;
    s.exclude = {".git", "node_modules", "__pycache__", ".venv", ".DS_Store", ".cache"};
    std::vector<std::vector<std::string>> clangd = {{"clangd", "--background-index", "--clang-tidy", "--header-insertion=never", "--completion-style=detailed"}};
    s.languages["cpp"].servers = clangd;
    s.languages["c"].servers = clangd;
    s.languages["python"].servers = {{"pyright-langserver", "--stdio"}, {"ruff", "server"}};
    s.languages["latex"].servers = {{"digestif"}};
    s.languages["latex"].tabSize = s.languages["bibtex"].tabSize = 2;
    s.languages["commonlisp"].tabSize = 2;
    s.languages["markdown"].wordWrap = "on";  // text goes on to the edge there, as in VS Code
    s.languages["json"].tabSize = 2;
    s.languages["makefile"].insertSpaces = 0;
    s.languages["go"].insertSpaces = 0;

    size_t before = problems.size();
    Json user = parse(settingsPath(), "settings.json");
    bool broken = problems.size() > before;
    if (broken && !themes.empty()) s = settings;  // keep the last good settings while the file has a typo
    else Reader{s, problems, "settings.json", true, pluginDefaults}.read(user);
    Json project = root.empty() ? Json() : parse(root + "/.nib/settings.json", ".nib/settings.json");
    Reader{s, problems, ".nib/settings.json", false, pluginDefaults}.read(project);
    settings = s;

    if (!broken || themes.empty()) {
        themes = builtinThemes();
        for (auto& f : themeFiles(dir_)) {
            Json j = parse(f, f.substr(f.rfind('/') + 1).c_str());
            if (!j.isObject()) continue;
            Theme t = builtinTheme(j["type"].str("dark") != "light");
            t.name = j["name"].str(f.substr(f.rfind('/') + 1, f.size() - f.rfind('/') - 6));
            t.apply(j, problems);
            themes.push_back(t);
        }
        for (auto& [name, o] : user["theme.overrides"].o) {
            bool hit = false;
            for (auto& t : themes) if (t.name == name) { t.apply(o, problems); hit = true; }
            if (!hit) problems.push_back("settings.json: no theme named \"" + name + "\"");
        }
    }
    light = builtinTheme(false); dark = builtinTheme(true);
    bool l = false, d = false;
    for (auto& t : themes) { if (t.name == s.lightTheme) light = t, l = true; if (t.name == s.darkTheme) dark = t, d = true; }
    if (!l) problems.push_back("No theme named \"" + s.lightTheme + "\"");
    if (!d) problems.push_back("No theme named \"" + s.darkTheme + "\"");

    bindings = defaultBindings();
    bindings.insert(bindings.end(), pluginBindings.begin(), pluginBindings.end());
    Json keys = parse(keysPath(), "keybindings.json");
    for (auto& k : keys.a) {
        Binding b = keyBinding(k["key"].str(), k["command"].str(), k["when"].str());
        if (b.chords.empty() || b.command.empty()) { problems.push_back("keybindings.json: every entry needs \"key\" and \"command\""); continue; }
        if (b.command[0] == '-') {
            std::erase_if(bindings, [&](auto& x) { return x.command == b.command.substr(1) && x.chords == b.chords; });
        } else bindings.push_back(b);
    }
}

// Replaces or adds one top level key while keeping comments and layout.
bool Config::setValue(const std::string& key, const Json& value, std::string& error) {
    std::string text = readTextFile(settingsPath());
    if (trim(text).empty()) text = "{\n}\n";
    Json j = Json::parse(text, &error);
    if (!error.empty()) return false;
    std::string v = value.dump();
    // Walk the text at depth one looking for the key.
    int depth = 0;
    size_t i = 0, close = std::string::npos, lastEnd = std::string::npos;
    bool comma = false;
    auto skipString = [&] { size_t b = i++; while (i < text.size() && text[i] != '"') i += text[i] == '\\' ? 2 : 1; i++; return text.substr(b + 1, i - b - 2); };
    while (i < text.size()) {
        char c = text[i];
        if (c == '/' && text[i + 1] == '/') { while (i < text.size() && text[i] != '\n') i++; continue; }
        if (c == '/' && text[i + 1] == '*') { i = text.find("*/", i + 2) + 2; continue; }
        if (isspace((unsigned char)c)) { i++; continue; }
        if (c == '"') {
            size_t b = i;
            std::string k = skipString();
            if (depth == 1 && k == key) {
                size_t p = text.find_first_not_of(" \t\r\n", i);
                if (p != std::string::npos && text[p] == ':') {
                    p = text.find_first_not_of(" \t\r\n", p + 1);
                    size_t e = p;
                    int d = 0;
                    for (i = p; i < text.size();) {
                        char x = text[i];
                        if (x == '"') { skipString(); e = i; if (!d) break; continue; }
                        if (x == '{' || x == '[') d++;
                        if (x == '}' || x == ']') { if (!d) { e = i; break; } if (!--d) { e = ++i; break; } }
                        if (!d && (x == ',' || isspace((unsigned char)x))) { e = i; break; }
                        i++;
                    }
                    text.replace(p, e - p, v);
                    (void)b;
                    return writeTextFile(settingsPath(), text);
                }
            }
            lastEnd = i; comma = false;
            continue;
        }
        if (c == '{' || c == '[') depth++;
        if (c == '}' || c == ']') if (--depth == 0) { close = i; break; }
        if (c == ',') comma = true;
        else if (depth) comma = false;
        i++;
        if (depth >= 1 && c != '{' && c != '[') lastEnd = i;
        else if (depth > 1) lastEnd = i;
    }
    if (close == std::string::npos) { error = "settings.json has no closing brace"; return false; }
    std::string line = "\n  " + Json(key).dump() + ": " + v;
    if (lastEnd == std::string::npos) text.insert(close, line.substr(1) + "\n");
    else text.insert(lastEnd, (comma ? "" : ",") + line);
    return writeTextFile(settingsPath(), text);
}
