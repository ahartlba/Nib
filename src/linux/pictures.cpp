#include "pictures.h"
#include <lunasvg.h>
#include <plutovg.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include "system.h"
#include "text.h"

namespace {
using Pixels = std::vector<uint32_t>;

const char* kindOf(const std::string& s) {
    auto has = [&](size_t at, std::string_view x) { return s.compare(at, x.size(), x) == 0; };
    if (s.size() < 16) return "";
    if (has(0, "\x89PNG")) return "PNG";
    if (has(0, "\xff\xd8")) return "JPEG";
    if (has(0, "GIF8")) return "GIF";
    if (has(0, "BM")) return "BMP";
    if (has(0, "RIFF") && has(8, "WEBP")) return "WEBP";
    if (has(0, std::string_view("II*\0", 4)) || has(0, std::string_view("MM\0*", 4))) return "TIFF";
    if (has(0, std::string_view("\0\0\1\0", 4))) return "ICO";
    if (has(4, "ftypavif")) return "AVIF";
    if (has(4, "ftyphei") || has(4, "ftypmif1")) return "HEIC";
    return "";
}
// How a camera was held, 1 to 8
int turnOf(const std::string& s) {
    auto b = [&](size_t i) { return i < s.size() ? (unsigned)(unsigned char)s[i] : 0u; };
    for (size_t i = 2; i + 4 < s.size() && b(i) == 0xFF && b(i + 1) != 0xDA;) {
        size_t n = b(i + 2) << 8 | b(i + 3);
        if (b(i + 1) == 0xE1 && s.compare(i + 4, 4, "Exif") == 0) {
            const size_t t = i + 10;
            const bool little = b(t) == 'I';
            auto two = [&](size_t a) { return little ? b(a) | b(a + 1) << 8 : b(a) << 8 | b(a + 1); };
            auto four = [&](size_t a) { return little ? two(a) | two(a + 2) << 16 : two(a) << 16 | two(a + 2); };
            const size_t list = t + four(t + 4);
            for (unsigned k = 0; k < two(list) && k < 200; k++) if (const size_t e = list + 2 + k * 12; two(e) == 0x112) { unsigned v = two(e + 8); return v >= 1 && v <= 8 ? (int)v : 1; }
            return 1;
        }
        i += 2 + std::max<size_t>(n, 2);
    }
    return 1;
}
void turnTo(int turn, Pixels& px, int& w, int& h) {
    if (turn < 2) return;
    const bool side = turn > 4;
    const int nw = side ? h : w, nh = side ? w : h;
    Pixels out(px.size());
    for (int y = 0; y < nh; y++) for (int x = 0; x < nw; x++) {
        int sx = side ? y : x, sy = side ? x : y;
        if (turn == 2 || turn == 3 || turn == 7 || turn == 8) sx = w - 1 - sx;
        if (turn == 3 || turn == 4 || turn == 6 || turn == 7) sy = h - 1 - sy;
        out[(size_t)y * nw + x] = px[(size_t)sy * w + sx];
    }
    px.swap(out);
    w = nw; h = nh;
}
// Every new pixel is the mean of those it covers.
void shrink(Pixels& px, int& w, int& h, double side) {
    const double k = std::min(1.0, side / std::max(w, h));
    const int nw = std::max(1, (int)std::lround(w * k)), nh = std::max(1, (int)std::lround(h * k));
    if (nw == w && nh == h) return;
    Pixels out((size_t)nw * nh);
    for (int y = 0; y < nh; y++) {
        const int y0 = (int)((long long)y * h / nh), y1 = std::max(y0 + 1, (int)((long long)(y + 1) * h / nh));
        for (int x = 0; x < nw; x++) {
            const int x0 = (int)((long long)x * w / nw), x1 = std::max(x0 + 1, (int)((long long)(x + 1) * w / nw));
            uint64_t sum[4] = {}, n = (uint64_t)(x1 - x0) * (y1 - y0);
            for (int sy = y0; sy < y1; sy++) for (int sx = x0; sx < x1; sx++) { uint32_t c = px[(size_t)sy * w + sx]; for (int i = 0; i < 4; i++) sum[i] += c >> (8 * i) & 255; }
            uint32_t c = 0;
            for (int i = 0; i < 4; i++) c |= (uint32_t)((sum[i] + n / 2) / n) << (8 * i);
            out[(size_t)y * nw + x] = c;
        }
    }
    px.swap(out);
    w = nw; h = nh;
}
bool take(plutovg_surface_t* s, Pixels& px, int& w, int& h) {
    if (!s) return false;
    w = plutovg_surface_get_width(s); h = plutovg_surface_get_height(s);
    px.resize((size_t)w * h);
    for (int y = 0; y < h; y++) memcpy(&px[(size_t)y * w], plutovg_surface_get_data(s) + (size_t)y * plutovg_surface_get_stride(s), (size_t)w * 4);
    plutovg_surface_destroy(s);
    return true;
}
int framesOf(const std::string& s) {  // of a GIF
    auto b = [&](size_t i) { return i < s.size() ? (size_t)(unsigned char)s[i] : 0; };
    auto table = [&](size_t flags) { return flags & 0x80 ? (size_t)3 << ((flags & 7) + 1) : 0; };
    int n = 0;
    for (size_t i = 13 + table(b(10)); i < s.size() && b(i) != 0x3B;) {
        if (b(i) == 0x2C) { n++; i += 11 + table(b(i + 9)); }
        else if (b(i) == 0x21) i += 2;
        else break;
        while (i < s.size() && b(i)) i += b(i) + 1;
        i++;
    }
    return std::max(n, 1);
}
// Almost every desktop has this library, and Nib works without it.
bool webp(const std::string& s, Pixels& px, int& w, int& h) {
    using Decode = uint8_t* (*)(const uint8_t*, size_t, int*, int*);
    using Free = void (*)(void*);
    static const auto [decode, release] = [] {
        std::string error;
        void* l = nullptr;
        for (auto* n : {"libwebp.so.7", "libwebp.so.6", "libwebpdecoder.so.3"}) if ((l = sys::openLibrary(n, error))) break;
        return std::pair{l ? (Decode)sys::symbol(l, "WebPDecodeBGRA") : nullptr, l ? (Free)sys::symbol(l, "WebPFree") : nullptr};
    }();
    uint8_t* d = decode && release ? decode((const uint8_t*)s.data(), s.size(), &w, &h) : nullptr;
    if (!d) return false;
    px.resize((size_t)w * h);
    for (size_t i = 0; i < px.size(); i++) {
        const uint8_t* c = d + i * 4;
        auto by = [&](int v) { return (uint32_t)((v * c[3] + 127) / 255); };
        px[i] = by(c[0]) | by(c[1]) << 8 | by(c[2]) << 16 | (uint32_t)c[3] << 24;
    }
    release(d);
    return true;
}
// An icon holds several sizes. The large ones are PNGs, and only those are drawn.
std::string largest(const std::string& s) {
    auto b = [&](size_t i) { return i < s.size() ? (size_t)(unsigned char)s[i] : 0; };
    auto four = [&](size_t i) { return b(i) | b(i + 1) << 8 | b(i + 2) << 16 | b(i + 3) << 24; };
    std::string best;
    size_t most = 0;
    for (size_t k = 0, n = b(4) | b(5) << 8; k < n && k < 100; k++) {
        const size_t e = 6 + k * 16, size = b(e) ? b(e) : 256, from = four(e + 12), length = four(e + 8);
        if (size > most && from < s.size() && s.compare(from, 4, "\x89PNG") == 0) { most = size; best = s.substr(from, length); }
    }
    return best;
}
bool decode(const std::string& s, const std::string& kind, Pixels& px, int& w, int& h) {
    if (s.size() > INT32_MAX) return false;
    if (kind == "WEBP") return webp(s, px, w, h);
    if (kind == "ICO") { std::string one = largest(s); return !one.empty() && take(plutovg_surface_load_from_image_data(one.data(), (int)one.size()), px, w, h); }
    if (kind == "TIFF" || kind == "AVIF" || kind == "HEIC" || !take(plutovg_surface_load_from_image_data(s.data(), (int)s.size()), px, w, h)) return false;
    if (kind == "JPEG") turnTo(turnOf(s), px, w, h);
    return true;
}
}

