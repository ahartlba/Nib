#include "pictures.h"
#include "win.h"
#include <lunasvg.h>
#include <propvarutil.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <cmath>
#include <mutex>
#include "system.h"
#include "text.h"

using Microsoft::WRL::ComPtr;

namespace {
struct Source {
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    std::string kind;
    UINT frames = 0, w = 0, h = 0;
    int turn = 1;  // as cameras store it, 1 to 8
    bool icon = false;
    HRESULT open(const std::string& path, const std::string* data = nullptr) {
        HRESULT r = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
        ComPtr<IWICStream> stream;
        if (SUCCEEDED(r) && data) {
            r = factory->CreateStream(&stream);
            if (SUCCEEDED(r)) r = stream->InitializeFromMemory((BYTE*)data->data(), (DWORD)data->size());
            if (SUCCEEDED(r)) r = factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder);
        } else if (SUCCEEDED(r)) r = factory->CreateDecoderFromFilename(win::path(path).c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder);
        if (SUCCEEDED(r)) r = decoder->GetFrameCount(&frames);
        if (FAILED(r)) return r;
        GUID format{};
        decoder->GetContainerFormat(&format);
        for (auto& [id, name] : {std::pair<GUID, const char*>{GUID_ContainerFormatPng, "PNG"}, {GUID_ContainerFormatJpeg, "JPEG"}, {GUID_ContainerFormatGif, "GIF"}, {GUID_ContainerFormatBmp, "BMP"}, {GUID_ContainerFormatTiff, "TIFF"}, {GUID_ContainerFormatIco, "ICO"}, {GUID_ContainerFormatWebp, "WEBP"}, {GUID_ContainerFormatHeif, "HEIC"}})
            if (format == id) kind = name;
        if (kind == "HEIC" && endsWith(lower(path), ".avif")) kind = "AVIF";
        icon = kind == "ICO";
        r = WINCODEC_ERR_FRAMEMISSING;
        for (UINT i = 0; i < (icon ? frames : std::min(frames, 1u)); i++) {  // an icon holds several sizes
            ComPtr<IWICBitmapFrameDecode> f;
            UINT fw = 0, fh = 0;
            HRESULT one = decoder->GetFrame(i, &f);
            if (SUCCEEDED(one)) one = f->GetSize(&fw, &fh);
            if (FAILED(one)) { if (!frame) r = one; continue; }
            if ((double)fw * fh > (double)w * h) { frame = f; w = fw; h = fh; r = S_OK; }
        }
        ComPtr<IWICMetadataQueryReader> about;
        if (frame && SUCCEEDED(frame->GetMetadataQueryReader(&about))) {
            PROPVARIANT v;
            PropVariantInit(&v);
            if (SUCCEEDED(about->GetMetadataByName(L"System.Photo.Orientation", &v)) && v.vt == VT_UI2 && v.uiVal >= 1 && v.uiVal <= 8) turn = v.uiVal;
            PropVariantClear(&v);
        }
        return r;
    }
    // In sRGB, upright and no larger than side.
    HRESULT read(double side, std::vector<uint32_t>& px, int& outW, int& outH) {
        double k = std::min(1.0, side / std::max(w, h));
        UINT sw = std::max(1u, (UINT)std::lround(w * k)), sh = std::max(1u, (UINT)std::lround(h * k));
        ComPtr<IWICBitmapSource> at = frame;
        ComPtr<IWICColorContext> from, srgb;
        ComPtr<IWICColorTransform> colours;
        UINT n = 0;
        if (SUCCEEDED(factory->CreateColorContext(&from)) && SUCCEEDED(frame->GetColorContexts(1, from.GetAddressOf(), &n)) && n && SUCCEEDED(factory->CreateColorContext(&srgb)) && SUCCEEDED(srgb->InitializeFromExifColorSpace(1))
            && SUCCEEDED(factory->CreateColorTransformer(&colours)) && SUCCEEDED(colours->Initialize(frame.Get(), from.Get(), srgb.Get(), GUID_WICPixelFormat32bppBGRA))) at = colours;
        ComPtr<IWICFormatConverter> pre;
        ComPtr<IWICBitmapScaler> scaler;
        ComPtr<IWICBitmap> kept;
        HRESULT r = factory->CreateFormatConverter(&pre);
        if (SUCCEEDED(r)) r = pre->Initialize(at.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom);
        if (SUCCEEDED(r)) at = pre;
        if (SUCCEEDED(r) && (sw != w || sh != h)) {
            r = factory->CreateBitmapScaler(&scaler);
            if (SUCCEEDED(r)) r = scaler->Initialize(at.Get(), sw, sh, WICBitmapInterpolationModeFant);
            if (SUCCEEDED(r)) at = scaler;
        }
        if (SUCCEEDED(r) && turn != 1) {
            static const WICBitmapTransformOptions how[] = {WICBitmapTransformRotate0, WICBitmapTransformFlipHorizontal, WICBitmapTransformRotate180, WICBitmapTransformFlipVertical,
                (WICBitmapTransformOptions)(WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal), WICBitmapTransformRotate90, (WICBitmapTransformOptions)(WICBitmapTransformRotate270 | WICBitmapTransformFlipHorizontal), WICBitmapTransformRotate270};
            ComPtr<IWICBitmapFlipRotator> rotator;
            r = factory->CreateBitmapFromSource(at.Get(), WICBitmapCacheOnLoad, &kept);  // turning reads all over the place
            if (SUCCEEDED(r)) r = factory->CreateBitmapFlipRotator(&rotator);
            if (SUCCEEDED(r)) r = rotator->Initialize(kept.Get(), how[turn - 1]);
            if (SUCCEEDED(r)) at = rotator;
        }
        UINT fw = 0, fh = 0;
        if (SUCCEEDED(r)) r = at->GetSize(&fw, &fh);
        if (FAILED(r)) return r;
        px.assign((size_t)fw * fh, 0);
        r = at->CopyPixels(nullptr, fw * 4, (UINT)(px.size() * 4), (BYTE*)px.data());
        if (FAILED(r)) px.clear();
        outW = (int)fw; outH = (int)fh;
        return r;
    }
};
}

