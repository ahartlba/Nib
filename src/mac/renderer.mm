#import "renderer.h"
#import <AppKit/AppKit.h>
#import <CoreText/CoreText.h>
#import <ImageIO/ImageIO.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <cmath>
#include <map>
#include <unordered_map>
#include "text.h"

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
struct Inst { float rect[4], clip[4], color[4], uv[4], p[4]; };
struct Glyph { float x = 0, y = 0, w = 0, h = 0, u = 0, v = 0; bool color = false, empty = true; };
struct Shaped { struct G { int font; CGGlyph glyph; float x; }; std::vector<G> glyphs; float width = 0; };

struct Atlas {
    id<MTLTexture> tex;
    int size, x = 1, y = 1, row = 0;
    bool place(int w, int h, int& ox, int& oy) {
        if (x + w + 1 > size) { x = 1; y += row + 1; row = 0; }
        if (y + h + 1 > size || w + 2 > size) return false;
        ox = x; oy = y;
        x += w + 1;
        row = std::max(row, h);
        return true;
    }
    void reset() { x = y = 1; row = 0; }
};

class MetalRenderer final : public Renderer, public Canvas {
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
        mono_ = makeAtlas(2048, MTLPixelFormatR8Unorm);
        color_ = makeAtlas(1024, MTLPixelFormatBGRA8Unorm);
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
    int font(const FontSpec& s) override {
        // Asked for several times per frame, so the key must be cheap to build.
        std::string key = s.family;
        key.append((const char*)&s.size, sizeof s.size);
        key += char('0' + s.bold + 2 * s.italic + 4 * s.ligatures);
        auto it = specs_.find(key);
        if (it != specs_.end()) return it->second;
        CTFontRef f = makeFont(s);
        int id = intern(f);
        CFRelease(f);
        return specs_[key] = id;
    }
    FontMetrics metrics(int f) override {
        auto it = metrics_.find(f);
        if (it != metrics_.end()) return it->second;
        CTFontRef ct = cts_[f];
        UniChar c = '0';
        CGGlyph g = 0;
        CGSize adv{};
        CTFontGetGlyphsForCharacters(ct, &c, &g, 1);
        CTFontGetAdvancesForGlyphs(ct, kCTFontOrientationHorizontal, &g, &adv, 1);
        return metrics_[f] = {(float)CTFontGetAscent(ct), (float)CTFontGetDescent(ct), (float)adv.width, (float)CTFontGetXHeight(ct)};
    }
    const Shaped& shape(int f, std::string_view s) {
        key_.assign((const char*)&f, sizeof f);
        key_.append(s);
        auto it = shapes_.find(key_);
        if (it != shapes_.end()) return it->second;
        if (shapes_.size() > 40000) shapes_.clear();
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
        return shapes_[key_] = std::move(out);
    }
    const Glyph& glyph(int f, CGGlyph g, int sub) {
        uint64_t key = (uint64_t)f << 20 | (uint64_t)g << 3 | sub;
        auto it = glyphs_.find(key);
        if (it != glyphs_.end()) return it->second;
        Glyph out;
        CTFontRef ct = cts_[f];
        CGRect b;
        CTFontGetBoundingRectsForGlyphs(ct, kCTFontOrientationHorizontal, &g, &b, 1);
        out.color = CTFontGetSymbolicTraits(ct) & kCTFontTraitColorGlyphs;
        if (b.size.width > 0 && b.size.height > 0) {
            float s = scale, fx = sub * 0.25f;
            int x0 = (int)floor(b.origin.x * s + fx) - 1, y0 = (int)floor(b.origin.y * s) - 1;
            int w = (int)ceil(CGRectGetMaxX(b) * s + fx) + 1 - x0, h = (int)ceil(CGRectGetMaxY(b) * s) + 1 - y0;
            int ax, ay;
            Atlas& atlas = out.color ? color_ : mono_;
            if (w < atlas.size / 2 && h < atlas.size / 2) {
                if (!atlas.place(w, h, ax, ay)) { full_ = true; static Glyph none; return none; }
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
                [atlas.tex replaceRegion:MTLRegionMake2D(ax, ay, w, h) mipmapLevel:0 withBytes:px.data() bytesPerRow:w * bpp];
                out.x = x0; out.y = -(y0 + h); out.w = w; out.h = h; out.u = ax; out.v = ay;
                out.empty = false;
            }
        }
        return glyphs_[key] = out;
    }
    void putGlyph(const Shaped::G& g, float x, float base, Color c) {
        float px = (x + g.x) * scale;
        float whole = floor(px + 0.125f);
        int sub = std::clamp((int)((px - whole) * 4 + 0.5f), 0, 3);
        const Glyph& gl = glyph(g.font, g.glyph, sub);
        if (gl.empty) return;
        float by = round(base * scale);
        Inst i{{whole + gl.x, by + gl.y, gl.w, gl.h}, {}, {}, {gl.u, gl.v, gl.u + gl.w, gl.v + gl.h}, {gl.color ? 4.f : 3.f}};
        push(i, c);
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

    // ------------------------------------------------------------ shapes
    void push(Inst i, Color c) {
        const Box& k = clips_.back();
        if (i.rect[0] > k.right() || i.rect[1] > k.bottom() || i.rect[0] + i.rect[2] < k.x || i.rect[1] + i.rect[3] < k.y) return;
        i.clip[0] = k.x; i.clip[1] = k.y; i.clip[2] = k.right(); i.clip[3] = k.bottom();
        i.color[0] = c.r; i.color[1] = c.g; i.color[2] = c.b; i.color[3] = c.a;
        insts_.push_back(i);
    }
    Box px(Box r) const {
        float x = round(r.x * scale), y = round(r.y * scale);
        return {x, y, round(r.right() * scale) - x, round(r.bottom() * scale) - y};
    }
    void boxInst(Box p, float kind, float radius, float extra, float grow, Color c) {
        if (p.w <= 0 || p.h <= 0) return;
        radius = std::min({radius * scale, p.w / 2, p.h / 2});
        push({{p.x - grow, p.y - grow, p.w + 2 * grow, p.h + 2 * grow}, {}, {}, {p.x + p.w / 2, p.y + p.h / 2, p.w / 2, p.h / 2}, {kind, radius, extra}}, c);
    }
    void rect(Box r, Color c, float radius) override { boxInst(px(r), 0, radius, 0, 0, c); }
    void frame(Box r, Color c, float radius, float t) override { boxInst(px(r), 1, radius, std::max(1.f, t * scale), 0, c); }
    void shadow(Box r, Color c, float radius, float blur) override { boxInst(px(r), 2, radius + blur / 2, blur * scale, blur * scale, c); }
    void line(float x0, float y0, float x1, float y1, Color c, float t) override {
        float s = scale, w = t * s;
        push({{(std::min(x0, x1)) * s - w, std::min(y0, y1) * s - w, fabsf(x1 - x0) * s + 2 * w, fabsf(y1 - y0) * s + 2 * w}, {}, {}, {x0 * s, y0 * s, x1 * s, y1 * s}, {5, w}}, c);
    }
    void squiggle(float x, float y, float w, Color c) override { push({{x * scale, (y - 2.5f) * scale, w * scale, 5 * scale}, {}, {}, {}, {6, 2.6f * scale, 1.1f * scale, 1.15f * scale}}, c); }
    int addImage(const void* bgra, int w, int h, bool shrinks) override {
        MTLTextureDescriptor* d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:w height:h mipmapped:shrinks];
        d.storageMode = MTLStorageModeShared;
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
    void dropImage(int id) override { images_.erase(id); }
    void image(int id, Box r, bool crisp) override {
        auto it = images_.find(id);
        if (it == images_.end()) return;
        shown_.push_back({insts_.size(), it->second});
        Box p = px(r);
        push({{p.x, p.y, p.w, p.h}, {}, {}, {0, 0, 1, 1}, {7, crisp ? 1.f : 0.f}}, {1, 1, 1, 1});
    }
    void pushClip(Box r) override {
        Box p = px(r), k = clips_.back();
        float x = std::max(p.x, k.x), y = std::max(p.y, k.y);
        clips_.push_back({x, y, std::max(0.f, std::min(p.right(), k.right()) - x), std::max(0.f, std::min(p.bottom(), k.bottom()) - y)});
    }
    void popClip() override { clips_.pop_back(); }

    // ------------------------------------------------------------ frames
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
                [e setFragmentTexture:k ? shown_[k - 1].second : color_.tex atIndex:2];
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
            td.storageMode = MTLStorageModeShared;
            id<MTLTexture> t = [dev_ newTextureWithDescriptor:td];
            id<MTLCommandBuffer> cb = [queue_ commandBuffer];
            encode(cb, t, clear);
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
    Atlas makeAtlas(int n, MTLPixelFormat f) {
        MTLTextureDescriptor* d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:f width:n height:n mipmapped:NO];
        d.storageMode = MTLStorageModeShared;
        return {[dev_ newTextureWithDescriptor:d], n};
    }
    void resetAtlas() {
        // New textures, because earlier frames may still be reading the old ones.
        mono_ = makeAtlas(2048, MTLPixelFormatR8Unorm);
        color_ = makeAtlas(1024, MTLPixelFormatBGRA8Unorm);
        glyphs_.clear();
    }
    std::string fontDir_, key_;
    id<MTLDevice> dev_;
    id<MTLCommandQueue> queue_;
    id<MTLRenderPipelineState> pipe_;
    Atlas mono_, color_;
    std::unordered_map<int, id<MTLTexture>> images_;
    std::vector<std::pair<size_t, id<MTLTexture>>> shown_;  // pictures of this frame, by their place in insts_
    int lastImage_ = 0;
    bool full_ = false;
    std::vector<CTFontRef> cts_;
    std::unordered_map<std::string, int> specs_;
    std::unordered_map<int, FontMetrics> metrics_;
    std::unordered_map<std::string, Shaped> shapes_;
    std::unordered_map<uint64_t, Glyph> glyphs_;
    std::vector<Inst> insts_;
    std::vector<Box> clips_{{}};
};
}  // namespace

std::unique_ptr<Renderer> Renderer::create(const std::string& fontDir) {
    auto r = std::make_unique<MetalRenderer>(fontDir);
    if (!r->init()) return nullptr;
    return r;
}
