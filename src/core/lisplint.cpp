#include "lisplint.h"
#include <limits.h>
#include <stdlib.h>
#include <unistd.h>
#include <algorithm>
#include <cstring>
#include "config.h"
#include "process.h"
#include "text.h"

namespace {
// Minimal reader that only tracks where forms start and end (byte offsets).
struct Forms {
    const std::string& s;
    size_t skipBlank(size_t i) const {
        while (i < s.size()) {
            if (isspace((unsigned char)s[i])) i++;
            else if (s[i] == ';') while (i < s.size() && s[i] != '\n') i++;
            else if (s[i] == '#' && i + 1 < s.size() && s[i + 1] == '|') {
                int d = 0;
                do {
                    if (s.compare(i, 2, "#|") == 0) { d++; i += 2; }
                    else if (s.compare(i, 2, "|#") == 0) { d--; i += 2; }
                    else i++;
                } while (d && i < s.size());
            } else break;
        }
        return i;
    }
    size_t skipForm(size_t i) const {
        i = skipBlank(i);
        int depth = 0;
        while (i < s.size()) {
            char c = s[i];
            if (c == '(') { depth++; i++; }
            else if (c == ')') { if (!depth) return i; i++; if (!--depth) return i; }
            else if (c == '"') { i++; while (i < s.size() && s[i] != '"') i += s[i] == '\\' ? 2 : 1; i++; if (!depth) return std::min(i, s.size()); }
            else if (c == '\'' || c == '`' || c == ',' || c == '@') i++;
            else if (c == '#' && i + 1 < s.size() && s[i + 1] == '\\') { i = std::min(i + 3, s.size()); while (i < s.size() && isalnum((unsigned char)s[i])) i++; if (!depth) return i; }
            else if (c == '#' && i + 1 < s.size() && (s[i + 1] == '\'' || s[i + 1] == '(')) { i += s[i + 1] == '\'' ? 2 : 1; }
            else {
                while (i < s.size() && !isspace((unsigned char)s[i]) && !strchr("()\"';`,", s[i])) i += s[i] == '\\' ? 2 : 1;
                if (!depth) return std::min(i, s.size());
            }
            if (depth) i = skipBlank(i);
        }
        return s.size();
    }
    // Start of the n-th child of the list at i, or npos.
    size_t child(size_t i, int n) const {
        i = skipBlank(i);
        while (i < s.size() && s[i] != '(') { if (!strchr("'`,@#", s[i])) return std::string::npos; i++; }
        if (i >= s.size()) return std::string::npos;
        i = skipBlank(i + 1);
        while (n-- > 0) { i = skipBlank(skipForm(i)); }
        return i < s.size() && s[i] != ')' ? i : std::string::npos;
    }
    // The form most likely missing its closing paren: one still open when another starts in column 0.
    size_t unclosed() const {
        size_t start = std::string::npos;
        int depth = 0;
        for (size_t i = 0; (i = skipBlank(i)) < s.size();) {
            char c = s[i];
            if (c == '(') {
                if (depth && (!i || s[i - 1] == '\n') && start != std::string::npos) return start;
                if (!depth++) start = i;
                i++;
            } else if (c == ')') { if (depth) depth--; i++; }
            else if (strchr("'`,@", c)) i++;
            else i = std::max(skipForm(i), i + 1);
        }
        return start;
    }
};
}  // namespace

std::vector<Diagnostic> parseLispReport(const std::string& report, const std::string& text) {
    std::vector<Diagnostic> out;
    Forms f{text};
    std::vector<size_t> starts = {0};
    for (size_t i = 0; i < text.size(); i++) if (text[i] == '\n') starts.push_back(i + 1);
    auto pos = [&](size_t b) {
        size_t l = std::upper_bound(starts.begin(), starts.end(), b) - starts.begin() - 1;
        return Pos{(int)l, int(b - starts[l])};
    };
    for (auto& row : split(report, '\n')) {
        auto col = split(row, '\t');
        if (col.size() < 4) continue;
        Diagnostic d;
        d.source = "sbcl";
        d.severity = col[0] == "error" ? Severity::Error : Severity::Warning;
        d.message = col[3];
        long off = atol(col[1].c_str());
        size_t b = 0;
        if (off == -3) b = std::min(f.unclosed(), text.size());
        else for (long k = 0; k < off && b < text.size(); k++) decodeUtf8(text, b);
        if (off >= 0 && off != 0) b = f.skipBlank(b);
        if (off == 0 && d.message.find("unmatched") == std::string::npos) b = f.skipBlank(b);
        if (!col[2].empty())
            for (auto& n : split(col[2], ',')) {
                size_t c = f.child(b, atoi(n.c_str()));
                if (c == std::string::npos) break;
                b = c;
            }
        // Point at the variable when the message names one.
        size_t e = f.skipForm(b);
        for (std::string key : {"The variable ", "undefined variable: ", "undefined function: "}) {
            size_t p = d.message.find(key);
            if (p == std::string::npos) continue;
            std::string name = d.message.substr(p + key.size());
            name = lower(name.substr(0, name.find(' ')));
            if (size_t q = name.rfind(':'); q != std::string::npos) name = name.substr(q + 1);
            std::string low = lower(std::string_view(text).substr(b, e - b));
            for (size_t at = 0; (at = low.find(name, at)) != std::string::npos; at++) {
                auto edge = [&](size_t i) { return i >= low.size() || isspace((unsigned char)low[i]) || strchr("()'`,\"#:", low[i]); };
                if (edge(at + name.size()) && (at == 0 || edge(at - 1))) { b += at; e = b + name.size(); break; }
            }
            break;
        }
        e = std::min({e, text.find('\n', b), text.size()});
        if (e <= b) e = std::min(b + 1, text.size());
        d.range = {pos(b), pos(e)};
        if (std::none_of(out.begin(), out.end(), [&](auto& o) { return o.range == d.range && o.message == d.message; })) out.push_back(d);
    }
    return out;
}

void lintLisp(const std::string& sbcl, const std::string& script, const std::string& text, std::function<void(std::vector<Diagnostic>, std::string)> done) {
    std::string prog = findProgram(sbcl);
    if (prog.empty()) return done({}, "SBCL is not installed. Run: brew install sbcl");
    const char* t = getenv("TMPDIR");
    std::string dir = std::string(t ? t : "/tmp") + "/nib-lint-XXXXXX";
    if (!mkdtemp(dir.data())) return done({}, "could not create a temporary folder");
    char real[PATH_MAX];
    std::string where = realpath(dir.c_str(), real) ? real : dir;
    writeTextFile(where + "/buffer.lisp", text);
    // Compiling runs the file's macros. Deny network access and writes outside the scratch folder.
    std::string profile = "(version 1)(allow default)(deny network*)(deny file-write*)(allow file-write* (subpath \"" + where + "\"))(allow file-write* (literal \"/dev/null\"))";
    runAsync({"/usr/bin/sandbox-exec", "-p", profile, prog, "--noinform", "--no-sysinit", "--no-userinit", "--disable-debugger", "--script", script, where + "/buffer.lisp", where + "/buffer.fasl"},
             where, "", [=](int status, std::string out) {
        for (auto* f : {"/buffer.lisp", "/buffer.fasl", "/buffer.fasl-tmp"}) unlink((where + f).c_str());
        rmdir(where.c_str());
        if (status == -2) return done({}, "SBCL took too long on this file");
        done(parseLispReport(out, text), "");
    }, 10000);
}
