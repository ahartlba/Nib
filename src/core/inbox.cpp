#include "inbox.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include "config.h"
#include "json.h"
#include "project.h"
#include "system.h"
#include "text.h"

static void clear(const std::string& folder) {
    for (auto& e : sys::entries(folder)) if (e.kind == sys::Entry::File) sys::removeFile(folder + "/" + e.name);
    sys::removeEmptyFolder(folder);
}
Inbox::Inbox(const std::string& stateDir) : folder_(stateDir + "/windows/" + std::to_string(sys::processId())) {
    for (auto& e : sys::entries(stateDir + "/windows"))  // left by a crash
        if (std::string f = stateDir + "/windows/" + e.name; e.kind == sys::Entry::Folder && atoi(e.name.c_str()) > 0 && (f == folder_ || !alive(f))) clear(f);
    sys::makeFolders(folder_);
    used();
}
Inbox::~Inbox() { clear(folder_); }
void Inbox::used() { writeTextFile(folder_ + "/used", ""); }
std::vector<std::pair<std::string, Request>> Inbox::take() {
    std::vector<std::pair<std::string, Request>> out;
    std::erase_if(gone_, [](auto& f) { sys::removeFile(f); return !fileExists(f); });
    std::vector<std::string> names;
    for (auto& e : sys::entries(folder_)) if (endsWith(e.name, ".json")) names.push_back(e.name.substr(0, e.name.size() - 5));
    std::sort(names.begin(), names.end());
    for (auto& n : names) {
        if (std::find(gone_.begin(), gone_.end(), folder_ + "/" + n + ".json") != gone_.end()) continue;
        const std::string file = folder_ + "/" + n;
        Json j = Json::parse(readTextFile(file + ".json"));
        Request q;
        for (auto& p : j["paths"].a) if (!p.str().empty()) q.paths.push_back(p.str());
        q.wait = j["wait"].boolean();
        q.front = j["front"].boolean();
        // The sender looks for the second one when the first one is gone
        if (std::string error; q.wait && !sys::saveFile(file + ".open", "", error)) q.wait = false;
        remove(file + ".json");
        out.push_back({n, q});
    }
    return out;
}
void Inbox::done(const std::string& name) { remove(folder_ + "/" + name + ".open"); }
// On Windows a virus scanner can hold a file for a moment. What is still there is tried again, and not read a second time.
void Inbox::remove(const std::string& file) {
    sys::removeFile(file);
    if (fileExists(file)) gone_.push_back(file);
}

bool Inbox::alive(const std::string& folder) { return isDir(folder) && sys::processRuns(atoi(nameOf(folder).c_str())); }
std::vector<std::string> Inbox::all(const std::string& stateDir) {
    std::vector<std::pair<long long, std::string>> found;
    for (auto& e : sys::entries(stateDir + "/windows")) {
        std::string f = stateDir + "/windows/" + e.name;
        if (auto i = sys::fileInfo(f + "/used"); i && alive(f)) found.push_back({-i->modified, f});
    }
    std::sort(found.begin(), found.end());
    std::vector<std::string> out;
    for (auto& f : found) out.push_back(f.second);
    return out;
}
std::string Inbox::post(const std::string& folder, const Request& q, std::string& error) {
    std::vector<Json> paths;
    for (auto& p : q.paths) paths.push_back(Json(p));
    Json j = Json::object({});
    j.set("paths", Json::array(paths));
    j.set("wait", q.wait);
    j.set("front", q.front);
    // In the order they were sent
    std::string file = folder + "/" + std::to_string(std::chrono::system_clock::now().time_since_epoch().count()) + "-" + std::to_string(sys::processId());
    if (!sys::saveFile(file + ".new", j.dump(), error)) return "";
    if (!sys::replaceFile(file + ".new", file + ".json")) { error = "cannot write to " + folder; sys::removeFile(file + ".new"); return ""; }
    return file;
}
