#include "renderer.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>
#include <fontconfig/fontconfig.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include FT_BITMAP_H
#include <hb-ot.h>
#include <hb.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include "../ui/painter.h"
#include "pictures.h"

// Everything on screen is one instanced draw call: rounded boxes, shadows, lines and glyphs.
static const char kVertex[] = R"(#version 330 core
layout(location = 0) in vec4 rect;
layout(location = 1) in vec4 clip;
layout(location = 2) in vec4 color;
layout(location = 3) in vec4 uv;
layout(location = 4) in vec4 p;
uniform vec2 size;
uniform float up;
flat out vec4 qrect, qclip, qcolor, quv, qp;
out vec2 at, tex;
void main() {
    vec2 c = vec2(gl_VertexID & 1, gl_VertexID >> 1);
    at = rect.xy + c * rect.zw;
    tex = mix(uv.xy, uv.zw, c);
    gl_Position = vec4((at / size * 2.0 - 1.0) * vec2(1.0, up), 0.0, 1.0);
    qrect = rect; qclip = clip; qcolor = color; quv = uv; qp = p;
}
)";
static const char kFragment[] = R"(#version 330 core
uniform sampler2D mono, colour, image;
flat in vec4 qrect, qclip, qcolor, quv, qp;
in vec2 at, tex;
out vec4 result;
float box(vec2 p, vec2 h, float r) { vec2 q = abs(p) - h + r; return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r; }
void main() {
    vec2 dx = dFdx(tex), dy = dFdy(tex);
    if (at.x < qclip.x || at.y < qclip.y || at.x > qclip.z || at.y > qclip.w) discard;
    int kind = int(qp.x);
    float a = 1.0;
    if (kind == 0 || kind == 1) {
        if (kind == 1 || qp.y > 0.0) {
            float d = box(at - quv.xy, quv.zw, qp.y);
            a = clamp(0.5 - d, 0.0, 1.0);
            if (kind == 1) a *= clamp(d + qp.z + 0.5, 0.0, 1.0);
        }
    } else if (kind == 2) {
        float d = box(at - quv.xy, quv.zw, qp.y);
        float t = clamp(0.5 - d / (2.0 * qp.z), 0.0, 1.0);
        a = t * t * (3.0 - 2.0 * t);
    } else if (kind == 3) a = texelFetch(mono, ivec2(tex), 0).r;
    else if (kind == 4) { result = texelFetch(colour, ivec2(tex), 0) * qcolor.a; return; }
    else if (kind == 7) {
        ivec2 n = textureSize(image, 0);
        result = qp.y > 0.0 ? texelFetch(image, min(ivec2(tex * vec2(n)), n - 1), 0) : textureGrad(image, tex, dx, dy);
        return;
    } else if (kind == 5) {
        vec2 pa = at - quv.xy, ba = quv.zw - quv.xy;
        float h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-4), 0.0, 1.0);
        a = clamp(qp.y * 0.5 + 0.5 - length(pa - ba * h), 0.0, 1.0);
    } else if (kind == 6) {
        float w = qp.y, y = qrect.y + qrect.w * 0.5, pi = 3.14159265;
        float ph = (at.x - qrect.x) * pi / w, slope = cos(ph) * qp.z * pi / w;
        float d = abs(at.y - y - sin(ph) * qp.z) / sqrt(1.0 + slope * slope);
        a = clamp(qp.w * 0.5 + 0.5 - d, 0.0, 1.0);
    }
    a *= qcolor.a;
    result = vec4(qcolor.rgb * a, a);
}
)";

