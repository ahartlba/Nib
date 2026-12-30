#include "devbox.h"
#include <algorithm>
#include <cstdio>
#include "programs.h"
#include "project.h"
#include "system.h"
#include "text.h"

namespace devbox {
static std::string hash(const std::string& s) {
    uint64_t h = 14695981039346656037u;
    for (unsigned char c : s) h = (h ^ c) * 1099511628211u;
    char r[17];
    snprintf(r, sizeof r, "%016llx", (unsigned long long)h);
    return r;
}
std::vector<std::string> find(const std::string& folder) {
    std::vector<std::string> r;
    for (auto* f : {"/.devcontainer/devcontainer.json", "/.devcontainer.json"}) if (fileExists(folder + f)) r.push_back(folder + f);
    if (isDir(folder + "/.devcontainer"))
        for (auto& e : listDir(folder + "/.devcontainer")) if (e.dir && fileExists(folder + "/.devcontainer/" + e.name + "/devcontainer.json")) r.push_back(folder + "/.devcontainer/" + e.name + "/devcontainer.json");
    return r;
}
static std::string clean(const std::string& s) {  // for the name of a container
    std::string r;
    for (unsigned char c : lower(s)) if (isalnum(c) && c < 128) r += (char)c; else if (!r.empty() && r.back() != '-') r += '-';
    while (!r.empty() && r.back() == '-') r.pop_back();
    return r.substr(0, 40);
}
static std::string expand(const std::string& s, const Config& c, bool late) {
    std::string r;
    for (size_t i = 0; i < s.size();) {
        size_t e = s.compare(i, 2, "${") ? s.npos : s.find('}', i);
        if (e == s.npos) { r += s[i++]; continue; }
        const std::string all = s.substr(i, e + 1 - i), v = s.substr(i + 2, e - i - 2);
        i = e + 1;
        if (v == "localWorkspaceFolder") r += c.folder;
        else if (v == "localWorkspaceFolderBasename") r += nameOf(c.folder);
        else if (v == "containerWorkspaceFolder" && late) r += c.workspace;
        else if (v == "containerWorkspaceFolderBasename" && late) r += nameOf(c.workspace);
        else if (v == "devcontainerId") r += c.name;
        else if (startsWith(v, "localEnv:") || startsWith(v, "env:")) {
            const std::string rest = v.substr(v.find(':') + 1);
            const size_t d = rest.find(':');
            std::string is = d == rest.npos ? "" : rest.substr(d + 1);
            for (auto& x : toolEnvironment()) if (startsWith(x, rest.substr(0, d) + "=")) is = x.substr(x.find('=') + 1);
            r += is;
        } else r += all;
    }
    return r;
}
static void expandAll(Json& j, const Config& c, bool late) {
    if (j.isString()) j.s = expand(j.s, c, late);
    for (auto& x : j.a) expandAll(x, c, late);
    for (auto& [k, x] : j.o) expandAll(x, c, late);
}
static std::string value(const Json& j) { return j.isString() ? j.s : j.dump(); }
static std::vector<std::string> list(const Json& j) {  // one text, or several
    std::vector<std::string> r;
    if (j.isString()) r.push_back(j.s);
    for (auto& x : j.a) r.push_back(value(x));
    return r;
}
static std::string joined(const std::string& base, const std::string& p) {
    std::string r = sys::isAbsolute(p) ? p : base + "/" + p;
    while (r.size() > 1 && r.back() == '/') r.pop_back();
    if (r.size() > 2 && r.compare(r.size() - 2, 2, "/.") == 0) r.resize(r.size() - 2);
    for (size_t i; (i = r.find("/../")) != r.npos && i;) {
        const size_t b = r.rfind('/', i - 1);
        if (b == r.npos) break;
        r.erase(b, i + 3 - b);
    }
    if (r.size() > 3 && r.compare(r.size() - 3, 3, "/..") == 0) r = dirName(r.substr(0, r.size() - 3));
    return r;
}
static std::string quoted(const std::string& s) {  // one part of what --mount takes, a line of comma-separated values
    if (s.find_first_of(",\"") == s.npos) return s;
    std::string r = "\"";
    for (char c : s) { if (c == '"') r += '"'; r += c; }
    return r + "\"";
}
bool read(const std::string& file, const std::string& folder, Config& c, std::string& error) {
    std::string text;
    if (!sys::readFile(file, text, error)) return false;
    Json j = Json::parse(text, &error);
    if (!j.isObject()) { error = nameOf(file) + (error.empty() ? " has to hold an object" : ", " + error); return false; }
    c = {};
    c.file = file;
    c.folder = folder;
    const bool usual = file == folder + "/.devcontainer/devcontainer.json" || file == folder + "/.devcontainer.json";
    const std::string base = clean(nameOf(folder));
    c.name = "nib-" + (base.empty() ? "" : base + "-") + hash(folder + (usual ? "" : "\n" + file)).substr(0, 8);
    c.title = j["name"].str(nameOf(folder));
    expandAll(j, c, false);

    std::string made = text;
    const std::string at = dirName(file);
    auto part = [&](const std::string& p) {
        std::string t, e;
        if (!sys::readFile(p, t, e)) { error = "Cannot read " + p + ": " + e; return false; }
        made += "\n" + t;
        return true;
    };
    const Json& b = j["build"];
    c.image = j["image"].str();
    for (auto& f : list(j["dockerComposeFile"])) c.compose.push_back(joined(at, f));
    std::string dockerfile = b["dockerfile"].str(j["dockerFile"].str());
    if (!c.compose.empty()) {
        c.service = j["service"].str();
        if (c.service.empty()) { error = nameOf(file) + " needs \"service\", the one of its dockerComposeFile to work in"; return false; }
        for (auto& f : c.compose) if (!part(f)) return false;
        for (auto& s : j["runServices"].a) if (s.str() != c.service) c.services.push_back(s.str());
        c.image.clear();
        c.idle = j["overrideCommand"].boolean(false);
        c.workspace = "/";
    } else {
        if (!dockerfile.empty()) {
            c.dockerfile = joined(at, dockerfile);
            c.context = joined(at, b["context"].str(j["context"].str(".")));
            c.target = b["target"].str();
            for (auto& [k, v] : b["args"].o) c.buildArguments.push_back(k + "=" + value(v));
            c.image.clear();
            if (!part(c.dockerfile)) return false;
        } else if (c.image.empty()) { error = nameOf(file) + " needs \"image\", \"build\" or \"dockerComposeFile\""; return false; }
        c.idle = j["overrideCommand"].boolean(true);
        c.workspace = "/workspaces/" + nameOf(folder);
    }
    c.mark = hash(made).substr(0, 12);
    c.workspaceMount = j["workspaceMount"].str();
    if (j["workspaceFolder"].isString()) c.workspace = expand(j["workspaceFolder"].s, c, true);
    else if (!c.workspaceMount.empty() && c.compose.empty()) { error = nameOf(file) + " has a \"workspaceMount\" and needs \"workspaceFolder\" with it"; return false; }
    while (c.workspace.size() > 1 && c.workspace.back() == '/') c.workspace.pop_back();
    if (c.workspace.empty() || c.workspace[0] != '/') if (!sys::isAbsolute(c.workspace)) { error = "The \"workspaceFolder\" in " + nameOf(file) + " has to start with /"; return false; }
    expandAll(j, c, true);
    c.workspaceMount = expand(c.workspaceMount, c, true);
    if (c.workspaceMount.empty()) c.workspaceMount = "type=bind," + quoted("source=" + folder) + "," + quoted("target=" + c.workspace);

    for (auto& m : j["mounts"].a) {
        if (m.isString()) { c.mounts.push_back(m.s); continue; }
        std::string t = "type=" + m["type"].str("volume");
        if (std::string s = m["source"].str(); !s.empty()) t += "," + quoted("source=" + s);
        c.mounts.push_back(t + "," + quoted("target=" + m["target"].str()));
    }
    c.runArguments = list(j["runArgs"]);
    if (j["init"].boolean()) c.runArguments.push_back("--init");
    if (j["privileged"].boolean()) c.runArguments.push_back("--privileged");
    for (auto& x : list(j["capAdd"])) { c.runArguments.push_back("--cap-add"); c.runArguments.push_back(x); }
    for (auto& x : list(j["securityOpt"])) { c.runArguments.push_back("--security-opt"); c.runArguments.push_back(x); }
    for (auto* k : {"appPort", "forwardPorts"}) {
        std::vector<std::string> all = list(j[k]);
        if (j[k].isNumber()) all = {j[k].dump()};
        for (auto& p : all) {
            // Only this computer reaches them. "db:5432", the port of another service, would need a way of its own
            if (p.find_first_not_of("0123456789") == p.npos) p = "127.0.0.1:" + p + ":" + p;
            else if (std::string(k) == "forwardPorts") { c.ignored.push_back("the port " + p); continue; }
            if (std::find(c.ports.begin(), c.ports.end(), p) == c.ports.end()) c.ports.push_back(p);
        }
    }
    for (auto& [k, v] : j["containerEnv"].o) c.variables.push_back(k + "=" + value(v));
    for (auto& [k, v] : j["remoteEnv"].o) if (!v.isNull()) c.toolVariables.push_back({k, value(v)});
    c.containerUser = j["containerUser"].str();
    c.user = j["remoteUser"].str();
    c.initialize = j["initializeCommand"];
    c.onCreate = j["onCreateCommand"];
    c.updateContent = j["updateContentCommand"];
    c.postCreate = j["postCreateCommand"];
    c.postStart = j["postStartCommand"];
    c.postAttach = j["postAttachCommand"];
    for (auto& [k, v] : j["features"].o) c.ignored.push_back("the feature " + nameOf(k));
    if (!c.compose.empty() && (!c.mounts.empty() || !c.runArguments.empty())) {
        c.ignored.push_back("mounts and runArgs, which belong into the Compose file");
        c.mounts.clear();
        c.runArguments.clear();
    }
    return true;
}
std::string fresh(const std::string& title, const std::string& image) {
    return "// The container this project is worked on in, as VS Code and others read it too: https://containers.dev/implementors/json_reference\n{\n"
           "    \"name\": " + Json(title).dump() + ",\n    \"image\": " + Json(image).dump() + ",\n"
           "    // Runs once in the new container, for example \"pip install -r requirements.txt\"\n    \"postCreateCommand\": \"\",\n"
           "    // Ports of the container that this computer can reach\n    \"forwardPorts\": []\n}\n";
}

std::vector<Argv> commands(const Json& j, bool windows) {
    std::vector<Argv> r;
    if (j.isString() && !trim(j.s).empty()) r.push_back(windows ? Argv{"powershell", "-NoProfile", "-Command", j.s} : Argv{"/bin/sh", "-c", j.s});
    if (j.isArray() && !j.a.empty()) r.push_back(list(j));
    for (auto& [k, x] : j.o) if (!x.isObject()) for (auto& c : commands(x, windows)) r.push_back(c);
    return r;
}
std::string readable(const Argv& a) {
    if (a.size() == 3 && a[1] == "-c") return a[2];
    if (a.size() == 4 && a[2] == "-Command") return a[3];
    std::string r;
    for (auto& x : a) r += (r.empty() ? "" : " ") + (x.find(' ') == x.npos ? x : "\"" + x + "\"");
    return r;
}

static const char* kIdle = "trap 'exit 0' TERM; while :; do sleep 1; done";  // ends at once when it is stopped
static std::vector<std::pair<std::string, std::string>> labels(const Config& c) { return {{"dev.nib.folder", c.folder}, {"dev.nib.mark", c.mark}}; }
std::string builtImage(const Config& c) { return c.dockerfile.empty() ? c.image : c.name; }
Argv build(const Config& c) {
    Argv a = {"build", "-t", builtImage(c), "-f", c.dockerfile};
    if (!c.target.empty()) a.insert(a.end(), {"--target", c.target});
    for (auto& x : c.buildArguments) a.insert(a.end(), {"--build-arg", x});
    a.push_back(c.context);
    return a;
}
Argv run(const Config& c) {
    Argv a = {"run", "-d", "--name", c.name};
    for (auto& [k, v] : labels(c)) a.insert(a.end(), {"--label", k + "=" + v});
    a.insert(a.end(), {"--mount", c.workspaceMount, "-w", c.workspace});
    for (auto& m : c.mounts) a.insert(a.end(), {"--mount", m});
    for (auto& v : c.variables) a.insert(a.end(), {"-e", v});
    for (auto& p : c.ports) a.insert(a.end(), {"-p", p});
    if (!c.containerUser.empty()) a.insert(a.end(), {"-u", c.containerUser});
    a.insert(a.end(), c.runArguments.begin(), c.runArguments.end());
    if (c.idle) a.insert(a.end(), {"--entrypoint", "/bin/sh"});
    a.push_back(builtImage(c));
    if (c.idle) a.insert(a.end(), {"-c", kIdle});
    return a;
}
Argv composeUp(const Config& c, const std::string& extra, bool again) {
    Argv a = {"compose", "-p", c.name};
    for (auto& f : c.compose) a.insert(a.end(), {"-f", f});
    a.insert(a.end(), {"-f", extra, "up", "-d"});
    if (again) a.insert(a.end(), {"--build", "--force-recreate"});
    if (!c.services.empty()) { a.push_back(c.service); a.insert(a.end(), c.services.begin(), c.services.end()); }
    return a;
}
std::string composeExtra(const Config& c) {  // JSON, which YAML includes. Compose reads $ as the start of a variable
    auto plain = [](std::string s) { for (size_t i = 0; (i = s.find('$', i)) != s.npos; i += 2) s.insert(i, "$"); return Json(s); };
    Json l = Json::object(), s = Json::object({{"container_name", c.name}});
    for (auto& [k, v] : labels(c)) l.set(k, plain(v));
    s.set("labels", l);
    if (c.idle) { s.set("entrypoint", Json::array({"/bin/sh", "-c", plain(kIdle)})); s.set("command", Json::array()); }
    if (!c.variables.empty()) { Json e = Json::array(); for (auto& v : c.variables) e.a.push_back(plain(v)); s.set("environment", e); }
    if (!c.ports.empty()) { Json p = Json::array(); for (auto& v : c.ports) p.a.push_back(v); s.set("ports", p); }
    if (!c.containerUser.empty()) s.set("user", c.containerUser);
    return Json::object({{"services", Json::object({{c.service, s}})}}).dump(1) + "\n";
}
Argv inside(const std::string& name, const std::string& user, const std::string& folder, const std::vector<std::string>& variables, const Argv& command) {
    Argv a = {"exec"};
    if (!user.empty()) a.insert(a.end(), {"-u", user});
    if (!folder.empty()) a.insert(a.end(), {"-w", folder});
    for (auto& v : variables) a.insert(a.end(), {"-e", v});
    a.push_back(name);
    a.insert(a.end(), command.begin(), command.end());
    return a;
}
void fromImage(Config& c, const std::string& metadata) {
    Json j = Json::parse(metadata);
    std::string user, container;
    auto one = [&](const Json& x) {
        user = x["remoteUser"].str(user);
        container = x["containerUser"].str(container);
        for (auto& [k, v] : x["remoteEnv"].o)
            if (!v.isNull() && std::none_of(c.toolVariables.begin(), c.toolVariables.end(), [&, k = k](auto& t) { return t.first == k; })) c.toolVariables.push_back({k, value(v)});
    };
    if (j.isObject()) one(j);
    for (auto& x : j.a) one(x);
    if (c.containerUser.empty()) c.containerUser = container;
    if (c.user.empty()) c.user = user;
}
std::vector<std::string> toolVariables(const Config& c, const Json& environment) {
    std::vector<std::string> r;
    for (auto& [k, v] : c.toolVariables) {
        std::string t = v;
        for (size_t i = 0; (i = t.find("${containerEnv:", i)) != t.npos;) {
            const size_t e = t.find('}', i);
            if (e == t.npos) break;
            std::string name = t.substr(i + 15, e - i - 15), is;
            if (size_t d = name.find(':'); d != name.npos) { is = name.substr(d + 1); name.resize(d); }
            for (auto& x : environment.a) if (startsWith(x.str(), name + "=")) is = x.s.substr(name.size() + 1);
            t.replace(i, e + 1 - i, is);
            i += is.size();
        }
        r.push_back(k + "=" + t);
    }
    return r;
}
}
