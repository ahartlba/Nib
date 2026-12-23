#pragma once
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Small JSON value. The parser also accepts // and /* */ comments and trailing commas,
// so it can read VS Code style settings files.
struct Json {
    enum Type { Null, Bool, Number, String, Array, Object };
    using Members = std::vector<std::pair<std::string, Json>>;

    Type type = Null;
    bool b = false;
    double n = 0;
    std::string s;  // a parsed number keeps its spelling here, so that it is written back unchanged
    std::vector<Json> a;
    Members o;

    Json() = default;
    Json(bool v) : type(Bool), b(v) {}
    Json(int v) : type(Number), n(v) {}
    Json(double v) : type(Number), n(v) {}
    Json(const char* v) : type(String), s(v) {}
    Json(std::string v) : type(String), s(std::move(v)) {}
    static Json array(std::vector<Json> v = {}) { Json j; j.type = Array; j.a = std::move(v); return j; }
    static Json object(Members v = {}) { Json j; j.type = Object; j.o = std::move(v); return j; }

    bool isNull() const { return type == Null; }
    bool isString() const { return type == String; }
    bool isNumber() const { return type == Number; }
    bool isArray() const { return type == Array; }
    bool isObject() const { return type == Object; }

    const Json* find(std::string_view key) const;
    const Json& operator[](std::string_view key) const;  // Null when missing
    Json& set(std::string key, Json v);                  // insert or replace

    std::string str(std::string def = "") const { return type == String ? s : def; }
    double num(double def = 0) const { return type == Number ? n : def; }
    int integer(int def = 0) const;
    bool boolean(bool def = false) const { return type == Bool ? b : def; }

    std::string dump(int indent = 0) const;
    // On failure returns Null and fills error with "line N: reason".
    static Json parse(std::string_view text, std::string* error = nullptr);
};