// What is newer than OpenGL 1.1 has to be asked for by name.
#define GL_FUNCTIONS(F) \
    F(PFNGLCREATESHADERPROC, CreateShader) F(PFNGLSHADERSOURCEPROC, ShaderSource) F(PFNGLCOMPILESHADERPROC, CompileShader) F(PFNGLGETSHADERIVPROC, GetShaderiv) F(PFNGLGETSHADERINFOLOGPROC, GetShaderInfoLog) \
    F(PFNGLCREATEPROGRAMPROC, CreateProgram) F(PFNGLATTACHSHADERPROC, AttachShader) F(PFNGLLINKPROGRAMPROC, LinkProgram) F(PFNGLGETPROGRAMIVPROC, GetProgramiv) F(PFNGLUSEPROGRAMPROC, UseProgram) \
    F(PFNGLGETUNIFORMLOCATIONPROC, GetUniformLocation) F(PFNGLUNIFORM1IPROC, Uniform1i) F(PFNGLUNIFORM1FPROC, Uniform1f) F(PFNGLUNIFORM2FPROC, Uniform2f) \
    F(PFNGLGENBUFFERSPROC, GenBuffers) F(PFNGLBINDBUFFERPROC, BindBuffer) F(PFNGLBUFFERDATAPROC, BufferData) F(PFNGLGENVERTEXARRAYSPROC, GenVertexArrays) F(PFNGLBINDVERTEXARRAYPROC, BindVertexArray) \
    F(PFNGLENABLEVERTEXATTRIBARRAYPROC, EnableVertexAttribArray) F(PFNGLVERTEXATTRIBPOINTERPROC, VertexAttribPointer) F(PFNGLVERTEXATTRIBDIVISORPROC, VertexAttribDivisor) \
    F(PFNGLDRAWARRAYSINSTANCEDPROC, DrawArraysInstanced) F(PFNGLACTIVETEXTUREPROC, ActiveTextureUnit) F(PFNGLGENERATEMIPMAPPROC, GenerateMipmap) \
    F(PFNGLGENFRAMEBUFFERSPROC, GenFramebuffers) F(PFNGLBINDFRAMEBUFFERPROC, BindFramebuffer) F(PFNGLFRAMEBUFFERTEXTURE2DPROC, FramebufferTexture2D) F(PFNGLCHECKFRAMEBUFFERSTATUSPROC, CheckFramebufferStatus) F(PFNGLDELETEFRAMEBUFFERSPROC, DeleteFramebuffers)
#define DECLARE(type, name) static type gl_##name;
GL_FUNCTIONS(DECLARE)

namespace {
struct Free {
    void operator()(FcPattern* p) const { FcPatternDestroy(p); }
    void operator()(FcCharSet* p) const { FcCharSetDestroy(p); }
    void operator()(FcFontSet* p) const { FcFontSetDestroy(p); }
};
template <class T> using Owned = std::unique_ptr<T, Free>;

class GLRenderer final : public Renderer, public Painter {
    using Draw = Painter::Draw;
    struct File { std::string path; int index = 0; FT_Face ft = nullptr; hb_face_t* hb = nullptr; float size = 0; };  // size: what FreeType is set to, in pixels
    struct Font { int file = -1; float size = 0; hb_font_t* hb = nullptr; bool ligatures = true, bold = false; std::string family; };

public:
    GLRenderer(SDL_Window* w, std::string fontDir) : window_(w), fontDir_(std::move(fontDir)) {}

    bool init(std::string& error) {
        if (!(context_ = SDL_GL_CreateContext(window_)) || !SDL_GL_MakeCurrent(window_, context_)) { error = std::string("OpenGL 3.3 is not available: ") + SDL_GetError(); return false; }
        SDL_GL_SetSwapInterval(1);
        bool all = true;
#define LOAD(type, name) all &= (gl_##name = (type)SDL_GL_GetProcAddress(strcmp(#name, "ActiveTextureUnit") ? "gl" #name : "glActiveTexture")) != nullptr;
        GL_FUNCTIONS(LOAD)
        if (!all) { error = "The graphics driver lacks a part of OpenGL 3.3"; return false; }
        if (FT_Init_FreeType(&ft_) || !FcInit()) { error = "The fonts cannot be loaded"; return false; }
        auto shader = [&](GLenum kind, const char* text) {
            GLuint s = gl_CreateShader(kind);
            GLint ok = 0;
            gl_ShaderSource(s, 1, &text, nullptr);
            gl_CompileShader(s);
            gl_GetShaderiv(s, GL_COMPILE_STATUS, &ok);
            if (!ok) { char log[2000] = ""; gl_GetShaderInfoLog(s, sizeof log, nullptr, log); error = std::string("The graphics driver refuses a shader: ") + log; }
            return s;
        };
        program_ = gl_CreateProgram();
        gl_AttachShader(program_, shader(GL_VERTEX_SHADER, kVertex));
        gl_AttachShader(program_, shader(GL_FRAGMENT_SHADER, kFragment));
        gl_LinkProgram(program_);
        GLint ok = 0;
        gl_GetProgramiv(program_, GL_LINK_STATUS, &ok);
        if (!error.empty() || !ok) { if (error.empty()) error = "The graphics driver cannot link the shaders"; return false; }
        gl_UseProgram(program_);
        gl_Uniform1i(gl_GetUniformLocation(program_, "mono"), 0);
        gl_Uniform1i(gl_GetUniformLocation(program_, "colour"), 1);
        gl_Uniform1i(gl_GetUniformLocation(program_, "image"), 2);
        size_ = gl_GetUniformLocation(program_, "size");
        up_ = gl_GetUniformLocation(program_, "up");
        gl_GenVertexArrays(1, &array_);
        gl_BindVertexArray(array_);
        gl_GenBuffers(1, &buffer_);
        gl_BindBuffer(GL_ARRAY_BUFFER, buffer_);
        for (GLuint i = 0; i < 5; i++) { gl_EnableVertexAttribArray(i); gl_VertexAttribDivisor(i, 1); }
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        resetAtlas();
        const uint32_t one = 0;
        blank_ = images_[addImage(&one, 1, 1, false)];  // the shader wants something in every place
        images_.clear();
        return true;
    }

