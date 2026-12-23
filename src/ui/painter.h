#pragma once
#include <algorithm>
#include <cmath>
#include <functional>
#include <unordered_map>
#include <vector>
#include "canvas.h"
#include "text.h"

// The part of drawing that is the same on every system: placing glyphs and shapes, clipping and caching.
// A renderer supplies fonts and hands insts_ to the graphics card, where every instance is one box.
class Painter : public Canvas {
public:
    using Draw = std::function<void(Canvas&)>;

    int font(const FontSpec& s) override {
        // Asked for several times per frame, so the key must be cheap to build.
        std::string key = s.family;
        key.append((const char*)&s.size, sizeof s.size);
        key += char('0' + s.bold + 2 * s.italic + 4 * s.ligatures);
        auto it = specs_.find(key);
        return it != specs_.end() ? it->second : specs_[key] = makeFontId(s);
    }
    FontMetrics metrics(int f) override {
        auto it = metrics_.find(f);
        return it != metrics_.end() ? it->second : metrics_[f] = makeMetrics(f);
    }
    float measure(int f, std::string_view s) override { return s.empty() ? 0 : shape(f, s).width; }
    float text(int f, float x, float base, std::string_view s, Color c) override {
        if (s.empty()) return 0;
        const Shaped& sh = shape(f, s);
        float w = sh.width;
        for (auto& g : sh.glyphs) putGlyph(g, x, base, c);
        return w;
    }
    void grid(int f, float x, float base, float cell, std::string_view s, Color c) override {
        float nat = metrics(f).advance;
        for (size_t i = 0; i < s.size();) {
            if (s[i] == ' ') { i++; x += cell; continue; }
            if (x > width) return;
            size_t e = i;
            while (e < s.size() && s[e] != ' ' && (unsigned char)s[e] < 0x80) e++;
            if (e < s.size() && (unsigned char)s[e] >= 0x80 && e > i) e--;  // may combine with the next character
            if (e > i) {
                const Shaped& sh = shape(f, s.substr(i, e - i));
                // Glyphs sit at multiples of the natural advance. Move them onto the pixel aligned grid.
                float fix = cell - nat;
                for (auto& g : sh.glyphs) putGlyph(g, x + std::round(g.x / nat) * fix, base, c);
                x += cell * (e - i);
                i = e;
                continue;
            }
            size_t n = nextGrapheme(s, i);
            int cells = graphemeCells(s, i, n);
            const Shaped& sh = shape(f, s.substr(i, n - i));
            float off = std::max(0.f, (cells * cell - sh.width) / 2);
            for (auto& g : sh.glyphs) putGlyph(g, x + off, base, c);
            x += cells * cell;
            i = n;
        }
    }

    void rect(Box r, Color c, float radius) override { boxInst(px(r), 0, radius, 0, 0, c); }
    void frame(Box r, Color c, float radius, float t) override { boxInst(px(r), 1, radius, std::max(1.f, t * scale), 0, c); }
    void shadow(Box r, Color c, float radius, float blur) override { boxInst(px(r), 2, radius + blur / 2, blur * scale, blur * scale, c); }
    void line(float x0, float y0, float x1, float y1, Color c, float t) override {
        float s = scale, w = t * s;
        push({{(std::min(x0, x1)) * s - w, std::min(y0, y1) * s - w, std::fabs(x1 - x0) * s + 2 * w, std::fabs(y1 - y0) * s + 2 * w}, {}, {}, {x0 * s, y0 * s, x1 * s, y1 * s}, {5, w}}, c);
    }
    void squiggle(float x, float y, float w, Color c) override { push({{x * scale, (y - 2.5f) * scale, w * scale, 5 * scale}, {}, {}, {}, {6, 2.6f * scale, 1.1f * scale, 1.15f * scale}}, c); }
    void image(int id, Box r, bool crisp) override {
        if (!hasImage(id)) return;
        shown_.push_back({insts_.size(), id});
        Box p = px(r);
        push({{p.x, p.y, p.w, p.h}, {}, {}, {0, 0, 1, 1}, {7, crisp ? 1.f : 0.f}}, {1, 1, 1, 1});
    }
    void pushClip(Box r) override {
        Box p = px(r), k = clips_.back();
        float x = std::max(p.x, k.x), y = std::max(p.y, k.y);
        clips_.push_back({x, y, std::max(0.f, std::min(p.right(), k.right()) - x), std::max(0.f, std::min(p.bottom(), k.bottom()) - y)});
    }
    void popClip() override { clips_.pop_back(); }

protected:
    // In pixels. kind (p[0]): 0 box, 1 outline, 2 shadow, 3 glyph, 4 colour glyph, 5 line, 6 squiggle, 7 picture
    struct Inst { float rect[4], clip[4], color[4], uv[4], p[4]; };
    struct Glyph { float x = 0, y = 0, w = 0, h = 0, u = 0, v = 0; bool color = false, empty = true; };
    struct Shaped { struct G { int font; uint16_t glyph; float x; }; std::vector<G> glyphs; float width = 0; };
    // Free room in a texture full of glyphs.
    struct Shelf {
        int size = 0, x = 1, y = 1, row = 0;
        bool place(int w, int h, int& ox, int& oy) {
            if (x + w + 1 > size) { x = 1; y += row + 1; row = 0; }
            if (y + h + 1 > size || w + 2 > size) return false;
            ox = x; oy = y;
            x += w + 1;
            row = std::max(row, h);
            return true;
        }
    };
    static constexpr int kMonoAtlas = 2048, kColorAtlas = 1024;

