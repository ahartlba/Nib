#pragma once
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include "document.h"
#include "json.h"
#include "python.h"
#include "programs.h"

std::string pathToUri(const std::string& path);
std::string uriToPath(const std::string& uri);

void changeUris(Json& j, const std::string& from, const std::string& to);  // whole strings and keys that begin with from

// One running language server. Everything here runs on the main thread.
class LspClient : public std::enable_shared_from_this<LspClient> {
public:
    using Reply = std::function<void(const Json& result, const std::string& error)>;
    LspClient(std::string name, std::vector<std::string> argv, std::string root) : name(std::move(name)), argv_(std::move(argv)), root_(std::move(root)) {}
    ~LspClient();
    bool start(std::string& error);
    void shutdown();

    std::string name;
    bool alive = false, ready = false;
    Json caps;
    PythonEnv python;  // set before start for Python servers
    std::function<void(const std::string& path, int version, std::vector<Json> diags)> onDiagnostics;
    // False while problems for the text as it is now are still on their way
    bool checked(const std::string& path) const { auto d = docs_.find(path); auto c = checked_.find(path); return !tellsVersion_ || d == docs_.end() || (c != checked_.end() && c->second == d->second.version); }
    std::function<void()> onExit, onReady;
    std::function<bool(const Json& edit)> onEdit;  // changes the server makes itself; false if they were not made

    void openDoc(const std::string& path, const std::string& langId, const std::string& text);
    void changeDoc(const std::string& path, const Change& c);   // queued until flush
    void replaceDoc(const std::string& path, const std::string& text);  // the whole text, queued as well
    void flush(const std::string& path);
    void saveDoc(const std::string& path);
    void closeDoc(const std::string& path);
    bool has(const std::string& capability) const;
    bool isOpen(const std::string& path) const { return docs_.count(path) > 0; }
    void request(const std::string& method, Json params, Reply reply);
    void notify(const std::string& method, Json params);

private:
    void send(const Json& j);
    void receive(const Json& m);
    void pullDiagnostics(const std::string& path);
    std::vector<std::string> argv_;
    std::string root_, host_;  // host_: the other computer it runs on
    std::shared_ptr<Process> proc_;
    int nextId_ = 1;
    std::map<int, Reply> pending_;
    std::vector<Json> waiting_;
    struct Open { int version; std::vector<Json> changes; };
    std::map<std::string, Open> docs_;
    std::map<std::string, int> checked_;  // the version the last problems were for
    bool tellsVersion_ = false;
};
Json lspPos(const Document& d, Pos p);
Pos fromLspPos(const Document& d, const Json& j);
Range fromLspRange(const Document& d, const Json& j);
std::vector<Diagnostic> parseDiagnostics(const Document& d, const std::vector<Json>& list, const std::string& fallbackSource);
// Splits a byte stream into LSP message bodies.
struct LspFramer {
    std::string buffer;
    std::vector<std::string> feed(const char* p, size_t n);
};
