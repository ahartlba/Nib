#include "unsaved.h"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <map>
#include <mutex>
#include <optional>
#include <thread>
#include "config.h"
#include "system.h"
#include "text.h"

struct Unsaved::Writer {
    using Job = std::vector<std::pair<std::string, std::optional<std::string>>>;  // files and what goes in, nothing to remove them
    std::mutex m;
    std::condition_variable wake, idle;
    std::map<std::string, Job> jobs;  // by what they are about
    bool busy = false, stop = false;
    std::thread thread{[this] { run(); }};

    void run() {
        std::unique_lock l(m);
        while (true) {
            wake.wait(l, [&] { return stop || !jobs.empty(); });
            if (jobs.empty()) return;
            Job j = std::move(jobs.begin()->second);
            jobs.erase(jobs.begin());
            busy = true;
            l.unlock();
            for (auto& [file, text] : j) {
                if (!text) sys::removeFile(file);
                else if (!writeTextFile(file, *text)) break;  // a full disk: what was there stays
            }
            l.lock();
            busy = false;
            if (jobs.empty()) idle.notify_all();
        }
    }
    void add(const std::string& name, Job j) {
        { std::lock_guard l(m); jobs[name] = std::move(j); }
        wake.notify_one();
    }
    void flush() {
        std::unique_lock l(m);
        idle.wait(l, [&] { return jobs.empty() && !busy; });
    }
    ~Writer() {
        { std::lock_guard l(m); stop = true; }
        wake.notify_one();
        thread.join();
    }
};

static void clear(const std::string& folder, std::shared_ptr<void>& lock) {
    for (auto& e : sys::entries(folder)) if (e.name != "lock") sys::removeFile(folder + "/" + e.name);
    lock.reset();
    sys::removeFile(folder + "/lock");
    sys::removeEmptyFolder(folder);
}
Unsaved::Unsaved(const std::string& stateDir) : all_(stateDir + "/unsaved") {
    auto now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    std::string ignored;
    sys::makeFolders(all_);
    for (int i = 0; i < 50 && !lock_; i++) {  // another window may take a new folder for one that was left
        folder_ = all_ + "/" + std::to_string(now + i) + "-" + std::to_string(sys::processId());
        if (sys::makeFolder(folder_, ignored)) lock_ = sys::lockFile(folder_ + "/lock");
    }
    writer_ = std::make_unique<Writer>();
}
Unsaved::~Unsaved() = default;

Unsaved::Left Unsaved::take() {
    Left out;
    std::vector<std::string> names;
    for (auto& e : sys::entries(all_)) if (e.kind == sys::Entry::Folder && all_ + "/" + e.name != folder_) names.push_back(e.name);
    std::sort(names.begin(), names.end(), std::greater<>());  // the latest first, its session is the one to go on with
    for (auto& n : names) {
        const std::string dir = all_ + "/" + n;
        auto lock = sys::lockFile(dir + "/lock");
        if (!lock) continue;
        // Something in there may be what ends Nib. After three times it is left alone.
        int tries = atoi(readTextFile(dir + "/tries").c_str());
        if (tries >= 3) {
            if (tries == 3) { out.given_up = dir; writeTextFile(dir + "/tries", "4"); }
            continue;
        }
        writeTextFile(dir + "/tries", std::to_string(tries + 1));
        if (Json s = Json::parse(readTextFile(dir + "/session.json")); s.isObject() && !out.session.isObject()) out.session = std::move(s);
        std::vector<int> ids;
        for (auto& e : sys::entries(dir)) if (int id = atoi(e.name.c_str()); id > 0 && endsWith(e.name, ".json")) ids.push_back(id);
        std::sort(ids.begin(), ids.end());
        for (int id : ids) {
            const std::string file = dir + "/" + std::to_string(id);
            Json j = Json::parse(readTextFile(file + ".json"));
            bool ok = false;
            Item i;
            i.text = readTextFile(file + ".text", &ok);
            if (!ok || !j.isObject()) continue;
            i.path = j["path"].str(); i.untitled = j["untitled"].str(); i.lang = j["lang"].str();
            i.modified = atoll(j["modified"].str().c_str()); i.size = atoll(j["size"].str().c_str());
            i.at = {j["line"].integer(), j["col"].integer()};
            i.notebook = j["notebook"].boolean(); i.front = j["front"].boolean();
            // A window that ended right after it had taken them leaves them twice
            if (std::none_of(out.items.begin(), out.items.end(), [&](auto& x) { return x.path == i.path && x.untitled == i.untitled && x.text == i.text; })) out.items.push_back(std::move(i));
        }
        left_.push_back({dir, lock});
    }
    return out;
}
void Unsaved::taken() {
    if (left_.empty()) return;
    flush();
    for (auto& [dir, lock] : left_) clear(dir, lock);
    left_.clear();
}
void Unsaved::put(int id, Item i) {
    const std::string file = folder_ + "/" + std::to_string(id);
    Json j = Json::object({{"path", i.path}, {"untitled", i.untitled}, {"lang", i.lang}, {"modified", std::to_string(i.modified)}, {"size", std::to_string(i.size)},
                           {"line", i.at.line}, {"col", i.at.col}, {"notebook", i.notebook}, {"front", i.front}});
    writer_->add(std::to_string(id), {{file + ".text", std::move(i.text)}, {file + ".json", j.dump()}});
}
void Unsaved::drop(int id) {
    const std::string file = folder_ + "/" + std::to_string(id);
    writer_->add(std::to_string(id), {{file + ".json", {}}, {file + ".text", {}}});
}
void Unsaved::session(std::string json) { writer_->add("session", {{folder_ + "/session.json", std::move(json)}}); }
void Unsaved::flush() { writer_->flush(); }
void Unsaved::finish() {
    taken();
    flush();
    clear(folder_, lock_);
}
