#include "lsp.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include "remote.h"
#include "system.h"
#include "text.h"

// A file on another computer: file:// becomes the mark and the name of the host, see remote.h
static std::string mark(const std::string& host) { std::string s = remote::outer(host, ""); while (s.back() == '/') s.pop_back(); return s; }
std::string pathToUri(const std::string& p) {
    if (remote::is(p)) return mark(remote::host(p)) + pathToUri(remote::inner(p)).substr(7);
    // file:///C:/x for a drive, file://server/x for a network folder
    bool drive = p.size() > 1 && p[1] == ':', share = sys::kWindows && startsWith(p, "//");
    std::string r = share ? "file:" : drive ? "file:///" : "file://";
    for (size_t i = 0; i < p.size(); i++) {
        unsigned char c = p[i];
        if ((drive && i == 1) || isalnum(c) || (c < 0x80 && strchr("/-_.~", c))) r += (char)c;
        else { char b[4]; snprintf(b, sizeof b, "%%%02X", c); r += b; }
    }
    return r;
}
std::string uriToPath(const std::string& u) {
    if (remote::is(u)) { const std::string h = remote::host(u); return remote::outer(h, uriToPath("file://" + u.substr(mark(h).size()))); }
    if (!startsWith(u, "file://")) return "";
    std::string r;
    for (size_t i = 7; i < u.size(); i++) {
        if (u[i] == '%' && i + 2 < u.size()) { r += (char)strtol(u.substr(i + 1, 2).c_str(), nullptr, 16); i += 2; }
        else r += u[i];
    }
    if (r.size() > 2 && r[0] == '/' && isalpha((unsigned char)r[1]) && r[2] == ':') { r.erase(0, 1); r[0] = (char)toupper((unsigned char)r[0]); }
    else if (sys::kWindows && !r.empty() && r[0] != '/') r = "//" + r;
    return r;
}
// Servers on another computer know the files there as their own. Texts are left alone, whatever they begin with.
void changeUris(Json& j, const std::string& from, const std::string& to) {
    auto change = [&](std::string& s) { if (startsWith(s, from) && s.size() > from.size() && s[from.size()] == '/') s.replace(0, from.size(), to); };
    if (j.isString()) return change(j.s);
    for (auto& x : j.a) changeUris(x, from, to);
    static const std::set<std::string> texts = {"text", "newText", "value", "contents", "message", "label", "insertText", "documentation", "newName", "query"};
    for (auto& [k, v] : j.o) { change(k); if (!texts.count(k)) changeUris(v, from, to); }
}
std::vector<std::string> LspFramer::feed(const char* p, size_t n) {
    buffer.append(p, n);
    std::vector<std::string> out;
    size_t at = 0;
    while (true) {
        size_t h = buffer.find("\r\n\r\n", at);
        if (h == std::string::npos) break;
        std::string head = lower(std::string_view(buffer).substr(at, h - at));
        size_t c = head.find("content-length:");
        size_t len = c == std::string::npos ? 0 : strtoul(head.c_str() + c + 15, nullptr, 10);
        if (buffer.size() < h + 4 + len) break;
        if (len) out.push_back(buffer.substr(h + 4, len));
        at = h + 4 + len;
    }
    buffer.erase(0, at);
    return out;
}

