#import "renderer.h"
#import <AppKit/AppKit.h>
#import <CoreText/CoreText.h>
#import <ImageIO/ImageIO.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <cmath>
#include <map>
#include <unordered_map>
#include "../ui/painter.h"

// Everything on screen is one instanced draw call: rounded boxes, shadows, lines and glyphs.
static NSString* const kShader = @R"(
#include <metal_stdlib>
using namespace metal;
struct Inst { float4 rect, clip, color, uv; float4 p; };
struct V { float4 pos [[position]]; float2 at; float2 uv; uint id [[flat]]; };
vertex V vs(uint v [[vertex_id]], uint i [[instance_id]], const device Inst* in [[buffer(0)]], constant float2& size [[buffer(1)]]) {
    float2 c = float2(v & 1, v >> 1);
    Inst q = in[i];
    V o;
    o.at = q.rect.xy + c * q.rect.zw;
    o.uv = mix(q.uv.xy, q.uv.zw, c);
    o.pos = float4(o.at / size * float2(2, -2) + float2(-1, 1), 0, 1);
    o.id = i;
    return o;
}
static float box(float2 p, float2 half_, float r) { float2 q = abs(p) - half_ + r; return length(max(q, 0)) + min(max(q.x, q.y), 0.0) - r; }
fragment float4 fs(V v [[stage_in]], const device Inst* in [[buffer(0)]], texture2d<float> mono [[texture(0)]], texture2d<float> color [[texture(1)]], texture2d<float> image [[texture(2)]]) {
    constexpr sampler smooth(filter::linear, mip_filter::linear, address::clamp_to_edge);
    constexpr sampler s(filter::nearest, coord::pixel);
    const device Inst& q = in[v.id];
    float2 p = v.at;
    if (p.x < q.clip.x || p.y < q.clip.y || p.x > q.clip.z || p.y > q.clip.w) discard_fragment();
    int kind = int(q.p.x);
    float a = 1;
    if (kind == 0 || kind == 1) {
        if (kind == 1 || q.p.y > 0) {
            float d = box(p - q.uv.xy, q.uv.zw, q.p.y);
            a = clamp(0.5 - d, 0.0, 1.0);
            if (kind == 1) a *= clamp(d + q.p.z + 0.5, 0.0, 1.0);
        }
    } else if (kind == 2) {
        float d = box(p - q.uv.xy, q.uv.zw, q.p.y);
        float t = clamp(0.5 - d / (2 * q.p.z), 0.0, 1.0);
        a = t * t * (3 - 2 * t);
    } else if (kind == 3) a = mono.sample(s, v.uv).r;
    else if (kind == 4) return color.sample(s, v.uv) * q.color.a;
    else if (kind == 7) return q.p.y > 0 ? image.sample(s, v.uv * float2(image.get_width(), image.get_height())) : image.sample(smooth, v.uv);
    else if (kind == 5) {
        float2 pa = p - q.uv.xy, ba = q.uv.zw - q.uv.xy;
        float h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-4), 0.0, 1.0);
        a = clamp(q.p.y * 0.5 + 0.5 - length(pa - ba * h), 0.0, 1.0);
    } else if (kind == 6) {
        float w = q.p.y, y = q.rect.y + q.rect.w * 0.5;
        float ph = (p.x - q.rect.x) * M_PI_F / w;
        float d = abs(p.y - y - sin(ph) * q.p.z) / sqrt(1 + pow(cos(ph) * q.p.z * M_PI_F / w, 2.0));
        a = clamp(q.p.w * 0.5 + 0.5 - d, 0.0, 1.0);
    }
    a *= q.color.a;
    return float4(q.color.rgb * a, a);
}
)";

namespace {
struct Atlas { id<MTLTexture> tex; };

class MetalRenderer final : public Renderer, public Painter {
    using Draw = Painter::Draw;
public:
    MetalRenderer(std::string fontDir) : fontDir_(std::move(fontDir)) {}
    ~MetalRenderer() override { for (auto f : cts_) CFRelease(f); }

