#include "script.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include "config.h"
#include "text.h"

bool Script::load(const std::string& file) {
    std::string err;
    steps_ = Json::parse(readTextFile(file), &err);
    if (!err.empty()) fprintf(stderr, "%s\n", err.c_str());
    return err.empty();
}
int Script::step(double now) {
    now += away_;
    now_ = now;
    if (now > nextTick_) { app_.tick(now); nextTick_ = now + 0.25; }
    auto draw = [this, now](Canvas& c) { app_.frame(c, now); };
    host_.rehearse(host_.w, host_.h, draw);
    if (idle_) {
        if (now < nextLook_) return -1;
        nextLook_ = now + 0.05;
        if (app_.shellsBusy()) { if (now < waitUntil_) return -1; printf("TIMEOUT waiting for the terminals\n"); fails_++; }
        idle_ = false;
        waitUntil_ = 0;
    }
    if (!waitFor_.empty()) {
        if (app_.debugState().find(waitFor_) != std::string::npos) { waitFor_.clear(); waitUntil_ = 0; }
        else if (now < waitUntil_) return -1;
        else { printf("TIMEOUT waiting for: %s\n%s\n", waitFor_.c_str(), app_.debugState().c_str()); fails_++; waitFor_.clear(); }
    } else if (now < waitUntil_) return -1;
    if (at_ >= steps_.a.size()) { printf("%s\n", fails_ ? "SCRIPT FAILED" : "script ok"); fflush(stdout); return fails_ ? 1 : 0; }
    auto s = steps_.a[at_++].a;
    s.resize(8);
    if (s[0].str() == "clock") {
        printf("clock %s %.1f\n", s[1].str().c_str(), std::chrono::duration<double, std::milli>(std::chrono::system_clock::now().time_since_epoch()).count());
        return -1;
    }
    if (s[0].str() == "time") {  // the step, and the frame after it
        std::vector<double> did, drew;
        auto clock = [] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
        for (int i = 0; i < s[3].integer(1); i++) {
            const double a = clock();
            if (int r = perform(s[2].a, draw); r >= 0) return r;
            const double b = clock();
            host_.rehearse(host_.w, host_.h, draw);
            did.push_back(b - a);
            drew.push_back(clock() - b);
        }
        std::sort(did.begin(), did.end());
        std::sort(drew.begin(), drew.end());
        auto at = [](std::vector<double>& v, double p) { return v.empty() ? 0 : v[std::min(v.size() - 1, (size_t)(p * v.size()))]; };
        printf("time %s %.3f %.3f %.3f %.3f\n", s[1].str().c_str(), at(did, 0.5), at(did, 0.99), at(drew, 0.5), at(drew, 0.99));
        return -1;
    }
    return perform(s, draw);
}
int Script::perform(std::vector<Json> s, const std::function<void(Canvas&)>& draw) {
    s.resize(8);
    const double now = now_;
    std::string op = s[0].str(), v = s[1].str();
    auto mods = [](Mouse m, const std::string& t) { m.shift = t.find("shift") != t.npos; m.alt = t.find("alt") != t.npos; m.cmd = t.find("cmd") != t.npos; m.right = t.find("right") != t.npos; return m; };
    if (op == "key") {
        std::string k = normalizeChord(v);
        if (!app_.key({k})) { if (k == "space") app_.insertText(" "); else if (nextGrapheme(k, 0) == k.size()) app_.insertText(v); else { printf("UNHANDLED key %s\n", k.c_str()); fails_++; } }
    } else if (op == "text") { for (size_t i = 0; i < v.size();) { size_t n = nextGrapheme(v, i); std::string g = v.substr(i, n - i); if (g == "\n") app_.key({"enter"}); else app_.insertText(g); i = n; } }
    else if (op == "run") app_.run(v);
    else if (op == "open") app_.openPath(v);
    else if (op == "address") app_.openPath(remote::typedAddress(v));
    else if (op == "write") writeTextFile(v, s[2].str());
    else if (op == "wait") waitUntil_ = now + s[1].num() / 1000;
    else if (op == "away") away_ += s[1].num();
    else if (op == "idle") { idle_ = true; waitUntil_ = now + s[1].num(8000) / 1000; }
    else if (op == "until") { waitFor_ = v; waitUntil_ = now + s[2].num(8000) / 1000; }
    else if (op == "shot") { if (!host_.shot(v, host_.w, host_.h, draw)) { printf("cannot write %s\n", v.c_str()); fails_++; } }
    else if (op == "dark") host_.dark = s[1].integer();
    else if (op == "size") { host_.w = s[1].num(); host_.h = s[2].num(); }
    else if (op == "answer") host_.answer = s[1].integer();
    else if (op == "choose") host_.choice = v;
    else if (op == "clip") host_.clip = v;
    else if (op == "leave") app_.prepareQuit();  // saves the session, for the "again" run of a scenario
    else if (op == "crash") { printf("script ok\n"); fflush(stdout); std::_Exit(fails_ ? 1 : 0); }  // without any goodbye
    else if (op == "state") { if (v.empty()) printf("%s\n", app_.debugState().c_str()); else writeTextFile(v, app_.debugState()); }
    else if (op == "same") {  // as the first time it was asked
        std::string got = Json::parse(app_.debugState())[v].dump(), want = seen_.emplace(v + s[2].str(), got).first->second;
        if (got != want) { printf("step %zu: %s is [%s], was [%s]\n", at_, v.c_str(), got.c_str(), want.c_str()); fails_++; }
    }
    else if (op == "expect") {
        Json st = Json::parse(app_.debugState());
        std::string got = st[v].isString() ? st[v].s : st[v].dump(), want = s[2].isString() ? s[2].s : s[2].dump();
        if (got != want) { printf("step %zu: %s is [%s], expected [%s]\n", at_, v.c_str(), got.c_str(), want.c_str()); fails_++; }
    } else if (op == "click" || op == "drag" || op == "move") {
        Mouse m; m.x = s[1].num(); m.y = s[2].num();
        if (op == "move") { m = mods(m, s[3].str()); app_.mouseMove(m); app_.modifiers(m.cmd); }
        else if (op == "click") { m = mods(m, s[3].str()); m.clicks = s[4].integer(1); app_.mouseMove(m); app_.mouseDown(m); app_.mouseUp(m); }
        else { m = mods(m, s[5].str()); app_.mouseDown(m); m.x = s[3].num(); m.y = s[4].num(); app_.mouseDrag(m); app_.mouseUp(m); }
    } else if (op == "named" || op == "onto") {  // the label of a graph, clicked or dragged onto another one
        Box a = app_.nameBox(v), b = op == "onto" ? app_.nameBox(s[2].str()) : a;
        if (a.w <= 0 || b.w <= 0) { printf("no name %s\n", v.c_str()); fails_++; return -1; }
        Mouse m;
        m.x = a.x + a.w / 2; m.y = a.y + a.h / 2;
        if (op == "named") { m = mods(m, s[2].str()); m.clicks = s[3].integer(1); }
        app_.mouseMove(m); app_.mouseDown(m);
        if (op == "onto") { m.x = b.x + b.w / 2; m.y = b.y + b.h / 2; app_.mouseDrag(m); if (s[3].isString()) host_.shot(s[3].str(), host_.w, host_.h, draw); }
        app_.mouseUp(m);
    } else if (op == "grab" || op == "over" || op == "release") {  // a drag in steps
        Mouse m; m.x = s[1].num(); m.y = s[2].num();
        if (op == "grab") { app_.mouseMove(m); app_.mouseDown(m); } else if (op == "over") app_.mouseDrag(m); else app_.mouseUp(mods(m, s[3].str()));
    } else if (op == "files") { Mouse m; m.x = s[2].num(); m.y = s[3].num(); app_.dragOver(m); app_.dropFiles({v}, m);  // as from another app
    } else if (op == "scroll") app_.scroll(s[1].num(), s[2].num(), true);
    else if (op == "wheel") host_.wheel(s[1].integer(), s[2].str() == "ctrl", s[3].boolean());
    else if (op == "pinch") app_.zoomGesture(1 + s[1].num(), 0);
    else { printf("unknown step %s\n", op.c_str()); fails_++; }
    return -1;
}
