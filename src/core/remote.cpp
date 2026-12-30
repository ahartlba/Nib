#include "remote.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>
#include <utility>
#include "project.h"
#include "text.h"
#include "wire.h"

namespace remote {
static const std::string kMark = "nib-ssh://";
constexpr double kPatience = 8;  // seconds without a sign of life. The helper gives one every two

bool is(const std::string& p) { return p.size() > kMark.size() && startsWith(p, kMark); }
std::string host(const std::string& p) { return is(p) ? p.substr(kMark.size(), p.find('/', kMark.size()) - kMark.size()) : ""; }
static bool drive(const std::string& p, size_t at) { return p.size() >= at + 2 && isalpha((unsigned char)p[at]) && p[at + 1] == ':' && (p.size() == at + 2 || p[at + 2] == '/'); }
std::string inner(const std::string& p) {
    if (!is(p)) return p;
    size_t s = p.find('/', kMark.size());
    if (s == p.npos) return "/";
    std::string r = p.substr(s);
    for (size_t i = 0; (i = r.find("//", i)) != r.npos;) r.erase(i, 1);
    if (drive(r, 1)) { r.erase(0, 1); if (r.size() == 2) r += '/'; else if (r.size() > 3 && r.back() == '/') r.pop_back(); }
    else if (r.size() > 1 && r.back() == '/') r.pop_back();
    return r;
}
std::string outer(const std::string& h, const std::string& path) {
    std::string r = kMark + h + (startsWith(path, "/") ? "" : "/") + path;
    while (r.back() == '/') r.pop_back();
    return r;
}
static const std::string kContainer = "container=";  // no host of ssh can be called that
std::string container(const std::string& h) { return startsWith(h, kContainer) ? h.substr(kContainer.size()) : ""; }
std::string ofContainer(const std::string& name) { return kContainer + name; }
std::string shown(const std::string& h) { auto c = container(h); return c.empty() ? h : c; }
static std::string shownHost(const std::string& path) { return shown(host(path)); }
bool validHost(const std::string& h) {
    if (startsWith(h, kContainer)) {
        const std::string c = h.substr(kContainer.size());
        return !c.empty() && c.size() < 200 && isalnum((unsigned char)c[0]) && std::all_of(c.begin(), c.end(), [](unsigned char x) { return isalnum(x) || x == '_' || x == '.' || x == '-'; });
    }
    if (h.empty() || h.size() > 255 || h[0] == '-' || h.find("@-") != h.npos) return false;
    return std::all_of(h.begin(), h.end(), [](unsigned char c) { return isalnum(c) || strchr("._-@:%[]\\", c); }) && h.find('\0') == h.npos;
}

std::string typedAddress(const std::string& text) {
    std::string t = trim(text), h, p;
    bool given;
    if (startsWith(t, "ssh://")) {
        size_t s = t.find('/', 6);
        given = s != t.npos && s + 1 < t.size();
        h = t.substr(6, s == t.npos ? s : s - 6);
        p = given ? t.substr(s) : "";
    } else {
        size_t b = t.find('['), from = b == t.npos ? 0 : t.find(']', b);
        if (from == t.npos) return "";
        size_t c = t.find(':', from);
        if (c != t.npos) {  // digits are a port
            size_t e = t.find_first_not_of("0123456789", c + 1);
            if (e == t.npos && c + 1 < t.size()) c = t.npos;
            else if (e != t.npos && e > c + 1 && t[e] == ':') c = e;
        }
        given = c != t.npos;
        h = t.substr(0, c);
        p = given ? t.substr(c + 1) : "";
    }
    if (!validHost(h)) return "";
    if (!given) return kMark + h + "/?";
    if (drive(p, 0) || (p.size() > 2 && p[1] == ':' && p[2] == '\\')) std::replace(p.begin(), p.end(), '\\', '/');
    else if (p[0] != '/') p = p == "~" || startsWith(p, "~/") ? "/" + p : "/~/" + p;
    return outer(h, p);
}

using Clock = std::chrono::steady_clock;
namespace {
struct Known {  // of one folder
    bool there = false;
    std::map<std::string, std::pair<char, std::optional<sys::FileInfo>>> names;
    unsigned used = 0;
};
struct Text { long long size, modified; std::string text; };
struct Stream { Output out; std::function<void(int, const std::string&)> exited; bool shell = false; };
struct Answer { bool done = false; Frame frame; };

struct Link : std::enable_shared_from_this<Link> {
    std::string host;
    Options o;
    std::function<void(bool, std::string)> done;
    std::mutex m;
    std::condition_variable cv;
    State state = State::Connecting;
    enum Step { Shell, Want, Sending, Greeting, Talking } step = Shell;
    std::string heard, helper, folder;  // folder: for what ssh says and asks
    std::shared_ptr<Process> ssh;
    std::map<std::string, std::string> answers, earlier;  // to what ssh asked, until there is a connection. earlier: to the first ssh of two
    About about;
    bool loose = false, windows = false, told = false, old = false;  // loose: README and readme are the same there. old: ssh asks only in terminals
    FrameReader reader;
    Clock::time_point last = Clock::now();
    int next = 0;
    std::map<int, Answer*> waiting;
    std::map<int, std::function<void(Frame)>> later;
    std::map<int, std::shared_ptr<Stream>> streams;
    std::map<std::string, Known> folders;
    std::map<std::string, std::string> real;
    std::map<std::string, Text> texts;
    struct { std::string key; int number = 0; std::vector<std::string> files; } listed;  // the files of the open folder
    std::vector<std::string> excluded;
    size_t textBytes = 0;
    unsigned clock = 0;

