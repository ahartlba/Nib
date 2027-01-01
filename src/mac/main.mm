#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>
#import <QuartzCore/CADisplayLink.h>
#include <signal.h>
#include <sys/stat.h>
#include "../ui/app.h"
#include "../ui/menus.h"
#include "../ui/script.h"
#include "nib_version.h"
#include "programs.h"
#import <ImageIO/ImageIO.h>
#import "renderer.h"
#include "video.h"
#include "text.h"

static NSString* ns(const std::string& s) { return [NSString stringWithUTF8String:s.c_str()] ?: @""; }
static std::string str(NSString* s) { return s.length ? std::string(s.UTF8String ?: "") : ""; }
static double clockNow() { return CACurrentMediaTime(); }

struct Options {
    std::vector<std::string> paths;
    std::string config, state, script;
    float w = 1180, h = 760;
    int dark = -1;  // -1 follows the system
    bool fresh = false;
};

// ---------------------------------------------------------------- keyboard

// Names of a key press in shortcut notation, most literal first. Later entries make shortcuts
// written for a US keyboard reachable on other layouts, e.g. Cmd+/ via Cmd+Shift+7 on German.
static std::vector<std::string> chordsFor(NSEvent* e) {
    static const std::map<int, std::string> special = {
        {kVK_Return, "enter"}, {kVK_ANSI_KeypadEnter, "enter"}, {kVK_Tab, "tab"}, {kVK_Space, "space"}, {kVK_Delete, "backspace"}, {kVK_ForwardDelete, "delete"}, {kVK_Escape, "escape"},
        {kVK_LeftArrow, "left"}, {kVK_RightArrow, "right"}, {kVK_UpArrow, "up"}, {kVK_DownArrow, "down"}, {kVK_Home, "home"}, {kVK_End, "end"}, {kVK_PageUp, "pageup"}, {kVK_PageDown, "pagedown"},
        {kVK_F1, "f1"}, {kVK_F2, "f2"}, {kVK_F3, "f3"}, {kVK_F4, "f4"}, {kVK_F5, "f5"}, {kVK_F6, "f6"}, {kVK_F7, "f7"}, {kVK_F8, "f8"}, {kVK_F9, "f9"}, {kVK_F10, "f10"}, {kVK_F11, "f11"}, {kVK_F12, "f12"}};
    static const std::map<int, std::string> us = {{kVK_ANSI_Grave, "`"}, {kVK_ANSI_LeftBracket, "["}, {kVK_ANSI_RightBracket, "]"}, {kVK_ANSI_Backslash, "\\"}, {kVK_ANSI_Slash, "/"}, {kVK_ANSI_Minus, "-"}, {kVK_ANSI_Equal, "="}, {kVK_ANSI_Comma, ","}, {kVK_ANSI_Period, "."}, {kVK_ANSI_Semicolon, ";"}, {kVK_ANSI_Quote, "'"}, {kVK_ISO_Section, "`"}};
    NSEventModifierFlags f = e.modifierFlags;
    bool cmd = f & NSEventModifierFlagCommand, ctrl = f & NSEventModifierFlagControl, alt = f & NSEventModifierFlagOption, shift = f & NSEventModifierFlagShift;
    auto make = [&](const std::string& k, bool sh, bool al) { return std::string(ctrl ? "ctrl+" : "") + (sh ? "shift+" : "") + (al ? "alt+" : "") + (cmd ? "cmd+" : "") + k; };
    if (auto it = special.find(e.keyCode); it != special.end()) return {make(it->second, shift, alt)};
    std::vector<std::string> out;
    auto addKey = [&](NSString* c, bool sh, bool al) {
        std::string k = lower(str(c));
        if (k.empty() || (unsigned char)k[0] < 0x21) return;
        std::string v = make(k, sh, al);
        if (std::find(out.begin(), out.end(), v) == out.end()) out.push_back(v);
    };
    NSString* plain = [e charactersByApplyingModifiers:0];
    if (cmd && !str(plain).empty() && (unsigned char)str(plain)[0] >= 0x80) plain = [e charactersByApplyingModifiers:NSEventModifierFlagCommand];  // e.g. Cyrillic
    addKey(plain, shift, alt);
    if (cmd || ctrl) {
        auto letter = [](NSString* s) { return s.length == 1 && isalpha([s characterAtIndex:0]); };
        if (shift) { NSString* s = [e charactersByApplyingModifiers:NSEventModifierFlagShift]; if (!letter(s)) addKey(s, false, alt); }
        if (alt) { NSString* s = [e charactersByApplyingModifiers:NSEventModifierFlagOption]; if (s.length && [s characterAtIndex:0] < 0x7F && !letter(s)) addKey(s, shift, false); }
        if (alt && shift) { NSString* s = [e charactersByApplyingModifiers:NSEventModifierFlagOption | NSEventModifierFlagShift]; if (s.length && [s characterAtIndex:0] < 0x7F && !letter(s)) addKey(s, false, false); }
        if (auto it = us.find(e.keyCode); it != us.end()) addKey(ns(it->second), shift, alt);
    }
    if (out.empty()) out.push_back(make("unidentified", shift, alt));
    return out;
}

// ---------------------------------------------------------------- view

@class NibView;
@interface NibDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate>
@property(nonatomic) Options options;
@property(nonatomic, strong) NSWindow* window;
@property(nonatomic, strong) NibView* view;
@end

@interface NibMenuPick : NSObject
@property NSInteger chosen;
@end
@implementation NibMenuPick
- (void)pick:(NSMenuItem*)i { self.chosen = i.tag; }
@end

