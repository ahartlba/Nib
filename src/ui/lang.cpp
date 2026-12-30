// Language servers, linting, completion and git markers.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include "app.h"
#include "lisplint.h"
#include "system.h"
#include "texlint.h"
#include "text.h"
#include "tools.h"

// What the servers object to in a script, but cells may do: end with a value, wait without a function, import late.
static bool fineInNotebook(const Document& d, const Diagnostic& g) {
    auto& cells = d.cells();
    auto& c = cells[d.cellAt(g.range.start.line)];
    if (c.type != 'c' || Notebook::marker(d.line(g.range.start.line))) return true;
    // Commands of IPython are blanked out for the servers, which then complain about what stands there instead.
    if (std::string t = trim(d.line(g.range.start.line)); !t.empty() && strchr("%!?", t[0])) return true;
    if (g.code == "E402" || g.code == "I001" || g.code == "F704" || g.code == "PLE1142" || g.message.find("\"await\" allowed only") != std::string::npos) return true;
    if (g.code != "reportUnusedExpression" && g.code != "B018") return false;
    for (int l = g.range.end.line + 1; l <= c.last; l++) if (std::string t = trim(d.line(l)); !t.empty() && t[0] != '#') return false;
    return true;
}

std::vector<std::shared_ptr<LspClient>> App::clientsFor(Document& d) {
    std::vector<std::shared_ptr<LspClient>> out;
    if (d.path.empty()) return out;
    const std::string there = remote::host(d.path);  // the servers run where the file is
    if (std::string why; !there.empty() && !remote::answers(there, why)) return out;
    std::string root = !root_.empty() && startsWith(d.path, root_ + "/") ? root_ : dirName(d.path);
    PythonEnv env;
    bool py = d.lang->id == "python";
    if (py) {
        root = pythonRoot(d.path, root_);
        env = pythonEnv(root);
        infos_[&d].python = env.version;
        infos_[&d].pythonKey = root + env.signature();
        if (!env.version.empty() && env.interpreter.empty() && hinted_.insert("python" + env.version).second)
            toast("This project uses Python " + env.version + ", which is not installed" + (there.empty() ? "" : " on " + there) + ", so Pyright checks against its default version. " + toolHint(d.path, "python@" + env.version), true);
    }
    for (auto& set : config_.settings.forLang(d.lang->id).servers) {
        const auto cmd = toolFor(d.path, set);
        std::string key = root + (py ? "\n" + env.signature() : "");
        for (auto& w : cmd) key += "\n" + w;
        auto& c = servers_[key];
        if (c && c->alive) { out.push_back(c); continue; }
        if (crashes_[key] >= 3) continue;
        c = std::make_shared<LspClient>(cmd[0].substr(cmd[0].rfind('/') + 1), cmd, root);
        c->python = env;
        c->onDiagnostics = [this, name = c->name](const std::string& path, int, std::vector<Json> list) {
            auto doc = findDoc(path);
            if (!doc || !config_.settings.lintEnabled) return;
            auto found = parseDiagnostics(*doc, list, name);
            if (doc->notebook) std::erase_if(found, [&](auto& g) { return fineInNotebook(*doc, g); });
            doc->setDiagnostics(name, std::move(found));
            touch();
        };
        c->onEdit = [this](const Json& edit) { return applyWorkspaceEdit(edit, true); };
        c->onExit = [this, key, there, name = c->name] {
            std::string why;
            const bool gone = !there.empty() && !remote::answers(there, why);  // it ended with the connection, and starts with the next one
            if (!gone && ++crashes_[key] == 3) toast(name + " keeps stopping, so it stays off until Nib restarts", true);
            for (auto& doc : docs()) {
                auto& cl = infos_[doc.get()].clients;
                size_t n = cl.size();
                std::erase_if(cl, [](auto& x) { return !x->alive; });
                if (cl.size() != n && !gone) { detach(*doc); attach(doc); }
            }
        };
        std::string err;
        if (!c->start(err)) {
            crashes_[key] = 3;
            servers_.erase(key);
            if (hinted_.insert(there + "/" + cmd[0]).second) {
                std::string how = toolHint(d.path, nameOf(cmd[0]));
                toast(err + (there.empty() ? "" : " on " + there) + (how.empty() ? "" : ". " + how), true);
            }
            continue;
        }
        out.push_back(c);
    }
    return out;
}
// clangd reads a .h file as C unless a compile_commands.json knows better. Name the language for headers that are clearly C++.
static void headerIsCpp(LspClient& c, Document& d) {
    if (d.path.size() < 3 || d.path.substr(d.path.size() - 2) != ".h") return;
    bool cpp = false;
    for (int i = 0; i < std::min(d.lineCount(), 3000) && !cpp; i++)
        for (auto& t : d.tokens(i)) {
            std::string w = d.line(i).substr(t.start, t.len);
            if (t.kind == Tok::Keyword && (w == "class" || w == "namespace" || w == "template" || w == "constexpr" || w == "public" || w == "using" || w == "operator" || w == "virtual")) { cpp = true; break; }
        }
    if (!cpp) return;
    std::vector<Json> cmd = {"clang++", "-xc++-header"};
    std::string cwd = dirName(d.path);
    auto in = [](const std::string& p) { return remote::inner(p); };  // these are no URIs
    bool flags = false;
    for (std::string p = cwd; !sys::isRoot(p); p = dirName(p)) {
        if (fileExists(p + "/compile_commands.json") || fileExists(p + "/build/compile_commands.json")) return;
        if (!flags && fileExists(p + "/compile_flags.txt")) {
            flags = true;
            cwd = p;
            for (auto& f : split(readTextFile(p + "/compile_flags.txt"), '\n')) if (std::string t = trim(f); !t.empty() && !startsWith(t, "-x")) cmd.push_back(t);
        }
    }
    if (!flags) cmd.push_back("-std=c++20");
    cmd.push_back(in(d.path));
    c.notify("workspace/didChangeConfiguration", Json::object({{"settings", Json::object({{"compilationDatabaseChanges", Json::object({{in(d.path), Json::object({{"workingDirectory", in(cwd)}, {"compilationCommand", Json::array(cmd)}})}})}})}}));
}
void App::attach(const std::shared_ptr<Document>& d) {
    auto it = infos_.find(d.get());
    if (it == infos_.end()) return;
    const int turn = ++it->second.attached;
    if (std::string why; remote::is(d->path) && remote::answers(remote::host(d->path), why)) {
        // Which server it takes depends on the folders above. They are fetched first, so that the window goes on in the meantime.
        std::vector<std::string> want;
        for (std::string p = dirName(d->path); ; p = dirName(p)) {
            for (auto* x : {"", "/.venv", "/venv", "/.venv/lib", "/venv/lib", "/pyproject.toml", "/.python-version", "/.venv/pyvenv.cfg", "/venv/pyvenv.cfg", "/compile_flags.txt"}) if (!remote::known(p + x)) want.push_back(p + x);
            if (p == root_ || sys::isRoot(p)) break;
        }
        if (!want.empty()) {
            std::sort(want.begin(), want.end(), [](auto& a, auto& b) { return a.size() < b.size(); });
            return remote::warm(want, [this, d, turn, path = d->path, a = alive()] {
                if (a.expired()) return;
                auto it = infos_.find(d.get());
                if (it != infos_.end() && it->second.attached == turn && d->path == path) attachNow(d);
            });
        }
    }
    attachNow(d);
}
void App::attachNow(const std::shared_ptr<Document>& d) {
    auto it = infos_.find(d.get());
    it->second.clients = clientsFor(*d);
    for (auto& c : it->second.clients) { if (d->lang->id == "cpp") headerIsCpp(*c, *d); c->openDoc(d->path, d->lang->id, d->notebook ? notebookCode(*d) : d->text()); }
    it->second.sentRev = d->revision;
    scheduleLint(*d);
}
void App::detach(Document& d) {
    auto it = infos_.find(&d);
    if (it == infos_.end()) return;
    for (auto& c : it->second.clients) c->closeDoc(d.path);
    it->second.clients.clear();
    it->second.syncGen++;
    it->second.attached++;
    d.diagnostics.clear();
}
void App::flush(Document& d) {
    auto& in = infos_[&d];
    if (d.notebook && in.sentRev != d.revision && !in.clients.empty()) {
        std::string code = notebookCode(d);
        for (auto& c : in.clients) c->replaceDoc(d.path, code);
        in.sentRev = d.revision;
    }
    for (auto& c : infos_[&d].clients) c->flush(d.path);
}

