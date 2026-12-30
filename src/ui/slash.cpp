// Commands of the user: /run, /lint, /format and whatever settings.json adds.
#include <algorithm>
#include <sstream>
#include "app.h"
#include "project.h"
#include "system.h"
#include "text.h"

// The file a command is about. Pages that only show changes are none.
static Document* fileOf(Editor* e) { return e && !e->doc->view ? e->doc.get() : nullptr; }

const SlashLine* App::slashFor(const std::string& name) {
    auto it = config_.settings.commands.find(name);
    if (it == config_.settings.commands.end()) return nullptr;
    auto* d = fileOf(editor());
    // A notebook is no script, although its cells are in Python.
    return slashLine(it->second, d ? d->path : "", d ? relative(d->path) : "", d && !d->notebook ? d->lang->id : "");
}
void App::listSlash(const std::string& typed) {
    size_t space = typed.find(' ');
    std::string name = typed.substr(0, space), args = space == std::string::npos ? "" : trim(typed.substr(space));
    auto* d = fileOf(editor());
    std::vector<PItem> fit, rest;
    for (auto& [n, lines] : config_.settings.commands) {
        PItem x;
        x.label = "/" + n;
        x.right = keyFor("/" + n);
        if (space != std::string::npos ? n != name : !fuzzyMatch(name, x.label, x.score, &x.hits)) continue;
        if (n == name) x.score += 1000;
        x.run = [this, n = n, args] { runSlash(n, args); };
        if (space == std::string::npos) x.fill = "/" + n + " ";
        if (auto* found = slashFor(n)) {
            auto* line = &found->line;
            // What will happen, in short
            if ((*line)[0] == '>') { auto c = commands_.find(trim(line->substr(1))); x.detail = c == commands_.end() || c->second.title.empty() ? trim(line->substr(1)) : c->second.title; }
            else {
                x.detail = *line + (args.empty() || line->find("${args}") != std::string::npos ? "" : " " + args);
                for (auto& [from, to] : {std::pair<std::string, std::string>{"${file}", d ? d->name() : "file"}, {"${python}", "python"}, {"${args}", args}})
                    for (size_t i = 0; (i = x.detail.find(from, i)) != std::string::npos; i += to.size()) x.detail.replace(i, from.size(), to);
            }
            fit.push_back(std::move(x));
        } else {
            x.detail = d ? "Not set up for this kind of file" : "Open a file first";
            rest.push_back(std::move(x));
        }
    }
    auto better = [](auto& a, auto& b) { return a.score > b.score; };
    std::stable_sort(fit.begin(), fit.end(), better);
    std::stable_sort(rest.begin(), rest.end(), better);
    pal_.shown = std::move(fit);
    pal_.shown.insert(pal_.shown.end(), rest.begin(), rest.end());
    // Flags from the settings, for the word that is being typed. They only help: any other is passed on as well.
    if (auto* found = space == std::string::npos ? nullptr : slashFor(name)) {
        std::string word = typed.substr(typed.find_last_of(' ') + 1), before = typed.substr(0, typed.size() - word.size());
        std::vector<PItem> flags;
        for (auto& [flag, note] : found->flags) {
            bool value = flag.back() == '=';  // --select= waits for more
            if (flag == word || (" " + before).find(" " + flag + (value ? "" : " ")) != std::string::npos) continue;
            PItem x;
            if (!fuzzyMatch(word, flag, x.score, &x.hits)) continue;
            if (startsWith(flag, word)) x.score += 1000;
            x.label = flag;
            x.detail = note;
            x.fill = "/" + before + flag + (value ? "" : " ");
            flags.push_back(std::move(x));
        }
        if (!word.empty()) std::stable_sort(flags.begin(), flags.end(), better);
        if (!flags.empty()) flags[0].right = "tab";
        pal_.shown.insert(pal_.shown.end(), flags.begin(), flags.end());
    }
    if (typed.empty()) pal_.shown.push_back({"Set Up Commands\u2026", "\"commands\" in settings.json", "", {}, [this] { openFile(config_.settingsPath()); }, nullptr});
}
void App::runSlash(const std::string& name, const std::string& args) {
    if (!config_.settings.commands.count(name)) return toast("There is no command /" + name + ". Add it to \"commands\" in settings.json", true);
    auto* found = slashFor(name);
    auto* e = editor();
    auto* d = fileOf(e);
    if (!found) return toast(d ? "/" + name + " is not set up for " + d->name() + ". Add its kind of file to \"commands\" in settings.json" : "Open a file first");
    std::string line = found->line;  // saving can load the settings again
    if (line[0] == '>') return run(trim(line.substr(1)));
    if (!d && usesFile(line)) return toast("Open a file first");
    // Programs read the file from the disk
    if (d && !d->binary && (d->dirty() || (d->path.empty() && usesFile(line)))) {
        bool fresh = d->path.empty();
        if (!save(*e)) return;
        if (fresh) {  // its name can change what fits
            found = slashFor(name);
            if (!found) return toast("/" + name + " is not set up for " + d->name());
            line = found->line;
            if (line[0] == '>') return run(trim(line.substr(1)));
        }
    }
    std::string path = d ? d->path : "", base = path.substr(path.rfind('/') + 1), folder = path.empty() ? "" : dirName(path);
    size_t dot = base.rfind('.');
    if (!dot) dot = std::string::npos;  // ".profile" has no extension
    std::map<std::string, std::string> values = {{"workspaceFolder", !root_.empty() ? root_ : !folder.empty() ? folder : sys::home()}};
    if (d) {
        values["file"] = path;
        values["fileBasename"] = base;
        values["fileBasenameNoExtension"] = base.substr(0, dot);
        values["fileExtname"] = dot == std::string::npos ? "" : base.substr(dot);
        values["fileDirname"] = folder;
        values["relativeFile"] = relative(path);
        values["lineNumber"] = std::to_string(e->main().head.line + 1);
    }
    if (line.find("${python}") != std::string::npos) {
        std::string p = projectPython(path);
        if (p.empty()) return toast("No Python found", true);
        values["python"] = p;
    }

    for (auto& [name, v] : values) if (name != "relativeFile") v = remote::inner(v);  // as the programs over there know them

    // One terminal is kept for commands. While a program still runs in it, the next command gets another.
    int at = -1, pi, ti;
    for (int i = 0; i < (int)term_.tabs.size(); i++) if (auto& v = term_.tabs[i]; v.commands && v.host == remote::host(root_) && !v.waiting && !v.t->exited && !v.t->busy() && (v.dock != Dock::Pane || findTab(v.t.get(), pi, ti))) at = i;
    Focus before = focus_ == Focus::Terminal ? Focus::Editor : focus_;
    bool fresh = at < 0;
    if (fresh) {
        if (!newTerminal()) return;  // it said why
        at = term_.active;
        term_.tabs[at].commands = true;
    }
    auto& v = term_.tabs[at];
    auto shell = shellKind(v.t->name);
    std::string text = expandLine(line, values, args, shell);
    if (text.empty()) return toast("The name of this file cannot be typed into a terminal", true);
    std::replace(text.begin(), text.end(), '\n', '\r');
    text += "\r";
    term_.active = at;
    if (v.dock == Dock::Pane) { if (findTab(v.t.get(), pi, ti)) { panes_[pi].active = ti; if (pi == activePane_) updateTitle(); } }
    else { term_.open = true; problems_.open = false; }
    focus_ = before;  // stay in the text, to go on editing
    v.scroll = 0;
    if (!fresh) v.t->write((shell == ShellKind::Posix || shell == ShellKind::Fish ? "\x15" : "") + text);  // without what was typed there
    else {
        // Wait for the prompt: the shell has said something and is quiet again
        v.waiting = true;
        auto sent = std::make_shared<int>(0);  // counts what the shell says, -1 when done
        std::weak_ptr<Terminal> weak = v.t;
        auto send = [this, sent, weak, text, a = alive()] {
            auto t = weak.lock();
            if (a.expired() || !t || *sent < 0) return;
            *sent = -1;
            t->write(text);
            for (auto& x : term_.tabs) if (x.t == t) x.waiting = false;
        };
        v.t->onUpdate = [this, sent, send] {
            touch();
            if (*sent < 0) return;
            int n = ++*sent;
            platform_.after(150, [sent, send, n] { if (*sent == n) send(); });
        };
        platform_.after(5000, send);
    }
    touch();
}
