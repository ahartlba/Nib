#include "formula.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include "config.h"
#include "syntax.h"
#include "system.h"
#include "texpreview.h"
#include "text.h"

static bool blank(char c) { return c == ' ' || c == '\t' || c == '\n'; }
static bool letter(char c) { return isalpha((unsigned char)c); }

size_t formulaEnd(const std::string& t, size_t i) {
    size_t n = i + 1 < t.size() && t[i + 1] == '$' ? 2 : 1, b = i + n;
    if (b >= t.size() || (n == 1 && blank(t[b]))) return t.npos;
    for (size_t e = b; e < t.size(); e++) {
        if (t[e] == '\\') { e++; continue; }
        if (n == 1 && t[e] == '`') return t.npos;  // code goes first
        if (t[e] != '$') continue;
        if (n == 2) { if (e + 1 < t.size() && t[e + 1] == '$') return e > b ? e + 2 : t.npos; continue; }
        return e > b && !blank(t[e - 1]) && !(e + 1 < t.size() && isdigit((unsigned char)t[e + 1])) ? e + 1 : t.npos;
    }
    return t.npos;
}
// How an environment is called inside a formula. Without one, its lines are set as they are.
static const std::map<std::string, std::string>& inner() {
    static const std::map<std::string, std::string> m = {{"math", ""}, {"displaymath", ""}, {"equation", ""}, {"align", "aligned"}, {"flalign", "aligned"}, {"alignat", "alignedat"}, {"gather", "gathered"}, {"multline", "gathered"}, {"eqnarray", "array"}};
    return m;
}
bool formulaBlock(const std::string& line) {
    if (!startsWith(line, "\\begin{")) return false;
    std::string env = line.substr(7, std::min(line.find('}'), line.size()) - 7);
    if (endsWith(env, "*")) env.pop_back();
    return inner().count(env) > 0;
}
// Past the group in braces that starts at i, or npos
static size_t group(const std::string& s, size_t i) {
    int depth = 0;
    for (; i < s.size(); i++) {
        if (s[i] == '\\') i++;
        else if (s[i] == '%') { while (i < s.size() && s[i] != '\n') i++; }
        else if (s[i] == '{') depth++;
        else if (s[i] == '}' && --depth <= 0) return depth ? s.npos : i + 1;
    }
    return s.npos;
}
// The next definition from i on: where it is, and how it is written so that it can be repeated.
static bool definition(const std::string& s, size_t i, size_t& from, size_t& to, std::string& text) {
    static const std::set<std::string> make = {"newcommand", "renewcommand", "providecommand", "DeclareMathOperator", "def"};
    for (; (i = s.find('\\', i)) != s.npos;) {
        from = i++;
        size_t w = i;
        while (i < s.size() && letter(s[i])) i++;
        std::string name = s.substr(w, i - w);
        if (i == w) { i++; continue; }
        if (!make.count(name)) continue;
        std::string star;
        if (i < s.size() && s[i] == '*') { star = "*"; i++; }
        auto skip = [&] { while (i < s.size() && blank(s[i])) i++; };
        skip();
        bool braces = i < s.size() && s[i] == '{';
        if (braces) { i++; skip(); }
        if (i >= s.size() || s[i] != '\\') continue;
        size_t c = i++;
        while (i < s.size() && letter(s[i])) i++;
        std::string what = s.substr(c, i - c);
        if (what.size() < 2) continue;
        skip();
        if (braces) { if (i >= s.size() || s[i] != '}') continue; i++; skip(); }
        size_t a = i;
        if (name == "def") while (i < s.size() && (s[i] == '#' || isdigit((unsigned char)s[i]))) i++;
        else while (i < s.size() && s[i] == '[') { size_t e = s.find(']', i); if (e == s.npos) break; i = e + 1; skip(); }
        std::string args = s.substr(a, i - a);
        if (i >= s.size() || s[i] != '{') continue;
        size_t e = group(s, i);
        if (e == s.npos) continue;
        std::string body = s.substr(i, e - i);
        to = e;
        if (name == "def") text = "\\def" + what + args + body;
        else text = "\\providecommand{" + what + "}{}\\renewcommand{" + what + "}" + (name == "DeclareMathOperator" ? "{\\operatorname" + star + body + "}" : args + body);
        return true;
    }
    return false;
}
std::string formulaCommands(const std::string& text) {
    std::string out, one;
    for (size_t i = 0, a, b; definition(text, i, a, b, one); i = b) out += one + "\n";
    return out;
}
static void drop(std::string& s, const char* what, const std::function<std::string(const std::string&)>& instead) {
    size_t n = strlen(what);
    for (size_t i = 0; (i = s.find(what, i)) != s.npos;) {
        size_t e = i + n;
        if (e < s.size() && letter(s[e])) { i = e; continue; }
        std::string arg;
        if (e < s.size() && s[e] == '{') { size_t z = group(s, e); if (z == s.npos) return; arg = s.substr(e + 1, z - e - 2); e = z; }
        std::string by = instead(arg);
        s.replace(i, e - i, by);
        i += by.size();
    }
}
std::string formulaSource(const std::string& tex, bool display) {
    // Letters and signs that Markdown writers type as they are
    static const std::map<std::string, const char*> signs = {
        {"α", "\\alpha"}, {"β", "\\beta"}, {"γ", "\\gamma"}, {"δ", "\\delta"}, {"ε", "\\varepsilon"}, {"ζ", "\\zeta"}, {"η", "\\eta"}, {"θ", "\\theta"}, {"κ", "\\kappa"}, {"λ", "\\lambda"}, {"μ", "\\mu"}, {"ν", "\\nu"}, {"ξ", "\\xi"},
        {"π", "\\pi"}, {"ρ", "\\rho"}, {"σ", "\\sigma"}, {"τ", "\\tau"}, {"φ", "\\varphi"}, {"χ", "\\chi"}, {"ψ", "\\psi"}, {"ω", "\\omega"}, {"Γ", "\\Gamma"}, {"Δ", "\\Delta"}, {"Θ", "\\Theta"}, {"Λ", "\\Lambda"}, {"Π", "\\Pi"}, {"Σ", "\\Sigma"}, {"Φ", "\\Phi"}, {"Ψ", "\\Psi"}, {"Ω", "\\Omega"},
        {"≤", "\\leq"}, {"≥", "\\geq"}, {"≠", "\\neq"}, {"≈", "\\approx"}, {"∞", "\\infty"}, {"∑", "\\sum"}, {"∏", "\\prod"}, {"∫", "\\int"}, {"×", "\\times"}, {"·", "\\cdot"}, {"→", "\\to"}, {"⇒", "\\Rightarrow"}, {"∈", "\\in"}, {"∀", "\\forall"}, {"∃", "\\exists"}, {"∂", "\\partial"}, {"∇", "\\nabla"}, {"±", "\\pm"}, {"−", "-"}, {"…", "\\ldots"}, {"′", "'"}};
    std::string s, one;
    for (auto& l : split(tex, '\n')) if (!trim(l).empty()) s += (s.empty() ? "" : "\n") + l;  // empty lines are errors in maths
    for (size_t a, b; definition(s, 0, a, b, one);) s.erase(a, b - a);
    // Numbers and labels have no place in a single formula, except those written out.
    for (auto* w : {"\\label", "\\nonumber", "\\notag"}) drop(s, w, [](auto&) { return std::string(); });
    for (auto* w : {"\\tag*", "\\tag"}) drop(s, w, [&](auto& arg) { return "\\qquad\\text{" + (w[4] ? arg : "(" + arg + ")") + "}"; });
    bool envs = false;
    for (size_t i = 0; i < s.size();) {
        bool begin = s.compare(i, 7, "\\begin{") == 0;
        if (!begin && s.compare(i, 5, "\\end{") != 0) { i += s[i] == '\\' ? 2 : 1; continue; }
        size_t n = i + (begin ? 7 : 5), e = s.find('}', n);
        if (e == s.npos) return "";
        std::string env = s.substr(n, e - n);
        if (endsWith(env, "*")) env.pop_back();
        auto it = inner().find(env);
        envs = true;
        if (it == inner().end()) { i = e + 1; continue; }
        std::string by = it->second.empty() ? "" : std::string(begin ? "\\begin{" : "\\end{") + it->second + "}" + (begin && env == "eqnarray" ? "{rcl}" : "");
        s.replace(i, e + 1 - i, by);
        i += by.size();
    }
    if (!envs && display && s.find("\\\\") != s.npos) s = "\\begin{gathered}" + s + "\\end{gathered}";
    for (size_t i = 0; i < s.size();) {
        if ((unsigned char)s[i] < 0x80) { i++; continue; }
        size_t n = nextGrapheme(s, i);
        if (auto it = signs.find(s.substr(i, n - i)); it != signs.end()) { std::string by = std::string("\\ensuremath{") + it->second + "}"; s.replace(i, n - i, by); i += by.size(); }
        else i = n;
    }
    s = trim(s);
    // An open brace would swallow the formulas after this one.
    int depth = 0;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '\\') i++;
        else if (s[i] == '%') { while (i < s.size() && s[i] != '\n') i++; }
        else if (s[i] == '{') depth++;
        else if (s[i] == '}' && --depth < 0) return "";
    }
    if (depth || s.empty()) return "";
    return std::string("$") + (display ? "\\displaystyle " : "") + s + "\n$";  // on its own line, after a comment as well
}
FormulaAt formulaAt(const Document& d, Pos p) {
    int a = 0, z = d.lineCount() - 1;
    if (d.notebook) { auto& c = d.cells()[d.cellAt(p.line)]; a = c.first; z = c.last; }
    std::string fence, commands = d.notebook ? "" : formulaCommands(d.text());
    for (int l = a; l <= p.line && l <= z;) {
        std::string t = trim(d.line(l));
        if (startsWith(t, "```") || startsWith(t, "~~~")) { if (fence.empty()) fence = t.substr(0, 3); else if (startsWith(t, fence)) fence.clear(); l++; continue; }
        if (!fence.empty() || t.empty()) { l++; continue; }
        // The lines up to an empty one belong together. Displayed formulas can have empty lines themselves.
        int from = l;
        std::string text;
        bool open = startsWith(t, "$$") && t.find("$$", 2) == t.npos;
        for (; l <= z; l++) {
            std::string x = trim(d.line(l));
            if (l > from && !open && (x.empty() || startsWith(x, "```") || startsWith(x, "~~~") || startsWith(x, "$$") || formulaBlock(x))) break;
            text += d.line(l) + "\n";
            if (open && l > from && x.find("$$") != x.npos) { l++; break; }
        }
        if (p.line >= l) continue;
        size_t at = p.col;
        for (int k = from; k < p.line; k++) at += d.line(k).size() + 1;
        auto place = [&](size_t i) { int k = from; while (i > d.line(k).size()) i -= d.line(k++).size() + 1; return Pos{k, (int)i}; };
        auto found = [&](size_t b, size_t e, const std::string& tex, bool display) -> FormulaAt {
            std::string s = formulaSource(tex, display);
            return {{place(b), place(e)}, s.empty() ? "" : (commands.empty() ? "" : commands) + s};
        };
        if (formulaBlock(t)) {
            size_t b = text.find("\\begin{"), e = text.find("\\end{" + t.substr(7, t.find('}') - 6), b);
            if (e != text.npos) { e = text.find('}', e) + 1; return at >= b && at <= e ? found(b, e, text.substr(b, e - b), true) : FormulaAt{}; }
        }
        for (size_t i = 0; i < text.size() && i <= at;) {
            if (text[i] == '\\') { i += 2; continue; }
            if (text[i] == '`') {
                size_t n = i;
                while (text[n] == '`') n++;
                size_t e = text.find(text.substr(i, n - i), n);
                i = e == text.npos ? n : e + n - i;
                continue;
            }
            if (text[i] != '$') { i++; continue; }
            size_t e = formulaEnd(text, i), n = text[i + 1] == '$' ? 2 : 1;
            if (e == text.npos) { i += n; continue; }
            if (at >= i && at <= e) return found(i, e, text.substr(i + n, e - i - 2 * n), n == 2);
            i = e;
        }
        return {};
    }
    return {};
}

