#include "texpreview.h"
#include <limits.h>
#include <stdlib.h>
#include <unistd.h>
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <set>
#include "config.h"
#include "process.h"
#include "project.h"
#include "text.h"

static bool letter(char c) { return isalpha((unsigned char)c) || c == '@'; }
static TexShot::Kind kindOf(std::string env) {
    static const std::set<std::string> math = {"math", "displaymath", "equation", "align", "alignat", "flalign", "gather", "multline", "eqnarray"};
    static const std::set<std::string> figure = {"tikzpicture", "tikzcd", "circuitikz", "pgfpicture", "forest", "tabular", "tabularx", "tabulary"};
    if (!env.empty() && env.back() == '*') env.pop_back();
    return math.count(env) ? TexShot::Math : figure.count(env) ? TexShot::Figure : TexShot::None;
}
TexShot texShotAt(const Document& d, Pos p) {
    // Image files: the command has to be on this line.
    auto& row = d.line(p.line);
    for (size_t i = 0; (i = row.find("\\includegraphics", i)) != row.npos;) {
        size_t b = row.find('{', i), e = b == row.npos ? b : row.find('}', b);
        if (e == row.npos) break;
        if (p.col >= (int)i && p.col <= (int)e) return {TexShot::Image, {{p.line, (int)i}, {p.line, int(e + 1)}}, trim(row.substr(b + 1, e - b - 1))};
        i = e;
    }
    struct Open { Pos at; std::string end; TexShot::Kind kind; };
    std::vector<Open> open;
    TexShot best;
    bool tabular = false;
    std::string verbatim;
    // Regions close from the inside out, so later ones are wider.
    auto close = [&](const Open& o, Pos end) {
        if (o.kind == TexShot::None || p < o.at || end < p) return;
        bool table = o.end.compare(0, 11, "\\end{tabula") == 0;
        if (best.kind == TexShot::Math && table) return;  // a formula in a table cell
        if (best.kind == TexShot::Figure && !tabular && o.kind == TexShot::Figure && table) return;
        best = {o.kind, {o.at, end}, d.slice({o.at, end})};
        tabular = table;
    };
    for (int l = 0; l < d.lineCount(); l++) {
        if (l > p.line && open.empty()) break;
        auto& s = d.line(l);
        // A blank line ends inline maths, so one stray $ does not swallow the rest of the file.
        if (trim(s).empty()) while (!open.empty() && (open.back().end == "$" || open.back().end == "$$")) open.pop_back();
        for (size_t i = 0; i < s.size();) {
            if (!verbatim.empty()) {
                size_t e = s.find(verbatim, i);
                if (e == s.npos) break;
                i = e + verbatim.size();
                verbatim.clear();
                continue;
            }
            if (s[i] == '%') break;
            size_t b = i;
            if (s[i] == '$') {
                std::string t = i + 1 < s.size() && s[i + 1] == '$' && (open.empty() || open.back().end != "$") ? "$$" : "$";
                i += t.size();
                if (!open.empty() && open.back().end == t) { Open o = open.back(); open.pop_back(); close(o, {l, (int)i}); }
                else open.push_back({{l, (int)b}, t, TexShot::Math});
                continue;
            }
            if (s[i] != '\\') { i++; continue; }
            i++;
            if (i >= s.size()) break;
            if (!letter(s[i])) {
                char c = s[i++];
                if (c == '[' || c == '(') open.push_back({{l, (int)b}, c == '[' ? "\\]" : "\\)", TexShot::Math});
                else if ((c == ']' || c == ')') && !open.empty() && open.back().end == s.substr(b, 2)) { Open o = open.back(); open.pop_back(); close(o, {l, (int)i}); }
                continue;
            }
            while (i < s.size() && letter(s[i])) i++;
            std::string w = s.substr(b + 1, i - b - 1);
            if (w == "verb" && i < s.size()) { size_t e = s.find(s[i], i + 1); i = e == s.npos ? s.size() : e + 1; continue; }
            if ((w != "begin" && w != "end") || i >= s.size() || s[i] != '{') continue;
            size_t e = s.find('}', i);
            if (e == s.npos) break;
            std::string env = s.substr(i + 1, e - i - 1), end = "\\end{" + env + "}";
            i = e + 1;
            if (w == "begin") {
                if (env == "verbatim" || env == "lstlisting" || env == "minted" || env == "Verbatim" || env == "comment") verbatim = end;
                else open.push_back({{l, (int)b}, end, kindOf(env)});
                continue;
            }
            // Leave unfinished inner parts behind when an outer one ends.
            size_t k = open.size();
            while (k && open[k - 1].end != end) k--;
            if (!k) continue;
            Open o = open[k - 1];
            open.resize(k - 1);
            close(o, {l, (int)i});
        }
    }
    return best;
}

