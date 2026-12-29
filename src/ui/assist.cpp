// Help while writing: parameters of a call, fixes for problems, snippets, and the symbols of the whole project.
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <thread>
#include "app.h"
#include "programs.h"
#include "text.h"

// ---------------------------------------------------------------- parameters

static bool listed(const Json& chars, char c) {
    for (auto& k : chars.a) if (k.s.size() == 1 && k.s[0] == c) return true;
    return false;
}
void App::typedForHint(const std::string& raw) {
    auto* e = editor();
    if (!e || !config_.settings.parameterHints || raw.empty() || hint_.open) return;
    auto c = provider(*e->doc, "signatureHelpProvider");
    if (!c && raw.back() == '(') { waitForServer("signatureHelpProvider", [this] { askHint(false); }); return; }
    if (c && listed(c->caps["signatureHelpProvider"]["triggerCharacters"], raw.back())) askHint(false);
}
void App::askHint(bool manual) {
    auto* e = editor();
    if (!e) return;
    if (manual && waitForServer("signatureHelpProvider", [this] { askHint(true); })) return;
    auto d = e->doc;
    auto c = provider(*d, "signatureHelpProvider");
    if (!c) { if (manual) toast("No language server can show parameters here"); return closeHint(); }
    flush(*d);
    const int seq = ++hint_.seq;
    hint_.at = e->main().head;
    hint_.rev = d->revision;
    hint_.doc = d.get();
    c->request("textDocument/signatureHelp", docPosition(*d, e->main().head), [this, d, seq, manual, a = alive()](const Json& r, const std::string&) {
        if (a.expired() || seq != hint_.seq) return;
        auto& list = r["signatures"].a;
        auto* e = editor();
        if (list.empty() || !e || e->doc != d) { if (manual) toast("No call here"); hint_.open = false; return touch(); }
        std::vector<Hint> was = std::move(hint_.all);
        hint_.all.clear();
        for (auto& s : list) {
            Hint h;
            h.label = s["label"].str();
            h.note = s["documentation"].isObject() ? s["documentation"]["value"].str() : s["documentation"].str();
            int at = s.find("activeParameter") && s["activeParameter"].isNumber() ? s["activeParameter"].integer() : r["activeParameter"].integer();
            auto& ps = s["parameters"].a;
            if (at >= 0 && at < (int)ps.size()) {
                const Json& l = ps[at]["label"];
                if (l.isArray() && l.a.size() == 2) h.span = {(int)byteFromUtf16(h.label, l.a[0].integer()), (int)byteFromUtf16(h.label, l.a[1].integer())};
                else if (size_t k = l.str().empty() ? std::string::npos : h.label.find(l.str()); k != std::string::npos) h.span = {(int)k, int(k + l.str().size())};
            }
            hint_.all.push_back(std::move(h));
        }
        // What was chosen by hand stays while the call is the same.
        const bool same = hint_.open && hint_.picked && was.size() == hint_.all.size() && was[0].label == hint_.all[0].label;
        if (!same) { hint_.sel = std::clamp(r["activeSignature"].integer(), 0, (int)hint_.all.size() - 1); hint_.picked = false; }
        hint_.open = true;
        touch();
    });
}
void App::followHint() {  // once per frame: the caret may have moved to another parameter or out of the call
    if (!hint_.open) return;
    auto* e = editor();
    if (!e || focus_ != Focus::Editor || e->doc.get() != hint_.doc || std::abs(e->main().head.line - hint_.at.line) > 40) return closeHint();
    if (e->main().head != hint_.at || e->doc->revision != hint_.rev) askHint(false);
}
void App::drawHint(Canvas& c) {
    auto& t = theme();
    auto& p = pane();
    if (caret_.y + lineH_ < p.code.y || caret_.y > p.code.bottom() || hint_.all.empty()) return;
    auto& h = hint_.all[hint_.sel];
    const float maxW = std::min(640.f, width_ - 40), lh = 20;
    // The signature can take several lines; the parameter is found again by its bytes.
    const size_t cols = std::max<size_t>(20, size_t((maxW - 28) / cell_));
    std::string count = hint_.all.size() > 1 ? std::to_string(hint_.sel + 1) + "/" + std::to_string(hint_.all.size()) : "";
    struct Row { size_t from, to; };
    std::vector<Row> rows;
    for (size_t b = 0; b < h.label.size() && rows.size() < 6;) {
        size_t z = byteFromVisual(h.label, visualColumn(h.label, b, 4) + (double)cols, 4);
        if (z < h.label.size()) { size_t k = h.label.rfind(' ', z); if (k != std::string::npos && k > b) z = k + 1; }
        z = std::max(z, nextGrapheme(h.label, b));
        rows.push_back({b, z});
        b = z;
    }
    std::string note = trim(h.note.substr(0, h.note.find("\n\n")));
    std::replace(note.begin(), note.end(), '\n', ' ');
    float w = 0;
    for (auto& r : rows) w = std::max(w, (float)visualColumn(h.label, r.to, 4) * cell_ - visualColumn(h.label, r.from, 4) * cell_);
    if (!note.empty()) w = std::max(w, std::min(maxW - 28, c.measure(fontSmall_, note)));
    const float side = count.empty() ? 0 : c.measure(fontSmall_, count) + 12;
    w = std::min(maxW, w + 28 + side);
    float height = rows.size() * lh + (note.empty() ? 0 : lh) + 14;
    float x = std::clamp(caret_.x - 14, 8.f, std::max(8.f, width_ - w - 10)), y = caret_.y - height - 6;
    if (y < 8) y = caret_.y + lineH_ + 5 + (sug_.open && !sug_.shown.empty() ? std::min<int>(9, (int)sug_.shown.size()) * 25 + 16 : 0);
    layer_ += 2;
    card(c, {x, y, w, height}, 10);
    auto m = c.metrics(fontCode_[0]);
    float ty = y + 7;
    if (!count.empty()) {
        Box b{x + 8, ty, side - 4, lh};
        if (hot(b, [this](const Mouse&) { nextHint(1); })) c.rect(b, t.currentLine, 5);
        auto s = c.metrics(fontSmall_);
        c.text(fontSmall_, x + 14, ty + (lh + s.ascent - s.descent) / 2, count, t.muted);
    }
    for (auto& r : rows) {
        float at = x + 14 + side, base = ty + (lh + m.ascent - m.descent) / 2;
        for (auto [from, to, on] : {std::tuple{r.from, std::min<size_t>(r.to, std::max<size_t>(r.from, h.span.first)), false}, {std::max<size_t>(r.from, h.span.first), std::min<size_t>(r.to, h.span.second), true}, {std::max<size_t>(r.from, h.span.second), r.to, false}}) {
            if (from >= to) continue;
            std::string s = h.label.substr(from, to - from);
            c.grid(fontCode_[on ? 1 : 0], at, base, cell_, s, on ? t.accent : t.text);
            at += visualColumn(s, s.size(), 4) * cell_;
        }
        ty += lh;
    }
    auto s = c.metrics(fontSmall_);
    if (!note.empty()) c.text(fontSmall_, x + 14, ty + (lh + s.ascent - s.descent) / 2, fit(c, fontSmall_, note, w - 28), t.muted);
    layer_ -= 3;
}
void App::nextHint(int dir) {
    if (int n = (int)hint_.all.size()) { hint_.sel = (hint_.sel + dir + n) % n; hint_.picked = true; }
    touch();
}

