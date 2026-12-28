#include "snippet.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <map>
#include "text.h"

namespace {
struct Node {
    enum Kind { Text, Stop, Var } kind;
    std::string text;  // or the name of a variable
    int number = 0;
    std::vector<Node> inner;
    bool given = false;  // it brings its own text
};
struct Parser {
    const std::string& s;
    size_t i = 0;
    std::map<int, std::vector<std::string>> choices;

    std::string name() {
        size_t b = i;
        if (i < s.size() && isdigit((unsigned char)s[i])) while (i < s.size() && isdigit((unsigned char)s[i])) i++;
        else while (i < s.size() && (isalnum((unsigned char)s[i]) || s[i] == '_')) i++;
        return s.substr(b, i - b);
    }
    static Node made(const std::string& n) {
        Node x{isdigit((unsigned char)n[0]) ? Node::Stop : Node::Var, n, 0, {}, false};
        if (x.kind == Node::Stop) x.number = std::min(atoi(n.substr(0, 6).c_str()), 9999);
        return x;
    }
    std::vector<Node> parse(bool nested, int depth = 0) {
        std::vector<Node> out;
        std::string text;
        auto flush = [&] { if (!text.empty()) out.push_back({Node::Text, text, 0, {}, false}); text.clear(); };
        while (i < s.size()) {
            char c = s[i];
            if (c == '\\' && i + 1 < s.size() && strchr("$}\\", s[i + 1])) { text += s[i + 1]; i += 2; continue; }
            if (c == '}' && nested) break;
            if (c != '$' || i + 1 >= s.size()) { text += c; i++; continue; }
            size_t start = i;
            bool brace = s[i + 1] == '{';
            i += brace ? 2 : 1;
            std::string n = name();
            if (n.empty()) { text += '$'; i = start + 1; continue; }
            Node x = made(n);
            if (brace) {
                bool ok = false;
                if (i < s.size() && s[i] == '}') { i++; ok = true; }
                else if (i < s.size() && s[i] == ':' && depth < 20) {
                    i++;
                    x.inner = parse(true, depth + 1);
                    x.given = true;
                    ok = i < s.size();
                    i++;
                } else if (i < s.size() && s[i] == '|' && x.kind == Node::Stop) {
                    std::vector<std::string> list(1);
                    for (i++; i < s.size() && s[i] != '|'; i++) {
                        if (s[i] == '\\' && i + 1 < s.size()) list.back() += s[++i];
                        else if (s[i] == ',') list.emplace_back();
                        else list.back() += s[i];
                    }
                    ok = i + 1 < s.size() && s[i + 1] == '}';
                    i += 2;
                    x.inner = {{Node::Text, list[0], 0, {}, false}};
                    x.given = true;
                    if (ok) choices[x.number] = list;
                } else if (i < s.size() && s[i] == '/') {  // a change to the text, which is left out
                    int slashes = 0, open = 0;
                    for (; i < s.size(); i++) {
                        if (s[i] == '\\') { i++; continue; }
                        if (s[i] == '/' && !open) slashes++;
                        if (s[i] == '{') open++;
                        if (s[i] == '}' && open-- == 0) break;
                    }
                    ok = i < s.size() && slashes >= 3;
                    i++;
                }
                if (!ok) { text += '$'; i = start + 1; continue; }
            }
            flush();
            out.push_back(std::move(x));
        }
        flush();
        return out;
    }
};
}

Snippet parseSnippet(const std::string& body, const SnippetVars& vars) {
    Parser p{body, 0, {}};
    auto nodes = p.parse(false);
    std::map<int, const Node*> first;  // what a place that comes again repeats
    auto collect = [&](auto& self, const std::vector<Node>& v) -> void {
        for (auto& n : v) {
            if (n.kind == Node::Stop && n.given && !first.count(n.number)) first[n.number] = &n;
            self(self, n.inner);
        }
    };
    collect(collect, nodes);
    Snippet out;
    bool end = false;
    auto write = [&](auto& self, const std::vector<Node>& v, int depth, bool copy) -> void {
        for (auto& n : v) {
            if (out.text.size() > 1 << 20) return;
            if (n.kind == Node::Text) { out.text += n.text; continue; }
            if (n.kind == Node::Var) {
                auto value = vars ? vars(n.text) : std::nullopt;
                if (value && !value->empty()) out.text += *value;
                else if (n.given) self(self, n.inner, depth, copy);
                else if (!value) out.text += n.text;  // not known: its name, as in VS Code
                continue;
            }
            size_t at = out.stops.size();
            if (!copy) out.stops.push_back({n.number, (int)out.text.size(), 0});
            if (n.given) self(self, n.inner, depth, copy);
            else if (auto f = first.find(n.number); f != first.end() && depth < 8) self(self, f->second->inner, depth + 1, true);
            if (!copy) { out.stops[at].to = (int)out.text.size(); end |= n.number == 0; }
        }
    };
    write(write, nodes, 0, false);
    if (!end) out.stops.push_back({0, (int)out.text.size(), (int)out.text.size()});
    for (auto& [n, list] : p.choices) out.choices.push_back({n, list});
    return out;
}

std::vector<SnippetEntry> readSnippets(const Json& file, const std::string& lang) {
    std::vector<SnippetEntry> out;
    auto text = [](const Json& j, const char* between) {
        if (!j.isArray()) return j.str();
        std::string r;
        for (size_t i = 0; i < j.a.size(); i++) r += (i ? between : "") + j.a[i].str();
        return r;
    };
    for (auto& [name, e] : file.o) {
        if (!e.isObject()) continue;
        if (std::string scope = e["scope"].str(); !scope.empty()) {
            bool mine = false;
            for (auto& l : split(scope, ',')) mine |= trim(l) == lang;
            if (!mine) continue;
        }
        std::string body = text(e["body"], "\n"), detail = text(e["description"], " ");
        if (body.empty()) continue;
        std::vector<std::string> prefixes;
        if (e["prefix"].isArray()) for (auto& p : e["prefix"].a) prefixes.push_back(p.str());
        else prefixes.push_back(e["prefix"].str());
        for (auto& p : prefixes) out.push_back({p, name, detail.empty() ? name : detail, body});
    }
    return out;
}