// Decodes a picture, or draws an SVG, into premultiplied pixels. Runs in the background.
static void readPicture(const PictureRequest& q, LoadedPicture& p, std::vector<uint32_t>& px, int& w, int& h) {
    CGImageRef pic = nullptr;
    NSImage* svg = nil;
    if (q.svg) {
        // macOS draws only what is in the text itself: files and addresses it refers to are not loaded.
        svg = [[NSImage alloc] initWithData:[NSData dataWithBytes:q.svg->data() length:q.svg->size()]];
        p.kind = "SVG";
        p.bytes = (long long)q.svg->size();
        if (!svg.isValid || svg.size.width <= 0 || svg.size.height <= 0) { p.error = "This is not a complete SVG drawing"; return; }
        p.w = svg.size.width; p.h = svg.size.height;
        float k = std::min(q.pixels, 4096 / std::max(p.w, p.h));
        w = std::max(1, (int)std::lround(p.w * k)); h = std::max(1, (int)std::lround(p.h * k));
    } else {
        NSURL* url = [NSURL fileURLWithPath:ns(q.path)];
        NSDictionary* a = [NSFileManager.defaultManager attributesOfItemAtPath:ns(q.path) error:nil];
        p.bytes = (long long)a.fileSize;
        if (q.data) p.bytes = (long long)q.data->size();
        CGImageSourceRef src = q.data ? CGImageSourceCreateWithData((__bridge CFDataRef)[NSData dataWithBytes:q.data->data() length:q.data->size()], nil)
            : a && p.bytes <= 1LL << 29 ? CGImageSourceCreateWithURL((__bridge CFURLRef)url, nil) : nullptr;
        size_t n = src ? CGImageSourceGetCount(src) : 0, best = 0;
        double area = 0;
        CFStringRef type = src ? CGImageSourceGetType(src) : nullptr;
        UTType* ut = type ? [UTType typeWithIdentifier:(__bridge NSString*)type] : nil;
        bool icon = [ut conformsToType:UTTypeICO] || [ut conformsToType:UTTypeICNS];
        for (size_t i = 0; i < (icon ? n : std::min<size_t>(n, 1)); i++) {  // an icon holds several sizes
            NSDictionary* d = CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(src, i, nil));
            double iw = [d[(id)kCGImagePropertyPixelWidth] doubleValue], ih = [d[(id)kCGImagePropertyPixelHeight] doubleValue];
            if (iw * ih <= area) continue;
            area = iw * ih; best = i;
            bool turned = [d[(id)kCGImagePropertyOrientation] intValue] >= 5;
            p.w = turned ? ih : iw; p.h = turned ? iw : ih;
        }
        if (area > 0) {
            // Enough for any screen, and at most 200 MB of memory.
            double side = std::max(p.w, p.h), most = std::min({side, 8192.0, side * std::sqrt(std::min(1.0, 5e7 / area))});
            pic = CGImageSourceCreateThumbnailAtIndex(src, best, (__bridge CFDictionaryRef)@{(id)kCGImageSourceCreateThumbnailFromImageAlways: @YES, (id)kCGImageSourceCreateThumbnailWithTransform: @YES, (id)kCGImageSourceThumbnailMaxPixelSize: @(ceil(most))});
        }
        if (src) CFRelease(src);
        p.kind = str(ut.preferredFilenameExtension.uppercaseString ?: @"");
        p.frames = icon ? 1 : (int)std::max<size_t>(n, 1);
        if (!pic) { p.error = !a && !q.data ? "The file is gone" : p.bytes > 1LL << 29 ? "This picture is larger than 500 MB" : "The file is damaged, or not a picture"; p.w = p.h = 0; return; }
        w = (int)CGImageGetWidth(pic); h = (int)CGImageGetHeight(pic);
    }
    px.assign((size_t)w * h, 0);
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef cg = CGBitmapContextCreate(px.data(), w, h, 8, w * 4, cs, (uint32_t)kCGImageAlphaPremultipliedFirst | (uint32_t)kCGBitmapByteOrder32Little);
    CGContextSetInterpolationQuality(cg, kCGInterpolationHigh);
    if (pic) CGContextDrawImage(cg, CGRectMake(0, 0, w, h), pic);
    else {
        [NSGraphicsContext saveGraphicsState];
        NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithCGContext:cg flipped:NO];
        [svg drawInRect:NSMakeRect(0, 0, w, h)];
        [NSGraphicsContext restoreGraphicsState];
    }
    CGContextRelease(cg);
    CGColorSpaceRelease(cs);
    if (pic) CGImageRelease(pic);
    p.judge(px);
}

class MacPlatform final : public Platform {
public:
    std::function<void()> onFrame;
    NSWindow* __weak window;
    std::string state, resources;
    int forcedDark = -1, answer = -1;  // answer, choice: canned replies for scripted tests
    std::string choice;
    std::string clip;
    bool headless = false;
    Renderer* renderer = nullptr;

