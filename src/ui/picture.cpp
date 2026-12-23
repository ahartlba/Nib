// Pictures in tabs. PNG, JPEG and the like have no text; an SVG is a text file with a second way to look at it.
#include <algorithm>
#include <cmath>
#include "app.h"
#include "text.h"

static std::string extension(const std::string& path) {
    size_t dot = path.rfind('.'), slash = path.rfind('/');
    return dot == std::string::npos || (slash != std::string::npos && dot < slash) ? "" : lower(path.substr(dot + 1));
}
bool isSvg(const std::string& path) { return extension(path) == "svg"; }
bool isPicture(const std::string& path) {
    static const std::set<std::string> known = {"png", "apng", "jpg", "jpeg", "jpe", "jfif", "gif", "webp", "bmp", "tif", "tiff", "heic", "heif", "avif", "ico", "icns", "tga", "psd", "jp2", "exr", "hdr"};
    return known.count(extension(path)) > 0;
}
static std::string fileSize(long long n) {
    char b[32];
    if (n < 1000) return std::to_string(n) + " bytes";
    snprintf(b, sizeof b, n < 999500 ? "%.0f KB" : "%.1f MB", n < 999500 ? n / 1e3 : n / 1e6);
    return b;
}

void LoadedPicture::judge(const std::vector<uint32_t>& pixels) {
    double light = 0, solid = 0;
    for (uint32_t v : pixels) {
        uint32_t al = v >> 24;
        if (al < 250) opaque = false;
        solid += al;
        light += 0.2126 * ((v >> 16) & 255) + 0.7152 * ((v >> 8) & 255) + 0.0722 * (v & 255);
    }
    pale = solid > 0 && light / solid > 0.6;
}
// Loads what a tab is about to show. An SVG is drawn again when its text or its size on screen changes.
void App::wantPicture(const std::shared_ptr<Document>& d, float pixels) {
    auto& v = pictures_[d.get()];
    v.used = now_;
    if (v.w > 0) pixels = std::min(pixels, 4096 / std::max(v.w, v.h));
    bool stale = v.rev != d->revision || (!v.image && v.error.empty()) || (!d->binary && v.image && (pixels > v.pixels * 1.05f || pixels < v.pixels * 0.5f));
    if (v.busy || !stale) return;
    v.busy = true;
    PictureRequest q{d->path, d->binary ? nullptr : std::make_shared<std::string>(d->text()), pixels};
    platform_.loadPicture(q, [this, a = alive(), w = std::weak_ptr<Document>(d), rev = d->revision, pixels](LoadedPicture p) {
        if (a.expired()) return;
        auto d = w.lock();
        auto it = d ? pictures_.find(d.get()) : pictures_.end();
        if (it == pictures_.end()) { if (p.image) platform_.dropImage(p.image); return; }
        auto& v = it->second;
        v.busy = false;
        v.rev = rev;
        v.pixels = pixels;
        v.error = p.error;
        touch();
        // While an SVG is being typed it is broken most of the time, so the last good drawing stays.
        if (!p.image && !d->binary) return;
        if (v.image) platform_.dropImage(v.image);
        static_cast<LoadedPicture&>(v) = p;
    });
}
void App::dropPicture(Document* d) {
    auto it = pictures_.find(d);
    if (it == pictures_.end()) return;
    if (it->second.image) platform_.dropImage(it->second.image);
    pictures_.erase(it);
}
void App::trimPictures() {  // photos are large, so hidden ones are read again when needed
    for (auto& [d, v] : pictures_) if (v.image && !v.busy && now_ - v.used > 30) {
        bool shown = false;
        for (auto& p : panes_) shown |= p.current() && p.current()->doc.get() == d && p.current()->pic.on;
        if (!shown) { platform_.dropImage(v.image); v.image = 0; }
    }
}
void App::imagesLost() {
    for (auto& [d, v] : pictures_) v.image = 0;
    trimNotes(true);
    previews_.clear();
    resetHover();
    touch();
}
void App::zoomPicture(int pi, double factor, float x, float y) {
    auto& p = panes_[pi];
    auto& k = p.current()->pic;
    auto it = pictures_.find(p.current()->doc.get());
    if (it == pictures_.end() || it->second.w <= 0) return;
    float old = k.shown, side = std::max(it->second.w, it->second.h);
    k.zoom = std::clamp((float)(old * factor), std::min(old, 16 / side), std::max(old, 64.f));
    // The spot under the pointer stays where it is.
    float cx = x - (p.code.x + p.code.w / 2), cy = y - (p.code.y + p.code.h / 2), g = k.zoom / old;
    k.x = cx - (cx - k.x) * g;
    k.y = cy - (cy - k.y) * g;
    touch();
}
int App::pictureAt(float x, float y) const {
    for (int i = 0; i < (int)panes_.size(); i++) if (panes_[i].current() && panes_[i].current()->pic.on && panes_[i].code.has(x, y)) return i;
    return -1;
}
void App::drawPicture(Canvas& c, int pi) {
    auto& p = panes_[pi];
    auto& t = theme();
    auto e = p.tabs[p.active];
    auto& k = e->pic;
    Box area = p.code;
    hots_.push_back({area, layer_, [this, pi](const Mouse& m) {
        if (pi != activePane_) { activePane_ = pi; find_.rev = -1; updateTitle(); }
        focus_ = Focus::Editor;
        auto& k = panes_[pi].current()->pic;
        if (m.clicks == 2) {  // between the whole picture and its real size
            if (k.zoom) k.zoom = k.x = k.y = 0; else zoomPicture(pi, 1 / k.shown, m.x, m.y);
            return;
        }
        drag_ = Drag::Picture;
        dragPane_ = pi;
        panX_ = m.x - k.x; panY_ = m.y - k.y;
    }, [this, pi](float dx, float dy) { if (auto* e = panes_[pi].current()) { e->pic.x -= dx; e->pic.y -= dy; } }, false});

    auto& v = pictures_[e->doc.get()];
    float whole = 1;
    if (v.w > 0) {
        whole = std::min(std::max(20.f, area.w - 48) / v.w, std::max(20.f, area.h - 48) / v.h);
        // Pixels are not blown up to fill the pane; a small drawing may grow to a comfortable size.
        whole = std::min(whole, e->doc->binary ? 1.f : std::max(1.f, 320 / std::max(v.w, v.h)));
    }
    k.shown = k.zoom ? k.zoom : whole;
    wantPicture(e->doc, k.shown * c.scale);
    auto m = c.metrics(fontUi_);
    auto say = [&](const std::string& s, float y, Color col) { std::string l = fit(c, fontUi_, s, area.w - 40); c.text(fontUi_, area.x + (area.w - c.measure(fontUi_, l)) / 2, y + (m.ascent - m.descent) / 2, l, col); };
    if (!v.image) {
        if (!v.error.empty()) say(v.error, area.y + area.h / 2, t.muted);
        return;
    }
    float w = v.w * k.shown, h = v.h * k.shown;
    float roomX = std::max(0.f, (w - area.w) / 2 + 24), roomY = std::max(0.f, (h - area.h) / 2 + 24);
    k.x = std::clamp(k.x, -roomX, roomX);
    k.y = std::clamp(k.y, -roomY, roomY);
    if (w <= area.w - 48) k.x = 0;
    if (h <= area.h - 48) k.y = 0;
    auto snap = [&](float x) { return std::round(x * c.scale) / c.scale; };
    Box b{snap(area.x + area.w / 2 + k.x - w / 2), snap(area.y + area.h / 2 + k.y - h / 2), w, h};
    c.pushClip(area);
    if (!v.opaque) {
        // A chequered ground shows what is see-through: a dark one behind light pictures, so that both can be seen.
        Color one = v.pale ? Color{0.227f, 0.239f, 0.235f, 1} : Color{1, 1, 1, 1}, two = v.pale ? Color{0.275f, 0.29f, 0.282f, 1} : Color{0.92f, 0.93f, 0.925f, 1};
        c.pushClip(b);
        Box seen{std::max(b.x, area.x), std::max(b.y, area.y), 0, 0};
        seen.w = std::min(b.right(), area.right()) - seen.x;
        seen.h = std::min(b.bottom(), area.bottom()) - seen.y;
        c.rect(seen, one);
        const float cell = 10;
        for (int y = int((seen.y - b.y) / cell); b.y + y * cell < seen.bottom(); y++)
            for (int x = int((seen.x - b.x) / cell); b.x + x * cell < seen.right(); x++)
                if ((x + y) & 1) c.rect({b.x + x * cell, b.y + y * cell, cell, cell}, two);
        c.popClip();
    }
    c.image(v.image, b, e->doc->binary && k.shown * c.scale >= 4);
    c.popClip();
    if (!v.error.empty()) say(v.error, area.y + 20, t.error);
}

