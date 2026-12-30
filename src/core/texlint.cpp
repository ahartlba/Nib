#include "texlint.h"
#include <algorithm>
#include <cstdlib>
#include <map>
#include "programs.h"
#include "system.h"
#include "text.h"
#include "tools.h"
#include "remote.h"

std::vector<Diagnostic> parseChktex(const std::string& report) {
    std::vector<Diagnostic> out;
    bool located = false;
    for (auto& l : split(report, '\n')) {
        auto p = split(l, '|');  // line|column|length|number|message
        if (p.size() < 5) continue;
        int line = atoi(p[0].c_str()) - 1, col = atoi(p[1].c_str()) - 1, len = atoi(p[2].c_str()), n = atoi(p[3].c_str());
        if (line < 0 || col < 0) continue;
        std::string msg = p[4];
        for (size_t i = 5; i < p.size(); i++) msg += "|" + p[i];
        Diagnostic d;
        d.range = {{line, col}, {line, col + std::max(1, len)}};
        // Mismatched braces and environments break the document; the rest is advice on typesetting.
        bool broken = n == 9 || n == 10 || (n >= 14 && n <= 17);
        d.severity = broken ? Severity::Error : Severity::Info;
        d.message = msg;
        d.source = "chktex";
        d.code = std::to_string(n);
        if (broken && n != 17) located = true;
        out.push_back(d);
    }
    // 17 only counts braces for the whole file, which adds nothing once the culprit is known.
    if (located) std::erase_if(out, [](auto& d) { return d.code == "17"; });
    return out;
}
void lintTex(const std::string& chktex, const std::string& text, std::function<void(std::vector<Diagnostic>, std::string)> done, const std::string& at) {
    auto missing = [=] { return "chktex is not installed" + (remote::is(at) ? " on " + remote::host(at) : "") + ", so LaTeX files are not checked. " + toolHint(at, "latex"); };
    if (!remote::is(at) && findProgram(chktex).empty()) return done({}, missing());
    std::string in = text;
    std::replace(in.begin(), in.end(), '\t', ' ');  // chktex counts a tab as eight columns
    // Runs outside the project, whose own .chktexrc could make chktex write files.
    const std::string where = !remote::is(at) ? "/" : systemOf(at) == "windows" ? homeOf(at) : remote::outer(remote::host(at), "/");
    runAsync(toolFor(where, {chktex, "-q", "-I0", "-f", "%l|%c|%d|%n|%m\n"}), where, in, [=](int status, std::string out) {
        if (status == -2) return done({}, "chktex took too long on this file");
        if (status == -1 && remote::is(at)) return lintTex(chktex, text, [done, missing](std::vector<Diagnostic> d, std::string error) { done(std::move(d), error.empty() ? "" : missing()); }, "");  // the one here does as well
        done(parseChktex(out), "");
    }, 10000);
}
std::vector<Diagnostic> lintBib(const Document& d) {
    std::vector<Diagnostic> out;
    std::map<std::string, int> keys;
    int depth = 0;
    Range open;
    auto add = [&](Range r, const std::string& m) { Diagnostic g; g.range = r; g.message = m; g.source = "bibtex"; out.push_back(g); };
    for (int l = 0; l < d.lineCount(); l++) {
        auto& s = d.line(l);
        size_t i = 0, f = s.find_first_not_of(" \t");
        if (f != s.npos && s[f] == '@') {
            size_t b = s.find_first_of("{(", f);
            if (b != s.npos) {
                // An entry starting inside another means the earlier one was never closed.
                if (depth > 0 && f == 0) { add(open, "This entry is never closed"); depth = 0; }
                if (depth == 0) {
                    std::string type = lower(trim(s.substr(f + 1, b - f - 1)));
                    open = {{l, (int)f}, {l, (int)b}};
                    size_t e = std::min(s.find(',', b), s.size());
                    std::string key = trim(s.substr(b + 1, e - b - 1));
                    if (type != "string" && type != "comment" && type != "preamble" && !key.empty() && e < s.size()) {
                        size_t k = s.find(key, b + 1);
                        auto [it, fresh] = keys.emplace(lower(key), l);
                        if (!fresh) add({{l, (int)k}, {l, int(k + key.size())}}, "The key \"" + key + "\" is already used in line " + std::to_string(it->second + 1));
                    }
                    if (s[b] == '(') { depth = 0; continue; }
                }
                i = b;
            }
        }
        if (!depth && (f == s.npos || s[f] != '@')) continue;
        for (; i < s.size(); i++) {
            if (s[i] == '\\') i++;
            else if (s[i] == '{') depth++;
            else if (s[i] == '}' && depth) depth--;
        }
    }
    if (depth > 0) add(open, "This entry is never closed");
    return out;
}
std::vector<TexName> texNames(const std::string& text, bool bib) {
    std::vector<TexName> out;
    auto lines = split(text, '\n');
    for (int l = 0; l < (int)lines.size(); l++) {
        auto& s = lines[l];
        size_t f = s.find_first_not_of(" \t");
        if (f == s.npos || s[f] == '%') continue;
        if (bib) {
            size_t b = s.find_first_of("{(", f), e = s.find(',', f);
            if (s[f] != '@') {
                // The title says more than the key.
                size_t q = s.find('=');
                if (q == s.npos || out.empty() || !out.back().detail.empty() || lower(trim(s.substr(0, q))) != "title") continue;
                std::string t = s.substr(q + 1);
                std::erase_if(t, [](char c) { return c == '{' || c == '}' || c == '"'; });
                t = trim(t);
                if (!t.empty() && t.back() == ',') t.pop_back();
                out.back().detail = t;
                continue;
            }
            if (b == s.npos || e == s.npos || e < b) continue;
            std::string raw = s.substr(b + 1, e - b - 1), key = trim(raw);
            if (key.empty() || key.find('=') != key.npos) continue;
            int c = int(b + 1 + raw.find(key));
            out.push_back({key, "", {{l, c}, {l, c + (int)key.size()}}, true});
            continue;
        }
        for (auto [cmd, cite] : {std::pair<std::string, bool>{"\\label{", false}, {"\\bibitem{", true}})
            for (size_t i = 0; (i = s.find(cmd, i)) != s.npos;) {
                size_t b = i + cmd.size(), e = s.find('}', b);
                if (e == s.npos) break;
                std::string around = trim(s.substr(0, i) + s.substr(e + 1));
                if (e > b) out.push_back({s.substr(b, e - b), around, {{l, (int)b}, {l, (int)e}}, cite});
                i = e;
            }
    }
    return out;
}
TexArg texArgument(const std::string& s, int col) {
    int i = std::min(col, (int)s.size()) - 1;
    while (i >= 0 && s[i] != '{') { if (s[i] == '}' || s[i] == '\\') return TexArg::None; i--; }
    if (i < 0) return TexArg::None;
    while (i > 0 && s[i - 1] == ']') { size_t o = s.rfind('[', i - 1); if (o == s.npos) return TexArg::None; i = (int)o; }
    int e = i;
    if (i > 0 && s[i - 1] == '*') { i--; e--; }
    while (i > 0 && isalpha((unsigned char)s[i - 1])) i--;
    if (i < 1 || s[i - 1] != '\\') return TexArg::None;
    std::string w = lower(s.substr(i, e - i));
    return w.find("cite") != w.npos ? TexArg::Cite : endsWith(w, "ref") && w != "href" ? TexArg::Label : TexArg::None;
}