    virtual int makeFontId(const FontSpec& s) = 0;
    virtual FontMetrics makeMetrics(int font) = 0;
    virtual Shaped makeShape(int font, std::string_view s) = 0;
    virtual Glyph makeGlyph(int font, uint16_t glyph, float shift) = 0;  // shift: part of a pixel to the right. Sets full_ when there is no room.
    virtual void makeAtlases() = 0;  // new ones, because earlier frames may still be reading the old
    virtual bool hasImage(int id) const = 0;

    void resetAtlas() { makeAtlases(); glyphs_.clear(); }
    void build(float w, float h, float s, const Draw& draw) {
        if (s != scale) resetAtlas();
        for (int attempt = 0; attempt < 2; attempt++) {
            width = w; height = h; scale = s;
            insts_.clear();
            shown_.clear();
            clips_ = {{0, 0, w * s, h * s}};
            full_ = false;
            draw(*this);
            if (!full_) break;
            resetAtlas();  // start over with only what this frame needs
        }
    }

    std::vector<Inst> insts_;
    std::vector<std::pair<size_t, int>> shown_;  // pictures of this frame, by their place in insts_
    bool full_ = false;

private:
    const Shaped& shape(int f, std::string_view s) {
        key_.assign((const char*)&f, sizeof f);
        key_.append(s);
        auto it = shapes_.find(key_);
        if (it != shapes_.end()) return it->second;
        if (shapes_.size() > 40000) shapes_.clear();
        return shapes_[key_] = makeShape(f, s);
    }
    void putGlyph(const typename Shaped::G& g, float x, float base, Color c) {
        float px = (x + g.x) * scale;
        float whole = std::floor(px + 0.125f);
        int sub = std::clamp((int)((px - whole) * 4 + 0.5f), 0, 3);
        uint64_t key = (uint64_t)g.font << 20 | (uint64_t)g.glyph << 3 | sub;
        auto it = glyphs_.find(key);
        if (it == glyphs_.end()) {
            bool was = full_;
            full_ = false;
            Glyph made = makeGlyph(g.font, g.glyph, sub * 0.25f);
            bool ok = !full_;
            full_ |= was;
            if (!ok) return;
            it = glyphs_.emplace(key, made).first;
        }
        const Glyph& gl = it->second;
        if (gl.empty) return;
        float by = std::round(base * scale);
        push({{whole + gl.x, by + gl.y, gl.w, gl.h}, {}, {}, {gl.u, gl.v, gl.u + gl.w, gl.v + gl.h}, {gl.color ? 4.f : 3.f}}, c);
    }
    void push(Inst i, Color c) {
        const Box& k = clips_.back();
        if (i.rect[0] > k.right() || i.rect[1] > k.bottom() || i.rect[0] + i.rect[2] < k.x || i.rect[1] + i.rect[3] < k.y) return;
        i.clip[0] = k.x; i.clip[1] = k.y; i.clip[2] = k.right(); i.clip[3] = k.bottom();
        i.color[0] = c.r; i.color[1] = c.g; i.color[2] = c.b; i.color[3] = c.a;
        insts_.push_back(i);
    }
    Box px(Box r) const {
        float x = std::round(r.x * scale), y = std::round(r.y * scale);
        return {x, y, std::round(r.right() * scale) - x, std::round(r.bottom() * scale) - y};
    }
    void boxInst(Box p, float kind, float radius, float extra, float grow, Color c) {
        if (p.w <= 0 || p.h <= 0) return;
        radius = std::min({radius * scale, p.w / 2, p.h / 2});
        push({{p.x - grow, p.y - grow, p.w + 2 * grow, p.h + 2 * grow}, {}, {}, {p.x + p.w / 2, p.y + p.h / 2, p.w / 2, p.h / 2}, {kind, radius, extra}}, c);
    }

    std::string key_;
    std::unordered_map<std::string, int> specs_;
    std::unordered_map<int, FontMetrics> metrics_;
    std::unordered_map<std::string, Shaped> shapes_;
    std::unordered_map<uint64_t, Glyph> glyphs_;
    std::vector<Box> clips_{{}};
};