void App::docChanged(Document* d, const Change& c) {
    eachHost([&](auto& h) { h.changed(*d, c); });
    auto& in = infos_[d];
    if (!d->notebook) for (auto& s : in.clients) s->changeDoc(d->path, c);
    int gen = ++in.syncGen;
    auto live = [this, d, a = alive()] { return !a.expired() && infos_.count(d); };
    platform_.after(std::min(config_.settings.lintDelay, 200), [=, this] { if (live() && infos_[d].syncGen == gen) flush(*d); });
    scheduleLint(*d);
    if (config_.settings.autoSave == "afterDelay" && !d->path.empty()) {
        int sg = ++in.saveGen;
        platform_.after(config_.settings.autoSaveDelay, [=, this] {
            if (!live() || infos_[d].saveGen != sg || !d->dirty() || infos_[d].conflict) return;
            for (auto& p : panes_) for (auto& t : p.tabs) if (t->doc.get() == d) { save(*t); return; }
        });
    }
}
void App::scheduleLint(Document& d) {
    const std::string id = d.lang->id;
    if ((id != "commonlisp" && id != "latex" && id != "bibtex") || !config_.settings.lintEnabled) return;
    int gen = ++infos_[&d].lintGen;
    Document* raw = &d;
    platform_.after(config_.settings.lintDelay, [this, raw, gen, a = alive()] {
        if (a.expired() || !infos_.count(raw) || infos_[raw].lintGen != gen) return;
        if (raw->lang->id == "bibtex") { raw->setDiagnostics("bibtex", lintBib(*raw)); return touch(); }
        bool tex = raw->lang->id == "latex";
        auto done = [this, raw, gen, a, tex](std::vector<Diagnostic> g, std::string err) {
            if (a.expired() || !infos_.count(raw) || infos_[raw].lintGen != gen) return;
            if (!err.empty() && hinted_.insert("lint:" + err).second) toast(err, true);
            raw->setDiagnostics(tex ? "chktex" : "sbcl", std::move(g));
            touch();
        };
        if (tex) lintTex(config_.settings.chktex, raw->text(), done, raw->path);
        else lintLisp(config_.settings.sbcl, platform_.resource("lint/lint.lisp"), raw->text(), done, raw->path);
    });
}

void App::nextProblem(int dir) {
    auto* e = editor();
    if (!e) return;
    std::vector<std::pair<std::shared_ptr<Document>, const Diagnostic*>> all;
    int cur = -1;
    for (auto& d : docs()) for (auto* g : d->allDiagnostics()) {
        if (d == e->doc && (dir > 0 ? g->range.start <= e->main().head : g->range.start < e->main().head)) cur = (int)all.size();
        all.push_back({d, g});
    }
    if (all.empty()) return toast("No problems found");
    int n = (int)all.size(), i = dir > 0 ? (cur + 1) % n : (cur + n) % n;
    if (dir < 0 && cur < 0) i = n - 1;
    auto [d, g] = all[i];
    Pos p = g->range.start;
    pushPlace();
    auto* t = show(d);
    t->setCursor(p);
    revealCaret(*t, true);
    focus_ = Focus::Editor;
    requestHover(p, false);
}

// ---------------------------------------------------------------- requests

