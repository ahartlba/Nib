#pragma once
#include <functional>
#include <memory>
#include <string>
#include "../ui/canvas.h"

struct SDL_Window;

class Renderer {
public:
    // The window has to have been made for OpenGL. Every call comes from the main thread.
    static std::unique_ptr<Renderer> create(SDL_Window* window, const std::string& fontDir, std::string& error);
    virtual ~Renderer() = default;
    virtual bool familyExists(const std::string& family) = 0;
    virtual int addImage(const void* bgra, int w, int h, bool shrinks = false) = 0;  // premultiplied; shrinks: looks good when drawn much smaller
    virtual void dropImage(int id) = 0;
    using Draw = std::function<void(Canvas&)>;
    virtual void present(int pixelsWide, int pixelsHigh, float scale, Color clear, const Draw& draw) = 0;
    virtual void rehearse(float w, float h, float scale, const Draw& draw) = 0;  // builds a frame without drawing it
    virtual bool snapshot(const std::string& png, float w, float h, float scale, Color clear, const Draw& draw) = 0;
};