    void requestFrame() override { if (onFrame) onFrame(); }
    void after(int ms, std::function<void()> f) override {
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)ms * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{ f(); });
    }
    std::string clipboard() override { return headless ? clip : str([NSPasteboard.generalPasteboard stringForType:NSPasteboardTypeString]); }
    void setClipboard(const std::string& s) override {
        if (headless) { clip = s; return; }
        [NSPasteboard.generalPasteboard clearContents];
        [NSPasteboard.generalPasteboard setString:ns(s) forType:NSPasteboardTypeString];
    }
    std::vector<std::string> openDialog(bool) override {
        if (headless) return {};
        NSOpenPanel* p = [NSOpenPanel openPanel];
        p.canChooseDirectories = p.canChooseFiles = p.allowsMultipleSelection = YES;
        p.showsHiddenFiles = NO;
        std::vector<std::string> r;
        if ([p runModal] == NSModalResponseOK) for (NSURL* u in p.URLs) r.push_back(str(u.path));
        return r;
    }
    std::string saveDialog(const std::string& dir, const std::string& name) override {
        if (headless) return dir.empty() ? "" : dir + "/" + name;
        NSSavePanel* p = [NSSavePanel savePanel];
        if (!dir.empty()) p.directoryURL = [NSURL fileURLWithPath:ns(dir)];
        p.nameFieldStringValue = ns(name);
        p.canCreateDirectories = YES;
        return [p runModal] == NSModalResponseOK ? str(p.URL.path) : "";
    }
    int menu(const std::vector<std::string>& items) override {
        if (headless) { for (size_t i = 0; i < items.size(); i++) if (items[i] == choice) return (int)i; return -1; }
        NSMenu* m = [NSMenu new];
        m.autoenablesItems = NO;
        NibMenuPick* pick = [NibMenuPick new];
        pick.chosen = -1;
        for (size_t i = 0; i < items.size(); i++) {
            if (items[i].empty()) { [m addItem:NSMenuItem.separatorItem]; continue; }
            NSMenuItem* it = [m addItemWithTitle:ns(items[i]) action:@selector(pick:) keyEquivalent:@""];
            it.target = pick;
            it.tag = (NSInteger)i;
        }
        // At the pointer, moved just enough to be on the screen as a whole.
        NSPoint at = NSEvent.mouseLocation;
        NSScreen* on = window.screen ?: NSScreen.mainScreen;
        for (NSScreen* s in NSScreen.screens) if (NSMouseInRect(at, s.frame, NO)) on = s;
        NSRect room = NSInsetRect(on.visibleFrame, 4, 4);
        NSSize size = m.size;
        at.x = MAX(NSMinX(room), MIN(at.x, NSMaxX(room) - size.width));
        at.y = MIN(NSMaxY(room), MAX(at.y, NSMinY(room) + size.height));
        [m popUpMenuPositioningItem:nil atLocation:at inView:nil];
        return (int)pick.chosen;
    }
    int confirm(const std::string& title, const std::string& detail, const std::vector<std::string>& buttons) override {
        if (headless) return answer < 0 ? 1 : answer;
        NSAlert* a = [NSAlert new];
        a.messageText = ns(title);
        a.informativeText = ns(detail);
        for (auto& b : buttons) [a addButtonWithTitle:ns(b)];
        return (int)([a runModal] - NSAlertFirstButtonReturn);
    }
    bool dark() override {
        if (forcedDark >= 0) return forcedDark;
        return [[NSApp.effectiveAppearance bestMatchFromAppearancesWithNames:@[NSAppearanceNameAqua, NSAppearanceNameDarkAqua]] isEqualToString:NSAppearanceNameDarkAqua];
    }
    bool reduceMotion() override { return NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion; }
    bool familyExists(const std::string& f) override { return renderer->familyExists(f); }
    std::string resource(const std::string& rel) override { return resources + "/" + rel; }
    std::string stateDir() override { return state; }
    void reveal(const std::string& p) override { if (!headless) [NSWorkspace.sharedWorkspace activateFileViewerSelectingURLs:@[[NSURL fileURLWithPath:ns(p)]]]; }
    bool trash(const std::string& p) override { return [NSFileManager.defaultManager trashItemAtURL:[NSURL fileURLWithPath:ns(p)] resultingItemURL:nil error:nil]; }
    int loadImage(const std::string& path, float zoom, bool trim, float& w, float& h) override {
        @autoreleasepool {
            const float k = 2, most = 2400;  // pixels per point, and the largest side in pixels
            NSURL* url = [NSURL fileURLWithPath:ns(path)];
            CGPDFDocumentRef pdf = lower(path.substr(path.rfind('.') + 1)) == "pdf" ? CGPDFDocumentCreateWithURL((__bridge CFURLRef)url) : nullptr;
            CGPDFPageRef page = pdf ? CGPDFDocumentGetPage(pdf, 1) : nullptr;
            CGImageRef pic = nullptr;
            CGSize size = CGSizeZero;
            CGRect box = CGRectZero;
            int turn = 0;
            if (page) {
                box = CGPDFPageGetBoxRect(page, kCGPDFCropBox);
                turn = ((CGPDFPageGetRotationAngle(page) % 360) + 360) % 360;
                size = turn % 180 ? CGSizeMake(box.size.height, box.size.width) : box.size;
            } else if (!pdf) {
                CGImageSourceRef src = CGImageSourceCreateWithURL((__bridge CFURLRef)url, nil);
                if (src) {
                    pic = CGImageSourceCreateThumbnailAtIndex(src, 0, (__bridge CFDictionaryRef)@{(id)kCGImageSourceCreateThumbnailFromImageAlways: @YES, (id)kCGImageSourceCreateThumbnailWithTransform: @YES, (id)kCGImageSourceThumbnailMaxPixelSize: @1400});
                    CFRelease(src);
                }
                if (pic) size = CGSizeMake(CGImageGetWidth(pic) / k, CGImageGetHeight(pic) / k);
            }
            int id = 0;
            if (size.width >= 1 && size.height >= 1) {
                float s = std::min(zoom * k, most / (float)std::max(size.width, size.height));
                int pw = std::max(1, (int)ceil(size.width * s)), ph = std::max(1, (int)ceil(size.height * s));
                std::vector<uint32_t> px((size_t)pw * ph);
                CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
                CGContextRef cg = CGBitmapContextCreate(px.data(), pw, ph, 8, pw * 4, cs, (uint32_t)kCGImageAlphaPremultipliedFirst | (uint32_t)kCGBitmapByteOrder32Little);
                CGContextSetInterpolationQuality(cg, kCGInterpolationHigh);
                if (page) {
                    CGContextScaleCTM(cg, s, s);
                    CGContextConcatCTM(cg, CGPDFPageGetDrawingTransform(page, kCGPDFCropBox, CGRectMake(0, 0, size.width, size.height), 0, true));
                    CGContextDrawPDFPage(cg, page);
                } else CGContextDrawImage(cg, CGRectMake(0, 0, pw, ph), pic);
                CGContextRelease(cg);
                CGColorSpaceRelease(cs);
                int x0 = 0, y0 = 0, x1 = pw, y1 = ph;
                if (trim) {
                    x0 = pw; y0 = ph; x1 = y1 = 0;
                    for (int y = 0; y < ph; y++) for (int x = 0; x < pw; x++) if (px[(size_t)y * pw + x] >> 24) { x0 = std::min(x0, x); x1 = std::max(x1, x + 1); y0 = std::min(y0, y); y1 = std::max(y1, y + 1); }
                }
                if (x1 > x0 && y1 > y0) {
                    int iw = x1 - x0, ih = y1 - y0;
                    std::vector<uint32_t> cut((size_t)iw * ih);
                    for (int y = 0; y < ih; y++) memcpy(&cut[(size_t)y * iw], &px[(size_t)(y + y0) * pw + x0], (size_t)iw * 4);
                    id = renderer->addImage(cut.data(), iw, ih);
                    w = iw / k; h = ih / k;
                }
            }
            if (pic) CGImageRelease(pic);
            if (pdf) CGPDFDocumentRelease(pdf);
            return id;
        }
    }
    int loadFormula(const std::string& pdf, int number, float scale, Color ink, int& w, int& h) override {
        @autoreleasepool {
            CGDataProviderRef data = CGDataProviderCreateWithCFData((__bridge CFDataRef)[NSData dataWithBytes:pdf.data() length:pdf.size()]);
            CGPDFDocumentRef doc = CGPDFDocumentCreateWithProvider(data);
            CGDataProviderRelease(data);
            CGPDFPageRef page = doc ? CGPDFDocumentGetPage(doc, number) : nullptr;
            int id = 0;
            if (page) {
                CGRect box = CGPDFPageGetBoxRect(page, kCGPDFMediaBox);
                float s = std::min(scale, 4000 / (float)std::max(1.0, std::max(box.size.width, box.size.height)));
                w = std::max(1, (int)ceil(box.size.width * s)); h = std::max(1, (int)ceil(box.size.height * s));
                std::vector<uint32_t> px((size_t)w * h);
                CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
                CGContextRef cg = CGBitmapContextCreate(px.data(), w, h, 8, w * 4, cs, (uint32_t)kCGImageAlphaPremultipliedFirst | (uint32_t)kCGBitmapByteOrder32Little);
                // The top left corner stays at the corner, so that the baseline is where it is expected.
                CGContextTranslateCTM(cg, 0, h);
                CGContextScaleCTM(cg, s, s);
                CGContextTranslateCTM(cg, -box.origin.x, -box.origin.y - box.size.height);
                CGContextDrawPDFPage(cg, page);
                CGContextRelease(cg);
                CGColorSpaceRelease(cs);
                for (auto& p : px) {  // black takes the colour of the text, others stay
                    uint32_t a = p >> 24, r = p >> 16 & 255, g = p >> 8 & 255, b = p & 255, dark = a - std::min(a, std::max({r, g, b}));
                    if (a) p = a << 24 | std::min(a, r + (uint32_t)(dark * ink.r + 0.5f)) << 16 | std::min(a, g + (uint32_t)(dark * ink.g + 0.5f)) << 8 | std::min(a, b + (uint32_t)(dark * ink.b + 0.5f));
                }
                id = renderer->addImage(px.data(), w, h);
            }
            if (doc) CGPDFDocumentRelease(doc);
            return id;
        }
    }
    void loadPicture(const PictureRequest& request, std::function<void(LoadedPicture)> done) override {
        PictureRequest q = request;  // blocks copy values, but keep references as they are
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            @autoreleasepool {
                LoadedPicture p;
                int w = 0, h = 0;
                auto px = std::make_shared<std::vector<uint32_t>>();
                readPicture(q, p, *px, w, h);
                dispatch_async(dispatch_get_main_queue(), ^{
                    LoadedPicture r = p;
                    if (!px->empty() && !(r.image = renderer->addImage(px->data(), w, h, true))) r.error = "There is not enough graphics memory for this picture";
                    done(r);
                });
            }
        });
    }
    void dropImage(int id) override { renderer->dropImage(id); }
    bool playsVideos() override { return true; }
    std::unique_ptr<VideoPlayer> openVideo(const VideoRequest& q) override { return openMacVideo(*renderer, q); }
    bool browse(const std::string& file) override {  // not what opens .html files, which can be an editor
        if (headless) return true;
        NSURL* app = [NSWorkspace.sharedWorkspace URLForApplicationToOpenURL:[NSURL URLWithString:@"https://example.com"]];
        if (!app) return openOutside(file);
        [NSWorkspace.sharedWorkspace openURLs:@[[NSURL fileURLWithPath:ns(file)]] withApplicationAtURL:app configuration:[NSWorkspaceOpenConfiguration configuration] completionHandler:nil];
        return true;
    }
    bool openOutside(const std::string& p) override { return headless || [NSWorkspace.sharedWorkspace openURL:[NSURL fileURLWithPath:ns(p)]]; }
    void openUrl(const std::string& url) override {
        NSURL* u = [NSURL URLWithString:ns(url)];
        if (!headless && ([u.scheme isEqualToString:@"http"] || [u.scheme isEqualToString:@"https"])) [NSWorkspace.sharedWorkspace openURL:u];
    }
    void windowTitle(const std::string& t, const std::string& path, bool edited) override {
        window.title = ns(t);
        window.representedURL = path.empty() ? nil : [NSURL fileURLWithPath:ns(path)];
        window.documentEdited = edited;
        [window standardWindowButton:NSWindowDocumentIconButton].hidden = YES;
    }
    void fullScreen() override { [window toggleFullScreen:nil]; }
    std::string commands() override { return str(NSBundle.mainBundle.bundlePath) + "/Contents/Helpers"; }
    void comeForward() override {
        if (headless) return;
        if (window.miniaturized) [window deminiaturize:nil];
        [window makeKeyAndOrderFront:nil];
        [NSApp activate];
    }
    void newWindow() override {
        if (headless) return;
        NSWorkspaceOpenConfiguration* c = [NSWorkspaceOpenConfiguration configuration];
        c.createsNewApplicationInstance = YES;
        c.arguments = @[@"--new"];
        [NSWorkspace.sharedWorkspace openApplicationAtURL:NSBundle.mainBundle.bundleURL configuration:c completionHandler:nil];
    }
    void quit() override { [NSApp terminate:nil]; }
};