std::string App::pictureNote(const Document& d) const {
    auto it = pictures_.find(const_cast<Document*>(&d));
    if (it == pictures_.end() || it->second.w <= 0) return "";
    auto& v = it->second;
    std::string r = std::to_string((int)std::lround(v.w)) + " \u00d7 " + std::to_string((int)std::lround(v.h));
    if (d.binary) r += "  " + v.kind + "  " + fileSize(v.bytes);
    if (v.frames > 1) r += "  1 of " + std::to_string(v.frames);
    return r;
}
void App::registerPictures() {
    add("picture.toggleSource", "SVG: Switch Between Picture and Text", [this] {
        auto* e = editor();
        if (!e || e->doc->binary || !isSvg(e->doc->path)) return toast("Only an SVG has both a picture and a text");
        e->pic.on = !e->pic.on;
        closeSuggest();
        hover_.open = find_.open = false;
        focus_ = Focus::Editor;
    });
    add("picture.showBeside", "SVG: Show Picture Beside the Text", [this] {
        auto* from = editor();
        if (!from || from->doc->binary || !isSvg(from->doc->path)) return toast("Only an SVG has both a picture and a text");
        openBeside(from->doc->path);
        if (editor() == from || !editor() || editor()->doc != from->doc) return;
        editor()->pic.on = true;
        from->pic.on = false;
        for (int i = 0; i < (int)panes_.size(); i++) if (panes_[i].current() == from) selectTab(i, panes_[i].active);
    });
}
