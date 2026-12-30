// Containers: working in one that is there, and in the one a project describes for itself. How they are reached is in
// core/remote.cpp, what the files of projects mean in core/devbox.cpp.
#include <algorithm>
#include "app.h"
#include "devbox.h"
#include "remote.h"
#include "system.h"
#include "text.h"

using devbox::Argv;
// What is remembered: "made", the containers of projects by name, "agreed", files the person has seen, and "told", folders
Json App::boxNotes() { Json j = Json::parse(readTextFile(platform_.stateDir() + "/containers.json")); return j.isObject() ? j : Json::object(); }
void App::noteBox(const std::string& kind, const std::string& key, Json v) {
    Json all = boxNotes(), part = all[kind].isObject() ? all[kind] : Json::object();
    part.set(key, std::move(v));
    all.set(kind, std::move(part));
    writeTextFile(platform_.stateDir() + "/containers.json", all.dump(1));
}
Argv App::docker(const Argv& arguments) const {
    Argv a = {config_.settings.dockerProgram};
    a.insert(a.end(), config_.settings.dockerArguments.begin(), config_.settings.dockerArguments.end());
    a.insert(a.end(), arguments.begin(), arguments.end());
    return a;
}
std::string App::dockerTrouble(int status, const std::string& said) const {
    if (status == -1) return said + ". Containers need Docker, or Podman with \"containers.program\" in the settings";
    std::string s = trim(said);
    if (s.find("daemon") != s.npos && (s.find("onnect") != s.npos || s.find("running") != s.npos)) return "Docker is not running. Start it and try again";
    if (size_t nl = s.rfind('\n'); nl != s.npos) s = trim(s.substr(nl + 1));
    return s.empty() ? config_.settings.dockerProgram + " failed" : s.substr(0, 300);
}

void App::registerContainers() {
    add("container.attach", "Containers: Attach to Container\u2026", [this] { chooseContainer(); });
    add("container.reopen", "Containers: Reopen Folder in Container", [this] { reopenInContainer(false); });
    add("container.rebuild", "Containers: Rebuild Container", [this] { reopenInContainer(true); });
    add("container.local", "Containers: Reopen Folder on This Computer", [this] {
        const std::string dir = boxFolder();
        if (dir.empty() || !remote::is(root_)) return toast("The open folder is not one of this computer in a container");
        openFolder(dir);
    });
    add("container.configure", "Containers: Configure Dev Container", [this] {
        const std::string dir = boxFolder();
        if (dir.empty()) return toast("Open a folder of this computer first");
        auto files = devbox::find(dir);
        if (files.empty()) return chooseImage(dir);
        const std::string box = remote::host(root_);
        openPath(box.empty() ? files[0] : root_ + files[0].substr(dir.size()));  // the same file, seen from where the person is
    });
    add("container.stop", "Containers: Stop Container", [this] {
        const std::string h = remote::host(root_), name = remote::container(h);
        if (name.empty()) return toast("The open folder is not in a container");
        for (auto& d : docs()) if (remote::host(d->path) == h && !confirmClose(*d)) return;
        layouts_[root_] = layout();
        const bool compose = boxNotes()["made"][name]["compose"].boolean();
        leaveFolder();
        again_.erase(h);
        remote::disconnect(h);
        runSteps({{"Stopping " + name, docker(compose ? Argv{"compose", "-p", name, "stop"} : Argv{"stop", name}), ""}}, [this, name](bool ok) { if (ok) toast("Stopped " + name); });
    });
    add("container.cancel", "Containers: Cancel Building", [this] {
        if (!making_) return toast("No container is being made");
        making_->stopped = true;
        if (making_->now) making_->now->kill();
    });
    add("container.log", "Containers: Show Log", [this] {
        const std::string f = platform_.stateDir() + "/container.log";
        if (fileExists(f)) openPath(f); else toast("Nothing was done with containers yet");
    });
}
// The folder of this computer that is open, or that the open one in a container belongs to
std::string App::boxFolder() {
    if (!remote::is(root_)) return root_;
    const std::string name = remote::container(remote::host(root_));
    return name.empty() ? "" : boxNotes()["made"][name]["folder"].str();
}