    bool on() { return state == State::On && std::chrono::duration<double>(Clock::now() - last).count() < kPatience; }
    void send(const Json& head, std::string_view data = {}) { if (ssh) ssh->write(packFrame(head, data)); }
    std::string why() { return state == State::On ? shown(host) + " does not answer" : "not connected to " + shown(host); }
    bool ask(Json head, std::string_view data, Frame& got, std::string& error);
    void askLater(Json head, std::string_view data, std::function<void(Frame)> f);
    const Known* open(const std::string& folder, std::unique_lock<std::mutex>& l, bool again, std::string* error = nullptr);
    void learn(const std::string& folder, const Json& j);
    void received(const char* p, size_t n);
    void talk(const char* p, size_t n);
    void take(Frame f);
    void ended(int status);
    void finish(bool ok, const std::string& why);
    void begin();
    void start(const std::vector<std::string>& argv);
    void install(const std::string& name);
    void listen();
};
std::mutex all;
std::map<std::string, std::shared_ptr<Link>> links, attempts;  // attempts: until they are connected
std::function<void()> changed;
std::atomic<bool> changeKnown{false};

// The folders with the questions of ssh. Those that are still there when Nib ends go with it.
bool clear(const std::string& folder) {
    for (auto& e : sys::here::entries(folder)) sys::here::removeFile(folder + "/" + e.name);
    sys::here::removeEmptyFolder(folder);
    return !sys::here::fileInfo(folder);
}
struct Left { std::mutex m; std::vector<std::string> folders; };
Left& left() {
    static Left* l = [] {  // never destroyed, because threads that are still running use it
        std::atexit([] { std::lock_guard g(left().m); for (auto& f : left().folders) clear(f); });
        return new Left;
    }();
    return *l;
}

std::shared_ptr<Link> find(const std::string& host) {
    std::lock_guard g(all);
    auto it = links.find(host);
    return it == links.end() ? nullptr : it->second;
}
std::shared_ptr<Link> attempt(const std::string& host) {
    std::lock_guard g(all);
    auto it = attempts.find(host);
    return it == attempts.end() ? nullptr : it->second;
}
std::shared_ptr<Link> linkOf(const std::string& path) { return find(host(path)); }
void tellChange() {  // once for many
    if (changeKnown.exchange(true)) return;
    postMain([] { changeKnown = false; if (changed) changed(); });
}
long long number(const Json& j) { return atoll(j.str().c_str()); }

bool Link::ask(Json head, std::string_view data, Frame& got, std::string& error) {
    Answer a;
    std::unique_lock l(m);
    if (!on()) { error = why(); return false; }
    const int id = ++next;
    head.set("id", id);
    waiting[id] = &a;
    send(head, data);
    while (!a.done && on()) cv.wait_for(l, std::chrono::milliseconds(200));
    waiting.erase(id);
    if (!a.done) { error = why(); return false; }
    got = std::move(a.frame);
    if (got.head.find("error")) { error = got.head["error"].str(); return false; }
    return true;
}
void Link::askLater(Json head, std::string_view data, std::function<void(Frame)> f) {
    std::unique_lock l(m);
    if (state != State::On) { Json e = Json::object({{"error", why()}}); l.unlock(); f({e, ""}); return; }
    const int id = ++next;
    head.set("id", id);
    later[id] = std::move(f);
    send(head, data);
}
void Link::learn(const std::string& folder, const Json& j) {
    Known k;
    k.there = j["there"].boolean();
    k.used = ++clock;
    for (auto& e : j["list"].a) {
        if (e.a.size() < 5) continue;
        std::optional<sys::FileInfo> f;
        if (std::string t = e.a[2].str(); t != "-") f = sys::FileInfo{t == "d", t == "r", number(e.a[3]), number(e.a[4])};
        k.names[e.a[0].str()] = {e.a[1].str("o")[0], f};
    }
    folders[folder] = std::move(k);
    real.clear();
    if (folders.size() > 400) {  // the one that was not looked at for the longest time
        auto old = std::min_element(folders.begin(), folders.end(), [](auto& a, auto& b) { return a.second.used < b.second.used; });
        send(Json::object({{"op", "forget"}, {"path", old->first}}));
        folders.erase(old);
    }
}
const Known* Link::open(const std::string& folder, std::unique_lock<std::mutex>& l, bool again, std::string* error) {
    if (auto it = folders.find(folder); it != folders.end() && !again) { it->second.used = ++clock; return &it->second; }
    l.unlock();
    Frame f;
    std::string e;
    const bool ok = ask(Json::object({{"op", "look"}, {"path", folder}}), {}, f, e);
    l.lock();
    if (!ok) { if (error) *error = e; return nullptr; }
    auto it = folders.find(folder);  // learnt when the answer came in
    return it == folders.end() ? nullptr : &it->second;
}

// ---------------------------------------------------------------- the way there

// Which system it is, and whether the helper is there already. One line without quotes of this kind and without
// exclamation marks, because the usual shell of the person reads it first, and that can be any.
const char* kBegin =
    "exec sh -c 'exec 2>&1; echo \"NIB-SHELL $(uname -sm)\"; read -r n || exit 1; d=\"$HOME/.nib/helper\"; f=\"$d/$n\"; "
    "if [ -x \"$f\" ]; then echo NIB-HAVE; else echo NIB-NEED; read -r s || exit 1; "
    "mkdir -p \"$d\" && chmod 700 \"$HOME/.nib\" \"$d\" && head -c \"$s\" > \"$f.$$\" && [ \"$(wc -c < \"$f.$$\")\" -eq \"$s\" ] && chmod 700 \"$f.$$\" && mv \"$f.$$\" \"$f\" || { rm -f \"$f.$$\"; exit 1; }; fi; "
    "exec \"$f\" serve 2>/dev/null'";
// The same for Windows, where cmd or PowerShell reads the line
const char* kBeginWindows = R"PS($ErrorActionPreference='Stop'
$ProgressPreference='SilentlyContinue'
$i=[Console]::OpenStandardInput()
$o=[Console]::OpenStandardOutput()
function Say($t){$b=[Text.Encoding]::UTF8.GetBytes($t+"`n");$o.Write($b,0,$b.Length);$o.Flush()}
function Line{$l=New-Object Collections.Generic.List[byte];while($true){$c=$i.ReadByte();if($c -lt 0){exit 1};if($c -eq 10){break};$l.Add($c)};[Text.Encoding]::UTF8.GetString($l.ToArray())}
try{
Say "NIB-SHELL Windows $env:PROCESSOR_ARCHITECTURE"
$n=Line;$d=Join-Path $env:USERPROFILE '.nib\helper';$f=Join-Path $d $n
if(Test-Path -LiteralPath $f){Say 'NIB-HAVE'}else{
Say 'NIB-NEED';[long]$s=Line
[void][IO.Directory]::CreateDirectory($d);$t="$f.$PID";$w=[IO.File]::Create($t);$b=New-Object byte[] 65536
while($s -gt 0){$k=$i.Read($b,0,[int][Math]::Min([long]$b.Length,$s));if($k -le 0){$w.Close();[IO.File]::Delete($t);exit 1};$w.Write($b,0,$k);$s-=$k}
$w.Close();[IO.File]::Move($t,$f)}
$p=New-Object Diagnostics.ProcessStartInfo;$p.FileName=$f;$p.Arguments='serve';$p.UseShellExecute=$false
$q=[Diagnostics.Process]::Start($p);$q.WaitForExit();exit $q.ExitCode
}catch{Say "$_";exit 1}
)PS";
std::string base64(const std::string& s) {
    static const char* set = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string r;
    for (size_t i = 0; i < s.size(); i += 3) {
        uint32_t n = (uint32_t)(unsigned char)s[i] << 16;
        if (i + 1 < s.size()) n |= (uint32_t)(unsigned char)s[i + 1] << 8;
        if (i + 2 < s.size()) n |= (unsigned char)s[i + 2];
        r += set[n >> 18]; r += set[n >> 12 & 63]; r += i + 1 < s.size() ? set[n >> 6 & 63] : '='; r += i + 2 < s.size() ? set[n & 63] : '=';
    }
    return r;
}
std::string beginWindows() {
    std::string wide;
    for (const char* p = kBeginWindows; *p; p++) { wide += *p; wide += '\0'; }
    return "powershell -NoProfile -NonInteractive -ExecutionPolicy Bypass -EncodedCommand " + base64(wide);
}
std::string helperFor(const std::string& uname) {  // the file in the folder with the helpers, or ""
    auto w = split(uname, ' ');
    std::string s = w[0], c = w.size() > 1 ? lower(w.back()) : "";
    if (c == "amd64") c = "x86_64";
    if (c == "arm64") c = "aarch64";
    if (startsWith(s, "MINGW") || startsWith(s, "MSYS") || startsWith(s, "CYGWIN")) { s = "Windows"; c = "x86_64"; }
    if (s == "Windows") return c == "x86_64" || c == "aarch64" ? "windows-x86_64.exe" : "";  // Windows on ARM runs these too
    if (c != "x86_64" && c != "aarch64") return "";
    return s == "Linux" ? "linux-" + c : s == "Darwin" ? "macos-" + c : "";
}
}
bool refused(const std::string& why) {
    for (auto* s : {"Permission denied", "verification failed", "authentication failures", "is not running", "No such container", "no such container", "is paused"}) if (why.find(s) != why.npos) return true;
    return false;
}

