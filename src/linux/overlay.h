#pragma once
#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <vector>
#include "../ui/canvas.h"
#include "text.h"

// Menus and questions, which SDL has none of. They are drawn over the window, and take all input while they are open.
class Overlay {
public:
    virtual ~Overlay() = default;
    bool done = false;
    int result = -1;
    virtual void draw(Canvas& c, const Theme& t) = 0;
    virtual void key(const std::string& k) = 0;
    virtual void move(float x, float y) = 0;
    virtual void press(float x, float y) = 0;
    virtual void release(float x, float y) = 0;
protected:
    void end(int r) { done = true; result = r; }
    static float middle(Canvas& c, int font, const Box& b) { auto m = c.metrics(font); return std::round(b.y + (b.h + m.ascent - m.descent) / 2); }
};

struct MenuEntry {
    std::string label, key;       // an empty label is a separator
    int id = -1;
    std::vector<MenuEntry> more = {};  // another menu beside it
};
class MenuOverlay final : public Overlay {
    static constexpr float kRow = 26, kLine = 9, kPad = 6;
    struct Column { std::vector<MenuEntry> items; Box box; int on = -1; bool placed = false; };
    std::vector<Column> cols_;
    float x_, y_;
    bool armed_ = false;  // the press that opened the menu does not choose something
public:
    MenuOverlay(std::vector<MenuEntry> items, float x, float y) : x_(x), y_(y) { cols_.push_back({std::move(items), {x, y, 0, 0}}); }

    void draw(Canvas& c, const Theme& t) override {
        const int font = c.font({"System", 13});
        for (size_t i = 0; i < cols_.size(); i++) {
            Column& k = cols_[i];
            if (!k.placed) {
                float w = 120, h = 2 * kPad;
                for (auto& e : k.items) { w = std::max(w, c.measure(font, e.label) + (e.key.empty() ? 0 : c.measure(font, e.key) + 28) + (e.more.empty() ? 0 : 20) + 36); h += e.label.empty() ? kLine : kRow; }
                k.box.w = std::ceil(std::min(w, c.width - 8)); k.box.h = std::min(h, c.height - 8);
                if (i && k.box.x + k.box.w > c.width - 4) k.box.x = cols_[i - 1].box.x - k.box.w + 4;
                k.box.x = std::max(4.f, std::min(k.box.x, c.width - k.box.w - 4));
                k.box.y = std::max(4.f, std::min(k.box.y, c.height - k.box.h - 4));
                k.placed = true;
            }
            c.shadow({k.box.x, k.box.y + 4, k.box.w, k.box.h}, t.shadow, 9, 18);
            c.rect(k.box, t.panel, 9);
            c.frame(k.box, t.border, 9);
            float y = k.box.y + kPad;
            c.pushClip(k.box);
            for (int n = 0; n < (int)k.items.size(); n++) {
                auto& e = k.items[n];
                if (e.label.empty()) { c.rect({k.box.x + 10, std::round(y + kLine / 2), k.box.w - 20, 1}, t.border); y += kLine; continue; }
                Box r{k.box.x + 5, y, k.box.w - 10, kRow};
                if (n == k.on) c.rect(r, t.accent.alpha(0.22f), 5);
                const float base = middle(c, font, r);
                c.text(font, r.x + 12, base, e.label, t.text);
                if (!e.key.empty()) c.text(font, r.right() - 12 - c.measure(font, e.key), base, e.key, t.muted);
                if (!e.more.empty()) { float cx = r.right() - 13, cy = r.y + r.h / 2; c.line(cx - 2, cy - 4, cx + 2, cy, t.muted); c.line(cx + 2, cy, cx - 2, cy + 4, t.muted); }
                y += kRow;
            }
            c.popClip();
        }
    }
    void key(const std::string& k) override {
        Column& c = cols_.back();
        const int n = (int)c.items.size();
        auto go = [&](int from, int by) { for (int i = 1; i <= n; i++) if (int at = ((from + by * i) % n + n) % n; !c.items[at].label.empty()) { c.on = at; return; } };
        if (k == "escape") { if (cols_.size() > 1) cols_.pop_back(); else end(-1); }
        else if (!n) return;
        else if (k == "down") go(c.on, 1);
        else if (k == "up") go(c.on < 0 ? n : c.on, -1);
        else if (k == "left") { if (cols_.size() > 1) cols_.pop_back(); }
        else if (c.on < 0) return;
        else if (k == "right") { if (!c.items[c.on].more.empty()) { open(cols_.size() - 1, c.on); cols_.back().on = 0; } }
        else if (k == "enter" || k == "space") choose(cols_.size() - 1, c.on);
    }
    void move(float x, float y) override {
        if (std::fabs(x - x_) + std::fabs(y - y_) > 6) armed_ = true;
        for (size_t i = cols_.size(); i-- > 0;) if (cols_[i].box.has(x, y)) {
            const int n = at(cols_[i], y);
            if (n == cols_[i].on && (n < 0 || !cols_[i].items[n].more.empty()) && i + 1 < cols_.size()) return;
            cols_[i].on = n;
            cols_.resize(i + 1);
            if (n >= 0 && !cols_[i].items[n].more.empty()) open(i, n);
            return;
        }
    }
    void press(float x, float y) override {
        armed_ = true;
        for (auto& c : cols_) if (c.box.has(x, y)) return;
        end(-1);
    }
    void release(float x, float y) override {
        if (!armed_) return;
        for (size_t i = cols_.size(); i-- > 0;) if (cols_[i].box.has(x, y)) { if (int n = at(cols_[i], y); n >= 0) choose(i, n); return; }
    }
private:
    static int at(const Column& c, float y) {
        float top = c.box.y + kPad;
        for (int n = 0; n < (int)c.items.size(); n++) {
            const float h = c.items[n].label.empty() ? kLine : kRow;
            if (y >= top && y < top + h) return c.items[n].label.empty() ? -1 : n;
            top += h;
        }
        return -1;
    }
    void open(size_t column, int n) {
        const Column c = cols_[column];
        float y = c.box.y;
        for (int i = 0; i < n; i++) y += c.items[i].label.empty() ? kLine : kRow;
        cols_.resize(column + 1);
        cols_.push_back({c.items[n].more, {c.box.right() - 4, y, 0, 0}});
    }
    void choose(size_t column, int n) {
        if (cols_[column].items[n].more.empty()) end(cols_[column].items[n].id);
        else if (column + 1 == cols_.size()) open(column, n);
    }
};