// Control + wheel changes the text size. Rolling away from you enlarges, whatever the scroll direction setting.
static void wheel(App* app, NSEvent* e) {
    static bool zooming = false;
    bool coasting = e.momentumPhase != NSEventPhaseNone;
    if (coasting && zooming) return;  // the rest of a zoom gesture must not scroll the text
    if (!coasting) zooming = (e.modifierFlags & NSEventModifierFlagControl) != 0;
    if (!zooming) return app->scroll(-e.scrollingDeltaX, -e.scrollingDeltaY, e.hasPreciseScrollingDeltas);
    double dy = e.directionInvertedFromDevice ? -e.scrollingDeltaY : e.scrollingDeltaY;
    if (dy) app->zoomGesture(1, e.hasPreciseScrollingDeltas ? dy / 20 : dy > 0 ? 1 : -1);
}

@interface NibView : NSView <NSTextInputClient> {
@public
    App* app;
    Renderer* renderer;
}
- (void)needFrame;
- (void)draw:(BOOL)sync;
@end

@implementation NibView {
    CAMetalLayer* _metal;
    CADisplayLink* _link;
    BOOL _dirty;
    NSString* _marked;
    int _dark;
}
- (instancetype)initWithFrame:(NSRect)f {
    if ((self = [super initWithFrame:f])) {
        _dark = -1;
        self.wantsLayer = YES;
        self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawDuringViewResize;
        [self registerForDraggedTypes:@[NSPasteboardTypeFileURL]];
        [self addTrackingArea:[[NSTrackingArea alloc] initWithRect:NSZeroRect options:NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited | NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect owner:self userInfo:nil]];
    }
    return self;
}
- (CALayer*)makeBackingLayer {
    _metal = [CAMetalLayer layer];
    _metal.pixelFormat = MTLPixelFormatBGRA8Unorm;
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    _metal.colorspace = cs;
    CGColorSpaceRelease(cs);
    _metal.delegate = (id<CALayerDelegate>)self;
    _metal.needsDisplayOnBoundsChange = YES;
    _metal.autoresizingMask = kCALayerWidthSizable | kCALayerHeightSizable;
    _metal.contentsGravity = kCAGravityTopLeft;
    return _metal;
}
- (BOOL)isFlipped { return YES; }
- (BOOL)isOpaque { return YES; }
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent*)e { return NO; }
- (BOOL)mouseDownCanMoveWindow { return NO; }
- (void)viewDidMoveToWindow {
    if (!self.window || _link) return;
    _metal.device = renderer->device();
    _link = [self displayLinkWithTarget:self selector:@selector(step:)];
    [_link addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
}
- (void)needFrame { _dirty = YES; _link.paused = NO; }
- (void)step:(CADisplayLink*)l {
    if (_dirty) [self draw:NO]; else _link.paused = YES;
}
- (void)displayLayer:(CALayer*)l { [self draw:YES]; }
- (void)setFrameSize:(NSSize)s { [super setFrameSize:s]; [self needFrame]; }
- (void)viewDidChangeBackingProperties { [super viewDidChangeBackingProperties]; [self needFrame]; }
- (void)draw:(BOOL)sync {
    if (!app || !self.window || self.bounds.size.width < 1) return;
    NSSize s = self.bounds.size;
    float k = self.window.backingScaleFactor;
    CGSize px = CGSizeMake(s.width * k, s.height * k);
    if (!CGSizeEqualToSize(px, _metal.drawableSize)) _metal.drawableSize = px;
    _metal.contentsScale = k;
    _metal.presentsWithTransaction = sync;
    _dirty = NO;
    if (_dark != app->isDark()) {
        _dark = app->isDark();
        self.window.appearance = [NSAppearance appearanceNamed:_dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
        Color b = app->background();
        self.window.backgroundColor = [NSColor colorWithSRGBRed:b.r green:b.g blue:b.b alpha:1];
    }
    __block bool more = false;
    App* a = app;
    bool* m = &more;
    renderer->present(_metal, s.width, s.height, k, app->background(), sync, [a, m](Canvas& c) { *m = a->frame(c, clockNow()); });
    [self updateCursor];
    if (more) [self needFrame];
}
- (BOOL)onTab:(NSPoint)inWindow {  // something to click in the title area
    NSPoint p = [self convertPoint:inWindow fromView:nil];
    return app && p.y >= 0 && p.y < 40 && NSPointInRect(p, self.bounds) && !app->inTitleBar(p.x, p.y);
}
- (void)updateCursor {
    if (!self.window.isKeyWindow) return;
    // Otherwise macOS moves the window when a tab is dragged.
    if (NSEvent.pressedMouseButtons == 0) {
        BOOL movable = ![self onTab:self.window.mouseLocationOutsideOfEventStream];
        if (self.window.movable != movable) self.window.movable = movable;
    }
    NSPoint p = [self convertPoint:self.window.mouseLocationOutsideOfEventStream fromView:nil];
    if (!NSPointInRect(p, NSInsetRect(self.bounds, 5, 5))) return;
    NSCursor* c = app->resizing() == 1 ? NSCursor.resizeLeftRightCursor : app->resizing() == 2 ? NSCursor.resizeUpDownCursor : app->wantsHand() ? NSCursor.pointingHandCursor : app->overText() ? NSCursor.IBeamCursor : NSCursor.arrowCursor;
    if (NSCursor.currentCursor != c) [c set];
}
- (void)cursorUpdate:(NSEvent*)e { [self updateCursor]; }

// Keyboard
- (void)keyDown:(NSEvent*)e {
    [NSCursor setHiddenUntilMouseMoves:YES];
    if (app->key(chordsFor(e))) return;
    [self interpretKeyEvents:@[e]];
}
- (BOOL)performKeyEquivalent:(NSEvent*)e {
    bool ours = (e.modifierFlags & NSEventModifierFlagCommand) || ((e.modifierFlags & NSEventModifierFlagControl) && e.keyCode == kVK_Tab);
    if (e.type == NSEventTypeKeyDown && ours && self.window.firstResponder == self && app->key(chordsFor(e))) return YES;
    return [super performKeyEquivalent:e];
}
- (void)doCommandBySelector:(SEL)s {}
- (void)insertText:(id)t replacementRange:(NSRange)r {
    _marked = nil;
    app->insertText(str([t isKindOfClass:NSAttributedString.class] ? [t string] : t));
}
- (void)setMarkedText:(id)t selectedRange:(NSRange)s replacementRange:(NSRange)r {
    NSString* v = [t isKindOfClass:NSAttributedString.class] ? [t string] : t;
    _marked = v.length ? [v copy] : nil;
    app->setMarked(str(v));
}
- (void)unmarkText { _marked = nil; app->setMarked(""); }
- (BOOL)hasMarkedText { return _marked != nil; }
- (NSRange)markedRange { return _marked ? NSMakeRange(0, _marked.length) : NSMakeRange(NSNotFound, 0); }
- (NSRange)selectedRange { return NSMakeRange(0, 0); }
- (NSArray<NSAttributedStringKey>*)validAttributesForMarkedText { return @[]; }
- (NSAttributedString*)attributedSubstringForProposedRange:(NSRange)r actualRange:(NSRangePointer)a { return nil; }
- (NSUInteger)characterIndexForPoint:(NSPoint)p { return 0; }
- (NSRect)firstRectForCharacterRange:(NSRange)r actualRange:(NSRangePointer)a {
    Box b = app->caretBox();
    return [self.window convertRectToScreen:[self convertRect:NSMakeRect(b.x, b.y, b.w, b.h) toView:nil]];
}

// Mouse
- (Mouse)mouse:(NSEvent*)e {
    NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
    NSEventModifierFlags f = e.modifierFlags;
    Mouse m;
    m.x = p.x; m.y = p.y;
    if (e.type == NSEventTypeLeftMouseDown || e.type == NSEventTypeRightMouseDown) m.clicks = (int)e.clickCount;
    m.right = e.type == NSEventTypeRightMouseDown || (e.type == NSEventTypeLeftMouseDown && (f & NSEventModifierFlagControl));
    m.shift = f & NSEventModifierFlagShift; m.alt = f & NSEventModifierFlagOption; m.cmd = f & NSEventModifierFlagCommand; m.ctrl = f & NSEventModifierFlagControl;
    return m;
}
- (void)mouseDown:(NSEvent*)e {
    Mouse m = [self mouse:e];
    if (app->inTitleBar(m.x, m.y)) {
        if (self.window.styleMask & NSWindowStyleMaskFullScreen) return;
        if (e.clickCount == 2) {
            NSString* act = [NSUserDefaults.standardUserDefaults stringForKey:@"AppleActionOnDoubleClick"];
            if ([act isEqualToString:@"Minimize"]) [self.window miniaturize:nil]; else if (![act isEqualToString:@"None"]) [self.window zoom:nil];
        } else [self.window performWindowDragWithEvent:e];
        return;
    }
    app->mouseDown(m);
}
- (void)rightMouseDown:(NSEvent*)e { app->mouseDown([self mouse:e]); }
- (void)mouseDragged:(NSEvent*)e { app->mouseDrag([self mouse:e]); }
- (void)mouseUp:(NSEvent*)e { app->mouseUp([self mouse:e]); }
- (void)mouseMoved:(NSEvent*)e { app->mouseMove([self mouse:e]); }
- (void)flagsChanged:(NSEvent*)e { app->modifiers(e.modifierFlags & NSEventModifierFlagCommand); [super flagsChanged:e]; }
- (void)mouseExited:(NSEvent*)e { app->mouseLeave(); }
- (void)scrollWheel:(NSEvent*)e { wheel(app, e); }
- (void)magnifyWithEvent:(NSEvent*)e { app->zoomGesture(1 + e.magnification, 0); }
- (Mouse)drag:(id<NSDraggingInfo>)s {
    NSPoint p = [self convertPoint:s.draggingLocation fromView:nil];
    Mouse m;
    m.x = p.x; m.y = p.y;
    return m;
}
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)s { app->dragOver([self drag:s]); return NSDragOperationCopy; }
- (NSDragOperation)draggingUpdated:(id<NSDraggingInfo>)s { app->dragOver([self drag:s]); return NSDragOperationCopy; }
- (void)draggingExited:(id<NSDraggingInfo>)s { app->dragExit(); }
- (BOOL)performDragOperation:(id<NSDraggingInfo>)s {
    std::vector<std::string> paths;
    for (NSURL* u in [s.draggingPasteboard readObjectsForClasses:@[NSURL.class] options:@{NSPasteboardURLReadingFileURLsOnlyKey: @YES}]) paths.push_back(str(u.path));
    app->dropFiles(paths, [self drag:s]);
    return YES;
}
@end

// The tabs lie under the title bar and its toolbar, which would keep a drag that starts on them.
@interface NibWindow : NSWindow
@end
@implementation NibWindow { BOOL _held; }
- (void)sendEvent:(NSEvent*)e {
    NibView* v = [self.contentView isKindOfClass:NibView.class] ? (NibView*)self.contentView : nil;
    if (e.type == NSEventTypeLeftMouseDown) {
        _held = v && self.isKeyWindow && [v onTab:e.locationInWindow];
        if (_held) return [v mouseDown:e];
    } else if (_held && e.type == NSEventTypeLeftMouseDragged) return [v mouseDragged:e];
    else if (_held && e.type == NSEventTypeLeftMouseUp) { _held = NO; return [v mouseUp:e]; }
    [super sendEvent:e];
}
@end

// ---------------------------------------------------------------- application

@implementation NibDelegate {
    std::unique_ptr<Renderer> _renderer;
    std::unique_ptr<MacPlatform> _platform;
    std::unique_ptr<App> _app;
    NSTimer* _timer;
    std::vector<std::string> _early;
    std::unique_ptr<Script> _script;
}
static void makeDirs(const std::string& p) { [NSFileManager.defaultManager createDirectoryAtPath:ns(p) withIntermediateDirectories:YES attributes:nil error:nil]; }

- (void)applicationWillFinishLaunching:(NSNotification*)n { NSWindow.allowsAutomaticWindowTabbing = NO; }
- (void)applicationDidFinishLaunching:(NSNotification*)n {
    auto& o = _options;
    std::string res = str(NSBundle.mainBundle.resourcePath), home = str(NSHomeDirectory());
    _renderer = Renderer::create(res + "/fonts");
    if (!_renderer) { NSAlert* a = [NSAlert new]; a.messageText = @"Nib needs a Mac with Metal graphics."; [a runModal]; exit(1); }
    _platform = std::make_unique<MacPlatform>();
    _platform->renderer = _renderer.get();
    _platform->resources = res;
    _platform->forcedDark = o.dark;
    _platform->headless = !o.script.empty();
    _platform->state = o.state.empty() ? home + "/Library/Application Support/Nib" : o.state;
    makeDirs(_platform->state);
    const char* xdg = getenv("XDG_CONFIG_HOME");
    std::string cfg = !o.config.empty() ? o.config : (xdg && *xdg ? std::string(xdg) : home + "/.config") + "/nib";
    _app = std::make_unique<App>(*_platform, cfg);

    if (_platform->headless) {
        _app->start(o.paths, !o.fresh);
        [self runScript];
        return;
    }
    [self buildWindow];
    _view->app = _app.get();
    _view->renderer = _renderer.get();
    _window.contentView = _view;
    __weak NibView* v = _view;
    _platform->window = _window;
    _platform->onFrame = [v] { [v needFrame]; };
    auto paths = o.paths;
    paths.insert(paths.end(), _early.begin(), _early.end());
    _app->start(paths, !o.fresh);
    [self buildMenu];
    [_window makeFirstResponder:_view];
    [_window makeKeyAndOrderFront:nil];
    [NSApp activate];
    App* a = _app.get();
    _timer = [NSTimer scheduledTimerWithTimeInterval:0.25 repeats:YES block:^(NSTimer*) { a->tick(clockNow()); }];
    [NSApp addObserver:self forKeyPath:@"effectiveAppearance" options:0 context:nil];
    [_view needFrame];
}
- (void)observeValueForKeyPath:(NSString*)k ofObject:(id)o change:(NSDictionary*)c context:(void*)x { if (_app) _app->appearanceChanged(); }
- (void)buildWindow {
    NSRect r = NSMakeRect(0, 0, _options.w, _options.h);
    _window = [[NibWindow alloc] initWithContentRect:r styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable | NSWindowStyleMaskFullSizeContentView backing:NSBackingStoreBuffered defer:NO];
    _window.titlebarAppearsTransparent = YES;
    _window.titleVisibility = NSWindowTitleHidden;
    _window.titlebarSeparatorStyle = NSTitlebarSeparatorStyleNone;
    NSToolbar* tb = [[NSToolbar alloc] initWithIdentifier:@"nib"];
    _window.toolbar = tb;  // an empty compact toolbar lines the window buttons up with the tabs
    _window.toolbarStyle = NSWindowToolbarStyleUnifiedCompact;
    _window.minSize = NSMakeSize(480, 320);
    _window.collectionBehavior = NSWindowCollectionBehaviorFullScreenPrimary;
    _window.releasedWhenClosed = NO;
    _window.delegate = self;
    _window.acceptsMouseMovedEvents = YES;
    [_window center];
    if (!_options.fresh) [_window setFrameAutosaveName:@"NibMain"]; else [_window cascadeTopLeftFromPoint:NSMakePoint(60 + arc4random_uniform(80), NSMaxY(NSScreen.mainScreen.visibleFrame) - 40 - arc4random_uniform(60))];
    _view = [[NibView alloc] initWithFrame:r];
}
- (void)application:(NSApplication*)a openURLs:(NSArray<NSURL*>*)urls {
    for (NSURL* u in urls) if (u.fileURL) { if (_app && _view) _app->openPath(str(u.path)); else _early.push_back(str(u.path)); }
}
- (void)windowDidBecomeKey:(NSNotification*)n { if (_app) _app->setActive(true); }
- (void)windowDidResignKey:(NSNotification*)n { if (_app) _app->setActive(false); }
// In full screen macOS shows a toolbar as an opaque strip above the tabs, and there are no window buttons to line up with.
- (void)setFull:(BOOL)on {
    _window.toolbar.visible = !on;
    if (_app) _app->setFullScreen(on);
    [_view needFrame];
}
- (void)windowWillEnterFullScreen:(NSNotification*)n { [self setFull:YES]; }
- (void)windowDidFailToEnterFullScreen:(NSWindow*)w { [self setFull:NO]; }
- (void)windowDidFailToExitFullScreen:(NSWindow*)w { [self setFull:YES]; }
- (void)windowDidExitFullScreen:(NSNotification*)n { [self setFull:NO]; }
- (BOOL)windowShouldClose:(NSWindow*)w { [NSApp terminate:nil]; return NO; }
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)a { return !_app || _platform->headless || _app->prepareQuit() ? NSTerminateNow : NSTerminateCancel; }
- (void)applicationWillTerminate:(NSNotification*)n { [_timer invalidate]; if (_view) _view->app = nullptr; if (_app) [NSApp removeObserver:self forKeyPath:@"effectiveAppearance"]; _app.reset(); }
- (BOOL)applicationSupportsSecureRestorableState:(NSApplication*)a { return YES; }