void Link::begin() {
    std::vector<std::string> argv;
    const std::string box = container(host);
    if (!box.empty()) {
        argv.push_back(o.program);
        argv.insert(argv.end(), o.arguments.begin(), o.arguments.end());
        argv.insert(argv.end(), {"exec", "-i"});
        if (!o.user.empty()) argv.insert(argv.end(), {"-u", o.user});
        for (auto& v : o.variables) argv.insert(argv.end(), {"-e", v});
        argv.insert(argv.end(), {box, "sh", "-c", kBegin});
        return start(argv);
    }
    // Without a terminal ssh asks through a program
    if (!o.ask.empty()) argv = {"NIB_ASK=" + folder, "SSH_ASKPASS=" + o.ask, "SSH_ASKPASS_REQUIRE=force"};
    if (!o.ask.empty() && sys::kWindows) argv.push_back("DISPLAY=:0");  // the one older versions go by
    argv.push_back(o.program);
    argv.insert(argv.end(), o.arguments.begin(), o.arguments.end());
    if (o.quiet || old) argv.insert(argv.end(), {"-o", "BatchMode=yes"});
    for (auto* x : {"ServerAliveInterval=5", "ServerAliveCountMax=3", "ConnectTimeout=20", "RemoteCommand=none", "ClearAllForwardings=yes", "EscapeChar=none", "LogLevel=INFO"}) { argv.push_back("-o"); argv.push_back(x); }
    argv.insert(argv.end(), {"-T", "-E", folder + "/log"});
    std::string name = host;
    if (size_t c = name.rfind(':'); c != name.npos && c + 1 < name.size() && name.find_first_not_of("0123456789", c + 1) == name.npos && (name.find(':') == c || name[c - 1] == ']')) {
        argv.insert(argv.end(), {"-p", name.substr(c + 1)});
        name.resize(c);
    }
    std::erase_if(name, [](char c) { return c == '[' || c == ']'; });
    argv.insert(argv.end(), {"--", name, windows ? beginWindows() : kBegin});
    start(argv);
}
void Link::start(const std::vector<std::string>& argv) {
    const bool box = !container(host).empty();
    step = Shell;
    heard.clear();
    std::weak_ptr<Link> weak = weak_from_this();
    std::string error;
    std::unique_lock l(m);  // what it says has to wait until there is a way to answer
    if (told) return;  // called off in the meantime
    auto p = Process::startHere(argv, "", [weak](const char* s, size_t n) { if (auto l = weak.lock()) l->received(s, n); }, [weak](int status) { if (auto l = weak.lock()) l->ended(status); }, error, box);
    if (p) { ssh = p; return; }
    l.unlock();
    if (box) return finish(false, error);
    finish(false, "ssh cannot be started: " + error + (sys::kWindows && o.program == "ssh" ? ". It is the optional feature \"OpenSSH Client\" in the settings of Windows" : ""));
}
void Link::received(const char* p, size_t n) {
    {
        std::lock_guard g(m);
        last = Clock::now();
    }
    if (step == Talking) return talk(p, n);
    heard.append(p, n);
    // Greetings of the shell can come before every one of these
    auto line = [&](const std::string& mark, std::string& rest) {
        size_t a = startsWith(heard, mark) ? 0 : heard.find("\n" + mark);
        if (a == heard.npos) return false;
        a += heard[a] == '\n';
        size_t e = heard.find('\n', a);
        if (e == heard.npos) return false;
        rest = trim(heard.substr(a + mark.size(), e - a - mark.size()));
        heard.erase(0, e + 1);
        return true;
    };
    std::string rest;
    if (step == Shell && line("NIB-SHELL ", rest)) {
        const std::string name = helperFor(rest);
        if (name.empty()) return finish(false, "Nib has no helper for " + rest);
        helper = o.helpers + "/" + name;
        std::string bytes, error;
        if (!sys::here::readFile(helper, bytes, error)) return finish(false, "This build of Nib has no helper for " + rest);
        uint64_t h = 14695981039346656037u;  // FNV-1a, so that every version has its own
        for (unsigned char c : bytes) h = (h ^ c) * 1099511628211u;
        char hex[17];
        snprintf(hex, sizeof hex, "%016llx", (unsigned long long)h);
        step = Want;
        std::lock_guard g(m);
        if (ssh) ssh->write("nib-" + std::string(hex) + (endsWith(name, ".exe") ? ".exe" : "") + "\n");
    }
    if (step == Want) {
        if (line("NIB-HAVE", rest)) step = Greeting;
        else if (line("NIB-NEED", rest)) { step = Sending; install(helper); }
    }
    if (step == Sending || step == Greeting) {
        size_t a = heard.find(kWireHello);
        if (a == heard.npos) return;
        std::string more = heard.substr(a + strlen(kWireHello));
        heard.clear();
        step = Talking;
        talk(more.data(), more.size());
    }
}
void Link::install(const std::string& file) {
    auto self = shared_from_this();
    auto go = [self, file](std::optional<std::string> yes) {
        if (!yes) return self->finish(false, "");
        std::string bytes, error;
        if (!sys::here::readFile(file, bytes, error)) return self->finish(false, "Cannot read " + file + ": " + error);
        std::lock_guard g(self->m);
        if (self->ssh) self->ssh->write(std::to_string(bytes.size()) + "\n" + bytes);
    };
    postMain([self, go] {
        if (self->o.question) self->o.question({Question::Install, self->host}, go); else go("yes");
    });
}
// What ssh asks for, a password or whether the host is the right one, arrives in the folder
void Link::listen() {
    std::thread([self = shared_from_this()] {
        std::vector<std::string> seen;
        while (true) {
            {
                std::unique_lock l(self->m);
                self->cv.wait_for(l, std::chrono::milliseconds(100), [&] { return self->told; });
                if (self->told) break;
            }
            for (auto& e : sys::here::entries(self->folder)) {
                if (!endsWith(e.name, ".ask") || std::find(seen.begin(), seen.end(), e.name) != seen.end()) continue;
                seen.push_back(e.name);
                std::string text, error, file = self->folder + "/" + e.name;
                if (!sys::here::readFile(file, text, error)) continue;
                Json j = Json::parse(text);
                {
                    // Only the first ssh shows that it is Windows over there. The second one is not told by asking again
                    std::unique_lock l(self->m);
                    if (auto a = self->earlier.find(j["text"].str()); a != self->earlier.end()) {
                        const std::string again = a->second;
                        self->earlier.erase(a);  // if it asks once more, it was a code that is good for one time
                        l.unlock();
                        sys::tellSecret(file.substr(0, file.size() - 4), "+" + again);
                        continue;
                    }
                }
                Question q{j["confirm"].boolean() ? Question::Confirm : Question::Secret, j["text"].str()};
                postMain([self, q, file] {
                    auto reply = [self, q, file](std::optional<std::string> a) {
                        if (a) { std::lock_guard g(self->m); if (!self->told) self->answers[q.text] = *a; }
                        sys::tellSecret(file.substr(0, file.size() - 4), a ? "+" + *a : "-");
                    };
                    if (self->o.question) self->o.question(q, reply); else reply({});
                });
            }
        }
        // The helper of ssh sees that the folder is gone, and ends. Until ssh has ended as well, it can still write something there
        for (int i = 0; i < 40 && !clear(self->folder); i++) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        std::lock_guard g(left().m);
        std::erase(left().folders, self->folder);
    }).detach();
}
void Link::finish(bool ok, const std::string& why) {
    std::shared_ptr<Process> gone;
    std::shared_ptr<Link> before;
    {
        std::scoped_lock g(all, m);
        if (told) return;
        told = true;
        answers.clear();
        earlier.clear();
        if (auto it = attempts.find(host); it != attempts.end() && it->second.get() == this) attempts.erase(it);
        if (ok) before = std::exchange(links[host], shared_from_this());
        state = ok ? State::On : State::Off;
        if (!ok) gone.swap(ssh);
    }
    cv.notify_all();
    if (gone) gone->kill();
    postMain([self = shared_from_this(), ok, why] {
        if (auto f = std::move(self->done)) f(ok, why);
    });
    if (gone || before) postMain([gone, before] {});  // not from its own thread
}
void Link::ended(int status) {
    if (step != Talking) {
        // Where sh is not known, it may be Windows. ssh itself ends with 255
        const bool box = !container(host).empty(), own = box || status == 255 || status == 255 << 8;
        std::string log, error, said;
        if (!box) sys::here::readFile(folder + "/log", log, error);
        bool again;
        { std::lock_guard g(m); again = step == Shell && !own && !told && !o.windows && !windows; if (again) { windows = true; earlier.swap(answers); } }
        if (again) return begin();
        if (step == Sending || step == Greeting || box) said = trim(heard);
        if (box && said.find("executable file not found") != said.npos) said = "there is no shell in this container, which Nib needs to start its helper";
        for (auto& l : split(log, '\n')) {
            std::string t = trim(l);
            if (t.empty() || t[0] == '@' || startsWith(t, "Warning: Permanently added")) continue;
            said += (said.empty() ? "" : " ") + t;
        }
        if (said.size() > 400) said = said.substr(said.size() - 400);
        if (old && refused(said)) said += " This ssh is older than 8.4 and asks only in terminals. Connect once in a terminal, use a key that ssh-agent knows, or install a newer one";
        return finish(false, said.empty() ? std::string(box ? o.program : "ssh") + " ended without saying why" : said);
    }
    std::map<int, std::function<void(Frame)>> l;
    std::map<int, std::shared_ptr<Stream>> s;
    bool lost;
    {
        std::lock_guard g(m);
        lost = state == State::On;
        if (lost) state = State::Lost;
        l.swap(later);
        s.swap(streams);
    }
    cv.notify_all();
    for (auto& [id, f] : l) f({Json::object({{"error", "the connection to " + shown(host) + " ended"}}), ""});
    for (auto& [id, x] : s) if (x->exited) x->exited(-1, "");
    if (lost) postMain([self = shared_from_this()] { if (self->o.lost) self->o.lost(); });
}
void Link::talk(const char* p, size_t n) {
    std::vector<Frame> got;
    if (!reader.feed(p, n, got)) { std::lock_guard g(m); if (ssh) ssh->kill(); return; }
    for (auto& f : got) take(std::move(f));
}
void Link::take(Frame f) {
    const Json& h = f.head;
    if (h.find("re")) {
        const int id = h["re"].integer();
        std::function<void(Frame)> then;
        {
            std::lock_guard g(m);
            if (h.find("list")) learn(h["path"].str(), h);  // here, or it could replace something newer
            if (auto it = waiting.find(id); it != waiting.end()) { it->second->frame = std::move(f); it->second->done = true; }
            else if (auto k = later.find(id); k != later.end()) { then = std::move(k->second); later.erase(k); }
        }
        cv.notify_all();
        if (then) then(std::move(f));
        return;
    }
    const std::string ev = h["ev"].str();
    if (ev == "hello") {
        {
            std::lock_guard g(m);
            about = {h["system"].str(), h["home"].str(), h["user"].str(), h["shell"].str()};
            loose = h["loose"].boolean();
        }
        finish(true, "");
    }
    else if (ev == "folder") {
        { std::lock_guard g(m); if (folders.count(h["path"].str())) learn(h["path"].str(), h); }
        tellChange();
    }
    else if (ev == "out" || ev == "exit") {
        const int of = h["of"].integer();
        std::shared_ptr<Stream> s;
        {
            std::lock_guard g(m);
            auto it = streams.find(of);
            if (it == streams.end()) return;
            s = it->second;
            if (ev == "exit") streams.erase(it);
        }
        if (ev == "exit") { if (s->exited) s->exited(h["status"].integer(), h["error"].str()); return; }
        s->out(f.data.data(), f.data.size());
        if (s->shell) { std::lock_guard g(m); send(Json::object({{"op", "shown"}, {"of", of}, {"n", (int)f.data.size()}})); }
    }
}