bool readThumbnail(const std::string& path, double most, std::vector<uint32_t>& px, int& w, int& h) {
    Source s;
    return SUCCEEDED(s.open(path)) && SUCCEEDED(s.read(most, px, w, h));
}

void readPicture(const PictureRequest& q, LoadedPicture& p, std::vector<uint32_t>& px, int& w, int& h) {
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
        auto info = q.data ? std::nullopt : sys::fileInfo(q.path);
        if (!info && !q.data) { p.error = "The file is gone"; return; }
        p.bytes = info ? (long long)info->size : (long long)q.data->size();
        if (p.bytes > 1LL << 29) { p.error = "This picture is larger than 500 MB"; return; }
        Source s;
        HRESULT r = s.open(q.path, q.data.get());
        if (SUCCEEDED(r)) {
            // Enough for any screen, and at most 200 MB of memory.
            double area = (double)s.w * s.h, side = std::max(s.w, s.h);
            r = s.read(ceil(std::min({side, 8192.0, side * std::sqrt(std::min(1.0, 5e7 / area))})), px, w, h);
        }
        p.kind = s.kind;
        if (FAILED(r)) {
            std::string end = lower(q.path.substr(q.path.rfind('.') + 1));
            bool missing = r == WINCODEC_ERR_COMPONENTNOTFOUND || r == WINCODEC_ERR_COMPONENTINITIALIZEFAILURE;
            p.error = missing && (end == "heic" || end == "heif") ? "Windows needs the \u201cHEIF Image Extensions\u201d and the \u201cHEVC Video Extensions\u201d from the Microsoft Store for this picture"
                    : missing && end == "avif" ? "Windows needs the free \u201cAV1 Video Extension\u201d from the Microsoft Store for this picture"
                    : missing && end == "webp" ? "Windows needs the free \u201cWebp Image Extensions\u201d from the Microsoft Store for this picture" : "The file is damaged, or not a picture";
            return;
        }
        bool turned = s.turn >= 5;
        p.w = (float)(turned ? s.h : s.w); p.h = (float)(turned ? s.w : s.h);
        p.frames = s.icon ? 1 : (int)std::max(s.frames, 1u);
    }
    p.judge(px);
}