std::string formulaSheet(const std::vector<std::string>& sources, const std::string& commands) {
    std::string s = "\\documentclass{article}\n\\usepackage{amsmath,amssymb,xcolor}\n";
    for (auto* p : {"mathtools", "bm", "cancel"}) s += std::string("\\IfFileExists{") + p + ".sty}{\\usepackage{" + p + "}}{}\n";
    s += "\\usepackage[active,tightpage]{preview}\n\\setlength\\PreviewBorder{" + std::to_string((int)kFormulaBorder) + "pt}\n" + commands + "\\begin{document}\n";
    for (size_t i = 0; i < sources.size(); i++)
        s += "\\typeout{NIB+" + std::to_string(i) + "}\n\\begin{preview}\\setbox0\\hbox{" + sources[i] + "}\\typeout{NIB= \\the\\wd0 \\the\\ht0 \\the\\dp0}\\copy0\\end{preview}\n\n";
    return s + "\\end{document}\n";
}
std::vector<FormulaPage> formulaPages(const std::string& log, size_t count) {
    std::vector<FormulaPage> out(count);
    size_t now = count;
    int page = 0;
    for (auto& l : split(log, '\n')) {
        if (startsWith(l, "NIB+")) now = (size_t)atoi(l.c_str() + 4);
        else if (now >= count) continue;
        else if (startsWith(l, "NIB= ")) {
            auto& p = out[now];
            if (p.page) continue;
            p.page = ++page;
            char* e = nullptr;
            p.w = strtof(l.c_str() + 5, &e);
            for (float* v : {&p.up, &p.down}) { while (*e && !isdigit((unsigned char)*e) && *e != '-' && *e != '.') e++; *v = strtof(e, &e); }
        } else if (l[0] == '!' && out[now].error.empty()) {
            out[now].error = trim(l.substr(1));
            if (startsWith(out[now].error, "LaTeX Error: ")) out[now].error = out[now].error.substr(13);
        }
    }
    return out;
}
void compileFormulas(const std::vector<std::string>& sources, const std::string& commands, std::function<void(std::shared_ptr<std::string>, std::vector<FormulaPage>)> done) {
    // Not in the folder of the document, where files could take the place of LaTeX's own.
    runTex(formulaSheet(sources, commands), {}, [n = sources.size(), done](std::string pdf, std::string error, const std::string& log) {
        auto pages = formulaPages(log, n);
        for (auto& p : pages) if (pdf.empty() || !p.page) { p.page = 0; p.again = !log.empty() && error != "LaTeX took too long"; if (p.error.empty()) p.error = error.empty() ? "LaTeX stopped before this formula" : error; }
        done(pdf.empty() ? nullptr : std::make_shared<std::string>(readTextFile(pdf)), std::move(pages));
    });
}