std::string texPreamble(const std::string& text) {
    size_t from = 0, cls = std::string::npos, doc = std::string::npos;
    // Commented lines do not count.
    for (auto& l : split(text, '\n')) {
        std::string code = l.substr(0, l.find('%'));
        size_t a = code.find("\\documentclass"), b = code.find("\\begin{document}");
        if (a != code.npos && cls == std::string::npos) cls = from + a;
        if (b != code.npos) { doc = from + b; break; }
        from += l.size() + 1;
    }
    return cls == std::string::npos || doc == std::string::npos ? "" : text.substr(cls, doc - cls);
}
static std::string magic(const std::string& text, const std::string& key) {
    int n = 0;
    for (auto& l : split(text.substr(0, 4000), '\n')) {
        if (++n > 20) break;
        std::string t = trim(l), k = lower(t);
        size_t at = k.find("!tex " + key), eq = t.find('=');
        if (t.empty() || t[0] != '%' || at == k.npos || eq == t.npos || eq < at) continue;
        return trim(t.substr(eq + 1));
    }
    return "";
}
std::string texRootHint(const std::string& text) { return magic(text, "root"); }
bool texIncludes(const std::string& text, const std::string& name) {
    std::string stem = name.size() > 4 && endsWith(lower(name), ".tex") ? name.substr(0, name.size() - 4) : name;
    for (auto* c : {"\\input{", "\\include{", "\\subfile{"})
        for (size_t i = 0; (i = text.find(c, i)) != text.npos;) {
            i += strlen(c);
            std::string f = trim(text.substr(i, text.find('}', i) - i));
            f = f.substr(f.rfind('/') + 1);
            if (f == stem || f == name) return true;
        }
    return false;
}
TexSetup texSetup(const std::string& text, const std::string& folder) {
    TexSetup s;
    s.folder = folder;
    s.preamble = texPreamble(text);
    std::string p = lower(magic(text, "program") + magic(text, "ts-program"));
    auto has = [&](const char* w) { return s.preamble.find(w) != std::string::npos; };
    if (p == "xelatex" || p == "lualatex" || p == "pdflatex") s.engine = p;
    else if (has("luacode") || has("\\directlua") || has("luatexja")) s.engine = "lualatex";
    else if (has("fontspec") || has("unicode-math") || has("\\setmainfont")) s.engine = "xelatex";
    return s;
}
std::vector<std::string> texImageCandidates(const TexSetup& s, const std::string& docFolder, const std::string& name) {
    std::vector<std::string> dirs = {s.folder + "/", docFolder + "/"}, out;
    if (size_t g = s.preamble.find("\\graphicspath"); g != std::string::npos) {
        size_t i = g + 13;
        int depth = 0;
        std::string cur;
        for (; i < s.preamble.size(); i++) {
            char c = s.preamble[i];
            if (c == '{') { depth++; cur.clear(); }
            else if (c == '}') { if (depth == 2) dirs.push_back(cur[0] == '/' ? cur : s.folder + "/" + cur); if (--depth <= 0) break; }
            else cur += c;
        }
    }
    if (name[0] == '/') dirs = {""};
    for (auto& d : dirs) for (auto* x : {"", ".pdf", ".png", ".jpg", ".jpeg", ".PDF", ".PNG", ".JPG"}) out.push_back(d + (d.empty() || d.back() == '/' ? "" : "/") + name + x);
    return out;
}
std::string texSource(const TexSetup& s, const TexShot& shot, const std::string& hex) {
    std::string pre = s.preamble, body = shot.source;
    if (pre.empty()) pre = "\\documentclass{article}\n\\usepackage{amsmath,amssymb,mathtools,bm,tikz,pgfplots,tikz-cd,booktabs,tabularx,multirow}\n\\pgfplotsset{compat=newest}\n";
    // The standalone class crops pages in its own way.
    if (size_t c = pre.find("{standalone}"); c != pre.npos) pre = "\\documentclass{article}\n\\usepackage{amsmath,tikz}\n" + pre.substr(c + 12);
    if (shot.kind == TexShot::Math) {
        // Numbers and labels mean nothing in a preview.
        for (size_t i = 0; (i = body.find("\\label{", i)) != body.npos;) { size_t e = body.find('}', i); if (e == body.npos) break; body.erase(i, e - i + 1); }
        if (startsWith(body, "\\begin{")) {
            size_t e = body.find('}'), z = body.rfind("\\end{");
            std::string env = body.substr(7, e - 7);
            if (env != "math" && env != "displaymath" && env.back() != '*' && z != body.npos && z > e) { body.insert(body.size() - 1, "*"); body.insert(e, "*"); }
        }
    }
    // Blank lines are errors in display maths while it is being written.
    if (shot.kind == TexShot::Math) { std::string t; for (auto& l : split(body, '\n')) if (!trim(l).empty()) t += (t.empty() ? "" : "\n") + l; body = t; }
    return pre + "\n\\usepackage{amsmath,xcolor}\n\\usepackage[active,tightpage" + (s.engine == "xelatex" ? ",xetex" : "") + "]{preview}\n\\setlength\\PreviewBorder{2pt}\n\\begin{document}\n"
        "\\ifdefined\\tikzexternaldisable\\tikzexternaldisable\\fi\n\\begin{preview}" + (shot.kind == TexShot::Math ? "\\color[HTML]{" + hex + "}%\n" : "%\n") + body + "%\n\\end{preview}\n\\end{document}\n";
}