// One after the other, with the last line of each on the screen and all of them in the log
void App::runSteps(std::vector<BoxStep> steps, std::function<void(bool)> done) {
    if (!making_) making_ = std::make_shared<Making>();
    auto m = making_;
    auto finish = [this, done](bool ok) {
        making_ = nullptr;
        toast_.until = now_;
        touch();
        done(ok);
    };
    if (steps.empty()) return finish(true);
    auto s = steps.front();
    steps.erase(steps.begin());
    boxLog_ += "\n> " + devbox::readable(s.argv) + "\n";
    auto show = [this, title = s.title](const std::string& line) { toast(title + " \u2026" + (line.empty() ? "" : "  " + line.substr(0, 90))); toast_.until = now_ + 3600; };
    show("");
    auto said = std::make_shared<std::string>();
    auto ended = [this, m, s, said, steps, done, finish, a = alive()](int status) {
        if (a.expired()) return;
        m->now = nullptr;
        writeTextFile(platform_.stateDir() + "/container.log", boxLog_);
        if (m->stopped) { finish(false); return toast("Cancelled"); }
        if (status == 0) return runSteps(steps, done);
        finish(false);
        toast(s.title + " did not work: " + dockerTrouble(status, *said) + ". \"Containers: Show Log\" has the rest", true);
    };
    std::string error;
    m->now = Process::startHere(s.argv, s.cwd, [this, m, said, show, a = alive()](const char* p, size_t n) {
        postMain([this, m, said, show, a, t = std::string(p, n)] {
            if (a.expired() || making_ != m) return;
            *said += t;
            if (said->size() > 1 << 16) said->erase(0, said->size() - (1 << 15));
            if (boxLog_.size() < 8 << 20) boxLog_ += t;
            std::string line = trim(*said);
            if (size_t c = line.find_last_of("\r\n"); c != line.npos) line = trim(line.substr(c + 1));
            std::erase_if(line, [](unsigned char c) { return c < 32; });
            show(line);
        });
    }, [ended](int status) { postMain([ended, status] { ended(status); }); }, error, true);
    if (!m->now) { *said = error; boxLog_ += error + "\n"; ended(-1); }
}
void App::lookAtBox(const std::string& name, std::function<void(int status, std::string said, std::string state, Json config)> then) {
    runHere(docker({"inspect", "--type", "container", "--format", "{{json .State.Status}}\n{{json .Config}}", name}), "", "", [then](int status, std::string out) {
        const size_t nl = out.find('\n');
        if (status || nl == out.npos) return then(status ? status : 1, out, "", {});
        then(0, "", Json::parse(out.substr(0, nl)).str(), Json::parse(out.substr(nl + 1)));
    }, 20000, true);
}