bool readThumbnail(const std::string& path, double most, Pixels& px, int& w, int& h) {
    std::string s, error;
    if (!sys::readFile(path, s, error) || !decode(s, kindOf(s), px, w, h)) return false;
    shrink(px, w, h, most);
    return true;
}
bool writePng(const std::string& path, Pixels& px, int w, int h) {
    auto* s = plutovg_surface_create_for_data((unsigned char*)px.data(), w, h, w * 4);
    bool ok = s && plutovg_surface_write_to_png(s, path.c_str());
    if (s) plutovg_surface_destroy(s);
    return ok;
}

void readPicture(const PictureRequest& q, LoadedPicture& p, Pixels& px, int& w, int& h) {
    if (q.svg) {
        // The library is built so that files and addresses an SVG refers to are not loaded.
        static std::mutex one;  // it keeps the fonts it found for everybody
        std::lock_guard lock(one);
        p.kind = "SVG";
        p.bytes = (long long)q.svg->size();
        auto doc = lunasvg::Document::loadFromData(q.svg->data(), q.svg->size());
        if (!doc || !(doc->width() > 0) || !(doc->height() > 0)) { p.error = "This is not a complete SVG drawing"; return; }
        p.w = doc->width(); p.h = doc->height();
        float k = std::min(q.pixels, 4096 / std::max(p.w, p.h));
        w = std::max(1, (int)std::lround(p.w * k)); h = std::max(1, (int)std::lround(p.h * k));
        auto drawn = doc->renderToBitmap(w, h);
        if (drawn.isNull()) { p.error = "This drawing is too large"; p.w = p.h = 0; return; }
        w = drawn.width(); h = drawn.height();
        px.resize((size_t)w * h);
        for (int y = 0; y < h; y++) memcpy(&px[(size_t)y * w], drawn.data() + (size_t)y * drawn.stride(), (size_t)w * 4);
    } else {
        std::string read, error;
        if (!q.data) {
            auto info = sys::fileInfo(q.path);
            if (!info) { p.error = "The file is gone"; return; }
            p.bytes = info->size;
            if (p.bytes > 1LL << 29) { p.error = "This picture is larger than 500 MB"; return; }
            if (!sys::readFile(q.path, read, error)) { p.error = error; return; }
        }
        const std::string& s = q.data ? *q.data : read;
        p.bytes = (long long)s.size();
        p.kind = kindOf(s);
        if (!decode(s, p.kind, px, w, h)) {
            const bool never = p.kind == "TIFF" || p.kind == "AVIF" || p.kind == "HEIC";
            p.error = never ? "Nib cannot read " + p.kind + " pictures on Linux" : p.kind == "WEBP" ? "This picture is not complete, or the library libwebp is not installed" : "The file is damaged, or not a picture";
            px.clear();
            return;
        }
        p.w = (float)w; p.h = (float)h;
        if (p.kind == "GIF") p.frames = framesOf(s);
        // Enough for any screen, and at most 200 MB of memory.
        const double area = (double)w * h, side = std::max(w, h);
        shrink(px, w, h, std::ceil(std::min({side, 8192.0, side * std::sqrt(std::min(1.0, 5e7 / area))})));
    }
    p.judge(px);
}