    // ------------------------------------------------------------ fonts
    static const char* bundled(const std::string& f) {
        static const std::map<std::string, const char*> m = {{"jetbrains mono", "JetBrainsMono"}, {"ibm plex mono", "IBMPlexMono"}, {"geist mono", "GeistMono"}, {"commit mono", "CommitMono"}, {"sf mono", "JetBrainsMono"}};
        auto it = m.find(lower(f));
        return it == m.end() ? nullptr : it->second;
    }
    static bool isInterface(const std::string& f) { std::string l = lower(f); return l.empty() || l == "system" || l == "sf pro"; }
    static bool installed(const std::string& f) {
        Owned<FcPattern> p(FcPatternCreate());
        FcPatternAddString(p.get(), FC_FAMILY, (const FcChar8*)f.c_str());
        FcObjectSet* what = FcObjectSetBuild(FC_FAMILY, nullptr);
        Owned<FcFontSet> s(FcFontList(nullptr, p.get(), what));
        FcObjectSetDestroy(what);
        return s && s->nfont > 0;
    }
    bool familyExists(const std::string& f) override { return isInterface(f) || bundled(f) || installed(f); }

    int file(const std::string& path, int index) {
        for (size_t i = 0; i < files_.size(); i++) if (files_[i].path == path && files_[i].index == index) return files_[i].ft ? (int)i : -1;
        File f{path, index};
        if (!FT_New_Face(ft_, path.c_str(), index, &f.ft)) {
            hb_blob_t* b = hb_blob_create_from_file(path.c_str());
            f.hb = hb_face_create(b, index & 0xFFFF);
            hb_blob_destroy(b);
        } else f.ft = nullptr;
        files_.push_back(f);
        return f.ft ? (int)files_.size() - 1 : -1;
    }
    // The installed font that fits best, and has this character if there is one
    int match(const std::vector<const char*>& families, bool bold, bool italic, bool mono, uint32_t cp = 0, bool colour = false) {
        Owned<FcPattern> p(FcPatternCreate());
        for (auto* f : families) FcPatternAddString(p.get(), FC_FAMILY, (const FcChar8*)f);
        FcPatternAddInteger(p.get(), FC_WEIGHT, bold ? (mono ? FC_WEIGHT_BOLD : FC_WEIGHT_DEMIBOLD) : FC_WEIGHT_REGULAR);
        FcPatternAddInteger(p.get(), FC_SLANT, italic ? FC_SLANT_ITALIC : FC_SLANT_ROMAN);
        if (mono) FcPatternAddInteger(p.get(), FC_SPACING, FC_MONO);
        if (colour) FcPatternAddBool(p.get(), FC_COLOR, FcTrue);
        Owned<FcCharSet> has(cp ? FcCharSetCreate() : nullptr);
        if (cp) { FcCharSetAddChar(has.get(), cp); FcPatternAddCharSet(p.get(), FC_CHARSET, has.get()); }
        FcConfigSubstitute(nullptr, p.get(), FcMatchPattern);
        FcDefaultSubstitute(p.get());
        FcResult r;
        Owned<FcPattern> found(FcFontMatch(nullptr, p.get(), &r));
        FcChar8* path = nullptr;
        int index = 0;
        if (!found || FcPatternGetString(found.get(), FC_FILE, 0, &path) != FcResultMatch) return -1;
        FcPatternGetInteger(found.get(), FC_INDEX, 0, &index);
        const int f = file((const char*)path, index);
        return f >= 0 && cp && !FT_Get_Char_Index(files_[f].ft, cp) ? -1 : f;
    }
    int intern(int file, float size, bool ligatures, bool bold, const std::string& family) {
        for (size_t i = 0; i < fonts_.size(); i++) { auto& f = fonts_[i]; if (f.file == file && f.size == size && f.ligatures == ligatures && f.bold == bold && f.family == family) return (int)i; }
        Font f{file, size, nullptr, ligatures, bold, family};
        if (file >= 0) {
            f.hb = hb_font_create(files_[file].hb);
            hb_ot_font_set_funcs(f.hb);
            hb_font_set_scale(f.hb, (int)std::lround(size * 64), (int)std::lround(size * 64));
            if (int instance = files_[file].index >> 16) hb_font_set_var_named_instance(f.hb, instance - 1);
        }
        fonts_.push_back(f);
        return (int)fonts_.size() - 1;
    }
    int makeFontId(const FontSpec& s) override {
        const char* own = bundled(s.family);
        int f = -1;
        if (isInterface(s.family)) f = match({"system-ui", "sans-serif"}, s.bold, s.italic, false);
        else if (!own && installed(s.family)) f = match({s.family.c_str(), "monospace"}, s.bold, s.italic, true);
        if (f < 0) {
            const std::string name = own ? own : "JetBrainsMono";
            f = file(fontDir_ + "/" + name + (s.bold && s.italic ? "-BoldItalic" : s.bold ? "-Bold" : s.italic ? "-Italic" : "-Regular") + (name == "CommitMono" ? ".otf" : ".ttf"), 0);
        }
        if (f < 0) f = match({"monospace"}, s.bold, s.italic, true);
        return intern(f, s.size, s.ligatures, s.bold, isInterface(s.family) ? "sans-serif" : "monospace");
    }
    FontMetrics makeMetrics(int id) override {
        auto& f = fonts_[id];
        if (f.file < 0) return {f.size, f.size * 0.25f, f.size * 0.6f, f.size * 0.5f};
        FT_Face t = files_[f.file].ft;
        const float k = f.size / std::max<int>(1, t->units_per_EM);
        hb_codepoint_t g = 0;
        hb_glyph_extents_t x{};
        const float advance = hb_font_get_nominal_glyph(f.hb, '0', &g) ? hb_font_get_glyph_h_advance(f.hb, g) / 64.f : f.size * 0.6f;
        const float high = hb_font_get_nominal_glyph(f.hb, 'x', &g) && hb_font_get_glyph_extents(f.hb, g, &x) ? x.y_bearing / 64.f : f.size * 0.5f;
        return {t->ascender * k, -t->descender * k, advance, high};
    }
    static bool silent(uint32_t c) { return c < 0x20 || c == 0x200B || c == 0x200C || c == 0x200D || c == 0x2060 || c == 0xFEFF || (c >= 0xFE00 && c <= 0xFE0F) || (c >= 0xE0020 && c <= 0xE007F); }
    // The font that draws a character: the one asked for, or an installed one that has it
    int fontFor(int id, std::string_view one) {
        uint32_t first = 0;
        bool all = true, picture = false;
        for (size_t i = 0; i < one.size();) {
            uint32_t c = decodeUtf8(one, i);
            if (c == 0xFE0F || (c >= 0x1F000 && c < 0x1FC00)) picture = true;
            if (silent(c)) continue;
            if (!first) first = c;
            if (fonts_[id].file < 0 || !FT_Get_Char_Index(files_[fonts_[id].file].ft, c)) { if (all) first = c; all = false; }
        }
        if (!first || (all && !picture)) return id;
        const Font f = fonts_[id];  // a copy: more fonts may move it
        const uint64_t key = (uint64_t)id << 32 | first << 1 | picture;
        auto it = others_.find(key);
        if (it == others_.end()) {
            int file = -1;
            if (picture) { file = match({"emoji"}, false, false, false, first, true); if (file >= 0 && !FT_HAS_COLOR(files_[file].ft)) file = -1; }
            if (file < 0 && !all) file = match({f.family.c_str()}, f.bold, false, false, first);
            it = others_.emplace(key, file < 0 ? id : intern(file, f.size, f.ligatures, f.bold, f.family)).first;
        }
        return it->second;
    }
    Shaped makeShape(int id, std::string_view s) override {
        Shaped out;
        auto scriptOf = [](std::string_view one) { size_t i = 0; return hb_unicode_script(hb_unicode_funcs_get_default(), decodeUtf8(one, i)); };
        auto plain = [](hb_script_t x) { return x == HB_SCRIPT_COMMON || x == HB_SCRIPT_INHERITED || x == HB_SCRIPT_UNKNOWN; };
        for (size_t i = 0; i < s.size();) {
            size_t e = nextGrapheme(s, i);
            const int font = fontFor(id, s.substr(i, e - i));
            hb_script_t script = scriptOf(s.substr(i, e - i));
            while (e < s.size()) {  // as much as one font can do at once
                const size_t n = nextGrapheme(s, e);
                const auto one = s.substr(e, n - e);
                const hb_script_t x = scriptOf(one);
                if (fontFor(id, one) != font || (!plain(x) && !plain(script) && x != script)) break;
                if (plain(script)) script = x;
                e = n;
            }
            run(out, font, s.substr(i, e - i), script);
            i = e;
        }
        return out;
    }
    void run(Shaped& out, int font, std::string_view s, hb_script_t script) {
        const Font& f = fonts_[font];
        if (!f.hb) return;
        hb_buffer_reset(text_);
        hb_buffer_add_utf8(text_, s.data(), (int)s.size(), 0, (int)s.size());
        hb_buffer_set_script(text_, script);
        hb_buffer_set_direction(text_, hb_script_get_horizontal_direction(script) == HB_DIRECTION_RTL ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
        hb_buffer_guess_segment_properties(text_);
        static const hb_feature_t off[] = {{HB_TAG('c', 'a', 'l', 't'), 0, 0, ~0u}, {HB_TAG('l', 'i', 'g', 'a'), 0, 0, ~0u}, {HB_TAG('c', 'l', 'i', 'g'), 0, 0, ~0u}};
        hb_shape(f.hb, text_, off, f.ligatures ? 0 : 3);
        unsigned n = 0;
        auto* info = hb_buffer_get_glyph_infos(text_, &n);
        auto* at = hb_buffer_get_glyph_positions(text_, &n);
        for (unsigned i = 0; i < n; i++) {
            if (info[i].codepoint <= 0xFFFF) out.glyphs.push_back({font, (uint16_t)info[i].codepoint, out.width + at[i].x_offset / 64.f});
            out.width += at[i].x_advance / 64.f;
        }
    }

    Glyph makeGlyph(int id, uint16_t g, float shift) override {
        Glyph out;
        const Font& f = fonts_[id];
        if (f.file < 0) return out;
        File& file = files_[f.file];
        const float px = f.size * scale;
        float shrink = 1;
        if (FT_IS_SCALABLE(file.ft)) {
            if (file.size != px) { if (FT_Set_Char_Size(file.ft, 0, (FT_F26Dot6)std::lround(px * 64), 72, 72)) return out; file.size = px; }
        } else if (file.ft->num_fixed_sizes > 0) {  // pictures in one size, such as Noto Color Emoji
            int best = 0;
            for (int i = 1; i < file.ft->num_fixed_sizes; i++) if (std::abs(file.ft->available_sizes[i].y_ppem / 64.f - px) < std::abs(file.ft->available_sizes[best].y_ppem / 64.f - px)) best = i;
            if (FT_Select_Size(file.ft, best)) return out;
            shrink = px / std::max(1.f, file.ft->available_sizes[best].y_ppem / 64.f);
        } else return out;
        if (FT_Load_Glyph(file.ft, g, (FT_HAS_COLOR(file.ft) ? FT_LOAD_COLOR : FT_LOAD_NO_BITMAP) | FT_LOAD_TARGET_LIGHT)) return out;
        FT_GlyphSlot slot = file.ft->glyph;
        if (slot->format == FT_GLYPH_FORMAT_OUTLINE) FT_Outline_Translate(&slot->outline, (FT_Pos)std::lround(shift * 64), 0);
        if (slot->format != FT_GLYPH_FORMAT_BITMAP && FT_Render_Glyph(slot, FT_RENDER_MODE_NORMAL)) return out;
        const FT_Bitmap& b = slot->bitmap;
        int w = (int)b.width, h = (int)b.rows;
        if (w <= 0 || h <= 0 || (b.pixel_mode != FT_PIXEL_MODE_GRAY && b.pixel_mode != FT_PIXEL_MODE_BGRA)) return out;
        out.color = b.pixel_mode == FT_PIXEL_MODE_BGRA;
        const int bytes = out.color ? 4 : 1;
        std::vector<uint8_t> data((size_t)w * h * bytes);
        for (int y = 0; y < h; y++) memcpy(&data[(size_t)y * w * bytes], b.buffer + (ptrdiff_t)y * b.pitch, (size_t)w * bytes);
        float left = (float)slot->bitmap_left, top = -(float)slot->bitmap_top;
        if (shrink != 1 && out.color) {
            const int nw = std::max(1, (int)std::lround(w * shrink)), nh = std::max(1, (int)std::lround(h * shrink));
            std::vector<uint8_t> small((size_t)nw * nh * 4);
            for (int y = 0; y < nh; y++) for (int x = 0; x < nw; x++) {
                const int x0 = x * w / nw, x1 = std::max(x0 + 1, (x + 1) * w / nw), y0 = y * h / nh, y1 = std::max(y0 + 1, (y + 1) * h / nh);
                unsigned sum[4] = {};
                for (int sy = y0; sy < y1; sy++) for (int sx = x0; sx < x1; sx++) for (int k = 0; k < 4; k++) sum[k] += data[((size_t)sy * w + sx) * 4 + k];
                for (int k = 0; k < 4; k++) small[((size_t)y * nw + x) * 4 + k] = (uint8_t)(sum[k] / ((x1 - x0) * (y1 - y0)));
            }
            data.swap(small);
            w = nw; h = nh;
            left = std::round(left * shrink); top = std::round(top * shrink);
        }
        Shelf& shelf = out.color ? colorShelf_ : monoShelf_;
        int ax, ay;
        if (w >= shelf.size / 2 || h >= shelf.size / 2) return out;
        if (!shelf.place(w, h, ax, ay)) { full_ = true; return {}; }
        gl_ActiveTextureUnit(out.color ? GL_TEXTURE1 : GL_TEXTURE0);
        glTexSubImage2D(GL_TEXTURE_2D, 0, ax, ay, w, h, out.color ? GL_BGRA : GL_RED, GL_UNSIGNED_BYTE, data.data());
        out.x = left; out.y = top; out.w = (float)w; out.h = (float)h; out.u = (float)ax; out.v = (float)ay;
        out.empty = false;
        return out;
    }
    void makeAtlases() override {
        auto make = [](GLenum unit, GLuint& t, int n, GLint kind, GLenum format, int bytes) {
            gl_ActiveTextureUnit(unit);
            if (t) glDeleteTextures(1, &t);
            glGenTextures(1, &t);
            glBindTexture(GL_TEXTURE_2D, t);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            std::vector<uint8_t> none((size_t)n * n * bytes);
            glTexImage2D(GL_TEXTURE_2D, 0, kind, n, n, 0, format, GL_UNSIGNED_BYTE, none.data());
        };
        make(GL_TEXTURE0, mono_, kMonoAtlas, GL_R8, GL_RED, 1);
        make(GL_TEXTURE1, color_, kColorAtlas, GL_RGBA8, GL_BGRA, 4);
        monoShelf_ = {kMonoAtlas};
        colorShelf_ = {kColorAtlas};
    }

    // ------------------------------------------------------------ pictures
    int addImage(const void* bgra, int w, int h, bool shrinks) override {
        GLint most = 0;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &most);
        if (w < 1 || h < 1 || w > most || h > most) return 0;
        while (glGetError() != GL_NO_ERROR) {}
        GLuint t = 0;
        gl_ActiveTextureUnit(GL_TEXTURE2);
        glGenTextures(1, &t);
        glBindTexture(GL_TEXTURE_2D, t);
        for (auto side : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T}) glTexParameteri(GL_TEXTURE_2D, side, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, shrinks ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_BGRA, GL_UNSIGNED_BYTE, bgra);
        if (shrinks) gl_GenerateMipmap(GL_TEXTURE_2D);
        if (glGetError() != GL_NO_ERROR) { glDeleteTextures(1, &t); return 0; }
        images_[++lastImage_] = t;
        return lastImage_;
    }
    void dropImage(int id) override { if (auto i = images_.find(id); i != images_.end()) { glDeleteTextures(1, &i->second); images_.erase(i); } }
    bool hasImage(int id) const override { return images_.count(id) > 0; }

