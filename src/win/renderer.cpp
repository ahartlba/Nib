#include "renderer.h"
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <dwrite_3.h>
#include <dxgi1_4.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstring>
#include <map>
#include "../ui/painter.h"

using Microsoft::WRL::ComPtr;
using namespace win;

// Everything on screen is one instanced draw call: rounded boxes, shadows, lines and glyphs.
static const char kShader[] = R"(
struct Inst { float4 rect, clip, color, uv, p; };
StructuredBuffer<Inst> insts : register(t0);
Texture2D<float> mono : register(t1);
Texture2D<float4> color : register(t2);
Texture2D<float4> image : register(t3);
SamplerState soft : register(s0);
cbuffer Frame : register(b0) { float2 size; uint first; uint unused; };
struct V { float4 pos : SV_Position; float2 at : AT; float2 uv : UV; nointerpolation uint id : ID; };
V vs(uint v : SV_VertexID, uint i : SV_InstanceID) {
    float2 c = float2(v & 1, v >> 1);
    Inst q = insts[first + i];
    V o;
    o.at = q.rect.xy + c * q.rect.zw;
    o.uv = lerp(q.uv.xy, q.uv.zw, c);
    o.pos = float4(o.at / size * float2(2, -2) + float2(-1, 1), 0, 1);
    o.id = first + i;
    return o;
}
float box(float2 p, float2 h, float r) { float2 q = abs(p) - h + r; return length(max(q, 0)) + min(max(q.x, q.y), 0) - r; }
float4 fs(V v) : SV_Target {
    Inst q = insts[v.id];
    float2 p = v.at, dx = ddx(v.uv), dy = ddy(v.uv);
    if (p.x < q.clip.x || p.y < q.clip.y || p.x > q.clip.z || p.y > q.clip.w) discard;
    int kind = int(q.p.x);
    float a = 1;
    if (kind == 0 || kind == 1) {
        if (kind == 1 || q.p.y > 0) {
            float d = box(p - q.uv.xy, q.uv.zw, q.p.y);
            a = saturate(0.5 - d);
            if (kind == 1) a *= saturate(d + q.p.z + 0.5);
        }
    } else if (kind == 2) {
        float d = box(p - q.uv.xy, q.uv.zw, q.p.y);
        float t = saturate(0.5 - d / (2 * q.p.z));
        a = t * t * (3 - 2 * t);
    } else if (kind == 3) a = mono.Load(int3(v.uv, 0));
    else if (kind == 4) return color.Load(int3(v.uv, 0)) * q.color.a;
    else if (kind == 7) {
        uint w, h;
        image.GetDimensions(w, h);
        if (q.p.y > 0) return image.Load(int3(min(uint2(v.uv * float2(w, h)), uint2(w - 1, h - 1)), 0));
        return image.SampleGrad(soft, v.uv, dx, dy);
    } else if (kind == 5) {
        float2 pa = p - q.uv.xy, ba = q.uv.zw - q.uv.xy;
        float h = saturate(dot(pa, ba) / max(dot(ba, ba), 1e-4));
        a = saturate(q.p.y * 0.5 + 0.5 - length(pa - ba * h));
    } else if (kind == 6) {
        float w = q.p.y, y = q.rect.y + q.rect.w * 0.5, pi = 3.14159265;
        float ph = (p.x - q.rect.x) * pi / w, slope = cos(ph) * q.p.z * pi / w;
        float d = abs(p.y - y - sin(ph) * q.p.z) / sqrt(1 + slope * slope);
        a = saturate(q.p.w * 0.5 + 0.5 - d);
    }
    a *= q.color.a;
    return float4(q.color.rgb * a, a);
}
)";