// ---------------------------------------------------------------- fixes

// Asks every server about a place and calls back once with all they offer.
void App::askActions(Range at, const std::string& only, std::function<void(std::vector<CodeAction>)> done) {
    auto* e = editor();
    if (!e) return;
    auto d = e->doc;
    struct Wait { int left = 0; std::vector<CodeAction> all; };
    auto w = std::make_shared<Wait>();
    std::vector<std::shared_ptr<LspClient>> ask;
    for (auto& c : infos_[d.get()].clients) if (c->alive && c->has("codeActionProvider")) ask.push_back(c);
    if (ask.empty()) return done({});
    flush(*d);
    w->left = (int)ask.size();
    const int rev = d->revision;
    for (auto& c : ask) {
        std::vector<Json> known;
        for (auto& [source, list] : d->diagnostics) if (source == c->name) for (auto& g : list) if (!g.raw.empty() && g.range.start <= at.end && at.start <= g.range.end) {
            Json j = Json::parse(g.raw);
            j.set("range", Json::object({{"start", lspPos(*d, g.range.start)}, {"end", lspPos(*d, g.range.end)}}));
            known.push_back(std::move(j));
        }
        Json context = Json::object({{"diagnostics", Json::array(known)}, {"triggerKind", 1}});
        if (!only.empty()) context.set("only", Json::array({only}));
        c->request("textDocument/codeAction", Json::object({{"textDocument", Json::object({{"uri", pathToUri(d->path)}})}, {"range", Json::object({{"start", lspPos(*d, at.start)}, {"end", lspPos(*d, at.end)}})}, {"context", context}}),
            [this, w, c, d, rev, done, a = alive()](const Json& r, const std::string&) {
                if (a.expired()) return;
                for (auto& x : r.a) if (!x.find("disabled")) w->all.push_back({c, x});
                if (--w->left) return;
                if (d->revision != rev) return toast("The file changed meanwhile. Try again.");
                done(std::move(w->all));
            });
    }
}
void App::quickFix(int left) {
    auto* e = editor();
    if (!e) return;
    if (waitForServer("codeActionProvider", [this] { quickFix(); })) return;
    if (!provider(*e->doc, "codeActionProvider")) return toast("No language server can fix things here");
    // Servers offer the fixes they found with the last problems. For an older text they would land in the wrong place.
    flush(*e->doc);
    for (auto& c : infos_[e->doc.get()].clients) if (left && c->alive && !c->checked(e->doc->path)) {
        platform_.after(50, [=, this, d = e->doc, head = e->main().head, a = alive()] {
            auto* now = a.expired() ? nullptr : editor();
            if (now && now->doc == d && now->main().head == head) quickFix(left - 1);
        });
        return;
    }
    Range at = e->main().range();
    if (at.empty()) {
        // On the line of a problem, but not on the problem itself: the nearest one is meant.
        const Diagnostic* best = nullptr;
        int far = 1 << 30;
        for (auto* g : e->doc->allDiagnostics()) {
            if (g->range.start.line > at.start.line || g->range.end.line < at.start.line) continue;
            int k = g->range.start <= at.start && at.start <= g->range.end ? 0 : g->range.start.line == at.start.line ? std::abs(g->range.start.col - at.start.col) : 1000;
            if (k < far) { far = k; best = g; }
        }
        if (best && far) at = {best->range.start, best->range.start};
    }
    askActions(at, "", [this](std::vector<CodeAction> all) {
        std::erase_if(all, [](auto& x) { return startsWith(x.action["kind"].str(), "source"); });  // about the whole file
        if (all.empty()) return toast("Nothing to fix here");
        std::stable_sort(all.begin(), all.end(), [](auto& x, auto& y) {
            auto rank = [](const Json& j) { return j["isPreferred"].boolean() ? 0 : startsWith(j["kind"].str(), "quickfix") ? 1 : 2; };
            return rank(x.action) < rank(y.action);
        });
        pal_.all.clear();
        for (auto& x : all) pal_.all.push_back({x.action["title"].str(), x.client->name, "", {}, [this, x] { perform(x); }, nullptr});
        openPalette(PMode::Places);
        pal_.title = "Fixes and changes";
    });
}
void App::organizeImports() {
    auto* e = editor();
    if (!e) return;
    if (waitForServer("codeActionProvider", [this] { organizeImports(); })) return;
    askActions({{0, 0}, e->doc->end()}, "source.organizeImports", [this](std::vector<CodeAction> all) {
        if (all.empty()) return toast("Nothing to sort");
        perform(all[0]);
    });
}
void App::perform(const CodeAction& x) {
    auto run = [this, c = x.client](const Json& action) {
        if (action["edit"].isObject() && !applyWorkspaceEdit(action["edit"], true)) return;
        const Json& cmd = action["command"].isObject() ? action["command"] : action;
        if (cmd["command"].isString()) {
            for (auto& d : docs()) flush(*d);
            c->request("workspace/executeCommand", Json::object({{"command", cmd["command"]}, {"arguments", cmd["arguments"].isArray() ? cmd["arguments"] : Json::array()}}), [this, a = alive()](const Json&, const std::string& err) {
                if (!a.expired() && !err.empty()) toast("Cannot do that: " + err, true);
            });
        }
        touch();
    };
    const Json& can = x.client->caps["codeActionProvider"]["resolveProvider"];
    // Only what has something left to look up
    if (x.action["edit"].isObject() || (!x.action.find("data") && !x.action["command"].isNull()) || !can.boolean()) return run(x.action);
    auto d = editor() ? editor()->doc : nullptr;
    x.client->request("codeAction/resolve", x.action, [this, run, d, rev = d ? d->revision : 0, a = alive()](const Json& r, const std::string& err) {
        if (a.expired()) return;
        if (!err.empty()) return toast("Cannot do that: " + err, true);
        if (d && d->revision != rev) return toast("The file changed meanwhile. Try again.");
        run(r);
    });
}