    // ------------------------------------------------------------ frames
    void drawInto(int w, int h, Color clear, bool down) {  // down: the first row of the result is the top
        glViewport(0, 0, w, h);
        glClearColor(clear.r, clear.g, clear.b, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        if (insts_.empty()) return;
        gl_BufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(insts_.size() * sizeof(Inst)), insts_.data(), GL_STREAM_DRAW);
        gl_Uniform2f(size_, (float)w, (float)h);
        gl_Uniform1f(up_, down ? 1.f : -1.f);
        gl_ActiveTextureUnit(GL_TEXTURE2);
        // One run per picture, because each needs its own texture.
        for (size_t k = 0, from = 0; k <= shown_.size(); k++) {
            const size_t to = k < shown_.size() ? shown_[k].first : insts_.size();
            if (to > from) {
                if (k) glBindTexture(GL_TEXTURE_2D, images_[shown_[k - 1].second]);
                for (GLuint i = 0; i < 5; i++) gl_VertexAttribPointer(i, 4, GL_FLOAT, GL_FALSE, sizeof(Inst), (const void*)(from * sizeof(Inst) + i * 4 * sizeof(float)));
                gl_DrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, (GLsizei)(to - from));
            }
            from = to;
        }
    }
    void present(int pw, int ph, float s, Color clear, const Draw& draw) override {
        build(pw / s, ph / s, s, draw);
        drawInto(pw, ph, clear, false);
        SDL_GL_SwapWindow(window_);
    }
    void rehearse(float w, float h, float s, const Draw& draw) override { build(w, h, s, draw); }
    bool snapshot(const std::string& path, float w, float h, float s, Color clear, const Draw& draw) override {
        build(w, h, s, draw);
        const int pw = (int)(w * s), ph = (int)(h * s);
        GLuint frame = 0, t = 0;
        gl_ActiveTextureUnit(GL_TEXTURE2);
        glGenTextures(1, &t);
        glBindTexture(GL_TEXTURE_2D, t);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, pw, ph, 0, GL_BGRA, GL_UNSIGNED_BYTE, nullptr);
        gl_GenFramebuffers(1, &frame);
        gl_BindFramebuffer(GL_FRAMEBUFFER, frame);
        gl_FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0);
        bool ok = gl_CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        if (ok) {
            glBindTexture(GL_TEXTURE_2D, blank_);  // it cannot be read while it is drawn into
            drawInto(pw, ph, clear, true);
            std::vector<uint32_t> px((size_t)pw * ph);
            glReadPixels(0, 0, pw, ph, GL_BGRA, GL_UNSIGNED_BYTE, px.data());
            for (auto& p : px) p |= 0xFF000000u;
            ok = writePng(path, px, pw, ph);
        } else fprintf(stderr, "Snapshot: the graphics driver cannot draw into a picture\n");
        gl_BindFramebuffer(GL_FRAMEBUFFER, 0);
        gl_DeleteFramebuffers(1, &frame);
        glDeleteTextures(1, &t);
        return ok;
    }

private:
    SDL_Window* window_;
    SDL_GLContext context_ = nullptr;
    std::string fontDir_;
    FT_Library ft_ = nullptr;
    hb_buffer_t* text_ = hb_buffer_create();
    std::vector<File> files_;
    std::vector<Font> fonts_;
    std::unordered_map<uint64_t, int> others_;
    GLuint program_ = 0, array_ = 0, buffer_ = 0, mono_ = 0, color_ = 0, blank_ = 0;
    GLint size_ = -1, up_ = -1;
    Shelf monoShelf_, colorShelf_;
    std::unordered_map<int, GLuint> images_;
    int lastImage_ = 0;
};
}  // namespace

std::unique_ptr<Renderer> Renderer::create(SDL_Window* window, const std::string& fontDir, std::string& error) {
    auto r = std::make_unique<GLRenderer>(window, fontDir);
    if (!r->init(error)) return nullptr;
    return r;
}
