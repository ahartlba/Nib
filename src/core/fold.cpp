#include "fold.h"
#include <algorithm>
#include <cstring>
#include "text.h"

static int latexLevel(const std::string& s) {
    static const char* const names[] = {"\\part", "\\chapter", "\\section", "\\subsection", "\\subsubsection", "\\paragraph"};
    for (int i = 0; i < 6; i++) if (startsWith(s, names[i])) { size_t n = strlen(names[i]); if (n < s.size() && (s[n] == '{' || s[n] == '*' || s[n] == '[')) return i; }
    return -1;
}
// 1 at the start of a region, -1 at its end
static int regionMark(const std::string& line) {
    if (line.find("region") == std::string::npos) return 0;
    std::string s = trim(line);
    if (startsWith(s, "#pragma")) s = trim(s.substr(7));
    else {
        size_t at = 0;
        while (at < s.size() && strchr("/*#;%<!- ", s[at])) at++;
        if (!at) return 0;
        s = s.substr(at);
    }
    auto is = [&](const char* w) { size_t n = strlen(w); return startsWith(s, w) && (s.size() == n || !isalnum((unsigned char)s[n])); };
    return is("region") ? 1 : is("endregion") ? -1 : 0;
}

std::vector<int> foldEnds(Document& d) {
    const int n = d.lineCount();
    std::vector<int> end(n);
    for (int i = 0; i < n; i++) end[i] = i;
    if (d.notebook || d.view || d.binary) return end;
    const std::string id = d.lang ? d.lang->id : "";
    const bool words = id == "markdown", latex = id == "latex";

    // By indentation. Blank lines at the end stay visible.
    std::vector<std::pair<int, int>> open;  // line and indentation
    int before = -1;
    for (int i = 0; i <= n; i++) {
        const std::string* s = i < n ? &d.line(i) : nullptr;
        size_t at = s ? s->find_first_not_of(" \t\r") : 0;
        if (at == std::string::npos) continue;
        int in = s ? visualColumn(*s, at, 4) : -1;
        while (!open.empty() && open.back().second >= in) { end[open.back().first] = std::max(before, open.back().first); open.pop_back(); }
        if (s) open.push_back({i, in});
        before = i;
    }
    if (n > 200000) return end;  // reading the brackets of so much text takes too long

    // Three comment lines or more, one below the other
    auto comment = [&](int l) { auto& t = d.tokens(l); return !t.empty() && t[0].kind == Tok::Comment; };
    if (!words) for (int i = 0; i < n;) {
        int k = i;
        while (k < n && comment(k)) k++;
        if (k - i >= 3) for (int l = i; l < k; l++) end[l] = l == i ? k - 1 : l;
        i = std::max(k, i + 1);
    }

    // Brackets that are open at the end of their line. The outermost one closes last and wins.
    struct Open { char c; int line; };
    std::vector<Open> stack;
    if (!words) for (int i = 0; i < n; i++) {
        auto& s = d.line(i);
        bool only = true;  // nothing but closing brackets so far
        size_t seen = 0;
        std::vector<std::pair<int, bool>> closed;
        for (auto& t : d.tokens(i)) {
            if (t.kind != Tok::Bracket) continue;
            for (; seen < (size_t)t.start && only; seen++) only = strchr(" \t)]}", s[seen]) != nullptr;
            const char c = s[t.start];
            if (strchr("([{", c)) { stack.push_back({c, i}); only = false; continue; }
            const char want = c == ')' ? '(' : c == ']' ? '[' : '{';
            size_t k = stack.size();
            while (k && stack[k - 1].c != want) k--;
            if (!k) continue;
            if (stack[k - 1].line != i) closed.push_back({stack[k - 1].line, only});
            stack.resize(k - 1);
        }
        const bool goesOn = !stack.empty() && stack.back().line == i;  // as in "b) {"
        for (auto& [from, first] : closed) end[from] = std::max(end[from], first || goesOn ? i - 1 : i);
    }

    if (words || latex) {
        std::vector<std::pair<int, int>> heads;  // line and level
        std::vector<std::pair<int, std::string>> parts;
        int fence = -1, filled = -1;
        auto close = [&](int level) { while (!heads.empty() && heads.back().second >= level) { end[heads.back().first] = std::max(filled, heads.back().first); heads.pop_back(); } };
        for (int i = 0; i < n; i++) {
            std::string s = trim(d.line(i));
            int level = -1;
            if (words) {
                if (startsWith(s, "```") || startsWith(s, "~~~")) { if (fence < 0) fence = i; else { end[fence] = std::max(fence, i - 1); fence = -1; } }
                else if (fence < 0 && !s.empty() && s[0] == '#') { size_t k = s.find_first_not_of('#'); if (k != std::string::npos && k <= 6 && s[k] == ' ') level = (int)k; }
            } else {
                level = latexLevel(s);
                if (startsWith(s, "\\begin{")) parts.push_back({i, s.substr(7, s.find('}') - std::min<size_t>(7, s.find('}')))});
                else if (startsWith(s, "\\end{")) {
                    std::string name = s.substr(5, s.find('}') - std::min<size_t>(5, s.find('}')));
                    if (name == "document") close(0);
                    for (size_t k = parts.size(); k--;) if (parts[k].second == name) { end[parts[k].first] = std::max(parts[k].first, i - 1); parts.resize(k); break; }
                }
            }
            if (level >= 0) { close(level); heads.push_back({i, level}); }
            if (!s.empty()) filled = i;
        }
        close(0);
    }

    std::vector<int> regions;
    for (int i = 0; i < n; i++) {
        int m = regionMark(d.line(i));
        if (m > 0) regions.push_back(i);
        if (m < 0 && !regions.empty()) { end[regions.back()] = i; regions.pop_back(); }
    }
    return end;
}
