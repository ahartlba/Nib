#pragma once
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#include <functional>
#include <memory>
#include "../ui/canvas.h"

class Renderer {
public:
    static std::unique_ptr<Renderer> create(const std::string& fontDir);
    virtual ~Renderer() = default;
    virtual id<MTLDevice> device() = 0;
    virtual bool familyExists(const std::string& family) = 0;
    virtual int addImage(const void* bgra, int w, int h, bool shrinks = false) = 0;  // premultiplied; shrinks: looks good when drawn much smaller
    virtual int showTexture(int old, id<MTLTexture> t) = 0;  // in place of that picture, or as a new one if old is 0
    virtual void dropImage(int id) = 0;
    using Draw = std::function<void(Canvas&)>;
    virtual void present(CAMetalLayer* layer, float w, float h, float scale, Color clear, bool sync, const Draw& draw) = 0;
    virtual void rehearse(float w, float h, float scale, const Draw& draw) = 0;  // builds a frame without drawing it
    virtual bool snapshot(const std::string& png, float w, float h, float scale, Color clear, const Draw& draw) = 0;
};