LspClient::~LspClient() { shutdown(); }
void LspClient::shutdown() {
    if (!proc_) return;
    if (alive && ready) {
        send(Json::object({{"jsonrpc", "2.0"}, {"id", nextId_++}, {"method", "shutdown"}, {"params", Json()}}));
        send(Json::object({{"jsonrpc", "2.0"}, {"method", "exit"}}));
    }
    alive = ready = false;
    proc_.reset();
}
bool LspClient::start(std::string& error) {
    std::weak_ptr<LspClient> weak = weak_from_this();
    auto framer = std::make_shared<LspFramer>();
    host_ = remote::host(root_);
    proc_ = Process::start(argv_, root_, [weak, framer, host = host_](const char* p, size_t n) {
        for (auto& body : framer->feed(p, n)) {
            auto j = std::make_shared<Json>(Json::parse(body));  // parsed off the main thread
            if (!host.empty()) changeUris(*j, "file://", mark(host));
            postMain([weak, j] { if (auto s = weak.lock()) s->receive(*j); });
        }
    }, [weak](int) {
        postMain([weak] {
            auto s = weak.lock();
            if (!s || !s->alive) return;
            s->alive = s->ready = false;
            auto pend = std::move(s->pending_);
            s->pending_.clear();
            for (auto& p : pend) p.second(Json(), "the server stopped");
            if (s->onExit) s->onExit();
        });
    }, error);
    if (!proc_) return false;
    alive = true;
    Json text = Json::object({
        {"synchronization", Json::object({{"didSave", true}})},
        {"completion", Json::object({{"completionItem", Json::object({{"snippetSupport", true}, {"documentationFormat", Json::array({"plaintext"})}, {"insertReplaceSupport", false}})}, {"contextSupport", true}})},
        {"hover", Json::object({{"contentFormat", Json::array({"plaintext"})}})},
        {"definition", Json::object({{"linkSupport", false}})}, {"references", Json::object()}, {"formatting", Json::object()},
        {"signatureHelp", Json::object({{"signatureInformation", Json::object({{"documentationFormat", Json::array({"plaintext"})}, {"parameterInformation", Json::object({{"labelOffsetSupport", true}})}, {"activeParameterSupport", true}})}})},
        {"codeAction", Json::object({{"codeActionLiteralSupport", Json::object({{"codeActionKind", Json::object({{"valueSet", Json::array({"", "quickfix", "refactor", "refactor.extract", "refactor.inline", "refactor.rewrite", "source", "source.organizeImports", "source.fixAll"})}})}})}, {"isPreferredSupport", true}, {"dataSupport", true}, {"resolveSupport", Json::object({{"properties", Json::array({"edit"})}})}})},
        {"rename", Json::object({{"prepareSupport", false}})},
        {"documentSymbol", Json::object({{"hierarchicalDocumentSymbolSupport", true}})},
        {"publishDiagnostics", Json::object({{"versionSupport", true}})},
        {"diagnostic", Json::object({{"dynamicRegistration", false}})},
    });
    Json params = Json::object({
        {"processId", host_.empty() ? Json(sys::processId()) : Json()}, {"clientInfo", Json::object({{"name", "Nib"}})},
        {"rootUri", pathToUri(root_)}, {"rootPath", remote::inner(root_)},
        {"workspaceFolders", Json::array({Json::object({{"uri", pathToUri(root_)}, {"name", root_.substr(root_.rfind('/') + 1)}})})},
        {"capabilities", Json::object({{"textDocument", text}, {"general", Json::object({{"positionEncodings", Json::array({"utf-16"})}})}, {"workspace", Json::object({{"configuration", true}, {"workspaceFolders", true}, {"applyEdit", true}, {"symbol", Json::object()}, {"executeCommand", Json::object()}, {"workspaceEdit", Json::object({{"documentChanges", true}})}})}})},
    });
    if (name == "ruff" && !python.version.empty()) {
        // Only a fallback: requires-python or target-version in the project goes first.
        std::string v = python.version;
        v.erase(std::remove(v.begin(), v.end(), '.'), v.end());
        params.set("initializationOptions", Json::object({{"settings", Json::object({{"configuration", Json::object({{"target-version", "py" + v}})}, {"configurationPreference", "filesystemFirst"}})}}));
    }
    int id = nextId_++;
    pending_[id] = [this](const Json& r, const std::string& err) {
        if (!err.empty()) return;
        caps = r["capabilities"];
        ready = true;
        send(Json::object({{"jsonrpc", "2.0"}, {"method", "initialized"}, {"params", Json::object()}}));
        send(Json::object({{"jsonrpc", "2.0"}, {"method", "workspace/didChangeConfiguration"}, {"params", Json::object({{"settings", Json::object()}})}}));
        auto w = std::move(waiting_);
        waiting_.clear();
        for (auto& m : w) send(m);
        for (auto& d : docs_) pullDiagnostics(d.first);
        if (onReady) onReady();
    };
    send(Json::object({{"jsonrpc", "2.0"}, {"id", id}, {"method", "initialize"}, {"params", params}}));
    return true;
}
void LspClient::send(const Json& j) {
    if (!proc_) return;
    std::string b;
    if (host_.empty()) b = j.dump();
    else { Json there = j; changeUris(there, mark(host_), "file://"); b = there.dump(); }
    proc_->write("Content-Length: " + std::to_string(b.size()) + "\r\n\r\n" + b);
}
void LspClient::notify(const std::string& m, Json p) {
    Json j = Json::object({{"jsonrpc", "2.0"}, {"method", m}, {"params", std::move(p)}});
    if (ready) send(j); else if (alive) waiting_.push_back(std::move(j));
}
void LspClient::request(const std::string& m, Json p, Reply r) {
    if (!alive) return r(Json(), "the server is not running");
    int id = nextId_++;
    pending_[id] = std::move(r);
    Json j = Json::object({{"jsonrpc", "2.0"}, {"id", id}, {"method", m}, {"params", std::move(p)}});
    if (ready) send(j); else waiting_.push_back(std::move(j));
}
bool LspClient::has(const std::string& c) const {
    const Json* j = caps.find(c);
    return j && !(j->type == Json::Null || (j->type == Json::Bool && !j->b));
}