class QuestionOverlay final : public Overlay {
    std::string title_, detail_;
    std::vector<std::string> buttons_;
    std::vector<Box> boxes_;
    int on_ = 0, cancel_, down_ = -1;
public:
    QuestionOverlay(std::string title, std::string detail, std::vector<std::string> buttons) : title_(std::move(title)), detail_(std::move(detail)), buttons_(std::move(buttons)), cancel_((int)buttons_.size() - 1) {
        for (int i = 0; i < (int)buttons_.size(); i++) if (buttons_[i] == "Cancel") cancel_ = i;
        boxes_.resize(buttons_.size());
    }
    void draw(Canvas& c, const Theme& t) override {
        const int strong = c.font({"System", 15, true}), font = c.font({"System", 13});
        float row = 24;
        for (auto& b : buttons_) row += std::max(84.f, c.measure(font, b) + 32) + 8;
        const float w = std::min(std::max(400.f, row + 16), c.width - 24);
        auto a = lines(c, strong, title_, w - 48), b = lines(c, font, detail_, w - 48);
        const float h = std::min(24.f + a.size() * 21 + (b.empty() ? 0 : 8 + b.size() * 19) + 22 + 32 + 20, (float)c.height - 16);
        Box k{std::round((c.width - w) / 2), std::round(std::max(8.f, (c.height - h) / 2 - 20)), w, h};
        c.rect({0, 0, c.width, c.height}, Color{0, 0, 0, t.dark ? 0.35f : 0.18f});
        c.shadow({k.x, k.y + 8, k.w, k.h}, t.shadow, 14, 32);
        c.rect(k, t.panel, 14);
        c.frame(k, t.border, 14);
        float y = k.y + 24 + 15;
        for (auto& l : a) { c.text(strong, k.x + 24, y, l, t.text); y += 21; }
        y += 6;
        c.pushClip({k.x, k.y, k.w, k.h - 60});
        for (auto& l : b) { c.text(font, k.x + 24, y, l, t.muted); y += 19; }
        c.popClip();
        float x = k.right() - 20;
        for (int i = 0; i < (int)buttons_.size(); i++) {  // the first, which Enter chooses, stands at the right
            const float bw = std::max(84.f, c.measure(font, buttons_[i]) + 32);
            x -= bw;
            Box q = boxes_[i] = {x, k.bottom() - 52, bw, 32};
            c.rect(q, i == on_ ? t.accent.alpha(down_ == i ? 0.4f : 0.26f) : t.currentLine, 8);
            if (i == on_) c.frame(q, t.accent.alpha(0.7f), 8);
            c.text(font, q.x + (q.w - c.measure(font, buttons_[i])) / 2, middle(c, font, q), buttons_[i], i == on_ ? t.accent : t.text);
            x -= 8;
        }
    }
    void key(const std::string& k) override {
        const int n = (int)buttons_.size();
        if (k == "escape") end(cancel_);
        else if (k == "enter" || k == "space") end(on_);
        else if (k == "left" || k == "tab") on_ = (on_ + 1) % n;
        else if (k == "right" || k == "shift+tab") on_ = (on_ + n - 1) % n;
    }
    void move(float x, float y) override { for (int i = 0; i < (int)boxes_.size(); i++) if (boxes_[i].has(x, y)) on_ = i; }
    void press(float x, float y) override { down_ = -1; for (int i = 0; i < (int)boxes_.size(); i++) if (boxes_[i].has(x, y)) down_ = on_ = i; }
    void release(float x, float y) override { if (down_ >= 0 && boxes_[down_].has(x, y)) end(down_); down_ = -1; }
private:
    static std::vector<std::string> lines(Canvas& c, int font, const std::string& s, float w) {
        std::vector<std::string> r;
        for (auto& part : split(s, '\n')) {
            std::string at;
            for (auto& word : split(part, ' ')) {
                if (!at.empty() && c.measure(font, at + " " + word) > w) { r.push_back(at); at.clear(); }
                at += (at.empty() ? "" : " ") + word;
                while (c.measure(font, at) > w) {  // a path longer than a line
                    size_t n = at.size();
                    while (n > 1 && c.measure(font, at.substr(0, n)) > w) n = prevGrapheme(at, n);
                    if (n >= at.size() || !n) break;
                    r.push_back(at.substr(0, n));
                    at.erase(0, n);
                }
            }
            r.push_back(at);
        }
        while (!r.empty() && r.back().empty()) r.pop_back();
        return r;
    }
};