State state(const std::string& h) {
    State s = State::Off;
    if (auto l = find(h)) { std::lock_guard g(l->m); s = l->state; }
    return s != State::On && attempt(h) ? State::Connecting : s;
}
About about(const std::string& h) { auto l = find(h); if (!l) return {}; std::lock_guard g(l->m); return l->about; }
void connect(const std::string& h, Options o, std::function<void(bool, std::string)> done) {
    if (!validHost(h)) return done(false, "\"" + h + "\" is not the name of a host");
    if (auto old = find(h)) {
        std::unique_lock l(old->m);
        if (old->state == State::On) { l.unlock(); return done(true, ""); }
    }
    if (auto other = attempt(h)) {
        if (!other->o.quiet || o.quiet) return done(false, "");
        other->finish(false, "");
    }
    auto l = std::make_shared<Link>();
    l->host = h;
    l->windows = o.windows;
    l->o = std::move(o);
    l->done = std::move(done);
    if (!container(h).empty()) {  // nothing asks anything on the way there
        { std::lock_guard g(all); attempts[h] = l; }
        return l->begin();
    }
    l->folder = sys::tempFolder("nib-ssh");
    if (l->folder.empty()) return l->done(false, "there is no folder for temporary files");
    { std::lock_guard g(left().m); left().folders.push_back(l->folder); }
    { std::lock_guard g(all); attempts[h] = l; }
    l->listen();
    if (l->o.quiet || l->o.ask.empty()) return l->begin();
    // Before 8.4 ssh asked in the terminal, even in one that nobody sees, and waited there forever
    std::vector<std::string> argv = {l->o.program};
    argv.insert(argv.end(), l->o.arguments.begin(), l->o.arguments.end());
    argv.push_back("-V");
    runHere(argv, "", "", [l](int, std::string said) {
        const size_t at = said.find("OpenSSH_");
        const size_t n = at == said.npos ? at : said.find_first_of("0123456789", at);
        int major = 0, minor = 0;
        l->old = n != said.npos && sscanf(said.c_str() + n, "%d.%d", &major, &minor) == 2 && (major < 8 || (major == 8 && minor < 4));
        l->begin();
    }, 5000, true);
}
void disconnect(const std::string& h) {
    if (auto l = attempt(h)) l->finish(false, "");
    std::shared_ptr<Link> l;
    {
        std::lock_guard g(all);
        auto it = links.find(h);
        if (it == links.end()) return;
        l = it->second;
        links.erase(it);
    }
    std::shared_ptr<Process> gone;
    { std::lock_guard g(l->m); l->state = State::Off; gone.swap(l->ssh); }
    if (gone) { gone->closeInput(); gone->kill(); }
    l->cv.notify_all();
}
bool answers(const std::string& h, std::string& error) {
    auto l = find(h);
    if (!l) { error = "not connected to " + shown(h); return false; }
    std::lock_guard g(l->m);
    if (!l->on()) { error = l->why(); return false; }
    return true;
}
void onChange(std::function<void()> f) { changed = std::move(f); }