void App::chooseContainer() {
    runHere(docker({"ps", "-a", "--format", "{{.Names}}\t{{.Image}}\t{{.State}}\t{{.Status}}"}), "", "", [this, a = alive()](int status, std::string out) {
        if (a.expired()) return;
        if (status) return toast(dockerTrouble(status, out), true);
        pal_.all.clear();
        for (bool running : {true, false})
            for (auto& line : ::split(out, '\n')) {
                auto f = ::split(trim(line), '\t');
                if (f.size() < 4 || (f[2] == "running") != running) continue;
                const std::string name = f[0].substr(0, f[0].find(',')), h = remote::ofContainer(name);
                if (!remote::validHost(h)) continue;
                pal_.all.push_back({name, f[1] + (running ? "" : "   " + lower(f[3])), "", {}, [this, h, name] {
                    connectHost(h, [this, h, name] { const auto& b = boxes_[name]; chooseFolder(h, b.folder == "/" ? "" : b.folder); });
                }, nullptr});
            }
        if (pal_.all.empty()) return toast("There are no containers. \"Containers: Reopen Folder in Container\" makes one for the open folder");
        openPalette(PMode::Places);
        pal_.title = "Attach to a container";
        pal_.other = nullptr;
    }, 20000, true);
}
// Starts it if it is not running, with what the project wants to happen then
void App::startContainer(const std::string& name, std::function<void(bool)> then) {
    lookAtBox(name, [this, name, then, a = alive()](int status, std::string said, std::string state, Json config) {
        if (a.expired()) return;
        if (status) { toast("Cannot connect to " + name + ": " + dockerTrouble(status, said), true); return then(false); }
        const Json made = boxNotes()["made"][name];
        BoxUser b;
        b.folder = config["WorkingDir"].str();
        if (made.isObject()) {
            b.user = made["user"].str();
            for (auto& v : made["variables"].a) b.variables.push_back(v.str());
        } else {
            devbox::Config c;
            devbox::fromImage(c, config["Labels"]["devcontainer.metadata"].str());
            b.user = c.user;
            b.variables = devbox::toolVariables(c, config["Env"]);
        }
        boxes_[name] = b;
        std::vector<BoxStep> steps;
        const bool start = state != "running";
        if (start) steps.push_back({"Starting " + name, docker(made["compose"].boolean() ? Argv{"compose", "-p", name, "start"} : Argv{state == "paused" ? "unpause" : "start", name}), ""});
        auto each = [&](const char* key, const char* title) {
            for (auto& c : devbox::commands(made[key])) steps.push_back({title, docker(devbox::inside(name, b.user, made["workspace"].str(), b.variables, c)), ""});
        };
        if (start || made["fresh"].boolean()) each("start", "Running postStartCommand");
        each("attach", "Running postAttachCommand");
        if (steps.empty()) return then(true);
        runSteps(steps, [this, name, then](bool ok) {
            if (Json m = boxNotes()["made"][name]; ok && m["fresh"].boolean()) { m.set("fresh", false); noteBox("made", name, m); }
            then(ok);
        });
    });
}

