#include "json.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "text.h"

static const Json kNull;

const Json* Json::find(std::string_view key) const {
    if (type == Object)
        for (auto& m : o)
            if (m.first == key) return &m.second;
    return nullptr;
}
const Json& Json::operator[](std::string_view key) const {
    auto* p = find(key);
    return p ? *p : kNull;
}
Json& Json::set(std::string key, Json v) {
    type = Object;
    for (auto& m : o)
        if (m.first == key) { m.second = std::move(v); return m.second; }
    o.emplace_back(std::move(key), std::move(v));
    return o.back().second;
}
int Json::integer(int def) const {
    if (type != Number || !(n > -2147483648.0 && n < 2147483647.0)) return def;
    return (int)n;
}

namespace {
struct Parser {
    std::string_view t;
    size_t i = 0;
    std::string err;
    int depth = 0;

    bool fail(const std::string& why) {
        if (err.empty()) {
            int line = 1;
            for (size_t k = 0; k < i && k < t.size(); k++) line += t[k] == '\n';
            err = "line " + std::to_string(line) + ": " + why;
        }
        return false;
    }
    void ws() {
        while (i < t.size()) {
            char c = t[i];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') i++;
            else if (c == '/' && i + 1 < t.size() && t[i + 1] == '/') {
                while (i < t.size() && t[i] != '\n') i++;
            } else if (c == '/' && i + 1 < t.size() && t[i + 1] == '*') {
                size_t e = t.find("*/", i + 2);
                i = e == std::string_view::npos ? t.size() : e + 2;
            } else break;
        }
    }
    bool hex4(unsigned& out) {
        if (i + 4 > t.size()) return fail("incomplete \\u escape");
        out = 0;
        for (int k = 0; k < 4; k++) {
            char c = t[i++];
            int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (d < 0) return fail("bad \\u escape");
            out = out * 16 + d;
        }
        return true;
    }
    bool string(std::string& out) {
        i++;
        while (true) {
            size_t st = i;
            while (i < t.size() && t[i] != '"' && t[i] != '\\' && t[i] != '\n') i++;
            out.append(t.substr(st, i - st));
            if (i >= t.size() || t[i] == '\n') return fail("unterminated string");
            if (t[i++] == '"') return true;
            if (i >= t.size()) return fail("unterminated string");
            char c = t[i++];
            switch (c) {
                case 'n': out += '\n'; break;
                case 't': out += '\t'; break;
                case 'r': out += '\r'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case '"': case '\\': case '/': out += c; break;
                case 'u': {
                    unsigned u, lo;
                    if (!hex4(u)) return false;
                    if (u >= 0xD800 && u < 0xDC00 && i + 1 < t.size() && t[i] == '\\' && t[i + 1] == 'u') {
                        i += 2;
                        if (!hex4(lo)) return false;
                        if (lo >= 0xDC00 && lo < 0xE000) u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
                        else u = 0xFFFD;
                    } else if (u >= 0xD800 && u < 0xE000) u = 0xFFFD;
                    appendUtf8(out, u);
                    break;
                }
                default: return fail("unknown escape");
            }
        }
    }
    bool value(Json& out) {
        ws();
        if (i >= t.size()) return fail("unexpected end of file");
        if (depth > 200) return fail("nested too deeply");
        char c = t[i];
        if (c == '{' || c == '[') {
            char close = c == '{' ? '}' : ']';
            out.type = c == '{' ? Json::Object : Json::Array;
            i++; depth++;
            while (true) {
                ws();
                if (i < t.size() && t[i] == close) { i++; break; }
                if (close == '}') {
                    if (i >= t.size() || t[i] != '"') return fail("expected a \"key\"");
                    std::string k;
                    if (!string(k)) return false;
                    ws();
                    if (i >= t.size() || t[i] != ':') return fail("expected ':' after \"" + k + "\"");
                    i++;
                    out.o.emplace_back(std::move(k), Json());
                    if (!value(out.o.back().second)) return false;
                } else {
                    out.a.emplace_back();
                    if (!value(out.a.back())) return false;
                }
                ws();
                if (i < t.size() && t[i] == ',') { i++; continue; }
                if (i < t.size() && t[i] == close) { i++; break; }
                return fail(std::string("expected ',' or '") + close + "'");
            }
            depth--;
            return true;
        }
        if (c == '"') { out.type = Json::String; return string(out.s); }
        auto lit = [&](const char* w) {
            std::string_view v(w);
            if (t.substr(i, v.size()) != v) return false;
            i += v.size();
            return true;
        };
        if (lit("true")) { out = Json(true); return true; }
        if (lit("false")) { out = Json(false); return true; }
        if (lit("null")) { out = Json(); return true; }
        for (auto* w : {"NaN", "Infinity", "-Infinity"}) if (lit(w)) { out = Json(0); out.s = w; return true; }  // as Python writes them
        if (c == '-' || (c >= '0' && c <= '9')) {
            size_t st = i++;
            while (i < t.size() && (isdigit((unsigned char)t[i]) || strchr(".eE+-", t[i]))) i++;
            std::string num(t.substr(st, i - st));
            char* end;
            out = Json(strtod(num.c_str(), &end));
            out.s = num;
            return *end ? fail("bad number") : true;
        }
        return fail(std::string("unexpected '") + c + "'");
    }
};

void quote(const std::string& s, std::string& out) {
    out += '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            default:
                if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); out += b; }
                else out += (char)c;
        }
    }
    out += '"';
}
void write(const Json& j, std::string& out, int indent, int level) {
    auto nl = [&](int l) { if (indent) { out += '\n'; out.append(l * indent, ' '); } };
    switch (j.type) {
        case Json::Null: out += "null"; break;
        case Json::Bool: out += j.b ? "true" : "false"; break;
        case Json::Number: {
            char b[40];
            if (!j.s.empty()) { out += j.s; break; }
            if (j.n == std::floor(j.n) && std::fabs(j.n) < 1e15) snprintf(b, sizeof b, "%lld", (long long)j.n);
            else snprintf(b, sizeof b, "%.12g", j.n);
            out += b;
            break;
        }
        case Json::String: quote(j.s, out); break;
        case Json::Array:
            out += '[';
            for (size_t i = 0; i < j.a.size(); i++) { if (i) out += ','; nl(level + 1); write(j.a[i], out, indent, level + 1); }
            if (!j.a.empty()) nl(level);
            out += ']';
            break;
        case Json::Object:
            out += '{';
            for (size_t i = 0; i < j.o.size(); i++) {
                if (i) out += ',';
                nl(level + 1);
                quote(j.o[i].first, out);
                out += indent ? ": " : ":";
                write(j.o[i].second, out, indent, level + 1);
            }
            if (!j.o.empty()) nl(level);
            out += '}';
            break;
    }
}
}  // namespace

std::string Json::dump(int indent) const {
    std::string out;
    write(*this, out, indent, 0);
    return out;
}
Json Json::parse(std::string_view text, std::string* error) {
    if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    Parser p{};
    p.t = text;
    Json j;
    bool ok = p.value(j);
    if (ok) { p.ws(); if (p.i < text.size()) ok = p.fail("unexpected text after the end"); }
    if (error) *error = p.err;
    return ok ? j : Json();
}