- (void)menuCommand:(NSMenuItem*)i { _app->run(str(i.representedObject)); }
- (NSMenu*)menu:(NSString*)title items:(std::vector<std::pair<const char*, const char*>>)items in:(NSMenu*)bar {
    NSMenu* m = [[NSMenu alloc] initWithTitle:title];
    for (auto& [label, cmd] : items) {
        if (!*label) { [m addItem:NSMenuItem.separatorItem]; continue; }
        NSMenuItem* i = [m addItemWithTitle:ns(label) action:@selector(menuCommand:) keyEquivalent:@""];
        i.target = self;
        i.representedObject = ns(cmd);
        std::string k = _app->keyFor(cmd);
        if (k.find(' ') != std::string::npos || k.empty()) continue;
        NSEventModifierFlags f = 0;
        for (auto& [p, bit] : std::vector<std::pair<std::string, NSEventModifierFlags>>{{"ctrl+", NSEventModifierFlagControl}, {"shift+", NSEventModifierFlagShift}, {"alt+", NSEventModifierFlagOption}, {"cmd+", NSEventModifierFlagCommand}})
            if (startsWith(k, p)) { f |= bit; k = k.substr(p.size()); }
        static const std::map<std::string, unichar> sp = {{"up", NSUpArrowFunctionKey}, {"down", NSDownArrowFunctionKey}, {"left", NSLeftArrowFunctionKey}, {"right", NSRightArrowFunctionKey}, {"f12", NSF12FunctionKey}, {"f2", NSF2FunctionKey}, {"f8", NSF8FunctionKey}, {"enter", '\r'}};
        if (auto s = sp.find(k); s != sp.end()) i.keyEquivalent = [NSString stringWithCharacters:&s->second length:1];
        else if (k.size() == 1) i.keyEquivalent = ns(k);
        else continue;
        i.keyEquivalentModifierMask = f;
    }
    NSMenuItem* top = [bar addItemWithTitle:title action:nil keyEquivalent:@""];
    top.submenu = m;
    return m;
}
- (void)buildMenu {
    NSMenu* bar = [NSMenu new];
    NSMenu* a = [self menu:@"Nib" items:{{"Settings\u2026", "workbench.action.openSettings"}, {"Keyboard Shortcuts\u2026", "workbench.action.openGlobalKeybindings"}, {"Colour Theme\u2026", "workbench.action.selectTheme"}, {"", ""}} in:bar];
    [a insertItemWithTitle:@"About Nib" action:@selector(orderFrontStandardAboutPanel:) keyEquivalent:@"" atIndex:0];
    [a insertItem:NSMenuItem.separatorItem atIndex:1];
    [a addItemWithTitle:@"Hide Nib" action:@selector(hide:) keyEquivalent:@"h"];
    NSMenuItem* others = [a addItemWithTitle:@"Hide Others" action:@selector(hideOtherApplications:) keyEquivalent:@"h"];
    others.keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagOption;
    [a addItem:NSMenuItem.separatorItem];
    [a addItemWithTitle:@"Quit Nib" action:@selector(terminate:) keyEquivalent:@"q"];
    for (auto& g : appMenus()) [self menu:ns(g.title) items:g.items in:bar];
    NSMenu* w = [self menu:@"Window" items:{} in:bar];
    [w addItemWithTitle:@"Minimize" action:@selector(performMiniaturize:) keyEquivalent:@"m"];
    [w addItemWithTitle:@"Zoom" action:@selector(performZoom:) keyEquivalent:@""];
    NSApp.windowsMenu = w;
    NSApp.mainMenu = bar;
}