// ---------------------------------------------------------------- files

static bool top(const std::string& in) { return in == "/" || (in.size() == 3 && in[1] == ':'); }
static std::string above(const std::string& in) { return drive(in, 0) && in.find('/') == in.rfind('/') ? in.substr(0, 3) : dirName(in); }

std::optional<sys::FileInfo> fileInfo(const std::string& path) {
    auto k = linkOf(path);
    if (!k) return {};
    const std::string in = inner(path);
    std::unique_lock l(k->m);
    if (top(in)) return sys::FileInfo{true, false, 0, 0};
    auto* f = k->open(above(in), l, false);
    if (!f) return {};
    const std::string name = nameOf(in);
    if (auto it = f->names.find(name); it != f->names.end()) return it->second.second;
    if (k->loose) for (auto& [n, x] : f->names) if (lower(n) == lower(name)) return x.second;
    return {};
}
std::vector<sys::Entry> entries(const std::string& folder) {
    std::vector<sys::Entry> r;
    auto k = linkOf(folder);
    if (!k) return r;
    std::unique_lock l(k->m);
    if (auto* f = k->open(inner(folder), l, false))
        for (auto& [n, x] : f->names) r.push_back({n, x.first == 'd' ? sys::Entry::Folder : x.first == 'f' ? sys::Entry::File : x.first == 'l' ? sys::Entry::Link : sys::Entry::Other});
    return r;
}
bool look(const std::string& folder, std::string& error) {
    auto k = linkOf(folder);
    if (!k) { error = "not connected to " + shownHost(folder); return false; }
    std::unique_lock l(k->m);
    return k->open(inner(folder), l, true, &error) != nullptr;
}
std::string realPath(const std::string& path) {
    auto k = linkOf(path);
    if (!k) return "";
    const std::string in = inner(path);
    {
        std::lock_guard g(k->m);
        if (auto it = k->real.find(in); it != k->real.end()) return it->second.empty() ? "" : outer(k->host, it->second);
    }
    Frame f;
    std::string error;
    if (!k->ask(Json::object({{"op", "real"}, {"path", in}}), {}, f, error)) return outer(k->host, in);  // as good as it gets without asking
    std::lock_guard g(k->m);
    const std::string r = k->real[in] = f.head["path"].str();
    return r.empty() ? "" : outer(k->host, r);
}
bool readFile(const std::string& path, std::string& out, std::string& error) {
    auto k = linkOf(path);
    if (!k) { error = "not connected to " + shownHost(path); return false; }
    const std::string in = inner(path);
    auto info = fileInfo(path);
    {
        std::lock_guard g(k->m);
        if (auto it = k->texts.find(in); info && it != k->texts.end()) {
            if (it->second.size == info->size && it->second.modified == info->modified) { out = it->second.text; return true; }
            k->textBytes -= it->second.text.size();
            k->texts.erase(it);
        }
    }
    Frame f;
    if (!k->ask(Json::object({{"op", "read"}, {"path", in}}), {}, f, error)) return false;
    out = std::move(f.data);
    std::lock_guard g(k->m);
    if (out.size() <= 16 << 20) {
        if (k->textBytes + out.size() > 64 << 20) { k->texts.clear(); k->textBytes = 0; }
        if (auto it = k->texts.find(in); it != k->texts.end()) k->textBytes -= it->second.text.size();
        k->texts[in] = {number(f.head["size"]), number(f.head["modified"]), out};
        k->textBytes += out.size();
    }
    return true;
}
bool saveFile(const std::string& path, const std::string& text, std::string& error) {
    auto k = linkOf(path);
    if (!k) { error = "not connected to " + shownHost(path); return false; }
    Frame f;
    return k->ask(Json::object({{"op", "save"}, {"path", inner(path)}}), text, f, error);
}
bool change(const char* op, const std::string& path, const std::string& to, std::string& error) {
    auto k = linkOf(path);
    if (!k) { error = "not connected to " + shownHost(path); return false; }
    Json q = Json::object({{"op", op}, {"path", inner(path)}});
    if (!to.empty()) q.set("to", inner(to));
    Frame f;
    return k->ask(q, {}, f, error);
}
bool erase(const std::string& path, std::string& error) { return change("erase", path, "", error); }
bool known(const std::string& path) {
    auto k = linkOf(path);
    if (!k) return true;  // there is nothing to wait for
    const std::string in = inner(path);
    std::lock_guard g(k->m);
    if (k->state != State::On) return true;
    if (k->folders.count(in)) return true;
    if (top(in)) return false;
    auto f = k->folders.find(above(in));
    if (f == k->folders.end()) return false;
    auto e = f->second.names.find(nameOf(in));
    if (e == f->second.names.end()) return !k->loose;
    if (!e->second.second || !e->second.second->regular) return !(e->second.second && e->second.second->folder);
    auto t = k->texts.find(in);
    return t != k->texts.end() && t->second.size == e->second.second->size && t->second.modified == e->second.second->modified && k->real.count(in);
}
void warm(std::vector<std::string> paths, std::function<void()> done) {
    std::thread([paths = std::move(paths), done = std::move(done)]() mutable {
        std::atomic<size_t> next{0};
        std::vector<std::thread> pool;
        for (size_t i = 0; i < std::min<size_t>(paths.size(), 6); i++) pool.emplace_back([&] {  // the way there and back counts, not the work
            for (size_t k; (k = next++) < paths.size();) {
                auto f = fileInfo(paths[k]);
                std::string text, error;
                if (f && f->folder) entries(paths[k]);
                else if (f && f->regular && f->size <= 16 << 20) { realPath(paths[k]); readFile(paths[k], text, error); }
            }
        });
        for (auto& t : pool) t.join();
        postMain(std::move(done));
    }).detach();
}