bool App::starting(Document& d) {
    for (auto& c : infos_[&d].clients) if (c->alive && !c->ready) return true;
    return false;
}
// A server needs a moment after a file is opened. Requests made before that run as soon as it is up,
// unless the caret has moved on by then.
bool App::waitForServer(const std::string& cap, std::function<void()> again, int left) {
    auto* e = editor();
    if (!e || provider(*e->doc, cap) || !starting(*e->doc) || !left) return false;
    platform_.after(80, [=, this, d = e->doc, at = e->main().head, a = alive()] {
        auto* now = a.expired() ? nullptr : editor();
        if (now && now->doc == d && now->main().head == at && !waitForServer(cap, again, left - 1)) again();
    });
    return true;
}
std::shared_ptr<LspClient> App::provider(Document& d, const std::string& cap) {
    for (auto& c : infos_[&d].clients) if (c->alive && c->has(cap)) return c;
    return nullptr;
}
Json App::docPosition(Document& d, Pos p) const {
    return Json::object({{"textDocument", Json::object({{"uri", pathToUri(d.path)}})}, {"position", lspPos(d, p)}});
}
static std::string plain(const Json& j) {  // hover contents come in several shapes
    if (j.isString()) return j.s;
    if (j.isObject()) return j["value"].str();
    std::string r;
    for (auto& x : j.a) r += (r.empty() ? "" : "\n") + plain(x);
    return r;
}
TexSetup App::texSetupFor(Document& d) {
    // The document itself, the file it names, or the project's file that includes it.
    std::string dir = dirName(d.path), text = d.text(), hint = texRootHint(text);
    auto read = [&](const std::string& p) { auto o = findDoc(p); return o ? o->text() : readTextFile(p); };
    if (!texPreamble(text).empty()) return texSetup(text, dir);
    if (!hint.empty()) {
        std::string p = absolutePath(sys::isAbsolute(hint) ? hint : dir + "/" + hint);
        if (!fileExists(p)) p += ".tex";
        if (std::string t = read(p); !texPreamble(t).empty()) return texSetup(t, dirName(p));
    }
    std::string name = d.path.substr(d.path.rfind('/') + 1), best;
    int looked = 0;
    // Over a slow way they are read in the background, and are there for the next time
    std::vector<std::string> later;
    for (auto& f : files_) {
        if (!endsWith(lower(f), ".tex") || ++looked > 400) continue;
        std::string p = root_ + "/" + f;
        if (!remote::known(p)) { later.push_back(p); continue; }
        std::string t = read(p);
        if (t.size() > 4 << 20 || texPreamble(t).empty()) continue;
        if (texIncludes(t, name)) return texSetup(t, dirName(p));
        // Otherwise the main file of a folder above, since includes can be nested.
        if (startsWith(dir + "/", dirName(p) + "/") && dirName(p).size() >= dirName(best).size()) best = p;
    }
    if (!later.empty()) remote::warm(later, [] {});
    return best.empty() ? texSetup("", dir) : texSetup(read(best), dirName(best));
}
bool App::requestPreview(Pos p) {
    auto* e = editor();
    bool markdown = config_.settings.markdownMath && e->doc->langAt(p.line)->family == Lang::Markdown;
    if (!(markdown || (config_.settings.texPreview && e->doc->lang->family == Lang::Tex)) || e->doc->lineCount() > 50000) return false;
    TexShot shot;
    if (markdown) { if (auto f = formulaAt(*e->doc, p); !f.source.empty()) shot = {TexShot::Math, f.range, (e->doc->notebook ? formulaCommands(e->doc->text()) : "") + f.source}; }
    else shot = texShotAt(*e->doc, p);
    if (shot.kind == TexShot::None || (shot.kind != TexShot::Image && !(sys::kPdf && sys::canConfine()))) return false;
    hover_.shot = shot;
    TexSetup setup = markdown ? TexSetup{} : texSetupFor(*e->doc);
    char colour[8];
    Color c = theme().text;
    snprintf(colour, sizeof colour, "%02X%02X%02X", (int)(c.r * 255 + 0.5f), (int)(c.g * 255 + 0.5f), (int)(c.b * 255 + 0.5f));
    float zoom = config_.settings.fontSize / 10 * (shot.kind == TexShot::Math ? 1.25f : 1.1f);
    std::string key = std::to_string(zoom) + setup.engine + "\n" + setup.folder + "\n";
    if (shot.kind == TexShot::Image) {
        std::string file;
        std::optional<sys::FileInfo> info;
        for (auto& f : texImageCandidates(setup, dirName(e->doc->path), shot.source)) if (info = sys::fileInfo(f); info && info->regular) { file = f; break; }
        key += file + (file.empty() ? "" : std::to_string(info->modified)) + shot.source;
        if (!previews_.count(key)) {
            Preview v;
            v.busy = false; v.paper = true;
            if (file.empty()) v.error = "Cannot find the image " + shot.source;
            else if (remote::is(file)) v.error = "Pictures on other computers cannot be shown here yet";
            else if (info->size > 100 << 20 || !(v.image = platform_.loadImage(file, 1, false, v.w, v.h))) v.error = "Cannot show " + file.substr(file.rfind('/') + 1);
            previews_[key] = v;
        }
    } else {
        key += texSource(setup, shot, colour);
        if (!previews_.count(key)) {
            previews_[key] = {};
            compilePreview(key, shot, setup, colour, false);
        }
    }
    previews_[key].used = ++previewClock_;
    // Keep the last few dozen.
    while (previews_.size() > 40) {
        auto old = previews_.end();
        for (auto i = previews_.begin(); i != previews_.end(); ++i) if (!i->second.busy && (old == previews_.end() || i->second.used < old->second.used)) old = i;
        if (old == previews_.end()) break;
        if (old->second.image) platform_.dropImage(old->second.image);
        previews_.erase(old);
    }
    hover_.preview = key;
    hover_.open = true;
    touch();
    return true;
}
void App::compilePreview(const std::string& key, const TexShot& shot, TexSetup setup, const std::string& colour, bool plain) {
    if (compiling_) {
        // The one that was waiting is no longer wanted.
        nextCompile_ = [this, key, shot, setup, colour, plain] { if (previews_.count(key)) compilePreview(key, shot, setup, colour, plain); };
        for (auto i = previews_.begin(); i != previews_.end();) if (i->second.busy && i->first != key && i->first != compilingKey_) i = previews_.erase(i); else ++i;
        return;
    }
    compiling_ = true;
    compilingKey_ = key;
    TexSetup use = setup;
    if (plain) { use.preamble.clear(); use.engine = "pdflatex"; }
    float zoom = config_.settings.fontSize / 10 * (shot.kind == TexShot::Math ? 1.25f : 1.1f);
    compileTex(texSource(use, shot, colour), use, [=, this, a = alive()](std::string pdf, std::string error) {
        if (a.expired()) return;
        compiling_ = false;
        auto it = previews_.find(key);
        if (it != previews_.end()) {
            auto& v = it->second;
            // A preamble that does not work here should not cost the preview.
            if (pdf.empty() && !plain && !setup.preamble.empty() && error != "LaTeX took too long") {
                v.error = error;
                return compilePreview(key, shot, setup, colour, true);
            }
            v.busy = false;
            v.paper = shot.kind != TexShot::Math;
            if (!pdf.empty()) v.image = platform_.loadImage(pdf, zoom, true, v.w, v.h);
            if (!plain || !v.image || error.size()) { if (v.error.empty()) v.error = error; }
            else v.error.clear();
            if (!v.image && v.error.empty()) v.error = "Nothing to show";
            touch();
        }
        if (nextCompile_) { auto f = std::move(nextCompile_); nextCompile_ = nullptr; f(); }
    });
}
void App::requestHover(Pos p, bool server) {
    auto* e = editor();
    if (!e) return;
    resetHover();
    int seq = hover_.seq;
    for (auto* g : e->doc->allDiagnostics()) if (g->range.start <= p && p <= g->range.end) hover_.diags.push_back(*g);
    hover_.at = p;
    hover_.open = !hover_.diags.empty();
    eachHost([&](auto& h) { h.hover(*e->doc, p, seq, false); });
    touch();
    if (requestPreview(p)) return;
    if (server && waitForServer("hoverProvider", [this, seq, p] { if (seq == hover_.seq) requestHover(p, true); })) return;
    auto c = server ? provider(*e->doc, "hoverProvider") : nullptr;
    if (!c) return;
    flush(*e->doc);
    c->request("textDocument/hover", docPosition(*e->doc, p), [this, seq, a = alive()](const Json& r, const std::string&) {
        if (a.expired() || seq != hover_.seq) return;
        std::string t = trim(plain(r["contents"]));
        for (auto* f : {"```python\n", "```cpp\n", "```\n", "```"}) for (size_t i; (i = t.find(f)) != std::string::npos;) t.erase(i, strlen(f));
        if (t.empty()) return;
        hover_.text = t;
        hover_.open = true;
        touch();
    });
}
std::vector<App::TexHit> App::texHits(TexArg kind) {
    std::vector<TexHit> out;
    std::set<std::string> done;
    auto add = [&](const std::string& path, const std::string& text) {
        bool bib = endsWith(lower(path), ".bib");
        if (kind == TexArg::Cite || !bib) for (auto& n : texNames(text, bib)) if (n.cite == (kind == TexArg::Cite)) out.push_back({path, n});
    };
    auto wanted = [](const std::string& p) { std::string l = lower(p); return endsWith(l, ".tex") || endsWith(l, ".bib") || endsWith(l, ".ltx"); };
    for (auto& d : docs()) if (wanted(d->path) && done.insert(d->path).second) add(d->path, d->text());
    std::vector<std::string> files;
    std::string dir = editor() ? dirName(editor()->doc->path) : "";
    for (auto& f : files_) if (wanted(f)) files.push_back(root_ + "/" + f);
    if (root_.empty() || !startsWith(dir + "/", root_ + "/")) for (auto& f : listDir(dir)) if (!f.dir && wanted(f.name)) files.push_back(dir + "/" + f.name);
    for (auto& f : files) {
        if (done.size() > 400 || !done.insert(f).second) continue;
        if (auto info = sys::fileInfo(f); !info || info->size > 8 << 20) continue;
        add(f, readTextFile(f));
    }
    return out;
}
void App::definition(Pos p) {
    auto* e = editor();
    if (e && e->doc->view) return openFromView(p.line);
    if (!e) return;
    if (e->doc->lang->family == Lang::Tex) {
        auto& s = e->doc->line(p.line);
        if (TexArg kind = texArgument(s, p.col); kind != TexArg::None) {
            size_t b = p.col, z = p.col;
            while (b && !strchr("{,", s[b - 1])) b--;
            while (z < s.size() && !strchr("},", s[z])) z++;
            std::string name = trim(s.substr(b, z - b));
            for (auto& x : texHits(kind)) if (x.name.name == name) { pushPlace(); openFile(x.path, x.name.at); return; }
            return toast(name.empty() ? "No symbol here" : "No definition found for " + name);
        }
    }
    if (waitForServer("definitionProvider", [this, p] { definition(p); })) return;
    auto c = provider(*e->doc, "definitionProvider");
    if (!c) {
        // Without a server, look for a defining form of the same name.
        std::string w = e->doc->slice(e->wordAt(p));
        if (e->doc->lang->family == Lang::Lisp && !w.empty())
            for (auto& d : docs()) {
                if (d->lang != e->doc->lang) continue;
                for (int l = 0; l < d->lineCount(); l++) {
                    std::string s = lower(d->line(l));
                    size_t k = s.find("(def"), sp = k == std::string::npos ? k : s.find(' ', k);
                    if (sp == std::string::npos || s.compare(sp + 1, w.size(), lower(w)) || (sp + 1 + w.size() < s.size() && !strchr(" ()", s[sp + 1 + w.size()]))) continue;
                    pushPlace();
                    show(d);
                    editor()->select({{l, (int)sp + 1}, {l, int(sp + 1 + w.size())}});
                    revealCaret(*editor(), true);
                    return;
                }
            }
        return toast(w.empty() ? "No symbol here" : "No definition found for " + w);
    }
    flush(*e->doc);
    c->request("textDocument/definition", docPosition(*e->doc, p), [this, a = alive()](const Json& r, const std::string& err) {
        if (a.expired()) return;
        const Json& loc = r.isArray() ? (r.a.empty() ? r : r.a[0]) : r;
        std::string path = uriToPath(loc[loc.find("targetUri") ? "targetUri" : "uri"].str());
        if (!err.empty() || path.empty()) return toast("No definition found");
        const Json& rg = loc.find("targetSelectionRange") ? loc["targetSelectionRange"] : loc["range"];
        if (auto* e = openFile(path)) { e->select(fromLspRange(*e->doc, rg)); e->main().anchor = e->main().lo(); e->main().head = e->main().anchor; revealCaret(*e, true); }
    });
}
void App::references() {
    auto* e = editor();
    if (!e) return;
    if (waitForServer("referencesProvider", [this] { references(); })) return;
    auto c = provider(*e->doc, "referencesProvider");
    if (!c) return toast("No language server can find references here");
    flush(*e->doc);
    Json p = docPosition(*e->doc, e->main().head);
    p.set("context", Json::object({{"includeDeclaration", true}}));
    std::string word = e->doc->slice(e->wordAt(e->main().head));
    c->request("textDocument/references", p, [this, word, a = alive()](const Json& r, const std::string&) {
        if (a.expired()) return;
        if (r.a.empty()) return toast("No references found");
        pal_.all.clear();
        std::map<std::string, std::vector<std::string>> cache;
        for (auto& l : r.a) {
            std::string path = uriToPath(l["uri"].str());
            int line = l["range"]["start"]["line"].integer(), ch = l["range"]["start"]["character"].integer();
            auto d = findDoc(path);
            if (!d && !cache.count(path)) cache[path] = ::split(readTextFile(path), '\n');
            std::string text = d ? (line < d->lineCount() ? d->line(line) : "") : (line < (int)cache[path].size() ? cache[path][line] : "");
            Pos at{line, (int)byteFromUtf16(text, ch)};
            pal_.all.push_back({trim(text), relative(path) + ":" + std::to_string(line + 1), "", {}, [this, path, at] { openFile(path, Range{at, at}); }, nullptr});
        }
        openPalette(PMode::Places);
        pal_.title = std::to_string(r.a.size()) + (r.a.size() == 1 ? " reference to " : " references to ") + word;
    });
}
void App::rename() {
    auto* e = editor();
    if (!e) return;
    std::weak_ptr<Document> w = e->doc;
    Pos at = e->main().head;
    std::string word = e->doc->slice(e->wordAt(at));
    if (trim(word).empty()) return;
    if (waitForServer("renameProvider", [this] { rename(); })) return;
    if (!provider(*e->doc, "renameProvider")) return toast("No language server can rename here");
    prompt("Rename " + word, word, [this, w, at, word](const std::string& v) {
        auto d = w.lock();
        std::string name = trim(v);
        if (!d || name.empty() || name == word || !infos_.count(d.get())) return;
        auto c = provider(*d, "renameProvider");
        if (!c) return;
        flush(*d);
        Json p = docPosition(*d, at);
        p.set("newName", name);
        int rev = d->revision;
        c->request("textDocument/rename", p, [this, d, rev, a = alive()](const Json& r, const std::string& err) {
            if (a.expired()) return;
            if (!err.empty()) return toast("Cannot rename: " + err, true);
            if (d->revision != rev) return toast("The file changed while renaming. Try again.", true);
            applyWorkspaceEdit(r);
        });
    });
}
bool App::applyWorkspaceEdit(const Json& we, bool quiet) {
    std::vector<std::pair<std::string, const Json*>> files;
    for (auto& [u, e] : we["changes"].o) files.push_back({uriToPath(u), &e});
    for (auto& dc : we["documentChanges"].a) if (!dc.find("edits")) { toast("This change would create, rename or delete files, which Nib leaves to you", true); return false; }
    for (auto& dc : we["documentChanges"].a) if (dc.find("edits")) files.push_back({uriToPath(dc["textDocument"]["uri"].str()), &dc["edits"]});
    int n = 0;
    if (editor()) quiet &= files.size() == 1 && files[0].first == editor()->doc->path;
    for (auto& [path, list] : files) {
        Editor* e = nullptr;
        if (auto d = findDoc(path)) { for (auto& p : panes_) for (auto& t : p.tabs) if (t->doc == d) e = t.get(); }
        else e = openFile(path, {}, false);
        if (!e) continue;
        std::vector<Edit> edits;
        for (auto& x : list->a) { edits.push_back({fromLspRange(*e->doc, x["range"]), x["newText"].str()}); n++; }
        e->applyEdits(std::move(edits));
    }
    if (!quiet) toast(std::to_string(n) + (n == 1 ? " change in " : " changes in ") + std::to_string(files.size()) + (files.size() == 1 ? " file" : " files") + ", not saved yet");
    updateTitle();
    touch();
    return !files.empty();
}
void App::format(Editor& ed, std::function<void()> then) {
    auto d = ed.doc;
    auto finish = [then] { if (then) then(); };
    if (d->lang->family == Lang::Lisp) { ed.reindentLisp(); afterCommand(true); return finish(); }
    if (d->notebook) {
        // Ruff reads whole notebooks and leaves the magic commands alone. The result comes back cell by cell.
        if (d->lang->id != "python") { if (!then) toast("No formatter is available for " + d->lang->name + " notebooks"); return finish(); }
        int rev = d->revision;
        std::string dir = d->path.empty() ? root_ : dirName(d->path);
        runAsync({"ruff", "format", "--stdin-filename", d->path.empty() ? "notebook.ipynb" : d->path, "-"}, dir, d->notebook->dump(*d), [this, d, dir, rev, finish, then, a = alive()](int st, std::string out) {
            if (a.expired()) return;
            Notebook n;
            std::string text, err;
            if (st == -1) { if (!then) toast(out + ". " + toolHint(dir, "ruff"), true); }
            else if (st || !n.load(out, text, err)) { if (!then) toast("Cannot format: Ruff cannot read a cell, or the notebook", true); }
            else if (d->revision == rev && infos_.count(d.get())) {
                Document made;
                made.notebook = std::make_shared<Notebook>(n);
                made.setText(text);
                auto was = d->cells();
                auto &now = made.cells();
                std::vector<Edit> edits;
                for (size_t i = 0; i < was.size() && was.size() == now.size(); i++)
                    if (std::string s = cellSource(made, now[i]); was[i].type == 'c' && s != cellSource(*d, was[i])) edits.push_back({{{was[i].first, 0}, d->clamp({was[i].last, 1 << 30})}, s});
                for (auto& pn : panes_) for (auto& t : pn.tabs) if (t->doc == d) { if (!edits.empty()) t->applyEdits(std::move(edits)); goto done; }
            }
        done:
            finish();
            touch();
        });
        return;
    }
    if (!then && editor() == &ed && waitForServer("documentFormattingProvider", [this] { if (editor()) format(*editor(), nullptr); })) return;
    auto c = provider(*d, "documentFormattingProvider");
    if (!c) { if (!then) toast("No formatter is available for " + d->lang->name); return finish(); }
    flush(*d);
    int rev = d->revision;
    Json p = Json::object({{"textDocument", Json::object({{"uri", pathToUri(d->path)}})}, {"options", Json::object({{"tabSize", ed.opt.tabSize}, {"insertSpaces", ed.opt.insertSpaces}})}});
    c->request("textDocument/formatting", p, [this, d, rev, finish, a = alive()](const Json& r, const std::string& err) {
        if (a.expired()) return;
        if (!err.empty()) toast("Cannot format: " + err, true);
        else if (d->revision == rev && infos_.count(d.get()))
            for (auto& pn : panes_) for (auto& t : pn.tabs) if (t->doc == d) {
                std::vector<Edit> edits;
                for (auto& x : r.a) edits.push_back({fromLspRange(*d, x["range"]), x["newText"].str()});
                t->applyEdits(std::move(edits));
                goto done;
            }
    done:
        finish();
        touch();
    });
}
void App::symbols() {
    auto* e = editor();
    if (!e) return;
    auto d = e->doc;
    auto item = [this](const std::string& name, const std::string& detail, Pos p) { return PItem{name, detail, "", {}, [this, p] { jumpTo(p); }, nullptr}; };
    auto c = provider(*d, "documentSymbolProvider");
    if (!c && starting(*d)) {
        pal_.loading = true;
        platform_.after(80, [this, d, a = alive()] { if (!a.expired() && pal_.open && pal_.mode == PMode::Symbols && editor() && editor()->doc == d) symbols(); });
        return;
    }
    if (!c) {
        pal_.loading = false;
        // Definitions as the highlighter sees them.
        for (int l = 0; l < d->lineCount(); l++) {
            auto& s = d->line(l);
            std::string t = trim(s);
            bool def = startsWith(lower(t), "(def") || startsWith(t, "def ") || startsWith(t, "class ") || startsWith(t, "function ") || startsWith(t, "#") ;
            if (!def || (t[0] == '#' && d->lang->family != Lang::Markdown)) continue;
            if (d->lang->family == Lang::Markdown) { pal_.all.push_back(item(trim(t.substr(t.find_first_not_of('#') == std::string::npos ? 0 : t.find_first_not_of('#'))), "", {l, 0})); continue; }
            auto w = ::split(t, ' ');
            std::string name = w.size() > 1 ? w[1].substr(0, w[1].find_first_of("(:")) : t;
            if (d->lang->family == Lang::Lisp && w.size() > 1) name = w[1];
            pal_.all.push_back(item(name, startsWith(w[0], "(") ? w[0].substr(1) : w[0], {l, (int)s.find(t)}));
        }
        if (pal_.all.empty()) pal_.all.push_back({"No symbols in this file", "", "", {}, nullptr, nullptr});
        return refreshPalette();
    }
    flush(*d);
    pal_.loading = true;
    c->request("textDocument/documentSymbol", Json::object({{"textDocument", Json::object({{"uri", pathToUri(d->path)}})}}), [this, d, item, a = alive()](const Json& r, const std::string&) {
        if (a.expired() || !pal_.open || pal_.mode != PMode::Symbols || !editor() || editor()->doc != d) return;
        static const char* kinds[] = {"", "file", "module", "namespace", "package", "class", "method", "property", "field", "constructor", "enum", "interface", "function", "variable", "constant", "string", "number", "boolean", "array", "object", "key", "null", "enum member", "struct", "event", "operator", "type parameter"};
        pal_.all.clear();
        pal_.loading = false;
        std::function<void(const std::vector<Json>&, const std::string&, int)> walk = [&](const std::vector<Json>& v, const std::string& in, int depth) {
            for (auto& s : v) {
                int k = std::clamp(s["kind"].integer(), 0, 26);
                const Json& rg = s.find("selectionRange") ? s["selectionRange"] : s["location"]["range"];
                std::string name = s["name"].str();
                pal_.all.push_back(item(name, std::string(kinds[k]) + (in.empty() ? "" : " in " + in), fromLspPos(*d, rg["start"])));
                if (depth < 8) walk(s["children"].a, name, depth + 1);
            }
        };
        walk(r.a, "", 0);
        if (pal_.all.empty()) pal_.all.push_back({"No symbols in this file", "", "", {}, nullptr, nullptr});
        refreshPalette();
        if (pal_.enter) { pal_.enter = false; listKey("enter"); }
    });
}