void compileTex(const std::string& source, const TexSetup& s, std::function<void(std::string, std::string)> done) {
    std::string prog = findProgram(s.engine);
    if (prog.empty()) return done("", s.engine + " is not installed. It comes with MacTeX: brew install --cask mactex-no-gui");
    const char *t = getenv("TMPDIR"), *h = getenv("HOME");
    std::string dir = std::string(t ? t : "/tmp") + "/nib-tex-XXXXXX";
    if (!mkdtemp(dir.data())) return done("", "Could not create a temporary folder");
    char real[PATH_MAX];
    std::string where = realpath(dir.c_str(), real) ? real : dir;
    writeTextFile(where + "/p.tex", source);
    // LuaLaTeX needs a folder for its font index, which takes seconds to rebuild.
    std::string cache = std::string(h ? h : where) + "/Library/Caches/dev.nib.editor/tex";
    std::error_code ec;
    std::filesystem::create_directories(cache, ec);
    if (realpath(cache.c_str(), real)) cache = real;
    // Looking at a document must be safe: no commands, no network, and no writes outside these two folders.
    auto quoted = [](std::string p) { for (size_t i = 0; (i = p.find_first_of("\"\\", i)) != p.npos; i += 2) p.insert(i, "\\"); return "\"" + p + "\""; };
    std::string profile = "(version 1)(allow default)(deny network*)(deny appleevent-send)(deny file-write*)(allow file-write* (subpath " + quoted(where) + ") (subpath " + quoted(cache) + ") (literal \"/dev/null\"))";
    std::vector<std::string> cmd = {"/usr/bin/sandbox-exec", "-p", profile, "/usr/bin/env", "max_print_line=1000"};
    if (s.engine == "lualatex") { cmd.push_back("TEXMFVAR=" + cache); cmd.push_back("TEXMFCACHE=" + cache); }
    for (auto& a : {prog, std::string("-no-shell-escape"), std::string("-interaction=nonstopmode"), "-output-directory=" + where, where + "/p.tex"}) cmd.push_back(a);
    runAsync(cmd, dirExists(s.folder) ? s.folder : where, "", [=](int status, std::string out) {
        std::string error, pdf = where + "/p.pdf";
        for (auto& l : split(out, '\n')) {
            if (l.empty() || l[0] != '!') continue;
            error = trim(l.substr(1));
            if (startsWith(error, "LaTeX Error: ")) error = error.substr(13);
            break;
        }
        if (status == -2) error = "LaTeX took too long";
        bool ok = status != -2 && fileExists(pdf) && std::filesystem::file_size(pdf) > 0;
        if (!ok && error.empty()) error = "LaTeX produced no output";
        done(ok ? pdf : "", error);
        std::error_code ignored;
        std::filesystem::remove_all(where, ignored);
    }, 15000);
}
