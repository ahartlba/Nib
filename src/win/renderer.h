#pragma once
#include <functional>
#include <memory>
#include <string>
#include "../ui/canvas.h"
#include "win.h"

class Renderer {
public:
    static std::unique_ptr<Renderer> create(const std::string& fontDir);
    virtual ~Renderer() = default;
    virtual bool familyExists(const std::string& family) = 0;
    virtual int addImage(const void* bgra, int w, int h, bool shrinks = false) = 0;  // premultiplied; shrinks: looks good when drawn much smaller
    virtual void dropImage(int id) = 0;
    using Draw = std::function<void(Canvas&)>;
    virtual bool present(HWND window, float w, float h, float scale, Color clear, const Draw& draw) = 0;  // false while nobody can see it
    virtual void rehearse(float w, float h, float scale, const Draw& draw) = 0;  // builds a frame without drawing it
    virtual bool snapshot(const std::string& png, float w, float h, float scale, Color clear, const Draw& draw) = 0;
    std::function<void()> onLost;  // the graphics card was reset, and all pictures are gone
};
