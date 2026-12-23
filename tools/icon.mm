// Draws the app icon. Usage: icon out.iconset, then: iconutil -c icns out.iconset -o resources/Nib.icns
#import <AppKit/AppKit.h>
#include <initializer_list>
static NSColor* rgb(int h) { return [NSColor colorWithSRGBRed:(h >> 16 & 255) / 255.0 green:(h >> 8 & 255) / 255.0 blue:(h & 255) / 255.0 alpha:1]; }
static void draw(CGFloat px) {
    CGFloat k = px / 1024;
    NSAffineTransform* t = [NSAffineTransform transform];
    [t scaleBy:k];
    [t concat];
    NSBezierPath* tile = [NSBezierPath bezierPathWithRoundedRect:NSMakeRect(100, 100, 824, 824) xRadius:186 yRadius:186];
    [NSGraphicsContext saveGraphicsState];
    NSShadow* sh = [NSShadow new];
    sh.shadowColor = [NSColor colorWithWhite:0 alpha:0.35]; sh.shadowBlurRadius = 24 * k; sh.shadowOffset = NSMakeSize(0, -10 * k);
    [sh set];
    [rgb(0x1a2523) setFill];
    [tile fill];
    [NSGraphicsContext restoreGraphicsState];
    [[[NSGradient alloc] initWithStartingColor:rgb(0x2d4742) endingColor:rgb(0x16201e)] drawInBezierPath:tile angle:-90];
    // The line being written, with the nib as its caret.
    [rgb(0x4d6d66) setFill];
    [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(212, 254, 180, 36) xRadius:18 yRadius:18] fill];
    [NSGraphicsContext saveGraphicsState];
    NSAffineTransform* r = [NSAffineTransform transform];
    [r translateXBy:430 yBy:270];
    [r rotateByDegrees:-32]; [r scaleBy:0.94];
    [r concat];
    NSBezierPath* n = [NSBezierPath bezierPath];
    [n moveToPoint:NSMakePoint(0, 0)];
    [n curveToPoint:NSMakePoint(-128, 330) controlPoint1:NSMakePoint(-34, 96) controlPoint2:NSMakePoint(-128, 214)];
    [n curveToPoint:NSMakePoint(-84, 520) controlPoint1:NSMakePoint(-128, 410) controlPoint2:NSMakePoint(-108, 462)];
    [n lineToPoint:NSMakePoint(84, 520)];
    [n curveToPoint:NSMakePoint(128, 330) controlPoint1:NSMakePoint(108, 462) controlPoint2:NSMakePoint(128, 410)];
    [n curveToPoint:NSMakePoint(0, 0) controlPoint1:NSMakePoint(128, 214) controlPoint2:NSMakePoint(34, 96)];
    [[[NSGradient alloc] initWithStartingColor:rgb(0xffc48c) endingColor:rgb(0xe8904a)] drawInBezierPath:n angle:0];
    [rgb(0x1d2b28) setFill];
    [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(-9, 40, 18, 270) xRadius:9 yRadius:9] fill];
    [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(-38, 290, 76, 76)] fill];
    [rgb(0xdfe9e4) setFill];
    [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(-94, 540, 188, 44) xRadius:14 yRadius:14] fill];
    [NSGraphicsContext restoreGraphicsState];
}
int main(int argc, char** argv) {
    @autoreleasepool {
        NSString* dir = argc > 1 ? @(argv[1]) : @"Nib.iconset";
        [NSFileManager.defaultManager createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil];
        for (int s : {16, 32, 128, 256, 512}) for (int x : {1, 2}) {
            int px = s * x;
            NSBitmapImageRep* b = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nil pixelsWide:px pixelsHigh:px bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSCalibratedRGBColorSpace bytesPerRow:0 bitsPerPixel:0];
            NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithBitmapImageRep:b];
            draw(px);
            [[b representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:[dir stringByAppendingFormat:@"/icon_%dx%d%s.png", s, s, x == 2 ? "@2x" : ""] atomically:YES];
        }
    }
}