- (void)runScript {
    __weak NibDelegate* weak = self;
    Renderer* r = _renderer.get();
    MacPlatform* p = _platform.get();
    App* a = _app.get();
    _script = std::make_unique<Script>(*a, ScriptHost{_options.w, _options.h, p->forcedDark, p->answer, p->choice, p->clip,
        [r](float w, float h, const Renderer::Draw& d) { r->rehearse(w, h, 2, d); },
        [r, a](const std::string& f, float w, float h, const Renderer::Draw& d) { return r->snapshot(f, w, h, 2, a->background(), d); },
        [a](int n, bool ctrl, bool precise) {  // a real event, as the window gets it
            CGEventRef c = CGEventCreateScrollWheelEvent(nil, precise ? kCGScrollEventUnitPixel : kCGScrollEventUnitLine, 1, n);
            CGEventSetFlags(c, ctrl ? kCGEventFlagMaskControl : (CGEventFlags)0);
            wheel(a, [NSEvent eventWithCGEvent:c]);
            CFRelease(c);
        }});
    if (!_script->load(_options.script)) exit(2);
    [NSTimer scheduledTimerWithTimeInterval:1.0 / 120 repeats:YES block:^(NSTimer* t) { [weak pumpScript]; }];
}
- (void)pumpScript {
    int code = _script->step(clockNow());
    if (code >= 0) { _app.reset(); exit(code); }
}
@end