// ---------------------------------------------------------------- completion

bool suggestByte(const Document& d, unsigned char c) {
    auto f = d.lang->family;
    return isWordByte(c) || (f == Lang::Lisp && c && strchr("-*+/<>=!?%&", c)) || ((f == Lang::Tex || f == Lang::Bib) && c && strchr(":-./+", c));
}

void App::suggest(bool manual, const std::string& trigger) {
    auto* e = editor();
    if (!e || e->main().hasSelection()) return;
    auto d = e->doc;
    Pos h = e->main().head;
    if (d->notebook && d->langAt(h.line) != d->lang) return;
    auto& s = d->line(h.line);
    if (d->notebook && !s.empty() && strchr("%!", s[0])) return;  // a command, where Python names would be in the way
    int b = h.col;
    while (b && suggestByte(*d, s[b - 1])) b--;
    if (TexArg arg = d->lang->family == Lang::Tex ? texArgument(s, h.col) : TexArg::None; arg != TexArg::None) {
        ++sug_.seq;
        sug_.all.clear(); sug_.shown.clear();
        sug_.start = {h.line, b};
        sug_.sel = 0; sug_.scroll = 0;
        sug_.manual = manual; sug_.incomplete = false;
        hover_.open = false;
        std::set<std::string> seen;
        for (auto& x : texHits(arg)) {
            if (!seen.insert(x.name.name).second) continue;
            SItem i;
            i.label = i.insert = i.filter = i.sort = x.name.name;
            i.detail = x.name.detail.empty() ? x.path.substr(x.path.rfind('/') + 1) : x.name.detail;
            i.kind = 18;
            sug_.all.push_back(i);
        }
        sug_.open = true;
        filterSuggestions();
        if (sug_.open && sug_.shown.empty()) { if (manual) toast(arg == TexArg::Cite ? "No citation keys found" : "No labels found"); closeSuggest(); }
        return;
    }
    // In LaTeX prose a list of words would only be in the way: commands and their arguments get one.
    if (!manual && trigger.empty() && d->lang->family == Lang::Tex && !(b && strchr("\\{,[=", s[b - 1]))) return;
    std::shared_ptr<LspClient> c;
    if (!trigger.empty()) {
        // Only ask when a server listed this character.
        std::string t = trigger.substr(trigger.size() - 1);
        for (auto& x : infos_[d.get()].clients)
            if (x->alive && x->has("completionProvider"))
                for (auto& k : x->caps["completionProvider"]["triggerCharacters"].a) if (k.s == t) c = x;
        if (!c && !(starting(*d) && (t == "." || t == ":" || t == ">") && d->lang->family != Lang::Lisp)) return;
        if (t == ">" && (h.col < 2 || s[h.col - 2] != '-')) return;
        if (t == ":" && (h.col < 2 || s[h.col - 2] != ':')) return;
    } else c = provider(*d, "completionProvider");
    if (!manual)
        for (auto& t : d->tokens(h.line))
            if (t.start < h.col && h.col <= t.start + t.len && (t.kind == Tok::Comment || (t.kind == Tok::String && d->lang->family != Lang::Tex) || t.kind == Tok::Number)) return;
    ++sug_.seq;
    sug_.all.clear(); sug_.shown.clear();
    sug_.start = {h.line, b};
    sug_.sel = 0; sug_.scroll = 0;
    sug_.manual = manual;
    sug_.open = true;
    hover_.open = false;
    if (config_.settings.wordCompletion && trigger.empty()) {
        // Words from open files of the same language, nearest lines first.
        std::set<std::string> seen;
        std::string own = s.substr(b, h.col - b);
        auto scan = [&](const Document& x, int l) {
            auto& t = x.line(l);
            if (t.size() > 2000) return;
            for (size_t i = 0; i < t.size();) {
                size_t st = i;
                while (i < t.size() && suggestByte(x, t[i])) i++;
                if (i - st > 2 && !isdigit((unsigned char)t[st]) && !(l == h.line && &x == d.get() && (int)st == b) && isWordByte(t[st])) { size_t z = i; while (z > st + 1 && d->lang->family == Lang::Tex && strchr(":-./+", t[z - 1])) z--; seen.insert(t.substr(st, z - st)); }
                if (i == st) i++;
            }
        };
        for (int k = 0; k < 3000 && seen.size() < 3000; k++) { if (h.line - k >= 0) scan(*d, h.line - k); if (k && h.line + k < d->lineCount()) scan(*d, h.line + k); }
        for (auto& x : docs()) if (x != d && x->lang == d->lang) for (int l = 0; l < std::min(x->lineCount(), 2000) && seen.size() < 6000; l++) scan(*x, l);
        if (d->lang->family != Lang::Tex) for (auto* set : {&d->lang->keywords, &d->lang->types, &d->lang->constants}) for (auto& k : *set) seen.insert(k);
        for (auto& w : seen) { SItem i; i.label = i.insert = i.filter = i.sort = w; i.word = true; if (d->lang->keywords.count(w)) i.kind = 14; sug_.all.push_back(i); }
    }
    if (trigger.empty()) addSnippets(*d, h.line);
    filterSuggestions();
    if (!c && !starting(*d)) { if (sug_.shown.empty()) { if (manual) toast("No suggestions"); closeSuggest(); } return; }
    sug_.open = true;  // stay ready for the server's answer
    sug_.trigger = trigger;
    askSuggestions(0);
}
void App::askSuggestions(int attempt, int waited) {
    auto* e = editor();
    if (!e || !sug_.open || e->main().head.line != sug_.start.line) return;
    auto d = e->doc;
    int seq = sug_.seq, ask = ++sug_.ask, line = sug_.start.line;
    auto again = [this, seq, ask, attempt, a = alive()] {
        platform_.after(attempt < 10 ? 80 : 250, [=, this] { if (!a.expired() && sug_.open && sug_.seq == seq && sug_.ask == ask) askSuggestions(attempt + 1); });
    };
    auto c = provider(*d, "completionProvider");
    if (!c) {
        // Waiting for the server to start does not use up the attempts it gets for a good answer.
        if (starting(*d) && waited < 240)
            platform_.after(waited < 10 ? 80 : 250, [=, this, a = alive()] { if (!a.expired() && sug_.open && sug_.seq == seq && sug_.ask == ask) askSuggestions(0, waited + 1); });
        return;
    }
    flush(*d);
    Json p = docPosition(*d, e->main().head);
    std::string t = attempt || waited || e->main().head != sug_.start ? "" : sug_.trigger;
    p.set("context", t.empty() ? Json::object({{"triggerKind", 1}}) : Json::object({{"triggerKind", 2}, {"triggerCharacter", t.substr(t.size() - 1)}}));
    c->request("textDocument/completion", p, [this, d, seq, ask, line, attempt, again, asked = e->main().head, a = alive()](const Json& r, const std::string&) {
        if (a.expired() || seq != sug_.seq || ask != sug_.ask || !sug_.open || !editor() || editor()->doc != d) return;
        auto& items = r.isArray() ? r.a : r["items"].a;
        std::vector<SItem> v;
        for (auto& j : items) {
            SItem i;
            i.label = trim(j["label"].str());
            i.insert = j["insertText"].str(i.label);
            const Json& te = j["textEdit"];
            if (te.isObject()) {
                i.insert = te["newText"].str(i.insert);
                Range rg = fromLspRange(*d, te.find("range") ? te["range"] : te["insert"]);
                if (rg.start.line == line && rg.end.line == line) i.range = rg;
            }
            i.filter = j["filterText"].str(i.label);
            i.sort = j["sortText"].str(i.label);
            i.detail = j["labelDetails"]["detail"].str(j["detail"].str());
            i.kind = j["kind"].integer();
            i.snippet = j["insertTextFormat"].integer() == 2 && i.insert.find('$') != std::string::npos;
            i.extra = j["additionalTextEdits"].a;
            v.push_back(std::move(i));
        }
        // Until clangd has read the headers it guesses with plain words from the file.
        sug_.incomplete = r["isIncomplete"].boolean();
        // More was typed since the question, and the answer to the shorter text was nothing.
        if (v.empty() && editor()->main().head != asked) return askSuggestions(attempt);
        // Names it already knows can be among them, but after a dot or an arrow only members make sense.
        auto& text = d->line(line);
        int at = sug_.start.col;
        bool member = at && at <= (int)text.size() && (text[at - 1] == '.' || (at > 1 && text[at - 1] == '>' && text[at - 2] == '-'));
        auto isMember = [](const SItem& i) { return i.kind == 2 || i.kind == 4 || i.kind == 5 || i.kind == 10 || i.kind == 24; };
        bool guess = d->lang->family == Lang::CLike && (v.empty() || std::any_of(v.begin(), v.end(), [](const SItem& i) { return i.kind == 1; }) || (r["isIncomplete"].boolean() && member && std::none_of(v.begin(), v.end(), isMember)));
        if (guess && attempt < 60) return again();
        if (attempt > 60 && (guess || sug_.moved)) {  // the plain words are there already, and maybe one is being chosen
            if (guess && attempt < 240) again();
            return;
        }
        std::set<std::string> have;
        for (auto& i : v) have.insert(i.insert);
        // Server results replace plain words, except keywords.
        for (auto& w : sug_.all) if ((w.own || (w.word && (v.empty() || w.kind == 14))) && !have.count(w.insert)) v.push_back(w);
        sug_.all = std::move(v);
        filterSuggestions();
        if (sug_.shown.empty() && sug_.open) { if (sug_.manual) toast("No suggestions"); closeSuggest(); }
        if (guess && sug_.open) again();  // the first start can take clangd long: its answer replaces the words
        touch();
    });
}
void App::filterSuggestions() {
    auto* e = editor();
    if (!e || !sug_.open) return;
    Pos h = e->main().head;
    auto& s = e->doc->line(h.line);
    if (h.line != sug_.start.line || h.col < sug_.start.col || e->main().hasSelection()) return closeSuggest();
    std::string pre = s.substr(sug_.start.col, h.col - sug_.start.col);
    for (unsigned char c : pre) if (!suggestByte(*e->doc, c)) return closeSuggest();
    if (pre.empty() && !sug_.manual && sug_.start.col && suggestByte(*e->doc, s[sug_.start.col - 1])) return closeSuggest();
    sug_.shown.clear();
    sug_.moved = false;
    for (int i = 0; i < (int)sug_.all.size(); i++) {
        auto& x = sug_.all[i];
        if ((x.word || x.own) && pre.empty() && !sug_.manual) continue;
        if (x.word && x.label == pre) continue;
        // Require the first letter to match, which keeps the list relevant.
        size_t f = x.filter.find_first_not_of("_.");
        if (!pre.empty() && (f == std::string::npos || (tolower(x.filter[f]) != tolower(pre[0]) && tolower(x.filter[0]) != tolower(pre[0])))) continue;
        if (!fuzzyMatch(pre, x.filter, x.score, &x.hits)) continue;
        int ignored;
        if (x.filter != x.label) fuzzyMatch(pre, x.label, ignored, &x.hits);
        if (startsWith(x.filter, pre)) x.score += 25;
        if (x.word) x.score -= 20;
        if (x.own) x.score -= 2;
        sug_.shown.push_back(i);
    }
    std::stable_sort(sug_.shown.begin(), sug_.shown.end(), [&](int a, int b) {
        auto &x = sug_.all[a], &y = sug_.all[b];
        return x.score != y.score && !pre.empty() ? x.score > y.score : x.sort < y.sort;
    });
    if (sug_.shown.size() > 200) sug_.shown.resize(200);
    // Nothing left to add once the only match is typed out.
    if (sug_.shown.size() == 1 && sug_.all[sug_.shown[0]].insert == pre && !sug_.manual) sug_.shown.clear();
    sug_.sel = 0;
    sug_.scroll = 0;
}
void App::acceptSuggestion() {
    auto* e = editor();
    if (!e || !sug_.open || sug_.sel >= (int)sug_.shown.size()) return;
    SItem it = sug_.all[sug_.shown[sug_.sel]];
    Pos h = e->main().head;
    int back = h.col - sug_.start.col;
    closeSuggest();
    if (it.range && e->cursors.size() == 1) {
        std::vector<Edit> edits = {{{std::min(it.range->start, h), std::max(h, it.range->end)}, it.insert}};
        for (auto& x : it.extra) {
            edits.push_back({fromLspRange(*e->doc, x["range"]), x["newText"].str()});
            if (!e->doc->notebook) continue;
            // An import must land in a cell with code, not in the text above the first one.
            auto& r = edits.back().range;
            for (auto& c : e->doc->cells()) if (c.type == 'c') { if (r.start.line <= c.first) r = {{c.first, 0}, {c.first, 0}}; else if (e->doc->langAt(r.start.line) != e->doc->lang) r = {{c.first, 0}, {c.first, 0}}; break; }
        }
        // Keep the caret at the end of the inserted text.
        e->setCursor(edits[0].range.end);
        if (it.snippet) {
            // The other edits first, so that the places of the snippet are where they belong.
            Range at = edits[0].range;
            edits.erase(edits.begin());
            e->select(at);
            if (!edits.empty()) e->applyEdits(edits);
            putSnippet(*e, 0, it.insert);
        } else e->applyEdits(edits);
    } else if (it.snippet) putSnippet(*e, back, it.insert);
    else e->replaceBefore(back, it.insert);
    if (it.snippet) {
        if (!it.own && config_.settings.parameterHints && e->inSnippet()) askHint(false);
        return updateTitle();
    }
    if (e->doc->lang->family == Lang::Tex && e->opt.autoClose && e->cursors.size() == 1) {
        // An environment name chosen from the list brings its \end along.
        Pos p = e->main().head;
        auto& line = e->doc->line(p.line);
        if (std::string b = "\\begin{" + it.insert; p.col >= (int)b.size() && line.compare(p.col - b.size(), b.size(), b) == 0 && p.col < (int)line.size() && line[p.col] == '}') {
            e->setCursor({p.line, p.col + 1});
            e->closeEnvironment();
        }
    }
    // Calls get their parentheses, with the caret between them when there is something to pass.
    if (!it.word && it.kind >= 2 && it.kind <= 4 && (e->doc->lang->id == "cpp" || e->doc->lang->id == "c") && e->cursors.size() == 1) {
        Pos p = e->main().head;
        auto& line = e->doc->line(p.line);
        std::string t = trim(line);
        bool taken = p.col < (int)line.size() && line[p.col] == '(', name = p.col >= (int)it.insert.size() && line.compare(p.col - it.insert.size(), it.insert.size(), it.insert) == 0;
        size_t at = p.col - it.insert.size();
        if (!taken && name && it.insert.find('(') == std::string::npos && !startsWith(t, "#") && !startsWith(t, "using ") && !(at && line[at - 1] == '&') && it.label.find('(') != std::string::npos) {
            if (it.label.find("()") != std::string::npos) e->replaceBefore(0, "()");
            else e->type("(");
        }
    }
    afterCommand(true);
    closeSuggest();
}