    bool init() {
        dev_ = MTLCreateSystemDefaultDevice();
        if (!dev_) return false;
        queue_ = [dev_ newCommandQueue];
        NSError* err = nil;
        id<MTLLibrary> lib = [dev_ newLibraryWithSource:kShader options:nil error:&err];
        if (!lib) { NSLog(@"Shader error: %@", err); return false; }
        MTLRenderPipelineDescriptor* d = [MTLRenderPipelineDescriptor new];
        d.vertexFunction = [lib newFunctionWithName:@"vs"];
        d.fragmentFunction = [lib newFunctionWithName:@"fs"];
        auto c = d.colorAttachments[0];
        c.pixelFormat = MTLPixelFormatBGRA8Unorm;
        c.blendingEnabled = YES;
        c.sourceRGBBlendFactor = c.sourceAlphaBlendFactor = MTLBlendFactorOne;
        c.destinationRGBBlendFactor = c.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
        pipe_ = [dev_ newRenderPipelineStateWithDescriptor:d error:&err];
        if (!pipe_) { NSLog(@"Pipeline error: %@", err); return false; }
        makeAtlases();
        return true;
    }
    id<MTLDevice> device() override { return dev_; }

    // ------------------------------------------------------------ fonts
    static const char* bundled(const std::string& f) {
        static const std::map<std::string, const char*> m = {{"jetbrains mono", "JetBrainsMono-%s.ttf"}, {"ibm plex mono", "IBMPlexMono-%s.ttf"}, {"geist mono", "GeistMono-%s.ttf"}, {"commit mono", "CommitMono-%s.otf"}};
        auto it = m.find(lower(f));
        return it == m.end() ? nullptr : it->second;
    }
    static bool isSystem(const std::string& f) { return f.empty() || f == "System" || f == "SF Pro" || f == "SF Mono" || f == "system"; }
    static NSString* ns(const std::string& s) { return [NSString stringWithUTF8String:s.c_str()] ?: @""; }
    bool familyExists(const std::string& f) override {
        return isSystem(f) || bundled(f) || [NSFontManager.sharedFontManager availableMembersOfFontFamily:ns(f)].count > 0;
    }
    CTFontRef makeFont(const FontSpec& s) {
        CTFontRef base = nullptr;
        if (const char* pat = bundled(s.family)) {
            char name[64];
            snprintf(name, sizeof name, pat, s.bold && s.italic ? "BoldItalic" : s.bold ? "Bold" : s.italic ? "Italic" : "Regular");
            NSURL* url = [NSURL fileURLWithPath:ns(fontDir_ + "/" + name)];
            NSArray* ds = CFBridgingRelease(CTFontManagerCreateFontDescriptorsFromURL((__bridge CFURLRef)url));
            if (ds.count) base = CTFontCreateWithFontDescriptor((__bridge CTFontDescriptorRef)ds[0], s.size, nullptr);
        }
        if (!base) {
            NSFont* f = nil;
            NSFontWeight w = s.bold ? NSFontWeightSemibold : NSFontWeightRegular;
            if (!isSystem(s.family))
                f = [NSFontManager.sharedFontManager fontWithFamily:ns(s.family) traits:(s.bold ? NSBoldFontMask : 0) | (s.italic ? NSItalicFontMask : 0) weight:s.bold ? 9 : 5 size:s.size];
            if (!f) {
                bool ui = s.family == "System" || s.family == "SF Pro" || s.family == "system";
                f = ui ? [NSFont systemFontOfSize:s.size weight:w] : [NSFont monospacedSystemFontOfSize:s.size weight:w];
                if (s.italic) f = [NSFont fontWithDescriptor:[f.fontDescriptor fontDescriptorWithSymbolicTraits:NSFontDescriptorTraitItalic] size:s.size] ?: f;
            }
            base = (CTFontRef)CFBridgingRetain(f);
        }
        if (!s.ligatures) {
            NSArray* off = @[@{(id)kCTFontOpenTypeFeatureTag: @"calt", (id)kCTFontOpenTypeFeatureValue: @0}, @{(id)kCTFontOpenTypeFeatureTag: @"liga", (id)kCTFontOpenTypeFeatureValue: @0}];
            CTFontDescriptorRef d = CTFontDescriptorCreateWithAttributes((__bridge CFDictionaryRef)@{(id)kCTFontFeatureSettingsAttribute: off});
            CTFontRef plain = CTFontCreateCopyWithAttributes(base, s.size, nullptr, d);
            CFRelease(d);
            if (plain) { CFRelease(base); base = plain; }
        }
        return base;
    }
    int intern(CTFontRef f) {
        for (size_t i = 0; i < cts_.size(); i++) if (cts_[i] == f || CFEqual(cts_[i], f)) return (int)i;
        cts_.push_back((CTFontRef)CFRetain(f));
        return (int)cts_.size() - 1;
    }
    int makeFontId(const FontSpec& s) override {
        CTFontRef f = makeFont(s);
        int id = intern(f);
        CFRelease(f);
        return id;
    }
    FontMetrics makeMetrics(int f) override {
        CTFontRef ct = cts_[f];
        UniChar c = '0';
        CGGlyph g = 0;
        CGSize adv{};
        CTFontGetGlyphsForCharacters(ct, &c, &g, 1);
        CTFontGetAdvancesForGlyphs(ct, kCTFontOrientationHorizontal, &g, &adv, 1);
        return {(float)CTFontGetAscent(ct), (float)CTFontGetDescent(ct), (float)adv.width, (float)CTFontGetXHeight(ct)};
    }
    Shaped makeShape(int f, std::string_view s) override {
        Shaped out;
        CFStringRef str = CFStringCreateWithBytes(nullptr, (const UInt8*)s.data(), s.size(), kCFStringEncodingUTF8, false);
        if (!str) {  // invalid UTF-8: show replacement characters
            std::string fix;
            for (size_t i = 0; i < s.size();) appendUtf8(fix, decodeUtf8(s, i));
            str = CFStringCreateWithBytes(nullptr, (const UInt8*)fix.data(), fix.size(), kCFStringEncodingUTF8, false);
        }
        NSDictionary* at = @{(id)kCTFontAttributeName: (__bridge id)cts_[f]};
        CFAttributedStringRef as = CFAttributedStringCreate(nullptr, str, (__bridge CFDictionaryRef)at);
        CTLineRef line = CTLineCreateWithAttributedString(as);
        out.width = (float)CTLineGetTypographicBounds(line, nullptr, nullptr, nullptr);
        CFArrayRef runs = CTLineGetGlyphRuns(line);
        for (CFIndex i = 0; i < CFArrayGetCount(runs); i++) {
            CTRunRef run = (CTRunRef)CFArrayGetValueAtIndex(runs, i);
            int rf = intern((CTFontRef)CFDictionaryGetValue(CTRunGetAttributes(run), kCTFontAttributeName));
            CFIndex n = CTRunGetGlyphCount(run);
            std::vector<CGGlyph> g(n);
            std::vector<CGPoint> p(n);
            CTRunGetGlyphs(run, {0, 0}, g.data());
            CTRunGetPositions(run, {0, 0}, p.data());
            for (CFIndex k = 0; k < n; k++) out.glyphs.push_back({rf, g[k], (float)p[k].x});
        }
        CFRelease(line); CFRelease(as); CFRelease(str);
        return out;
    }
    Glyph makeGlyph(int f, uint16_t g, float fx) override {
        Glyph out;
        CTFontRef ct = cts_[f];
        CGRect b;
        CTFontGetBoundingRectsForGlyphs(ct, kCTFontOrientationHorizontal, &g, &b, 1);
        out.color = CTFontGetSymbolicTraits(ct) & kCTFontTraitColorGlyphs;
        if (b.size.width > 0 && b.size.height > 0) {
            float s = scale;
            int x0 = (int)floor(b.origin.x * s + fx) - 1, y0 = (int)floor(b.origin.y * s) - 1;
            int w = (int)ceil(CGRectGetMaxX(b) * s + fx) + 1 - x0, h = (int)ceil(CGRectGetMaxY(b) * s) + 1 - y0;
            int ax, ay;
            Shelf& shelf = out.color ? colorShelf_ : monoShelf_;
            if (w < shelf.size / 2 && h < shelf.size / 2) {
                if (!shelf.place(w, h, ax, ay)) { full_ = true; return {}; }
                int bpp = out.color ? 4 : 1;
                std::vector<uint8_t> px(w * h * bpp);
                CGColorSpaceRef cs = out.color ? CGColorSpaceCreateWithName(kCGColorSpaceSRGB) : nullptr;
                CGContextRef cg = CGBitmapContextCreate(px.data(), w, h, 8, w * bpp, cs, out.color ? (uint32_t)kCGImageAlphaPremultipliedFirst | (uint32_t)kCGBitmapByteOrder32Little : (uint32_t)kCGImageAlphaOnly);
                CGContextSetShouldSmoothFonts(cg, false);
                CGContextSetShouldSubpixelPositionFonts(cg, true);
                CGContextSetShouldSubpixelQuantizeFonts(cg, false);
                CGContextTranslateCTM(cg, fx - x0, -y0);
                CGContextScaleCTM(cg, s, s);
                CGPoint at = CGPointZero;
                CTFontDrawGlyphs(ct, &g, &at, 1, cg);
                CGContextRelease(cg);
                if (cs) CGColorSpaceRelease(cs);
                [(out.color ? color_ : mono_).tex replaceRegion:MTLRegionMake2D(ax, ay, w, h) mipmapLevel:0 withBytes:px.data() bytesPerRow:w * bpp];
                out.x = x0; out.y = -(y0 + h); out.w = w; out.h = h; out.u = ax; out.v = ay;
                out.empty = false;
            }
        }
        return out;
    }