// ---------------------------------------------------------------- snippets

const std::vector<SnippetEntry>& App::snippetsFor(const Lang& lang) {
    auto it = snippets_.find(lang.id);
    if (it != snippets_.end()) return it->second;
    auto& out = snippets_[lang.id];
    auto add = [&](const std::string& path, bool own) {
        if (!fileExists(path)) return;
        std::string err;
        Json j = Json::parse(readTextFile(path), &err);
        if (!err.empty()) { if (!own) toast(path.substr(path.rfind('/') + 1) + ", " + err, true); return; }
        for (auto& s : readSnippets(j, lang.id)) {
            // The same name again, in the settings folder or the project, replaces what comes with Nib.
            std::erase_if(out, [&](auto& o) { return o.prefix == s.prefix && o.name == s.name; });
            out.push_back(std::move(s));
        }
    };
    add(platform_.resource("snippets/" + lang.id + ".json"), true);
    std::vector<std::string> folders = {config_.dir() + "/snippets"};
    if (!root_.empty()) { folders.push_back(root_ + "/.vscode"); folders.push_back(root_ + "/.nib/snippets"); }
    for (size_t i = 0; i < folders.size(); i++) {
        if (i != 1) add(folders[i] + "/" + lang.id + ".json", false);
        for (auto& f : listDir(folders[i])) if (!f.dir && endsWith(f.name, ".code-snippets")) add(folders[i] + "/" + f.name, false);
    }
    return out;
}
SnippetVars App::snippetVars(Editor& e) {
    std::string path = e.doc->path, name = e.doc->name(), selected = e.main().hasSelection() ? e.doc->slice(e.main().range()) : "", word = e.doc->slice(e.wordAt(e.main().head));
    std::string line = e.doc->line(e.main().head.line);
    int at = e.main().head.line;
    return [=, this](const std::string& n) -> std::optional<std::string> {
        if (n == "TM_SELECTED_TEXT") return selected;
        if (n == "TM_CURRENT_WORD") return word;
        if (n == "TM_CURRENT_LINE") return line;
        if (n == "TM_LINE_INDEX") return std::to_string(at);
        if (n == "TM_LINE_NUMBER") return std::to_string(at + 1);
        if (n == "TM_FILENAME") return name;
        if (n == "TM_FILENAME_BASE") return name.substr(0, name.rfind('.') == 0 ? std::string::npos : name.rfind('.'));
        if (n == "TM_DIRECTORY") return path.empty() ? "" : dirName(path);
        if (n == "TM_FILEPATH") return path;
        if (n == "RELATIVE_FILEPATH") return relative(path);
        if (n == "WORKSPACE_FOLDER") return root_;
        if (n == "WORKSPACE_NAME") return root_.substr(root_.rfind('/') + 1);
        if (n == "CLIPBOARD") return platform_.clipboard();
        if (startsWith(n, "CURRENT_")) {
            static const std::pair<const char*, const char*> kinds[] = {{"YEAR", "%Y"}, {"YEAR_SHORT", "%y"}, {"MONTH", "%m"}, {"MONTH_NAME", "%B"}, {"MONTH_NAME_SHORT", "%b"}, {"DATE", "%d"}, {"DAY_NAME", "%A"}, {"DAY_NAME_SHORT", "%a"}, {"HOUR", "%H"}, {"MINUTE", "%M"}, {"SECOND", "%S"}};
            std::tm tm{};
            for (auto& [k, f] : kinds) if (n.substr(8) == k && sys::localTime(time(nullptr), tm)) { char b[64]; strftime(b, sizeof b, f, &tm); return std::string(b); }
        }
        return std::nullopt;
    };
}
void App::addSnippets(Document& d, int line) {
    for (auto& s : snippetsFor(*d.langAt(line))) {
        if (s.prefix.empty()) continue;
        SItem i;
        i.label = i.filter = i.sort = s.prefix;
        i.insert = s.body;
        i.detail = s.name;
        i.kind = 15;
        i.snippet = i.own = true;
        sug_.all.push_back(std::move(i));
    }
}
void App::putSnippet(Editor& e, int before, const std::string& body) {
    guarded(e, [&](Editor& x) { x.insertSnippet(before, body, snippetVars(x)); });
    afterCommand(true);
    offerChoices();
}
void App::moveStop(int dir) {
    if (auto* e = editor()) { e->nextStop(dir); closeSuggest(); revealCaret(*e); offerChoices(); touch(); }
}
void App::offerChoices() {  // ${1|a,b|} brings a list along
    auto* e = editor();
    auto* list = e && e->inSnippet() ? e->stopChoices() : nullptr;
    if (!list || e->cursors.size() != 1) return;
    std::vector<std::string> words = *list;
    Range at = e->main().range();
    e->setCursor(at.end);
    ++sug_.seq;
    sug_.all.clear(); sug_.shown.clear();
    for (size_t k = 0; k < words.size(); k++) {
        SItem i;
        i.label = i.insert = i.filter = words[k];
        i.sort = std::string(1, char('a' + std::min<size_t>(k, 25))) + words[k];
        i.range = at;
        i.kind = 12;
        sug_.all.push_back(std::move(i));
        sug_.shown.push_back((int)k);
    }
    sug_.start = at.start;
    sug_.sel = 0; sug_.scroll = 0;
    sug_.manual = sug_.open = true;
    sug_.moved = false;
    sug_.incomplete = false;
}
void App::insertSnippet() {
    auto* e = editor();
    if (!e) return;
    pal_.all.clear();
    for (auto& s : snippetsFor(*e->doc->langAt(e->main().head.line))) pal_.all.push_back({s.name, s.detail == s.name ? "" : s.detail, s.prefix, {}, [this, body = s.body] { if (auto* x = editor()) putSnippet(*x, 0, body); }, nullptr});
    if (pal_.all.empty()) return toast("There are no snippets for " + e->doc->lang->name + " yet. Configure Snippets makes a file for them");
    openPalette(PMode::Places);
    pal_.title = "Insert a snippet";
}
void App::configureSnippets() {
    auto go = [this](const Lang& l) {
        std::string path = config_.dir() + "/snippets/" + l.id + ".json", err;
        if (!fileExists(path)) {
            sys::makeFolders(config_.dir() + "/snippets");
            const char* text = "// Snippets for %. The prefix is what you type; $1, $2 are the places Tab goes to, ${1:text} has a text to start with, $0 comes last.\n{\n"
                               "  // \"Note\": { \"prefix\": \"note\", \"body\": [\"NOTE(${1:name}): $0\"], \"description\": \"A note with a name\" }\n}\n";
            std::string s = text;
            s.replace(s.find('%'), 1, l.name);
            if (!sys::saveFile(path, s, err)) return toast(err, true);
        }
        openFile(path);
    };
    pal_.all.clear();
    const Lang* now = editor() ? editor()->doc->lang : nullptr;
    for (auto& l : allLangs()) {
        PItem x{l.name, "", "", {}, [go, &l] { go(l); }, nullptr};
        if (&l == now) pal_.all.insert(pal_.all.begin(), std::move(x)); else pal_.all.push_back(std::move(x));
    }
    openPalette(PMode::Places);
    pal_.title = "Snippets for which language?";
}