// ---------------------------------------------------------------- programs

std::vector<std::string> innerArguments(const std::string& host, std::vector<std::string> argv) {
    if (host.empty()) return argv;
    const std::string mark = kMark + host;
    for (auto& a : argv) for (size_t i = 0; (i = a.find(mark, i)) != a.npos;) {
        const size_t e = i + mark.size();
        if (e < a.size() && a[e] != '/') { i = e; continue; }  // a host whose name goes on
        if (e == a.size()) a.replace(i, mark.size(), "/");
        else a.erase(i, mark.size() + (drive(a, e + 1) ? 1 : 0));
        i++;
    }
    return argv;
}
static Json list(const std::vector<std::string>& v) { Json j = Json::array(); for (auto& s : v) j.a.push_back(s); return j; }

namespace {
struct Far : Process {
    std::shared_ptr<Link> link;
    int id;
    ~Far() override { tell("close"); }
    void tell(const char* op, std::string_view data = {}) { std::lock_guard g(link->m); if (link->state == State::On) link->send(Json::object({{"op", op}, {"of", id}}), data); }
    void write(std::string data) override { tell("in", data); }
    void closeInput() override { tell("eof"); }
    void kill() override { tell("kill"); }
};
struct FarShell : ::Shell {
    std::shared_ptr<Link> link;
    int id;
    void tell(Json q, std::string_view data = {}) { q.set("of", id); std::lock_guard g(link->m); if (link->state == State::On) link->send(q, data); }
    ~FarShell() override {
        tell(Json::object({{"op", "close"}}));
        std::lock_guard g(link->m);
        link->streams.erase(id);
    }
    void write(const std::string& s) override { tell(Json::object({{"op", "type"}}), s); }
    void resize(int c, int r) override { tell(Json::object({{"op", "size"}, {"cols", c}, {"rows", r}})); }
    bool busy() const override {
        Frame f;
        std::string error;
        return link->ask(Json::object({{"op", "busy"}, {"of", id}}), {}, f, error) && f.head["busy"].boolean();
    }
};
}
std::shared_ptr<Process> start(const std::vector<std::string>& argv, const std::string& cwd, Output out, std::function<void(int)> exited, std::string& error, bool withErrors) {
    auto k = linkOf(cwd);
    if (!k) { error = "not connected to " + shownHost(cwd); return nullptr; }
    auto p = std::make_shared<Far>();
    p->link = k;
    auto s = std::make_shared<Stream>();
    s->out = std::move(out);
    s->exited = [exited = std::move(exited)](int status, const std::string&) { if (exited) exited(status); };
    { std::lock_guard g(k->m); p->id = ++k->next; k->streams[p->id] = s; }
    Frame f;
    if (k->ask(Json::object({{"op", "start"}, {"of", p->id}, {"argv", list(innerArguments(k->host, argv))}, {"cwd", inner(cwd)}, {"errors", withErrors}}), {}, f, error)) return p;
    std::lock_guard g(k->m);
    k->streams.erase(p->id);
    return nullptr;
}
std::shared_ptr<::Shell> shell(const ::Shell::Options& o, Output out, std::function<void()> ended, std::string& error) {
    auto k = linkOf(o.cwd);
    if (!answers(host(o.cwd), error)) return nullptr;
    auto p = std::make_shared<FarShell>();
    p->link = k;
    p->name = k->about.shell;
    auto s = std::make_shared<Stream>();
    s->shell = true;
    s->out = out;
    s->exited = [out, ended = std::move(ended)](int, const std::string& why) {
        if (!why.empty()) out(why.data(), why.size());
        ended();
    };
    std::lock_guard g(k->m);
    p->id = ++k->next;
    k->streams[p->id] = s;
    // The program and the folder with the nib command belong to this computer
    k->send(Json::object({{"op", "shell"}, {"of", p->id}, {"cwd", inner(o.cwd)}, {"cols", o.cols}, {"rows", o.rows}, {"program", ""}}));
    return p;
}
void run(std::vector<std::string> argv, std::string cwd, std::string input, std::function<void(int, std::string)> done, int timeoutMs, bool withErrors) {
    auto finish = [done = std::move(done)](Frame f) {
        const bool failed = f.head.find("error") != nullptr;
        postMain([done, status = failed ? -1 : f.head["status"].integer(-1), out = failed ? f.head["error"].str() : std::move(f.data)] { done(status, out); });
    };
    auto k = linkOf(cwd);
    if (!k) return finish({Json::object({{"error", "not connected to " + shownHost(cwd)}}), ""});
    k->askLater(Json::object({{"op", "run"}, {"argv", list(innerArguments(k->host, std::move(argv)))}, {"cwd", inner(cwd)}, {"ms", timeoutMs}, {"errors", withErrors}}), input, finish);
}
bool question(const std::string& at, Json q, Json& answer, std::string& error) {
    auto k = linkOf(at);
    if (!k) { error = "not connected to " + shownHost(at); return false; }
    { std::lock_guard g(k->m); q.set("exclude", list(k->excluded)); }
    Frame f;
    if (!k->ask(std::move(q), {}, f, error)) return false;
    answer = std::move(f.head);
    return true;
}
void box(const std::string& at, std::vector<std::string> argv, const std::vector<std::pair<std::string, std::string>>& files, std::function<void(int, std::string)> done, int timeoutMs) {
    auto k = linkOf(at);
    if (!k) return postMain([done = std::move(done)] { done(-1, ""); });
    std::string data;
    Json names = Json::array();
    for (auto& [name, text] : files) { names.a.push_back(Json::array({name, (int)text.size()})); data += text; }
    k->askLater(Json::object({{"op", "box"}, {"argv", list(innerArguments(k->host, std::move(argv)))}, {"files", names}, {"ms", timeoutMs}}), data, [done = std::move(done)](Frame f) {
        postMain([done, status = f.head.find("error") ? -1 : f.head["status"].integer(-1), out = std::move(f.data)] { done(status, out); });
    });
}
// The list stays on both sides, and what is new since the last time comes as "+name" or "-name".
void index(const std::string& root, std::vector<std::string> exclude, std::function<void(std::vector<std::string>)> done) {
    auto k = linkOf(root);
    if (!k) return postMain([done = std::move(done)] { done({}); });
    const std::string key = inner(root) + '\n' + list(exclude).dump();
    int have;
    { std::lock_guard g(k->m); k->excluded = exclude; have = k->listed.key == key ? k->listed.number : 0; }
    k->askLater(Json::object({{"op", "index"}, {"path", inner(root)}, {"exclude", list(exclude)}, {"have", have}}), {}, [k, key, done = std::move(done)](Frame f) {
        std::vector<std::string> v = split(f.data, '\0'), out;
        std::erase(v, "");
        {
            std::lock_guard g(k->m);
            auto& l = k->listed;
            if (f.head.find("error")) out = l.key == key ? l.files : out;
            else {
                if (f.head["changes"].boolean()) {
                    std::vector<std::string> gone, more, rest;  // all in order
                    for (auto& s : v) (s[0] == '-' ? gone : more).push_back(s.substr(1));
                    std::set_difference(l.files.begin(), l.files.end(), gone.begin(), gone.end(), std::back_inserter(rest));
                    l.files.clear();
                    std::merge(rest.begin(), rest.end(), more.begin(), more.end(), std::back_inserter(l.files));
                } else l.files = std::move(v);
                l.key = key;
                l.number = f.head["number"].integer();
                out = l.files;
            }
        }
        postMain([done, out = std::move(out)]() mutable { done(std::move(out)); });
    });
}
std::shared_ptr<SearchJob> search(const std::string& root, const std::vector<std::string>& files, const std::string& query, const FindOptions& opt,
                                  std::function<void(std::vector<SearchHit>, bool)> batch, int limit, const std::map<std::string, std::string>& open) {
    auto job = std::make_shared<SearchJob>();
    auto finish = [job, batch](const std::string& error) { postMain([job, batch, error] { if (!job->cancel) { job->error = error; batch({}, true); } }); };
    auto k = linkOf(root);
    if (!k) { finish("not connected to " + shownHost(root)); return job; }
    std::vector<SearchHit> own;
    std::string skip;
    Finder f(query, opt);
    for (auto& [name, text] : open) if (std::binary_search(files.begin(), files.end(), name)) {
        searchText(name, text, f, std::max(0, limit - (int)own.size()), own);
        skip += name + '\0';
    }
    limit -= (int)own.size();
    if (!own.empty()) postMain([job, batch, own = std::move(own)]() mutable { if (!job->cancel) batch(std::move(own), false); });
    if (limit <= 0) { finish(""); return job; }
    auto s = std::make_shared<Stream>();
    s->out = [job, batch](const char* p, size_t n) {
        std::vector<SearchHit> hits;
        auto v = split(std::string(p, n), '\0');
        for (size_t i = 0; i + 5 < v.size(); i += 6) hits.push_back({v[i], atoi(v[i + 1].c_str()), atoi(v[i + 2].c_str()), atoi(v[i + 3].c_str()), v[i + 5], atoi(v[i + 4].c_str())});
        postMain([job, batch, hits = std::move(hits)]() mutable { if (!job->cancel) batch(std::move(hits), false); });
    };
    s->exited = [finish](int status, const std::string& why) { finish(!why.empty() ? why : status < 0 ? "the connection ended" : ""); };
    std::lock_guard g(k->m);
    if (!k->on()) { finish(k->why()); return job; }
    const int id = ++k->next;
    k->streams[id] = s;
    job->stopped = [w = std::weak_ptr<Link>(k), id] {
        auto k = w.lock();
        if (!k) return;
        std::lock_guard g(k->m);
        if (k->streams.erase(id) && k->state == State::On) k->send(Json::object({{"op", "stop"}, {"of", id}}));
    };
    k->send(Json::object({{"op", "search"}, {"of", id}, {"path", inner(root)}, {"query", query}, {"case", opt.matchCase}, {"word", opt.wholeWord}, {"regex", opt.regex}, {"limit", limit}, {"exclude", list(k->excluded)}}), skip);
    return job;
}
}