    // ------------------------------------------------------------ pictures
    int addImage(const void* bgra, int w, int h, bool shrinks) override {
        MTLTextureDescriptor* d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:w height:h mipmapped:shrinks];
        d.storageMode = textures();
        id<MTLTexture> t = [dev_ newTextureWithDescriptor:d];
        if (!t) return 0;
        [t replaceRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:0 withBytes:bgra bytesPerRow:w * 4];
        if (t.mipmapLevelCount > 1) {
            id<MTLCommandBuffer> cb = [queue_ commandBuffer];
            id<MTLBlitCommandEncoder> e = [cb blitCommandEncoder];
            [e generateMipmapsForTexture:t];
            [e endEncoding];
            [cb commit];
        }
        images_[++lastImage_] = t;
        return lastImage_;
    }
    int showTexture(int old, id<MTLTexture> t) override { if (!old) old = ++lastImage_; images_[old] = t; return old; }
    void dropImage(int id) override { images_.erase(id); }
    bool hasImage(int id) const override { return images_.count(id) > 0; }

    // ------------------------------------------------------------ frames
    void encode(id<MTLCommandBuffer> cb, id<MTLTexture> target, Color clear) {
        MTLRenderPassDescriptor* rp = [MTLRenderPassDescriptor new];
        rp.colorAttachments[0].texture = target;
        rp.colorAttachments[0].loadAction = MTLLoadActionClear;
        rp.colorAttachments[0].storeAction = MTLStoreActionStore;
        rp.colorAttachments[0].clearColor = MTLClearColorMake(clear.r, clear.g, clear.b, 1);
        id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:rp];
        if (!insts_.empty()) {
            id<MTLBuffer> buf = [dev_ newBufferWithBytes:insts_.data() length:insts_.size() * sizeof(Inst) options:MTLResourceStorageModeShared];
            float size[2] = {(float)target.width, (float)target.height};
            [e setRenderPipelineState:pipe_];
            [e setVertexBuffer:buf offset:0 atIndex:0];
            [e setVertexBytes:size length:sizeof size atIndex:1];
            [e setFragmentBuffer:buf offset:0 atIndex:0];
            [e setFragmentTexture:mono_.tex atIndex:0];
            [e setFragmentTexture:color_.tex atIndex:1];
            // One run per picture, because each needs its own texture.
            for (size_t k = 0, from = 0; k <= shown_.size(); k++) {
                size_t to = k < shown_.size() ? shown_[k].first : insts_.size();
                [e setFragmentTexture:k ? images_[shown_[k - 1].second] : color_.tex atIndex:2];
                if (to > from) [e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4 instanceCount:to - from baseInstance:from];
                from = to;
            }
        }
        [e endEncoding];
    }
    void present(CAMetalLayer* layer, float w, float h, float s, Color clear, bool sync, const Draw& draw) override {
        @autoreleasepool {
            build(w, h, s, draw);
            id<CAMetalDrawable> d = [layer nextDrawable];
            if (!d) return;
            static bool told = !getenv("NIB_TIMES");  // for tools/bench.py: when the first frame was on the screen
            if (!told) [d addPresentedHandler:^(id<MTLDrawable> x) {
                if (told || !x.presentedTime) return;  // 0: another frame took its place
                told = true;
                printf("clock shown %.1f\n", ([NSDate date].timeIntervalSince1970 + x.presentedTime - CACurrentMediaTime()) * 1000);
                fflush(stdout);
            }];
            id<MTLCommandBuffer> cb = [queue_ commandBuffer];
            encode(cb, d.texture, clear);
            if (sync) { [cb commit]; [cb waitUntilScheduled]; [d present]; }
            else { [cb presentDrawable:d]; [cb commit]; }
        }
    }
    void rehearse(float w, float h, float s, const Draw& draw) override { @autoreleasepool { build(w, h, s, draw); } }
    bool snapshot(const std::string& path, float w, float h, float s, Color clear, const Draw& draw) override {
        @autoreleasepool {
            build(w, h, s, draw);
            int pw = (int)(w * s), ph = (int)(h * s);
            MTLTextureDescriptor* td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:pw height:ph mipmapped:NO];
            td.usage = MTLTextureUsageRenderTarget;
            td.storageMode = textures();
            id<MTLTexture> t = [dev_ newTextureWithDescriptor:td];
            id<MTLCommandBuffer> cb = [queue_ commandBuffer];
            encode(cb, t, clear);
            if (t.storageMode == MTLStorageModeManaged) {
                id<MTLBlitCommandEncoder> e = [cb blitCommandEncoder];
                [e synchronizeResource:t];
                [e endEncoding];
            }
            [cb commit];
            [cb waitUntilCompleted];
            std::vector<uint8_t> px(pw * ph * 4);
            [t getBytes:px.data() bytesPerRow:pw * 4 fromRegion:MTLRegionMake2D(0, 0, pw, ph) mipmapLevel:0];
            CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
            CGContextRef cg = CGBitmapContextCreate(px.data(), pw, ph, 8, pw * 4, cs, (uint32_t)kCGImageAlphaNoneSkipFirst | (uint32_t)kCGBitmapByteOrder32Little);
            CGImageRef img = CGBitmapContextCreateImage(cg);
            NSURL* url = [NSURL fileURLWithPath:ns(path)];
            CGImageDestinationRef dst = CGImageDestinationCreateWithURL((__bridge CFURLRef)url, (__bridge CFStringRef)UTTypePNG.identifier, 1, nullptr);
            bool ok = false;
            if (dst) { CGImageDestinationAddImage(dst, img, nullptr); ok = CGImageDestinationFinalize(dst); CFRelease(dst); }
            CGImageRelease(img); CGContextRelease(cg); CGColorSpaceRelease(cs);
            return ok;
        }
    }

