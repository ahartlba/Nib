#pragma once
#include <string>
#include <string_view>
#include "config.h"

struct Box {
    float x = 0, y = 0, w = 0, h = 0;
    float right() const { return x + w; }
    float bottom() const { return y + h; }
    bool has(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
    Box inset(float d) const { return {x + d, y + d, w - 2 * d, h - 2 * d}; }
    Box inset(float dx, float dy) const { return {x + dx, y + dy, w - 2 * dx, h - 2 * dy}; }
};
struct FontSpec {
    std::string family;
    float size = 13;
    bool bold = false, italic = false, ligatures = true;
};
struct FontMetrics { float ascent, descent, advance, xHeight; };

// Drawing surface in points, origin at the top left. Implemented by the platform.
class Canvas {
public:
    virtual ~Canvas() = default;
    float width = 0, height = 0, scale = 2;

    virtual int font(const FontSpec& spec) = 0;
    virtual FontMetrics metrics(int font) = 0;
    virtual float measure(int font, std::string_view s) = 0;
    virtual float text(int font, float x, float baseline, std::string_view s, Color c) = 0;  // returns the advance
    // Places every character on a fixed grid. Text must not contain tabs.
    virtual void grid(int font, float x, float baseline, float cell, std::string_view s, Color c) = 0;

    virtual void rect(Box r, Color fill, float radius = 0) = 0;
    virtual void frame(Box r, Color line, float radius, float thickness = 1) = 0;
    virtual void shadow(Box r, Color c, float radius, float blur) = 0;
    virtual void line(float x0, float y0, float x1, float y1, Color c, float thickness = 1.25f) = 0;
    virtual void squiggle(float x, float y, float w, Color c) = 0;
    virtual void image(int id, Box r, bool crisp = false) = 0;  // from Platform; crisp keeps the pixels square
    virtual void pushClip(Box r) = 0;
    virtual void popClip() = 0;
};