static Json pythonSettings(const PythonEnv& env) {
    std::vector<Json> extra;
    for (auto& p : env.packages) extra.push_back(remote::inner(p));
    Json j = Json::object({{"analysis", Json::object({{"autoSearchPaths", true}, {"useLibraryCodeForTypes", true}, {"diagnosticMode", "openFilesOnly"}, {"typeCheckingMode", "standard"}, {"extraPaths", Json::array(extra)}})}});
    // Pyright takes its version from an interpreter; pythonVersion in the project's own config still wins.
    if (!env.interpreter.empty()) j.set("pythonPath", remote::inner(env.interpreter));
    return j;
}
void LspClient::receive(const Json& m) {
    const Json& id = m["id"];
    std::string method = m["method"].str();
    auto self = shared_from_this();
    if (method.empty()) {
        auto it = pending_.find(id.integer(-1));
        if (it == pending_.end()) return;
        Reply r = std::move(it->second);
        pending_.erase(it);
        const Json& e = m["error"];
        r(m["result"], e.isObject() ? e["message"].str("request failed") : "");
        return;
    }
    const Json& p = m["params"];
    if (!id.isNull()) {
        Json result;
        if (method == "workspace/configuration") {
            result = Json::array();
            for (auto& it : p["items"].a) {
                std::string sec = it["section"].str();
                result.a.push_back(sec == "python" ? pythonSettings(python) : sec == "python.analysis" ? pythonSettings(python)["analysis"] : Json());
            }
        } else if (method == "workspace/workspaceFolders") result = Json::array({Json::object({{"uri", pathToUri(root_)}, {"name", root_.substr(root_.rfind('/') + 1)}})});
        else if (method == "workspace/applyEdit") result = Json::object({{"applied", onEdit && onEdit(p["edit"])}});
        else if (method == "workspace/diagnostic/refresh") { for (auto& d : docs_) pullDiagnostics(d.first); }
        send(Json::object({{"jsonrpc", "2.0"}, {"id", id}, {"result", result}}));
        return;
    }
    if (method == "textDocument/publishDiagnostics" && onDiagnostics) {
        std::string path = uriToPath(p["uri"].str());
        auto it = docs_.find(path);
        if (it == docs_.end()) return;
        const Json& v = p["version"];
        // Results for an older text would sit in the wrong place; newer ones are on their way.
        if (v.isNumber() && v.integer() != it->second.version) return;
        tellsVersion_ |= v.isNumber();
        checked_[path] = it->second.version;
        onDiagnostics(path, it->second.version, p["diagnostics"].a);
    }
}
void LspClient::pullDiagnostics(const std::string& path) {
    if (!ready || !has("diagnosticProvider") || !docs_.count(path)) return;
    int version = docs_[path].version;
    std::weak_ptr<LspClient> weak = weak_from_this();
    request("textDocument/diagnostic", Json::object({{"textDocument", Json::object({{"uri", pathToUri(path)}})}}), [weak, path, version](const Json& r, const std::string& e) {
        auto s = weak.lock();
        if (!s || !e.empty() || !s->onDiagnostics || r["kind"].str() != "full") return;
        auto it = s->docs_.find(path);
        if (it != s->docs_.end() && it->second.version == version) s->onDiagnostics(path, version, r["items"].a);
    });
}
void LspClient::openDoc(const std::string& path, const std::string& lang, const std::string& text) {
    if (docs_.count(path)) return;
    docs_[path] = {1, {}};
    notify("textDocument/didOpen", Json::object({{"textDocument", Json::object({{"uri", pathToUri(path)}, {"languageId", lang}, {"version", 1}, {"text", text}})}}));
    pullDiagnostics(path);
}
void LspClient::changeDoc(const std::string& path, const Change& c) {
    auto it = docs_.find(path);
    if (it == docs_.end()) return;
    auto pos = [](int l, int ch) { return Json::object({{"line", l}, {"character", ch}}); };
    it->second.changes.push_back(Json::object({{"range", Json::object({{"start", pos(c.start.line, c.startU16)}, {"end", pos(c.oldEnd.line, c.oldEndU16)}})}, {"text", c.text}}));
}
void LspClient::replaceDoc(const std::string& path, const std::string& text) {
    auto it = docs_.find(path);
    if (it != docs_.end()) it->second.changes = {Json::object({{"text", text}})};
}
void LspClient::flush(const std::string& path) {
    auto it = docs_.find(path);
    if (it == docs_.end() || it->second.changes.empty()) return;
    it->second.version++;
    notify("textDocument/didChange", Json::object({{"textDocument", Json::object({{"uri", pathToUri(path)}, {"version", it->second.version}})}, {"contentChanges", Json::array(std::move(it->second.changes))}}));
    it->second.changes.clear();
    pullDiagnostics(path);
}
void LspClient::saveDoc(const std::string& path) {
    if (!docs_.count(path)) return;
    flush(path);
    notify("textDocument/didSave", Json::object({{"textDocument", Json::object({{"uri", pathToUri(path)}})}}));
}
void LspClient::closeDoc(const std::string& path) {
    if (docs_.erase(path)) notify("textDocument/didClose", Json::object({{"textDocument", Json::object({{"uri", pathToUri(path)}})}}));
}

Json lspPos(const Document& d, Pos p) {
    p = d.clamp(p);
    return Json::object({{"line", p.line}, {"character", utf16Length(std::string_view(d.line(p.line)).substr(0, p.col))}});
}
Pos fromLspPos(const Document& d, const Json& j) {
    int l = j["line"].integer();
    if (l < 0) return {};
    if (l >= d.lineCount()) return d.end();
    return {l, (int)byteFromUtf16(d.line(l), j["character"].integer())};
}
Range fromLspRange(const Document& d, const Json& j) { return {fromLspPos(d, j["start"]), fromLspPos(d, j["end"])}; }
std::vector<Diagnostic> parseDiagnostics(const Document& d, const std::vector<Json>& list, const std::string& fallback) {
    std::vector<Diagnostic> out;
    for (auto& x : list) {
        Diagnostic g;
        g.range = fromLspRange(d, x["range"]);
        g.severity = (Severity)std::clamp(x["severity"].integer(1), 1, 4);
        g.message = x["message"].str();
        g.raw = x.dump();
        g.source = x["source"].str(fallback);
        const Json& c = x["code"];
        g.code = c.isNumber() ? c.dump() : c.str();
        out.push_back(std::move(g));
    }
    return out;
}