void App::offerContainer() {
    if (root_.empty() || remote::is(root_) || devbox::find(root_).empty() || boxNotes()["told"][root_].boolean()) return;
    noteBox("told", root_, true);
    toast("This folder has a dev container. \"Containers: Reopen Folder in Container\" works in it");
}
void App::chooseImage(const std::string& folder) {
    runHere(docker({"images", "--format", "{{.Repository}}:{{.Tag}}"}), "", "", [this, folder, a = alive()](int status, std::string out) {
        if (a.expired()) return;
        if (status) return toast(dockerTrouble(status, out), true);
        pal_.all.clear();
        std::vector<std::string> names;
        auto make = [this, folder](const std::string& image) {
            return [this, folder, image] {
                const std::string dir = folder + "/.devcontainer", file = dir + "/devcontainer.json";
                std::string err;
                if (!isDir(dir) && !sys::makeFolder(dir, err)) return toast("Cannot make " + dir + ": " + err, true);
                if (!sys::saveFile(file, devbox::fresh(nameOf(folder), image), err)) return toast("Cannot save " + file + ": " + err, true);
                refreshTree();
                openPath(file);
                noteBox("told", folder, true);
                toast("Change what you need, save, and use \"Containers: Reopen Folder in Container\"");
            };
        };
        auto offer = [&](const std::string& image, const std::string& detail) {
            if (std::find(names.begin(), names.end(), image) != names.end()) return;
            names.push_back(image);
            pal_.all.push_back({image, detail, "", {}, make(image), nullptr});
        };
        for (auto& l : ::split(out, '\n')) if (std::string i = trim(l); !i.empty() && i.find("<none>") == i.npos) offer(i, "on this computer");
        for (auto& [i, d] : {std::pair{"mcr.microsoft.com/devcontainers/base:debian", "Debian with Git"}, {"mcr.microsoft.com/devcontainers/python:3", "Python"}, {"mcr.microsoft.com/devcontainers/cpp:debian", "C and C++"}}) offer(i, std::string(d) + ", to be downloaded");
        openPalette(PMode::Places);
        pal_.title = "Which image is the container made from? Choose one, or type its name";
        pal_.other = [this, make](const std::string& q) -> std::optional<PItem> {
            const std::string i = trim(q);
            if (i.empty() || i[0] == '-' || i.find_first_of(" \t\"'") != i.npos || std::any_of(pal_.all.begin(), pal_.all.end(), [&](auto& x) { return x.label == i; })) return {};
            return PItem{"Use " + i, "", "", {}, make(i), nullptr};
        };
    }, 20000, true);
}
void App::reopenInContainer(bool again, const std::string& file) {
    if (making_) return toast("A container is being made already. \"Containers: Cancel Building\" stops that");
    const std::string folder = boxFolder(), in = remote::container(remote::host(root_));
    if (folder.empty()) return toast(root_.empty() ? "Open a folder first" : "Dev containers are made for folders of this computer");
    if (!in.empty() && !again) return toast("The folder is open in its container already");
    boxLog_.clear();
    auto files = devbox::find(folder);
    std::string use = file;
    if (use.empty() && !in.empty()) use = boxNotes()["made"][in]["file"].str();  // the one it was made from
    if (use.empty()) {
        if (files.empty()) return chooseImage(folder);
        if (files.size() > 1) {
            pal_.all.clear();
            for (auto& f : files) pal_.all.push_back({f.substr(folder.size() + 1), Json::parse(readTextFile(f))["name"].str(), "", {}, [this, again, f] { reopenInContainer(again, f); }, nullptr});
            openPalette(PMode::Places);
            pal_.title = "Which container?";
            pal_.other = nullptr;
            return;
        }
        use = files[0];
    }
    auto c = std::make_shared<devbox::Config>();
    std::string err;
    if (!devbox::read(use, folder, *c, err)) return toast(err, true);
    // The file comes with the project, and what it says is done: only after the person has seen it, and again after a change
    if (boxNotes()["agreed"][use].str() != c->mark) {
        std::string t = "It is made from " + (!c->compose.empty() ? "the service " + c->service + " in " + nameOf(c->compose[0]) : !c->dockerfile.empty() ? nameOf(c->dockerfile) : c->image) + ", and can change the files in " + relative(folder) + ".";
        auto list = [&](const char* title, const std::vector<std::string>& v, size_t most = 4) {
            if (v.empty()) return;
            t += std::string("\n\n") + title;
            for (size_t i = 0; i < v.size() && i < most; i++) t += "\n" + (v[i].size() > 160 ? v[i].substr(0, prevGrapheme(v[i], 160)) + "\u2026" : v[i]);
            if (v.size() > most) t += "\nand " + std::to_string(v.size() - most) + " more";
        };
        auto lines = [](std::vector<Json> all, bool win) { std::vector<std::string> r; for (auto& j : all) for (auto& x : devbox::commands(j, win)) r.push_back(devbox::readable(x)); return r; };
        list("Runs on this computer, outside the container:", lines({c->initialize}, sys::kWindows), 12);
        list("Runs in the container:", lines({c->onCreate, c->updateContent, c->postCreate, c->postStart, c->postAttach}, false));
        std::vector<std::string> more = c->mounts;
        std::string options;
        for (auto& x : c->runArguments) options += (options.empty() ? "" : " ") + x;
        if (!options.empty()) more.push_back(options);
        list("Asks Docker for:", more, 12);
        list("Nib leaves out:", c->ignored);
        t += "\n\nNib copies its helper (less than 1 MB) into the container. Only go on if you trust this project.";
        asked_ = "Open " + nameOf(folder) + " in its container? " + t;
        if (platform_.confirm("Open " + nameOf(folder) + " in its container?", t, {"Open in Container", "Cancel"}) != 0) return;
        noteBox("agreed", use, c->mark);
    }
    lookAtBox(c->name, [this, c, again, a = alive()](int status, std::string said, std::string, Json config) {
        if (a.expired()) return;
        const bool none = status && lower(said).find("no such") != said.npos;
        if (status && !none) return toast(dockerTrouble(status, said), true);
        if (!none && config["Labels"]["dev.nib.folder"].str() != c->folder) return toast("There is another container called " + c->name + ", which Nib leaves alone", true);
        bool anew = again;
        if (!none && !again && config["Labels"]["dev.nib.mark"].str() != c->mark) {
            const int n = platform_.confirm("Rebuild the container?", "What it is made from has changed since. Rebuilding replaces it: what was installed or saved in it outside the project is lost.", {"Rebuild", "Open As It Is", "Cancel"});
            if (n == 2 || n < 0) return;
            anew = n == 0;
        }
        if (none || anew) return makeContainer(c, !none);
        if (!boxNotes()["made"][c->name]["ready"].boolean()) return finishContainer(c);  // the first time did not get to the end
        openRemote(remote::outer(remote::ofContainer(c->name), boxNotes()["made"][c->name]["workspace"].str()));
    });
}
void App::makeContainer(std::shared_ptr<devbox::Config> c, bool old) {
    const std::string h = remote::ofContainer(c->name);
    if (remote::state(h) != remote::State::Off) { again_.erase(h); remote::disconnect(h); }
    const bool compose = !c->compose.empty();
    std::vector<BoxStep> before;
    for (auto& x : devbox::commands(c->initialize, sys::kWindows)) before.push_back({"Running initializeCommand", x, c->folder});
    const std::string extra = platform_.stateDir() + "/" + c->name + ".yml";
    if (compose) {
        writeTextFile(extra, devbox::composeExtra(*c));
        before.push_back({"Building the container", docker(devbox::composeUp(*c, extra, old)), c->folder});
        return runSteps(before, [this, c](bool ok) { if (ok) finishContainer(c); });
    }
    if (!c->dockerfile.empty()) before.push_back({"Building the image", docker(devbox::build(*c)), c->folder});
    auto label = [this, c, a = alive()](std::function<void(int, std::string)> then) {
        runHere(docker({"image", "inspect", "--format", "{{index .Config.Labels \"devcontainer.metadata\"}}", devbox::builtImage(*c)}), "", "", [a, then](int status, std::string out) { if (!a.expired()) then(status, out); });
    };
    auto start = [this, c, old](const std::string& metadata) {
        devbox::fromImage(*c, metadata);
        std::vector<BoxStep> steps;
        if (old) steps.push_back({"Removing the old container", docker({"rm", "-f", c->name}), ""});
        steps.push_back({"Starting the container", docker(devbox::run(*c)), c->folder});
        runSteps(steps, [this, c](bool ok) { if (ok) finishContainer(c); });
    };
    runSteps(before, [this, c, label, start](bool ok) {
        if (!ok) return;
        label([this, c, label, start](int status, std::string out) {
            if (!status) return start(out);
            runSteps({{"Downloading " + c->image, docker({"pull", c->image}), ""}}, [label, start](bool ok) { if (ok) label([start](int, std::string out) { start(out); }); });
        });
    });
}
// It runs. What it is told to do once, then the connection
void App::finishContainer(std::shared_ptr<devbox::Config> c) {
    lookAtBox(c->name, [this, c, a = alive()](int status, std::string said, std::string state, Json config) {
        if (a.expired()) return;
        if (status) return toast(dockerTrouble(status, said), true);
        devbox::fromImage(*c, config["Labels"]["devcontainer.metadata"].str());
        auto variables = devbox::toolVariables(*c, config["Env"]);
        // The files can belong to somebody else there, and Git would refuse to look at them
        for (auto& v : {std::string("GIT_CONFIG_COUNT=1"), std::string("GIT_CONFIG_KEY_0=safe.directory"), "GIT_CONFIG_VALUE_0=" + c->workspace}) variables.push_back(v);
        Json v = Json::array();
        for (auto& x : variables) v.a.push_back(x);
        Json made = Json::object({{"folder", c->folder}, {"file", c->file}, {"workspace", c->workspace}, {"user", c->user}, {"variables", v}, {"compose", !c->compose.empty()},
                                  {"start", c->postStart}, {"attach", c->postAttach}, {"fresh", true}, {"ready", false}});
        noteBox("made", c->name, made);
        std::vector<BoxStep> steps;
        if (state != "running") steps.push_back({"Starting the container", docker({"start", c->name}), ""});
        for (auto& [j, title] : {std::pair{&c->onCreate, "Running onCreateCommand"}, {&c->updateContent, "Running updateContentCommand"}, {&c->postCreate, "Running postCreateCommand"}})
            for (auto& x : devbox::commands(*j)) steps.push_back({title, docker(devbox::inside(c->name, c->user, c->workspace, variables, x)), ""});
        const std::string path = remote::outer(remote::ofContainer(c->name), c->workspace);
        runSteps(steps, [this, c, made, path](bool ok) mutable {
            if (!ok) return;
            made.set("ready", true);
            noteBox("made", c->name, made);
            openRemote(path);
        });
    });
}