namespace {
bool report(const char* what, HRESULT r) {
    if (FAILED(r)) fprintf(stderr, "%s: %s (0x%08lx)\n", what, errorText((DWORD)r).c_str(), (unsigned long)r);
    return SUCCEEDED(r);
}

// DirectWrite lays text out into this, which keeps the glyphs and where they go.
class Collector final : public IDWriteTextRenderer {
public:
    std::function<void(const DWRITE_GLYPH_RUN&, float)> run;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if (id == __uuidof(IUnknown) || id == __uuidof(IDWritePixelSnapping) || id == __uuidof(IDWriteTextRenderer)) { *out = this; return S_OK; }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }  // lives on the stack
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void*, BOOL* off) override { *off = TRUE; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetCurrentTransform(void*, DWRITE_MATRIX* m) override { *m = {1, 0, 0, 1, 0, 0}; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void*, FLOAT* k) override { *k = 1; return S_OK; }
    HRESULT STDMETHODCALLTYPE DrawGlyphRun(void*, FLOAT x, FLOAT, DWRITE_MEASURING_MODE, const DWRITE_GLYPH_RUN* r, const DWRITE_GLYPH_RUN_DESCRIPTION*, IUnknown*) override { run(*r, x); return S_OK; }
    HRESULT STDMETHODCALLTYPE DrawUnderline(void*, FLOAT, FLOAT, const DWRITE_UNDERLINE*, IUnknown*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE DrawStrikethrough(void*, FLOAT, FLOAT, const DWRITE_STRIKETHROUGH*, IUnknown*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE DrawInlineObject(void*, FLOAT, FLOAT, IDWriteInlineObject*, BOOL, BOOL, IUnknown*) override { return S_OK; }
};

class D3DRenderer final : public Renderer, public Painter {
    using Draw = Painter::Draw;
    struct Font {
        ComPtr<IDWriteFontFace3> face;
        float size = 0;
        ComPtr<IDWriteTextFormat> format;    // only for those that were asked for, not for substitutes
        ComPtr<IDWriteTypography> features;
    };
    struct Image { ComPtr<ID3D11ShaderResourceView> view; };

public:
    explicit D3DRenderer(std::string fontDir) : fontDir_(std::move(fontDir)) {}

    bool init() {
        if (!report("DirectWrite", DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory5), (IUnknown**)write_.GetAddressOf()))) return false;
        if (!report("Imaging", CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&imaging_)))) return false;
        write_->GetSystemFontCollection(FALSE, (IDWriteFontCollection1**)system_.GetAddressOf(), FALSE);
        loadBundled();
        return makeDevice();
    }

    // ------------------------------------------------------------ fonts
    static const char* bundled(const std::string& f) {
        static const std::map<std::string, const char*> m = {{"jetbrains mono", "JetBrainsMono"}, {"ibm plex mono", "IBMPlexMono"}, {"geist mono", "GeistMono"}, {"commit mono", "CommitMono"}, {"sf mono", "JetBrainsMono"}};
        auto it = m.find(lower(f));
        return it == m.end() ? nullptr : it->second;
    }
    static bool isInterface(const std::string& f) { std::string l = lower(f); return l.empty() || l == "system" || l == "sf pro"; }
    bool installed(const std::string& f) {
        UINT32 at;
        BOOL there = FALSE;
        return system_ && SUCCEEDED(system_->FindFamilyName(wide(f).c_str(), &at, &there)) && there;
    }
    bool familyExists(const std::string& f) override { return isInterface(f) || bundled(f) || installed(f); }

    // The bundled files disagree on how they name families and weights, so each one becomes a family of its own.
    void loadBundled() {
        ComPtr<IDWriteFontSetBuilder1> set;
        if (FAILED(write_->CreateFontSetBuilder(&set))) return;
        for (auto* family : {"JetBrainsMono", "IBMPlexMono", "GeistMono", "CommitMono"}) for (auto* style : {"Regular", "Bold", "Italic", "BoldItalic"}) {
            std::wstring name = wide(std::string(family) + "-" + style);
            std::wstring file = path(fontDir_ + "/" + utf8(name) + (strcmp(family, "CommitMono") ? ".ttf" : ".otf"));
            ComPtr<IDWriteFontFaceReference> face;
            if (FAILED(write_->CreateFontFaceReference(file.c_str(), nullptr, 0, DWRITE_FONT_SIMULATIONS_NONE, &face))) continue;
            DWRITE_FONT_PROPERTY p[] = {
                {DWRITE_FONT_PROPERTY_ID_WEIGHT_STRETCH_STYLE_FAMILY_NAME, name.c_str(), L"en-us"}, {DWRITE_FONT_PROPERTY_ID_TYPOGRAPHIC_FAMILY_NAME, name.c_str(), L"en-us"}, {DWRITE_FONT_PROPERTY_ID_WIN32_FAMILY_NAME, name.c_str(), L"en-us"},
                {DWRITE_FONT_PROPERTY_ID_WEIGHT_STRETCH_STYLE_FACE_NAME, L"Regular", L"en-us"}, {DWRITE_FONT_PROPERTY_ID_FULL_NAME, name.c_str(), L"en-us"},
                {DWRITE_FONT_PROPERTY_ID_WEIGHT, L"400", L""}, {DWRITE_FONT_PROPERTY_ID_STRETCH, L"5", L""}, {DWRITE_FONT_PROPERTY_ID_STYLE, L"0", L""}};
            report("Font", set->AddFontFaceReference(face.Get(), p, ARRAYSIZE(p)));
        }
        ComPtr<IDWriteFontSet> fonts;
        if (report("Fonts", set->CreateFontSet(&fonts))) report("Fonts", write_->CreateFontCollectionFromFontSet(fonts.Get(), &own_));
    }
    int makeFontId(const FontSpec& s) override {
        std::wstring family;
        IDWriteFontCollection* from = system_.Get();
        auto weight = s.bold ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_REGULAR;
        auto style = s.italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL;
        const char* file = bundled(s.family);
        if (isInterface(s.family)) { family = L"Segoe UI"; if (s.bold) weight = DWRITE_FONT_WEIGHT_SEMI_BOLD; }
        else if (!file && installed(s.family)) family = wide(s.family);
        else {
            family = wide(std::string(file ? file : "JetBrainsMono") + (s.bold && s.italic ? "-BoldItalic" : s.bold ? "-Bold" : s.italic ? "-Italic" : "-Regular"));
            from = own_.Get();
            weight = DWRITE_FONT_WEIGHT_REGULAR;
            style = DWRITE_FONT_STYLE_NORMAL;
        }
        Font f;
        f.size = s.size;
        for (int attempt = 0; attempt < 3 && !f.face; attempt++) {
            if (attempt) { family = attempt == 1 ? L"Consolas" : L"Courier New"; from = system_.Get(); }
            UINT32 at = 0;
            BOOL there = FALSE;
            ComPtr<IDWriteFontFamily> fam;
            ComPtr<IDWriteFont> font;
            ComPtr<IDWriteFontFace> face;
            if (!from || FAILED(from->FindFamilyName(family.c_str(), &at, &there)) || !there) continue;
            if (FAILED(from->GetFontFamily(at, &fam)) || FAILED(fam->GetFirstMatchingFont(weight, DWRITE_FONT_STRETCH_NORMAL, style, &font)) || FAILED(font->CreateFontFace(&face))) continue;
            face.As(&f.face);
        }
        write_->CreateTextFormat(family.c_str(), from, weight, style, DWRITE_FONT_STRETCH_NORMAL, std::max(1.f, s.size), L"en-us", &f.format);
        if (f.format) f.format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        if (!s.ligatures && SUCCEEDED(write_->CreateTypography(&f.features)))
            for (auto tag : {DWRITE_FONT_FEATURE_TAG_CONTEXTUAL_ALTERNATES, DWRITE_FONT_FEATURE_TAG_STANDARD_LIGATURES, DWRITE_FONT_FEATURE_TAG_CONTEXTUAL_LIGATURES}) f.features->AddFontFeature({tag, 0});
        fonts_.push_back(f);
        return (int)fonts_.size() - 1;
    }
    int intern(IDWriteFontFace* face, float size) {
        ComPtr<IDWriteFontFace3> f;
        if (FAILED(face->QueryInterface(IID_PPV_ARGS(&f)))) return -1;
        ComPtr<IDWriteFontFace5> mine;
        f.As(&mine);
        for (size_t i = 0; i < fonts_.size(); i++) if (fonts_[i].size == size && fonts_[i].face && (fonts_[i].face == f || (mine && mine->Equals(fonts_[i].face.Get())))) return (int)i;
        fonts_.push_back({f, size, nullptr, nullptr});
        return (int)fonts_.size() - 1;
    }
    FontMetrics makeMetrics(int f) override {
        auto& font = fonts_[f];
        if (!font.face) return {font.size, font.size * 0.25f, font.size * 0.6f, font.size * 0.5f};
        DWRITE_FONT_METRICS m;
        ((IDWriteFontFace*)font.face.Get())->GetMetrics(&m);
        UINT32 zero = '0';
        UINT16 g = 0;
        INT32 advance = 0;
        font.face->GetGlyphIndices(&zero, 1, &g);
        font.face->GetDesignGlyphAdvances(1, &g, &advance, FALSE);
        float k = font.size / std::max<int>(1, m.designUnitsPerEm);
        return {m.ascent * k, m.descent * k, advance * k, m.xHeight * k};
    }
    Shaped makeShape(int f, std::string_view s) override {
        Shaped out;
        auto format = fonts_[f].format;
        auto features = fonts_[f].features;
        std::wstring w = wide(s);
        ComPtr<IDWriteTextLayout> layout;
        if (!format || FAILED(write_->CreateTextLayout(w.data(), (UINT32)w.size(), format.Get(), 1e6f, 1e4f, &layout))) return out;
        if (features) layout->SetTypography(features.Get(), {0, (UINT32)w.size()});
        DWRITE_TEXT_METRICS m;
        if (SUCCEEDED(layout->GetMetrics(&m))) out.width = m.widthIncludingTrailingWhitespace;
        Collector c;
        c.run = [&](const DWRITE_GLYPH_RUN& r, float x) {
            int font = r.fontFace ? intern(r.fontFace, r.fontEmSize) : -1;
            if (font < 0) return;
            bool back = r.bidiLevel & 1;  // right to left: starts at the right edge
            for (UINT32 i = 0; i < r.glyphCount; i++) {
                float adv = r.glyphAdvances ? r.glyphAdvances[i] : 0, off = r.glyphOffsets ? r.glyphOffsets[i].advanceOffset : 0;
                if (back) x -= adv;
                out.glyphs.push_back({font, r.glyphIndices[i], back ? x - off : x + off});
                if (!back) x += adv;
            }
        };
        layout->Draw(nullptr, &c, 0, 0);
        return out;
    }

    // Coverage of one glyph run at the origin, in pixels.
    struct Cover { RECT box{}; std::vector<uint8_t> px; };
    Cover cover(const DWRITE_GLYPH_RUN& run, float x) {
        Cover c;
        ComPtr<IDWriteGlyphRunAnalysis> a;
        if (FAILED(write_->CreateGlyphRunAnalysis(&run, nullptr, DWRITE_RENDERING_MODE1_NATURAL_SYMMETRIC, DWRITE_MEASURING_MODE_NATURAL, DWRITE_GRID_FIT_MODE_DEFAULT, DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE, x, 0, &a))) return c;
        if (FAILED(a->GetAlphaTextureBounds(DWRITE_TEXTURE_ALIASED_1x1, &c.box)) || c.box.right <= c.box.left || c.box.bottom <= c.box.top) { c.box = {}; return c; }
        c.px.resize((size_t)(c.box.right - c.box.left) * (c.box.bottom - c.box.top));
        if (FAILED(a->CreateAlphaTexture(DWRITE_TEXTURE_ALIASED_1x1, &c.box, c.px.data(), (UINT32)c.px.size()))) c = {};
        return c;
    }
    Glyph makeGlyph(int f, uint16_t g, float shift) override {
        Glyph out;
        auto& font = fonts_[f];
        if (!font.face) return out;
        FLOAT advance = 0;
        DWRITE_GLYPH_OFFSET offset{};
        DWRITE_GLYPH_RUN run{font.face.Get(), font.size * scale, 1, &g, &advance, &offset, FALSE, 0};
        ComPtr<IDWriteColorGlyphRunEnumerator> layers;
        out.color = font.face->IsColorFont() && SUCCEEDED(write_->TranslateColorGlyphRun(shift, 0, &run, nullptr, DWRITE_MEASURING_MODE_NATURAL, nullptr, 0, &layers)) && layers;
        std::vector<uint8_t> px;
        RECT box{};
        if (!out.color) { Cover c = cover(run, shift); box = c.box; px = std::move(c.px); }
        else {
            struct Layer { Cover c; DWRITE_COLOR_F color; };
            std::vector<Layer> all;
            BOOL more = FALSE;
            while (SUCCEEDED(layers->MoveNext(&more)) && more) {
                const DWRITE_COLOR_GLYPH_RUN* r = nullptr;
                if (FAILED(layers->GetCurrentRun(&r))) break;
                Layer l{cover(r->glyphRun, r->baselineOriginX), r->paletteIndex == 0xFFFF ? DWRITE_COLOR_F{0.5f, 0.5f, 0.5f, 1} : r->runColor};
                if (l.c.px.empty()) continue;
                if (all.empty()) box = l.c.box; else box = {std::min(box.left, l.c.box.left), std::min(box.top, l.c.box.top), std::max(box.right, l.c.box.right), std::max(box.bottom, l.c.box.bottom)};
                all.push_back(std::move(l));
            }
            int w = box.right - box.left;
            px.resize((size_t)w * (box.bottom - box.top) * 4);
            for (auto& l : all) {
                size_t i = 0;
                const float part[4] = {l.color.b, l.color.g, l.color.r, 1};
                for (int y = l.c.box.top; y < l.c.box.bottom; y++) for (int x = l.c.box.left; x < l.c.box.right; x++) {
                    float a = l.c.px[i++] / 255.f * l.color.a;
                    uint8_t* p = &px[((size_t)(y - box.top) * w + (x - box.left)) * 4];
                    for (int k = 0; k < 4; k++) p[k] = (uint8_t)(p[k] * (1 - a) + part[k] * a * 255 + 0.5f);
                }
            }
        }
        int w = box.right - box.left, h = box.bottom - box.top, ax, ay;
        Shelf& shelf = out.color ? colorShelf_ : monoShelf_;
        if (px.empty() || w >= shelf.size / 2 || h >= shelf.size / 2) return out;
        if (!shelf.place(w, h, ax, ay)) { full_ = true; return {}; }
        D3D11_BOX to{(UINT)ax, (UINT)ay, 0, (UINT)(ax + w), (UINT)(ay + h), 1};
        context_->UpdateSubresource((out.color ? color_ : mono_).Get(), 0, &to, px.data(), w * (out.color ? 4 : 1), 0);
        out.x = (float)box.left; out.y = (float)box.top; out.w = (float)w; out.h = (float)h; out.u = (float)ax; out.v = (float)ay;
        out.empty = false;
        return out;
    }

    // ------------------------------------------------------------ pictures
    int addImage(const void* bgra, int w, int h, bool shrinks) override {
        D3D11_TEXTURE2D_DESC d{(UINT)w, (UINT)h, shrinks ? 0u : 1u, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, (UINT)(D3D11_BIND_SHADER_RESOURCE | (shrinks ? D3D11_BIND_RENDER_TARGET : 0)), 0, (UINT)(shrinks ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0)};
        ComPtr<ID3D11Texture2D> t;
        Image i;
        if (FAILED(device_->CreateTexture2D(&d, nullptr, &t)) || FAILED(device_->CreateShaderResourceView(t.Get(), nullptr, &i.view))) return 0;
        context_->UpdateSubresource(t.Get(), 0, nullptr, bgra, w * 4, 0);
        if (shrinks) context_->GenerateMips(i.view.Get());
        images_[++lastImage_] = i;
        return lastImage_;
    }
    void dropImage(int id) override { images_.erase(id); }
    bool hasImage(int id) const override { return images_.count(id) > 0; }

    // ------------------------------------------------------------ frames
    void drawInto(ID3D11RenderTargetView* target, int w, int h, Color clear) {
        const float back[4] = {clear.r, clear.g, clear.b, 1};
        context_->ClearRenderTargetView(target, back);
        if (insts_.empty()) return;
        if (insts_.size() > room_) {
            size_t n = std::max<size_t>(4096, insts_.size() * 3 / 2);
            D3D11_BUFFER_DESC d{(UINT)(n * sizeof(Inst)), D3D11_USAGE_DYNAMIC, D3D11_BIND_SHADER_RESOURCE, D3D11_CPU_ACCESS_WRITE, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, sizeof(Inst)};
            buffer_.Reset();
            bufferView_.Reset();
            room_ = 0;
            if (FAILED(device_->CreateBuffer(&d, nullptr, &buffer_)) || FAILED(device_->CreateShaderResourceView(buffer_.Get(), nullptr, &bufferView_))) return;
            room_ = n;
        }
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(context_->Map(buffer_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
        memcpy(m.pData, insts_.data(), insts_.size() * sizeof(Inst));
        context_->Unmap(buffer_.Get(), 0);
        D3D11_VIEWPORT port{0, 0, (float)w, (float)h, 0, 1};
        context_->RSSetViewports(1, &port);
        context_->RSSetState(raster_.Get());
        context_->OMSetRenderTargets(1, &target, nullptr);
        context_->OMSetBlendState(blend_.Get(), nullptr, ~0u);
        context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        context_->IASetInputLayout(nullptr);
        context_->VSSetShader(vs_.Get(), nullptr, 0);
        context_->PSSetShader(ps_.Get(), nullptr, 0);
        context_->VSSetConstantBuffers(0, 1, frame_.GetAddressOf());
        context_->VSSetShaderResources(0, 1, bufferView_.GetAddressOf());
        ID3D11ShaderResourceView* views[] = {bufferView_.Get(), monoView_.Get(), colorView_.Get(), colorView_.Get()};
        context_->PSSetShaderResources(0, 4, views);
        context_->PSSetSamplers(0, 1, sampler_.GetAddressOf());
        // One run per picture, because each needs its own texture.
        for (size_t k = 0, from = 0; k <= shown_.size(); k++) {
            size_t to = k < shown_.size() ? shown_[k].first : insts_.size();
            if (to > from) {
                if (k) context_->PSSetShaderResources(3, 1, images_[shown_[k - 1].second].view.GetAddressOf());
                struct { float w, h; UINT first, unused; } c{(float)w, (float)h, (UINT)from, 0};
                context_->UpdateSubresource(frame_.Get(), 0, nullptr, &c, 0, 0);
                context_->DrawInstanced(4, (UINT)(to - from), 0, 0);
            }
            from = to;
        }
        ID3D11RenderTargetView* none = nullptr;
        context_->OMSetRenderTargets(1, &none, nullptr);
    }
    bool present(HWND window, float w, float h, float s, Color clear, const Draw& draw) override {
        UINT pw = (UINT)std::max(1.f, std::round(w * s)), ph = (UINT)std::max(1.f, std::round(h * s));
        if (!chain_ && !makeChain(window, pw, ph)) { recover(); return false; }
        if (pw != chainW_ || ph != chainH_) {
            if (!usable(chain_->ResizeBuffers(0, pw, ph, DXGI_FORMAT_UNKNOWN, 0))) return false;
            chainW_ = pw; chainH_ = ph;
        }
        build(w, h, s, draw);
        ComPtr<ID3D11Texture2D> back;
        ComPtr<ID3D11RenderTargetView> target;
        if (!usable(chain_->GetBuffer(0, IID_PPV_ARGS(&back))) || !usable(device_->CreateRenderTargetView(back.Get(), nullptr, &target))) return false;
        drawInto(target.Get(), pw, ph, clear);
        target.Reset();
        back.Reset();
        HRESULT r = chain_->Present(1, 0);
        return usable(r) && r != DXGI_STATUS_OCCLUDED;
    }
    void rehearse(float w, float h, float s, const Draw& draw) override { build(w, h, s, draw); }
    bool snapshot(const std::string& file, float w, float h, float s, Color clear, const Draw& draw) override {
        build(w, h, s, draw);
        UINT pw = (UINT)(w * s), ph = (UINT)(h * s);
        D3D11_TEXTURE2D_DESC d{pw, ph, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
        ComPtr<ID3D11Texture2D> t, copy;
        ComPtr<ID3D11RenderTargetView> target;
        if (!report("Snapshot", device_->CreateTexture2D(&d, nullptr, &t)) || !report("Snapshot", device_->CreateRenderTargetView(t.Get(), nullptr, &target))) return false;
        drawInto(target.Get(), pw, ph, clear);
        d.Usage = D3D11_USAGE_STAGING;
        d.BindFlags = 0;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        D3D11_MAPPED_SUBRESOURCE m;
        if (!report("Snapshot", device_->CreateTexture2D(&d, nullptr, &copy))) return false;
        context_->CopyResource(copy.Get(), t.Get());
        if (!report("Snapshot", context_->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &m))) return false;
        ComPtr<IWICStream> out;
        ComPtr<IWICBitmapEncoder> png;
        ComPtr<IWICBitmapFrameEncode> frame;
        ComPtr<IWICBitmap> pic;
        bool ok = report("PNG", imaging_->CreateBitmapFromMemory(pw, ph, GUID_WICPixelFormat32bppBGR, m.RowPitch, m.RowPitch * ph, (BYTE*)m.pData, &pic))
            && report("PNG", imaging_->CreateStream(&out)) && report("PNG", out->InitializeFromFilename(path(file).c_str(), GENERIC_WRITE)) && report("PNG", imaging_->CreateEncoder(GUID_ContainerFormatPng, nullptr, &png))
            && report("PNG", png->Initialize(out.Get(), WICBitmapEncoderNoCache)) && report("PNG", png->CreateNewFrame(&frame, nullptr)) && report("PNG", frame->Initialize(nullptr)) && report("PNG", frame->WriteSource(pic.Get(), nullptr))
            && report("PNG", frame->Commit()) && report("PNG", png->Commit());
        context_->Unmap(copy.Get(), 0);
        return ok;
    }

private:
    bool makeDevice() {
        D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
        HRESULT r = E_FAIL;
        for (auto kind : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {  // WARP draws without a graphics card
            r = D3D11CreateDevice(nullptr, kind, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, &level, 1, D3D11_SDK_VERSION, &device_, nullptr, &context_);
            if (SUCCEEDED(r)) break;
        }
        if (!report("Direct3D", r)) return false;
        auto compile = [&](const char* entry, const char* target, ComPtr<ID3DBlob>& code) {
            ComPtr<ID3DBlob> errors;
            HRESULT r = D3DCompile(kShader, sizeof kShader - 1, "nib", nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
            if (FAILED(r) && errors) fprintf(stderr, "%s\n", (const char*)errors->GetBufferPointer());
            return report("Shader", r);
        };
        if (!vsCode_ && (!compile("vs", "vs_5_0", vsCode_) || !compile("fs", "ps_5_0", psCode_))) return false;
        D3D11_BLEND_DESC b{};
        b.RenderTarget[0] = {TRUE, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL};
        D3D11_RASTERIZER_DESC rs{};
        rs.FillMode = D3D11_FILL_SOLID;
        rs.CullMode = D3D11_CULL_NONE;
        rs.DepthClipEnable = TRUE;
        D3D11_SAMPLER_DESC s{};
        s.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        s.MaxLOD = D3D11_FLOAT32_MAX;
        D3D11_BUFFER_DESC c{16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
        if (!report("Direct3D", device_->CreateVertexShader(vsCode_->GetBufferPointer(), vsCode_->GetBufferSize(), nullptr, &vs_)) || !report("Direct3D", device_->CreatePixelShader(psCode_->GetBufferPointer(), psCode_->GetBufferSize(), nullptr, &ps_))
            || !report("Direct3D", device_->CreateBlendState(&b, &blend_)) || !report("Direct3D", device_->CreateRasterizerState(&rs, &raster_)) || !report("Direct3D", device_->CreateSamplerState(&s, &sampler_)) || !report("Direct3D", device_->CreateBuffer(&c, nullptr, &frame_))) return false;
        resetAtlas();
        return monoView_ && colorView_;
    }
    bool makeChain(HWND window, UINT w, UINT h) {
        ComPtr<IDXGIDevice1> dx;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> factory;
        if (FAILED(device_.As(&dx)) || FAILED(dx->GetAdapter(&adapter)) || FAILED(adapter->GetParent(IID_PPV_ARGS(&factory)))) return false;
        dx->SetMaximumFrameLatency(1);  // what is typed shows up at the next refresh
        DXGI_SWAP_CHAIN_DESC1 d{};
        d.Width = w;
        d.Height = h;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        d.BufferCount = 2;
        d.Scaling = DXGI_SCALING_NONE;
        d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        d.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        if (!report("Window", factory->CreateSwapChainForHwnd(device_.Get(), window, &d, nullptr, nullptr, &chain_))) return false;
        factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
        chainW_ = w; chainH_ = h;
        return true;
    }
    bool usable(HRESULT r) {
        if (SUCCEEDED(r)) return true;
        report("Direct3D", r);
        recover();
        return false;
    }
    // After a driver update or a crash of the graphics card everything has to be made again.
    void recover() {
        if (context_) context_->ClearState();
        images_.clear();
        chain_.Reset(); buffer_.Reset(); bufferView_.Reset(); mono_.Reset(); monoView_.Reset(); color_.Reset(); colorView_.Reset();
        vs_.Reset(); ps_.Reset(); blend_.Reset(); raster_.Reset(); sampler_.Reset(); frame_.Reset();
        room_ = 0;
        if (context_) context_->Flush();  // a window can have only one swap chain, and it goes away with this
        context_.Reset(); device_.Reset();
        if (!makeDevice()) {
            // Falls back to drawing without the graphics card, so this is close to impossible. Unsaved text is worth asking again.
            while (MessageBoxW(nullptr, L"Nib cannot reach the graphics card. Unsaved text would be lost if Nib stopped now.", L"Nib", MB_ICONERROR | MB_RETRYCANCEL) == IDRETRY) if (makeDevice()) break;
            if (!device_ || !monoView_) ExitProcess(1);
        }
        if (onLost) onLost();
    }
    void makeAtlases() override {
        auto make = [&](int n, DXGI_FORMAT f, ComPtr<ID3D11Texture2D>& t, ComPtr<ID3D11ShaderResourceView>& v) {
            D3D11_TEXTURE2D_DESC d{(UINT)n, (UINT)n, 1, 1, f, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
            t.Reset(); v.Reset();
            if (report("Glyphs", device_->CreateTexture2D(&d, nullptr, &t))) report("Glyphs", device_->CreateShaderResourceView(t.Get(), nullptr, &v));
        };
        make(kMonoAtlas, DXGI_FORMAT_R8_UNORM, mono_, monoView_);
        make(kColorAtlas, DXGI_FORMAT_B8G8R8A8_UNORM, color_, colorView_);
        monoShelf_ = {kMonoAtlas};
        colorShelf_ = {kColorAtlas};
    }

    std::string fontDir_;
    ComPtr<IDWriteFactory5> write_;
    ComPtr<IDWriteFontCollection1> system_, own_;
    std::vector<Font> fonts_;
    ComPtr<IWICImagingFactory> imaging_;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<ID3DBlob> vsCode_, psCode_;
    ComPtr<ID3D11VertexShader> vs_;
    ComPtr<ID3D11PixelShader> ps_;
    ComPtr<ID3D11BlendState> blend_;
    ComPtr<ID3D11RasterizerState> raster_;
    ComPtr<ID3D11SamplerState> sampler_;
    ComPtr<ID3D11Buffer> frame_, buffer_;
    ComPtr<ID3D11ShaderResourceView> bufferView_, monoView_, colorView_;
    ComPtr<ID3D11Texture2D> mono_, color_;
    size_t room_ = 0;
    ComPtr<IDXGISwapChain1> chain_;
    UINT chainW_ = 0, chainH_ = 0;
    Shelf monoShelf_, colorShelf_;
    std::unordered_map<int, Image> images_;
    int lastImage_ = 0;
};
}  // namespace

std::unique_ptr<Renderer> Renderer::create(const std::string& fontDir) {
    auto r = std::make_unique<D3DRenderer>(fontDir);
    if (!r->init()) return nullptr;
    return r;
}