int main(int argc, const char** argv) {
    signal(SIGPIPE, SIG_IGN);
    // A link called nib to this program was the way to have the command before it was one of its own.
    if (std::string name = argv[0]; name == "nib" || endsWith(name, "/nib")) {
        std::string helper = dirName(dirName(sys::realPath(str(NSBundle.mainBundle.executablePath)))) + "/Helpers/nib";
        execv(helper.c_str(), (char**)argv);
    }
    postMain = [](std::function<void()> f) { dispatch_async(dispatch_get_main_queue(), ^{ f(); }); };
    @autoreleasepool {
        Options o;
        for (int i = 1; i < argc; i++) {
            std::string a = argv[i];
            auto next = [&] { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
            if (a == "--new") o.fresh = true;
            else if (a == "--config") o.config = next();
            else if (a == "--state") o.state = next();
            else if (a == "--script") o.script = next();
            else if (a == "--light") o.dark = 0;
            else if (a == "--dark") o.dark = 1;
            else if (a == "--size") { std::string s = next(); sscanf(s.c_str(), "%fx%f", &o.w, &o.h); }
            else if (a == "--version") { printf("Nib " NIB_VERSION "\n"); return 0; }
            else if (a == "--help") { printf("Usage: Nib [--new] [--light|--dark] [--config DIR] [file[:line[:col]] | folder]...\n"); return 0; }
            else if (a[0] == '-') { if (startsWith(a, "-NS") || startsWith(a, "-Apple")) i++; }
            else o.paths.push_back(absolutePath(a));
        }
        NSApplication* app = NSApplication.sharedApplication;
        app.activationPolicy = o.script.empty() ? NSApplicationActivationPolicyRegular : NSApplicationActivationPolicyProhibited;
        static NibDelegate* d = [NibDelegate new];
        d.options = o;
        app.delegate = d;
        [app run];
    }
    return 0;
}