// ---------------------------------------------------------------- symbols of the project

// The servers search as you type. Languages without one are searched for their defining forms.
void App::findSymbols(const std::string& q) {
    const int seq = ++everywhere_.seq;
    std::vector<std::shared_ptr<LspClient>> ask;
    bool starts = false;
    for (auto& [k, c] : servers_) if (c && c->alive) { starts |= !c->ready; if (c->has("workspaceSymbolProvider")) ask.push_back(c); }
    pal_.loading = false;
    if (q.empty()) return;
    if (starts) platform_.after(250, [this, seq, a = alive()] { if (!a.expired() && seq == everywhere_.seq && pal_.open && pal_.mode == PMode::Everywhere) refreshPalette(); });
    everywhere_.fresh = true;
    auto put = [this, seq](std::vector<PItem> v) {
        if (seq != everywhere_.seq || !pal_.open || pal_.mode != PMode::Everywhere) return;
        if (everywhere_.fresh) pal_.all.clear();
        everywhere_.fresh = false;
        for (auto& x : v) pal_.all.push_back(std::move(x));
        std::stable_sort(pal_.all.begin(), pal_.all.end(), [](auto& x, auto& y) { return x.label != y.label ? x.label < y.label : x.right < y.right; });
        everywhere_.shown = true;
        refreshPalette();
        everywhere_.shown = false;
        if (pal_.enter && !pal_.shown.empty()) { pal_.enter = false; listKey("enter"); }
    };
    pal_.loading = !ask.empty() || starts;
    for (auto& c : ask) c->request("workspace/symbol", Json::object({{"query", q}}), [this, put, a = alive()](const Json& r, const std::string&) {
        if (a.expired()) return;
        static const char* kinds[] = {"", "file", "module", "namespace", "package", "class", "method", "property", "field", "constructor", "enum", "interface", "function", "variable", "constant", "string", "number", "boolean", "array", "object", "key", "null", "enum member", "struct", "event", "operator", "type parameter"};
        std::vector<PItem> v;
        for (auto& s : r.a) {
            std::string path = uriToPath(s["location"]["uri"].str()), in = s["containerName"].str(), kind = kinds[std::clamp(s["kind"].integer(), 0, 26)];
            if (path.empty()) continue;
            v.push_back({s["name"].str(), kind + (in.empty() ? "" : " in " + in), relative(path), {}, [this, path, at = s["location"]["range"]] {
                pushPlace();
                if (auto* e = openFile(path)) { Pos p = fromLspPos(*e->doc, at["start"]); e->setCursor(p); revealCaret(*e, true); }
            }, nullptr});
        }
        pal_.loading = false;
        put(std::move(v));
    });
    // Lisp
    std::vector<std::string> files;
    std::map<std::string, std::string> open;
    for (auto& f : files_) if (std::string l = lower(f); endsWith(l, ".lisp") || endsWith(l, ".cl") || endsWith(l, ".lsp") || endsWith(l, ".asd")) { if (files.size() < 4000) files.push_back(f); }
    if (files.empty()) return;
    for (auto& d : docs()) if (d->dirty() && startsWith(d->path, root_ + "/")) open[d->path.substr(root_.size() + 1)] = d->text();
    std::thread([this, put, files, open, root = root_, want = lower(q), a = alive()] {
        struct Def { std::string name, form, path; Pos at; };
        std::vector<Def> found;
        for (auto& f : files) {
            std::string text, err;
            if (auto o = open.find(f); o != open.end()) text = o->second;
            else if (auto info = sys::fileInfo(root + "/" + f); !info || info->size > 4 << 20 || !sys::readFile(root + "/" + f, text, err)) continue;
            int n = 0;
            for (auto& line : ::split(text, '\n')) {
                size_t b = line.find_first_not_of(" \t");
                if (b != std::string::npos && startsWith(lower(line.substr(b, 4)), "(def")) {
                    size_t sp = line.find(' ', b), from = sp == std::string::npos ? sp : line.find_first_not_of(" (", sp), to = from == std::string::npos ? from : line.find_first_of(" ()\r", from);
                    int score;
                    if (from != std::string::npos) if (std::string name = line.substr(from, to == std::string::npos ? to : to - from); fuzzyMatch(want, name, score)) found.push_back({name, line.substr(b + 1, sp - b - 1), f, {n, (int)from}});
                }
                n++;
                if (found.size() > 2000) break;
            }
        }
        postMain([this, put, found, root, a] {
            if (a.expired()) return;
            std::vector<PItem> v;
            for (auto& d : found) v.push_back({d.name, d.form, d.path, {}, [this, path = root + "/" + d.path, at = d.at] { pushPlace(); if (auto* e = openFile(path)) { e->setCursor(at); revealCaret(*e, true); } }, nullptr});
            put(std::move(v));
        });
    }).detach();
}

void App::registerAssist() {
    add("editor.action.triggerParameterHints", "Show Parameters", [this] { askHint(true); });
    add("closeParameterHints", "", [this] { closeHint(); });
    add("showNextParameterHint", "", [this] { nextHint(1); });
    add("showPrevParameterHint", "", [this] { nextHint(-1); });
    add("editor.action.quickFix", "Quick Fix", [this] { quickFix(); });
    add("editor.action.organizeImports", "Sort Imports", [this] { organizeImports(); });
    add("jumpToNextSnippetPlaceholder", "", [this] { moveStop(1); });
    add("jumpToPrevSnippetPlaceholder", "", [this] { moveStop(-1); });
    add("leaveSnippet", "", [this] { if (auto* e = editor()) { e->leaveSnippet(); e->singleCursor(); } });
    add("editor.action.insertSnippet", "Insert Snippet", [this] { insertSnippet(); });
    add("workbench.action.openSnippets", "Configure Snippets", [this] { configureSnippets(); });
    add("workbench.action.showAllSymbols", "Go to Symbol in Project", [this] { openPalette(PMode::Everywhere, "#"); });
}
