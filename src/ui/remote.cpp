// Working on other computers over ssh: the way there, choosing a folder, and what is different with files over there.
#include <algorithm>
#include "app.h"
#include "remote.h"
#include "system.h"
#include "text.h"
#include "words.h"

// The names in ~/.ssh/config, without patterns
static std::vector<std::string> configuredHosts() {
    std::vector<std::string> r;
    for (auto& line : split(readTextFile(sys::home() + "/.ssh/config"), '\n')) {
        std::string l = trim(line);
        size_t e = l.find_first_of(" \t=");
        if (e == l.npos || lower(l.substr(0, e)) != "host") continue;
        std::replace(l.begin(), l.end(), '\t', ' ');
        std::replace(l.begin(), l.end(), '=', ' ');
        for (auto& n : split(l.substr(e), ' ')) if (n.find_first_of("*?!\"") == n.npos && remote::validHost(n) && std::find(r.begin(), r.end(), n) == r.end()) r.push_back(n);
    }
    return r;
}
static std::string hostsFile(const Platform& p) { return const_cast<Platform&>(p).stateDir() + "/hosts.json"; }

void App::registerRemote() {
    remote::onChange([this, a = alive()] {
        if (a.expired()) return;
        lastFileCheck_ = 0;
        if (remote::is(root_)) refreshTree();
        touch();
    });
    add("remote.connect", "SSH: Connect to Host\u2026", [this] { chooseHost(); });
    add("remote.openFolder", "SSH: Open Folder on This Host\u2026", [this] {
        if (!remote::is(root_)) return chooseHost();
        chooseFolder(remote::host(root_), "");
    });
    add("container.reconnect", "Containers: Connect Again", [this] { run("remote.reconnect"); });
    add("remote.reconnect", "SSH: Connect Again", [this] { if (remote::is(root_)) connectAgain(remote::host(root_), false); else toast("The open folder is on this computer"); });
    add("remote.disconnect", "SSH: Disconnect", [this] {
        const std::string h = remote::host(root_);
        if (h.empty() || remote::state(h) == remote::State::Off) return toast("Not connected to another computer");
        for (auto& d : docs()) if (remote::host(d->path) == h && !confirmClose(*d)) return;
        layouts_[root_] = layout();
        leaveFolder();
        again_.erase(h);
        remote::disconnect(h);
        toast("Disconnected from " + remote::shown(h));
    });
    add("remote.menu", "", [this] {
        const std::string h = remote::host(root_), box = remote::container(h);
        std::vector<std::pair<std::string, std::string>> items = {{box.empty() ? "Open Folder on This Host\u2026" : "Open Folder in This Container\u2026", "remote.openFolder"}};
        if (box.empty()) items.push_back({"Connect to Another Host\u2026", "remote.connect"});
        else {
            items.push_back({"Attach to Another Container\u2026", "container.attach"});
            if (!boxFolder().empty()) items.insert(items.end(), {{"", ""}, {"Reopen Folder on This Computer", "container.local"}, {"Configure Dev Container", "container.configure"}, {"Rebuild Container", "container.rebuild"}});
            items.push_back({"Stop Container", "container.stop"});
        }
        items.push_back({"", ""});
        if (remote::state(h) != remote::State::On) items.insert(items.begin(), {{"Connect Again", "remote.reconnect"}, {"", ""}});
        items.push_back({"Disconnect", "remote.disconnect"});
        std::vector<std::string> titles;
        for (auto& i : items) titles.push_back(i.first);
        auto life = alive();
        int n = platform_.menu(titles);
        if (!life.expired() && n >= 0 && n < (int)items.size()) run(items[n].second);
    });
}
void App::chooseHost() {
    pal_.all.clear();
    std::vector<std::string> names;
    auto offer = [&](const std::string& h, const std::string& detail) {
        if (std::find(names.begin(), names.end(), h) != names.end()) return;
        names.push_back(h);
        pal_.all.push_back({h, detail, "", {}, [this, h] { connectHost(h, [this, h] { chooseFolder(h, ""); }); }, nullptr});
    };
    Json known = Json::parse(readTextFile(hostsFile(platform_)));
    for (auto& [h, j] : known.o) if (remote::validHost(h)) offer(h, "used before");
    for (auto& h : configuredHosts()) offer(h, "~/.ssh/config");
    openPalette(PMode::Places);
    pal_.title = "Connect over SSH: choose a host, or type user@host";
    pal_.other = [this](const std::string& q) -> std::optional<PItem> {
        std::string h = trim(q);
        if (startsWith(h, "ssh ")) h = trim(h.substr(4));
        if (!remote::validHost(h) || std::any_of(pal_.all.begin(), pal_.all.end(), [&](auto& x) { return x.label == h; })) return {};
        return PItem{"Connect to " + h, "", "", {}, [this, h] { connectHost(h, [this, h] { chooseFolder(h, ""); }); }, nullptr};
    };
}
// The answers of the person to what ssh wants to know
void App::answerRemote(const std::string& host, const remote::Question& q, std::function<void(std::optional<std::string>)> reply) {
    if (q.kind == remote::Question::Install) {
        if (const std::string box = remote::container(host); !box.empty()) {
            // Whoever opened a project in its container was told before
            const bool go = boxNotes()["made"][box].isObject() || platform_.confirm("Put the helper of Nib into " + box + "?", "To show files and start programs there, Nib copies a small program (less than 1 MB) into the folder .nib in the home folder of the container. It runs only while you are connected.", {"Copy and Connect", "Cancel"}) == 0;
            return reply(go ? std::optional<std::string>("yes") : std::nullopt);
        }
        const bool yes = platform_.confirm("Put the helper of Nib on " + host + "?", "To show files and start programs there, Nib copies a small program (less than 1 MB) into the folder .nib in your home folder on that computer, and starts it over SSH. It runs only while you are connected.", {"Copy and Connect", "Cancel"}) == 0;
        return reply(yes ? std::optional<std::string>("yes") : std::nullopt);
    }
    if (q.kind == remote::Question::Confirm) {
        std::string text = q.text.substr(0, q.text.find("Are you sure"));
        const bool yes = platform_.confirm("Is this the right computer?", trim(text) + "\n\nCompare the fingerprint with the one you were given, if you can. SSH remembers it when you go on.", {"Go On", "Cancel"}) == 0;
        return reply(yes ? std::optional<std::string>("yes") : std::nullopt);
    }
    std::string title = trim(q.text);
    for (size_t nl; (nl = title.find('\n')) != title.npos;) title = trim(title.substr(nl + 1));
    prompt(title.empty() ? "Password for " + host : title, "", [reply](const std::string& v) { reply(v); });
    pal_.secret = true;
    pal_.dismissed = [reply] { reply({}); };
}
void App::connectHost(const std::string& host, std::function<void()> then, std::function<void()> otherwise, bool quiet) {
    const std::string box = remote::container(host);
    if (box.empty() || quiet || remote::state(host) == remote::State::On) return reachHost(host, then, otherwise, quiet);
    startContainer(box, [=, this](bool ok) { if (ok) reachHost(host, then, otherwise, quiet); else if (otherwise) otherwise(); });
}
void App::reachHost(const std::string& host, std::function<void()> then, std::function<void()> otherwise, bool quiet) {
    remote::Options o;
    o.quiet = quiet;
    const std::string box = remote::container(host), shown = remote::shown(host);
    o.program = box.empty() ? config_.settings.sshProgram : config_.settings.dockerProgram;
    o.arguments = box.empty() ? config_.settings.sshArguments : config_.settings.dockerArguments;
    if (!box.empty()) { o.user = boxes_[box].user; o.variables = boxes_[box].variables; }
    o.helpers = platform_.resource("helpers");
    o.ask = platform_.commands() + "/nib" + (sys::kWindows ? ".exe" : "");
    Json known = Json::parse(readTextFile(hostsFile(platform_)));
    o.windows = known[host]["system"].str() == "windows";
    auto refused = std::make_shared<bool>(false);
    if (quiet) o.question = [refused](const remote::Question&, std::function<void(std::optional<std::string>)> reply) { *refused = true; reply({}); };
    else o.question = [this, host, a = alive()](const remote::Question& q, std::function<void(std::optional<std::string>)> reply) { if (a.expired()) reply({}); else answerRemote(host, q, reply); };
    o.lost = [this, host, shown, a = alive()] {
        if (a.expired()) return;
        toast("The connection to " + shown + " is gone. What you type is kept here, and Nib tries to connect again", true);
        again_[host] = {now_ + 1};
        if (search_.running) startSearch(true);  // it says why nothing more comes
        touch();
    };
    const bool there = remote::state(host) == remote::State::On;
    if (!there && !quiet) { toast("Connecting to " + shown + " \u2026"); toast_.until = now_ + 600; }
    remote::connect(host, o, [this, host, shown, box, there, then, otherwise, quiet, refused, a = alive()](bool ok, std::string why) {
        if (a.expired()) return;
        if (!there && !quiet) toast_.until = now_;
        touch();
        if (!ok) {
            if (auto it = again_.find(host); it != again_.end() && (*refused || !why.empty())) {
                static const int pauses[] = {1, 2, 5, 10, 20, 30, 60};
                it->second.at = now_ + pauses[std::min<size_t>(++it->second.tries, std::size(pauses) - 1)];
                // Asking again and again for a password could lock the account
                if (*refused || remote::refused(why)) {
                    again_.erase(it);
                    if (quiet) toast("Nib cannot connect to " + shown + " again without asking you. \"" + (box.empty() ? "SSH" : "Containers") + ": Connect Again\" goes on", true);
                }
            }
            if (!why.empty() && !quiet) toast("Cannot connect to " + shown + ": " + why, true);
            if (otherwise) otherwise();
            return;
        }
        again_.erase(host);
        // The hosts of the last time, newest first
        if (box.empty()) {
        Json all = Json::parse(readTextFile(hostsFile(platform_))), now = Json::object({{host, Json::object({{"system", remote::about(host).system}})}});
        for (auto& [h, j] : all.o) if (h != host && now.o.size() < 20) now.set(h, j);
        writeTextFile(hostsFile(platform_), now.dump(1));
        }
        if (then) then();
        if (there) return;
        // What ran for the files over there ended with the last connection
        std::erase_if(crashes_, [&](auto& x) { return startsWith(x.first, remote::outer(host, "") + "/"); });
        for (auto& d : docs()) if (remote::host(d->path) == host && infos_[d.get()].clients.empty()) attach(d);
    });
}
void App::chooseFolder(const std::string& host, const std::string& in) {
    const auto about = remote::about(host);
    const std::string dir = in.empty() ? about.home : in, path = remote::outer(host, dir);
    remote::warm({path}, [this, host, dir, path, home = about.home, a = alive()] {
        if (a.expired()) return;
        if (std::string err; !remote::answers(host, err)) return toast(err, true);
        if (!isDir(path)) return toast("There is no folder " + dir + " on " + remote::shown(host), true);
        pal_.all.clear();
        pal_.all.push_back({"Open this folder", dir, "", {}, [this, path] { openFolder(path); }, nullptr});
        if (!sys::isRoot(path)) pal_.all.push_back({"..", "", "", {}, [this, host, up = remote::inner(dirName(path))] { chooseFolder(host, up); }, nullptr});
        else if (dir != "/") pal_.all.push_back({"..", "other drives", "", {}, [this, host] { chooseFolder(host, "/"); }, nullptr});
        auto all = listDir(path);
        for (bool hidden : {false, true}) for (auto& f : all) if (f.dir && (f.name[0] == '.') == hidden) pal_.all.push_back({f.name, "", "", {}, [this, host, to = remote::inner(path + "/" + f.name)] { chooseFolder(host, to); }, nullptr});
        openPalette(PMode::Places);
        pal_.title = "Folder on " + remote::shown(host) + ": " + dir;
        pal_.other = [this, host, home](const std::string& q) -> std::optional<PItem> {
            std::string p = trim(q);
            if (p == "~" || startsWith(p, "~/")) p = home + p.substr(1);
            if (!startsWith(p, "/") && !(p.size() > 2 && p[1] == ':')) return {};
            std::replace(p.begin(), p.end(), '\\', '/');
            return PItem{"Go to " + p, "", "", {}, [this, host, p] { chooseFolder(host, p); }, nullptr};
        };
    });
}
std::vector<std::string> App::openOn(const std::string& host) {
    std::vector<std::string> r;
    if (remote::host(root_) == host) r.push_back(root_);
    for (auto& d : docs()) if (remote::host(d->path) == host) r.push_back(d->path);
    for (auto& e : tree_.expanded) if (remote::host(e) == host) r.push_back(e);
    return r;
}
void App::connectAgain(const std::string& host, bool quiet) {
    if (auto it = again_.find(host); it != again_.end()) {
        if (remote::state(host) == remote::State::On || openOn(host).empty()) { again_.erase(it); if (quiet) return; }
        else it->second.at = now_ + 90;  // until this attempt has ended
    }
    connectHost(host, [this, host, a = alive()] {
        auto want = openOn(host);
        if (remote::host(root_) == host) for (auto* f : {"/.nib", "/.nib/settings.json", "/.editorconfig", "/.vscode"}) want.push_back(root_ + f);
        remote::warm(want, [this, host, a] {
            std::string why;
            if (a.expired() || !remote::answers(host, why)) return;
            lastFileCheck_ = 0;
            if (remote::host(root_) == host) {
                eachHost([&](auto& h) { h.folder(root_); });
                reindex();
                refreshTree();
            }
            toast("Connected to " + remote::shown(host) + " again");
        });
    }, nullptr, quiet);
}
void App::openAddress(const std::string& path) {
    const std::string h = remote::host(path);
    const int turn = ++remoteTurn_;
    connectHost(h, [this, h, path, turn, a = alive()] {
        std::string in = remote::inner(path);
        if (turn != remoteTurn_) return;  // another folder was opened in the meantime
        if (in == "/?") return chooseFolder(h, "");
        if (in == "/~" || startsWith(in, "/~/")) in = remote::about(h).home + in.substr(2);
        const std::string p = remote::outer(h, in);
        std::vector<std::string> want = {p};
        for (std::string s = p; want.size() < 3;) {  // it may end with a line and a column
            size_t c = s.rfind(':');
            if (c == s.npos || c + 1 >= s.size() || s.find_first_not_of("0123456789", c + 1) != s.npos) break;
            s.resize(c);
            want.push_back(s);
        }
        remote::warm(want, [this, h, in, p, want, turn, a] {
            if (a.expired() || turn != remoteTurn_) return;
            if (std::string why; !remote::answers(h, why)) return toast(why, true);
            if (isDir(p)) openFolder(p);
            else if (std::any_of(want.begin(), want.end(), [](auto& w) { return fileExists(w); })) openPath(p, true);
            else toast("There is no " + in + " on " + remote::shown(h), true);
        });
    });
}
// Everything the folder needs to open is fetched first, so that the window goes on in the meantime.
void App::openRemote(const std::string& path, std::function<void()> then, std::function<void()> otherwise) {
    const std::string h = remote::host(path);
    const int turn = ++remoteTurn_;
    if (!then) then = [this, path] { openFolder(path, true); };
    connectHost(h, [this, path, h, turn, then, otherwise, a = alive()] {
        std::vector<std::string> want = {path, path + "/.nib", path + "/.nib/settings.json", path + "/.editorconfig", path + "/.vscode"};
        if (auto l = layouts_.find(path); l != layouts_.end())
            for (auto& p : l->second["panes"].a) for (auto& t : p["tabs"].a) if (remote::host(t["path"].str()) == h) want.push_back(t["path"].str());
        for (auto& d : docs()) if (remote::host(d->path) == h) want.push_back(d->path);
        for (auto& e : tree_.expanded) if (remote::host(e) == h) want.push_back(e);
        remote::warm(want, [this, path, h, turn, then, otherwise, a] {
            if (a.expired()) return;
            if (turn != remoteTurn_) { if (otherwise) otherwise(); return; }  // another folder was opened in the meantime
            std::string err;
            if (!remote::answers(h, err)) { toast(err, true); if (otherwise) otherwise(); return; }
            if (!isDir(path)) { toast("There is no folder " + remote::inner(path) + " on " + remote::shown(h), true); if (otherwise) otherwise(); return; }
            then();
        });
    }, otherwise);
}
// The folder of the last time, once the other computer answers. Until then its unsaved changes wait.
void App::resumeRemote(const Json& session, std::vector<Unsaved::Item> items) {
    heldItems_ = std::move(items);
    heldRoot_ = session["root"].str();
    auto after = [this](bool) {
        heldRoot_.clear();
        auto items = std::move(heldItems_);
        heldItems_.clear();
        restoreUnsaved(std::move(items));
        updateTitle();
    };
    openRemote(heldRoot_, [this, session, after] {
        const std::string root = heldRoot_;
        openFolder(root, true);
        tree_.open = session["tree"].boolean() || !pane().front();
        sideOn_ = session["panel"].str();
        if (!side()) sideOn_.clear();
        after(true);
    }, [after] { after(false); });
}
void App::leaveFolder() {
    auto open = docs();
    panes_.assign(1, {});
    grid_.row(1);
    activePane_ = 0;
    for (auto& d : open) release(d);
    root_.clear();
    eachHost([&](auto& h) { h.folder(""); });
    tree_.expanded.clear();
    tree_.rows.clear();
    tree_.open = false;
    files_.clear();
    recent_.clear();
    sideOn_.clear();
    reloadConfig();
    focus_ = Focus::Editor;
    updateTitle();
    touch();
}
// To the trash of the computer it is on. Where that is not possible, it can be deleted for good, but not without asking.
bool App::trash(const std::string& path) {
    if (!remote::is(path)) return platform_.trash(path);
    std::string why, err;
    if (remote::change("trash", path, "", why)) return true;
    if (!remote::answers(remote::host(path), err)) return false;
    if (platform_.confirm("Delete " + nameOf(path) + " for good?", "It cannot go to the trash on " + remote::shown(remote::host(path)) + " (" + why + "). This cannot be undone.", {"Delete for Good", "Cancel"}) != 0) return false;
    if (remote::erase(path, err)) return true;
    toast(err, true);
    return false;
}