private:
    // Graphics cards of Intel Macs keep their own copy of a texture.
    MTLStorageMode textures() const { return dev_.hasUnifiedMemory ? MTLStorageModeShared : MTLStorageModeManaged; }
    Atlas makeAtlas(int n, MTLPixelFormat f) {
        MTLTextureDescriptor* d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:f width:n height:n mipmapped:NO];
        d.storageMode = textures();
        return {[dev_ newTextureWithDescriptor:d]};
    }
    void makeAtlases() override {
        mono_ = makeAtlas(kMonoAtlas, MTLPixelFormatR8Unorm);
        color_ = makeAtlas(kColorAtlas, MTLPixelFormatBGRA8Unorm);
        monoShelf_ = {kMonoAtlas};
        colorShelf_ = {kColorAtlas};
    }
    std::string fontDir_;
    id<MTLDevice> dev_;
    id<MTLCommandQueue> queue_;
    id<MTLRenderPipelineState> pipe_;
    Atlas mono_, color_;
    Shelf monoShelf_, colorShelf_;
    std::unordered_map<int, id<MTLTexture>> images_;
    int lastImage_ = 0;
    std::vector<CTFontRef> cts_;
};
}  // namespace

std::unique_ptr<Renderer> Renderer::create(const std::string& fontDir) {
    auto r = std::make_unique<MetalRenderer>(fontDir);
    if (!r->init()) return nullptr;
    return r;
}
