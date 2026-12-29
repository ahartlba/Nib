#pragma once
#include <functional>
#include <map>
#include <string>
#include "app.h"

// Runs the app without a window, for tests: nib --script steps.json. Steps:
//   ["key", "cmd+p"]  ["text", "abc"]  ["run", "command.id"]  ["wait", 200]  ["shot", "file.png"]
//   ["until", "text that must appear in the state", 5000]  ["click", x, y, "shift+alt", clicks]
//   ["away", 40] seconds pass without a frame, as in another app
//   ["idle", 8000] until no program runs in the terminals
//   ["drag", x0, y0, x1, y1, "shift+alt"]  ["move", x, y, "cmd"]  ["wheel", n, "ctrl", precise]  ["pinch", 0.1]  ["scroll", dx, dy]  ["state", "file.json"]
//   ["clock", "name"] prints the time, ["time", "name", step, n] how long a step and the frame after it take: half of them, and 99 of 100
//   ["expect", "key", "value"]  ["dark", 1]  ["size", w, h]  ["answer", 0]
struct ScriptHost {
    float w, h;
    int &dark, &answer;           // of the platform: canned replies
    std::string &choice, &clip;
    std::function<void(float, float, const std::function<void(Canvas&)>&)> rehearse;
    std::function<bool(const std::string&, float, float, const std::function<void(Canvas&)>&)> shot;
    std::function<void(int, bool ctrl, bool precise)> wheel;
};
class Script {
public:
    Script(App& app, ScriptHost host) : app_(app), host_(std::move(host)) {}
    bool load(const std::string& file);
    int step(double now);  // to be called about 120 times per second; the exit code once it is done, else -1

private:
    int perform(std::vector<Json> step, const std::function<void(Canvas&)>& draw);
    App& app_;
    ScriptHost host_;
    Json steps_;
    size_t at_ = 0;
    double away_ = 0, now_ = 0, waitUntil_ = 0, nextTick_ = 0, nextLook_ = 0;
    std::map<std::string, std::string> seen_;
    std::string waitFor_;
    bool idle_ = false;
    int fails_ = 0;
};
