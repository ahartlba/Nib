// Plays videos with AVFoundation. Each new picture goes to the graphics card without being copied.
#import <AVFoundation/AVFoundation.h>
#import <CoreVideo/CoreVideo.h>
#include <deque>
#include "system.h"
#include "text.h"
#include "video.h"

static NSString* ns(const std::string& s) { return [NSString stringWithUTF8String:s.c_str()] ?: @""; }

class MacVideo final : public VideoPlayer {
public:
    MacVideo(Renderer& r, const VideoRequest& q) : renderer_(r), loop_(q.loop) {
        std::string file = q.path;
        if (q.data) {  // AVFoundation wants a file, and goes by its name
            const std::string end = q.type == "video/quicktime" ? "mov" : q.type == "video/webm" ? "webm" : q.type == "video/ogg" ? "ogv" : "mp4";
            folder_ = sys::tempFolder("nib-video");
            file_ = file = folder_ + "/video." + end;
            std::string why = "there is no folder for temporary files";
            if (folder_.empty() || !sys::here::saveFile(file, *q.data, why)) { error = "The video cannot be read: " + why; return; }
        }
        NSDictionary* form = @{(id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_32BGRA), (id)kCVPixelBufferMetalCompatibilityKey: @YES, (id)kCVPixelBufferIOSurfacePropertiesKey: @{}};
        out_ = [[AVPlayerItemVideoOutput alloc] initWithPixelBufferAttributes:form];
        out_.suppressesPlayerRendering = YES;
        item_ = [AVPlayerItem playerItemWithURL:[NSURL fileURLWithPath:ns(file)]];
        [item_ addOutput:out_];
        player_ = [AVPlayer playerWithPlayerItem:item_];
        player_.actionAtItemEnd = AVPlayerActionAtItemEndPause;
        player_.preventsDisplaySleepDuringVideoPlayback = NO;
        CVMetalTextureCacheCreate(nil, nil, renderer_.device(), nil, &cache_);
    }
    ~MacVideo() override {
        [player_ pause];
        [player_ replaceCurrentItemWithPlayerItem:nil];
        if (image_) renderer_.dropImage(image_);
        for (auto t : held_) CFRelease(t);
        if (cache_) CFRelease(cache_);
        if (!folder_.empty()) { sys::here::removeFile(file_); sys::here::removeEmptyFolder(folder_); }
    }
    bool update() override {
        if (!error.empty()) return false;
        if (item_.status == AVPlayerItemStatusFailed) { error = [&] { std::string s = item_.error.localizedDescription.UTF8String ?: ""; return "macOS cannot play this video" + (s.empty() ? "" : ": " + s); }(); return false; }
        if (item_.status != AVPlayerItemStatusReadyToPlay) return true;
        if (!ready) {
            length = CMTIME_IS_NUMERIC(item_.duration) ? CMTimeGetSeconds(item_.duration) : 0;
            for (AVPlayerItemTrack* t in item_.tracks) sound |= [t.assetTrack.mediaType isEqualToString:AVMediaTypeAudio];
            ready = true;
            w = (float)item_.presentationSize.width;
            h = (float)item_.presentationSize.height;
            if (w < 1 || h < 1) { error = "There is no picture in this video, or macOS cannot read its format"; return false; }
            if (wanted_ < 0) wanted_ = 0;
        }
        seekOn();
        if (playing_ && !seeking_ && length > 0 && player_.rate == 0 && at() >= length - 0.01) {
            if (loop_) { wanted_ = 0; seekOn(); } else playing_ = false;
        }
        if (playing_ && !seeking_ && player_.rate == 0) [player_ play];
        CMTime t = player_.rate > 0 ? [out_ itemTimeForHostTime:CACurrentMediaTime()] : player_.currentTime;
        if ([out_ hasNewPixelBufferForItemTime:t]) if (CVPixelBufferRef px = [out_ copyPixelBufferForItemTime:t itemTimeForDisplay:nil]) { show(px); CVPixelBufferRelease(px); fresh_ = true; }
        return playing_ || seeking_ || !fresh_;
    }
    void play(bool on) override {
        if (on && !playing_ && length > 0 && at() >= length - 0.01) { wanted_ = 0; fresh_ = false; }
        playing_ = on;
        if (!on) [player_ pause];
    }
    bool playing() const override { return playing_; }
    void seek(double t) override { wanted_ = std::clamp(t, 0.0, length); fresh_ = false; }
    double at() const override {
        if (wanted_ >= 0) return wanted_;
        if (seeking_) return aim_;
        double t = CMTimeGetSeconds(player_.currentTime);
        return t > 0 ? t : 0;
    }
    int image() const override { return image_; }

private:
    // One after the other: a new one would stop the one that is on its way, and nothing would show while the slider moves.
    void seekOn() {
        if (seeking_ || wanted_ < 0) return;
        seeking_ = true;
        aim_ = wanted_;
        wanted_ = -1;
        [player_ seekToTime:CMTimeMakeWithSeconds(aim_, 60000) toleranceBefore:kCMTimeZero toleranceAfter:kCMTimeZero completionHandler:[this, a = std::weak_ptr<int>(alive_)](BOOL) {
            dispatch_async(dispatch_get_main_queue(), ^{ if (!a.expired()) seeking_ = false; });
        }];
    }
    void show(CVPixelBufferRef px) {
        CVMetalTextureRef t = nullptr;
        CVMetalTextureCacheCreateTextureFromImage(nil, cache_, px, nil, MTLPixelFormatBGRA8Unorm, CVPixelBufferGetWidth(px), CVPixelBufferGetHeight(px), 0, &t);
        if (!t) return;
        image_ = renderer_.showTexture(image_, CVMetalTextureGetTexture(t));
        held_.push_back(t);  // the card may still be drawing the ones before
        while (held_.size() > 4) { CFRelease(held_.front()); held_.pop_front(); }
        CVMetalTextureCacheFlush(cache_, 0);
    }
    Renderer& renderer_;
    std::shared_ptr<int> alive_ = std::make_shared<int>();
    std::string folder_, file_;
    AVPlayer* player_ = nil;
    AVPlayerItem* item_ = nil;
    AVPlayerItemVideoOutput* out_ = nil;
    CVMetalTextureCacheRef cache_ = nullptr;
    std::deque<CVMetalTextureRef> held_;
    int image_ = 0;
    bool loop_ = false, playing_ = false, seeking_ = false, fresh_ = false;
    double wanted_ = -1, aim_ = 0;
};
std::unique_ptr<VideoPlayer> openMacVideo(Renderer& renderer, const VideoRequest& q) { return std::make_unique<MacVideo>(renderer, q); }
