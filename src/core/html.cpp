#include "html.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <string_view>
#include "text.h"

static char low(char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; }
// what: in small letters
static size_t findTag(const std::string& s, std::string_view what, size_t from = 0) {
    for (size_t i = s.find('<', from); i != s.npos; i = s.find('<', i + 1)) {
        size_t k = 0;
        while (k < what.size() && i + 1 + k < s.size() && low(s[i + 1 + k]) == what[k]) k++;
        if (k < what.size()) continue;
        const char next = i + 1 + k < s.size() ? s[i + 1 + k] : ' ';
        if (!std::isalnum((unsigned char)next) && next != '-') return i;
    }
    return s.npos;
}
static std::string plainValue(std::string v) {  // of an attribute
    for (auto& [from, to] : {std::pair<const char*, const char*>{"&quot;", "\""}, {"&#39;", "'"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&amp;", "&"}})
        for (size_t i = 0; (i = v.find(from, i)) != v.npos; i++) v.replace(i, std::string_view(from).size(), to);
    return v;
}
// Calls f(name, value) for what the tag at i says, and returns where it ends. A value can be a whole video, and is not copied.
template <class F> static size_t readTag(const std::string& s, size_t i, F f) {
    auto space = [&](size_t k) { return std::isspace((unsigned char)s[k]) || s[k] == '/'; };
    i++;
    while (i < s.size() && !space(i) && s[i] != '>') i++;
    while (true) {
        while (i < s.size() && space(i)) i++;
        if (i >= s.size()) return s.size();
        if (s[i] == '>') return i + 1;
        size_t a = i;
        while (i < s.size() && !std::isspace((unsigned char)s[i]) && s[i] != '=' && s[i] != '>' && s[i] != '/') i++;
        std::string name = s.substr(a, i - a);
        std::transform(name.begin(), name.end(), name.begin(), low);
        size_t k = i;
        while (k < s.size() && std::isspace((unsigned char)s[k])) k++;
        std::string_view value;
        if (k < s.size() && s[k] == '=') {
            k++;
            while (k < s.size() && std::isspace((unsigned char)s[k])) k++;
            if (k < s.size() && (s[k] == '"' || s[k] == '\'')) {
                size_t e = std::min(s.find(s[k], k + 1), s.size());
                value = std::string_view(s).substr(k + 1, e - k - 1);
                i = std::min(e + 1, s.size());
            } else {
                i = k;
                while (i < s.size() && !std::isspace((unsigned char)s[i]) && s[i] != '>') i++;
                value = std::string_view(s).substr(k, i - k);
            }
        } else if (i == a) i++;  // a lone sign
        f(name, value);
    }
}
std::optional<HtmlVideo> videoIn(const std::string& html) {
    size_t at = findTag(html, "video");
    if (at == html.npos) return {};
    HtmlVideo v;
    auto source = [&](std::string_view s) {
        if (!v.base64.empty() || !v.source.empty()) return;
        if (s.substr(0, 5) != "data:") { v.source = plainValue(std::string(s)); return; }
        size_t comma = s.find(',');
        if (comma == s.npos) return;
        std::string_view head = s.substr(5, comma - 5);
        if (head.size() < 7 || head.substr(head.size() - 7) != ";base64") return;
        v.type = head.substr(0, head.find(';'));
        v.base64 = s.substr(comma + 1);
    };
    auto size = [](std::string_view s) {
        std::string n(s.substr(0, 20));
        float x = (float)atof(n.c_str());
        return n.find('%') == n.npos && x >= 1 && x < 20000 ? x : 0;
    };
    size_t i = readTag(html, at, [&](const std::string& name, std::string_view value) {
        if (name == "src") source(value);
        else if (name == "width") v.w = size(value);
        else if (name == "height") v.h = size(value);
        else if (name == "loop") v.loop = true;
        else if (name == "autoplay") v.starts = true;
    });
    const size_t end = findTag(html, "/video", i);
    while (v.base64.empty() && v.source.empty() && (i = findTag(html, "source", i)) < end) {
        std::string type;
        i = readTag(html, i, [&](const std::string& name, std::string_view value) {
            if (name == "src") source(value);
            else if (name == "type") type = value.substr(0, std::min<size_t>(value.find(';'), 60));
        });
        if (v.type.empty()) v.type = type;
    }
    if (v.base64.empty() && v.source.empty()) return {};
    return v;
}
std::string withoutTags(const std::string& html) {
    std::string r;
    for (size_t i = 0; i < html.size();) {
        if (html[i] != '<') { r += html[i++]; continue; }
        size_t e = html.find('>', i);
        if (e == html.npos) { r += html[i++]; continue; }
        size_t a = i + 1;
        const bool closes = a < e && html[a] == '/';
        if (closes) a++;
        std::string name;
        while (a < e && name.size() < 10 && std::isalnum((unsigned char)html[a])) name += low(html[a++]);
        i = e + 1;
        if (closes ? name == "tr" || name == "p" || name == "div" : name == "br") r += '\n';
        if (!closes && (name == "script" || name == "style")) {
            size_t k = findTag(html, "/" + name, i);
            i = k == html.npos ? html.size() : std::min(html.find('>', k), html.size() - 1) + 1;
        }
    }
    return trim(r);
}
bool isStandIn(const std::string& text) {
    std::string t = trim(text.substr(0, 400));
    return t.size() > 2 && text.size() < 400 && t[0] == '<' && t.back() == '>' && t.find('\n') == t.npos;
}
bool needsBrowser(const std::string& html, const std::string& text) {
    if (isStandIn(text)) return true;
    for (auto* x : {"script", "video", "audio", "iframe", "canvas", "svg", "img", "object", "embed"}) if (findTag(html, x) != html.npos) return true;
    return false;
}
std::string fileAddress(const std::string& path) {
    std::string r = "file://";
    if (path.empty() || path[0] != '/') r += '/';  // C:/…
    for (unsigned char c : path) {
        if (std::isalnum(c) || (c < 0x80 && std::string_view("/-_.~:").find((char)c) != std::string_view::npos)) { r += (char)c; continue; }
        r += '%';
        r += "0123456789ABCDEF"[c >> 4];
        r += "0123456789ABCDEF"[c & 15];
    }
    return r;
}
std::string browserPage(const std::string& html, const std::string& title, const std::string& folder) {
    const std::string mark = "\xEF\xBB\xBF";  // says that this is UTF-8, whatever else the page says
    if (findTag(html, "html") != html.npos || findTag(html, "!doctype") != html.npos) return mark + html;
    std::string name;
    for (char c : title) name += c == '<' ? "&lt;" : c == '&' ? "&amp;" : std::string(1, c);
    return mark + "<!DOCTYPE html>\n<html><head><meta charset=\"utf-8\"><title>" + name + "</title>" + (folder.empty() ? "" : "<base href=\"" + fileAddress(folder) + "/\">") +
        "</head>\n<body>\n" + html + "\n</body></html>\n";
}
