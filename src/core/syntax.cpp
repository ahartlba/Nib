#include <set>
#include "syntax.h"
#include <algorithm>
#include <cctype>
#include <cstring>
#include "text.h"

static std::unordered_set<std::string> words(const char* s) {
    std::unordered_set<std::string> r;
    for (auto& w : split(s, ' ')) if (!w.empty()) r.insert(w);
    return r;
}
static std::vector<Lang> makeLangs() {
    std::vector<Lang> v;
    const char* cKw = "auto break case const continue default do else enum extern for goto if inline register restrict return sizeof static struct switch typedef typeof union volatile while _Atomic _Generic _Noreturn _Static_assert static_assert alignas alignof constexpr thread_local";
    const char* cTy = "void char short int long float double signed unsigned bool _Bool size_t ssize_t ptrdiff_t intptr_t uintptr_t int8_t int16_t int32_t int64_t uint8_t uint16_t uint32_t uint64_t wchar_t FILE va_list";
    const char* cCo = "true false NULL nullptr stdin stdout stderr";
    std::string cppKw = std::string(cKw) + " alignas alignof and and_eq asm bitand bitor catch class co_await co_return co_yield compl concept const_cast consteval constexpr constinit decltype delete dynamic_cast explicit export final friend import module mutable namespace new noexcept not not_eq operator or or_eq override private protected public reinterpret_cast requires static_assert static_cast template this thread_local throw try typeid typename using virtual xor xor_eq";
    std::string cppTy = std::string(cTy) + " char8_t char16_t char32_t string string_view vector map set unordered_map unordered_set array pair tuple optional variant unique_ptr shared_ptr weak_ptr function span";
    v.push_back({"plaintext", "Plain Text", Lang::Plain, {"txt", "log"}, {}, {}, {}, "", "", "", 4});
    v.push_back({"cpp", "C++", Lang::CLike, {"cpp", "cc", "cxx", "c++", "hpp", "hh", "hxx", "h", "ipp", "inl", "tpp", "ino"}, words(cppKw.c_str()), words(cppTy.c_str()), words(cCo), "//", "/*", "*/", 4});
    v.push_back({"c", "C", Lang::CLike, {"c"}, words(cKw), words(cTy), words(cCo), "//", "/*", "*/", 4});
    v.push_back({"python", "Python", Lang::Python, {"py", "pyi", "pyw"},
        words("and as assert async await break class continue def del elif else except finally for from global if import in is lambda match case nonlocal not or pass raise return try while with yield type"),
        words("int float str bytes bool list dict set tuple object complex frozenset bytearray type range"),
        words("True False None self cls NotImplemented Ellipsis __name__ __file__"), "#", "", "", 4});
    v.push_back({"commonlisp", "Common Lisp", Lang::Lisp, {"lisp", "lsp", "cl", "asd", "asdf"},
        words("defun defmacro defvar defparameter defconstant defclass defstruct defgeneric defmethod defpackage deftype defsetf define-condition define-compiler-macro define-modify-macro define-symbol-macro in-package let let* flet labels macrolet symbol-macrolet lambda if when unless cond case ecase ccase typecase etypecase ctypecase and or not progn prog1 prog2 prog prog* block return return-from tagbody go loop do do* dolist dotimes do-symbols setf setq psetf psetq incf decf push pop pushnew multiple-value-bind multiple-value-call multiple-value-setq multiple-value-list destructuring-bind values declare declaim proclaim eval-when quote function funcall apply handler-case handler-bind restart-case restart-bind ignore-errors unwind-protect catch throw with-open-file with-output-to-string with-input-from-string with-slots with-accessors with-hash-table-iterator the locally load-time-value assert check-type error warn signal use-package require export import"),
        {}, words("t nil pi"), ";;", "#|", "|#", 2});
    v.push_back({"json", "JSON", Lang::JsonF, {"json", "jsonc", "webmanifest", "clangd-json", "ipynb"}, {}, {}, words("true false null"), "//", "/*", "*/", 2});
    v.push_back({"javascript", "JavaScript", Lang::CLike, {"js", "mjs", "cjs", "jsx"}, words("async await break case catch class const continue debugger default delete do else export extends finally for from function get if import in instanceof let new of return set static super switch this throw try typeof var void while with yield"), words("Array Boolean Date Error Map Number Object Promise RegExp Set String Symbol"), words("true false null undefined NaN Infinity"), "//", "/*", "*/", 2});
    v.push_back({"typescript", "TypeScript", Lang::CLike, {"ts", "tsx", "mts"}, words("abstract as async await break case catch class const continue declare default delete do else enum export extends finally for from function get if implements import in instanceof interface keyof let namespace new of private protected public readonly return satisfies set static super switch this throw try type typeof var void while yield"), words("any bigint boolean never number object string symbol unknown void Array Map Promise Record Set"), words("true false null undefined NaN Infinity"), "//", "/*", "*/", 2});
    v.push_back({"rust", "Rust", Lang::CLike, {"rs"}, words("as async await break const continue crate dyn else enum extern fn for if impl in let loop match mod move mut pub ref return self static struct super trait type union unsafe use where while"), words("bool char f32 f64 i8 i16 i32 i64 i128 isize str u8 u16 u32 u64 u128 usize Box Option Result Self String Vec"), words("true false None Some Ok Err"), "//", "/*", "*/", 4});
    v.push_back({"go", "Go", Lang::CLike, {"go"}, words("break case chan const continue default defer else fallthrough for func go goto if import interface map package range return select struct switch type var"), words("bool byte complex64 complex128 error float32 float64 int int8 int16 int32 int64 rune string uint uint8 uint16 uint32 uint64 uintptr any"), words("true false nil iota"), "//", "/*", "*/", 4});
    v.push_back({"java", "Java", Lang::CLike, {"java", "kt", "swift", "cs"}, words("abstract assert break case catch class const continue default do else enum extends final finally for func fun guard if implements import in instanceof interface internal let native new override package private protected public return static super switch synchronized this throw throws try val var void volatile where while"), words("boolean byte char double float int long short String Object Int Bool Double Float"), words("true false null nil self"), "//", "/*", "*/", 4});
    v.push_back({"shellscript", "Shell", Lang::Hash, {"sh", "bash", "zsh", "zshrc", "bashrc", "profile"}, words("if then else elif fi for while until do done case esac in function select return exit local export readonly declare set unset source alias"), {}, words("true false"), "#", "", "", 2});
    v.push_back({"cmake", "CMake", Lang::Hash, {"cmake"}, words("if else elseif endif foreach endforeach while endwhile function endfunction macro endmacro set include project add_executable add_library add_subdirectory target_link_libraries target_include_directories target_compile_options target_compile_definitions find_package cmake_minimum_required install option message"), {}, words("ON OFF TRUE FALSE PUBLIC PRIVATE INTERFACE REQUIRED"), "#", "", "", 4});
    v.push_back({"makefile", "Makefile", Lang::Hash, {"mk", "make"}, words("ifeq ifneq ifdef ifndef else endif include define endef export"), {}, {}, "#", "", "", 4});
    v.push_back({"yaml", "YAML", Lang::Hash, {"yml", "yaml"}, {}, {}, words("true false null yes no"), "#", "", "", 2});
    v.push_back({"toml", "TOML", Lang::Hash, {"toml", "ini", "cfg", "conf", "gitignore", "gitconfig"}, {}, {}, words("true false"), "#", "", "", 4});
    v.push_back({"markdown", "Markdown", Lang::Markdown, {"md", "markdown"}, {}, {}, {}, "", "<!--", "-->", 2});
    v.push_back({"latex", "LaTeX", Lang::Tex, {"tex", "ltx", "sty", "cls", "tikz"},
        words("documentclass usepackage RequirePackage ProvidesPackage ProvidesClass LoadClass newcommand renewcommand providecommand DeclareMathOperator DeclareRobustCommand NewDocumentCommand RenewDocumentCommand newenvironment renewenvironment newtheorem newif def edef gdef let input include includeonly begin end part chapter section subsection subsubsection paragraph subparagraph bibliography bibliographystyle addbibresource printbibliography makeatletter makeatother item maketitle tableofcontents appendix"),
        {}, {}, "%", "", "", 2});
    v.push_back({"bibtex", "BibTeX", Lang::Bib, {"bib"}, {}, {}, {}, "%", "", "", 2});
    return v;
}
const std::vector<Lang>& allLangs() { static const auto v = makeLangs(); return v; }
const Lang* plainLang() { return &allLangs()[0]; }
const Lang* langById(std::string_view id) {
    for (auto& l : allLangs()) if (l.id == id) return &l;
    return nullptr;
}
const Lang* langForFile(const std::string& path, std::string_view first) {
    std::string name = path.substr(path.rfind('/') + 1);
    if (name == "CMakeLists.txt") return langById("cmake");
    if (name == "Makefile" || name == "makefile" || name == "GNUmakefile") return langById("makefile");
    if (name == ".sbclrc") return langById("commonlisp");
    if (name == ".clangd" || name == ".clang-format" || name == ".clang-tidy") return langById("yaml");
    size_t dot = name.rfind('.');
    if (dot != std::string::npos) {
        std::string ext = lower(name.substr(dot + 1));
        for (auto& l : allLangs()) for (auto& e : l.extensions) if (e == ext) return &l;
    }
    if (startsWith(first, "#!")) {
        if (first.find("python") != first.npos) return langById("python");
        if (first.find("sbcl") != first.npos) return langById("commonlisp");
        if (first.find("sh") != first.npos) return langById("shellscript");
    }
    return plainLang();
}

// Exit states. The low byte is the mode, the rest carries data.
namespace {
enum Mode { Normal = 0, Block = 1, RawString = 2, Triple = 3, LispString = 4, PreprocCont = 5, Fence = 6, LineCont = 7, Template = 8, Dollar = 9, Dollars = 10, Bracketed = 11, Parens = 12, MathEnv = 13, Verbatim = 14, BibBrace = 15, BibQuote = 16, FString = 17 };

// Raw string delimiters seen so far. Plugins colour text on their own thread, with states of their own.
std::vector<std::string>& delims() { static thread_local std::vector<std::string> d; return d; }
int delimIndex(const std::string& s) {
    auto& d = delims();
    for (size_t i = 0; i < d.size(); i++) if (d[i] == s) return (int)i;
    d.push_back(s);
    return (int)d.size() - 1;
}

struct Lexer {
    const Lang& L;
    std::string_view s;
    std::vector<Token>* out;
    size_t i = 0;

    void emit(size_t b, size_t e, Tok k) {
        if (!out || e <= b) return;
        if (!out->empty() && k != Tok::Bracket && out->back().kind == k && out->back().start + out->back().len == (int)b) out->back().len += int(e - b);
        else out->push_back({(int)b, int(e - b), k});
    }
    char at(size_t k) const { return k < s.size() ? s[k] : 0; }
    static bool ident(unsigned char c) { return isalnum(c) || c == '_' || c == '$' || c >= 0x80; }

    // Consumes up to the closing quote. Returns false if the line ended first.
    bool quoted(char q, bool escapes = true) {
        while (i < s.size()) {
            if (escapes && s[i] == '\\') { i += 2; continue; }
            if (s[i++] == q) { return true; }
        }
        i = s.size();
        return false;
    }
    void number() {
        size_t b = i;
        while (i < s.size() && (isalnum((unsigned char)s[i]) || s[i] == '.' || s[i] == '_' || (s[i] == '\'' && isalnum((unsigned char)at(i + 1))) ||
                                ((s[i] == '+' || s[i] == '-') && strchr("eEpP", s[i - 1]) && i > b && !(at(b + 1) == 'x' && strchr("eE", s[i - 1])))))
            i++;
        emit(b, i, Tok::Number);
    }
    void punct() {
        char c = s[i];
        emit(i, i + 1, strchr("()[]{}", c) ? Tok::Bracket : strchr("+-*/%=<>!&|^~?", c) ? Tok::Operator : Tok::Text);
        i++;
    }
    bool blockComment(int& depth, bool nest) {
        size_t b = i;
        while (i < s.size()) {
            if (s.substr(i, L.blockClose.size()) == L.blockClose) {
                i += L.blockClose.size();
                if (--depth == 0) { emit(b, i, Tok::Comment); return true; }
            } else if (nest && s.substr(i, L.blockOpen.size()) == L.blockOpen) { depth++; i += L.blockOpen.size(); }
            else i++;
        }
        emit(b, i, Tok::Comment);
        return false;
    }

    int clike(int st) {
        int mode = st & 255, data = st >> 8;
        bool c = L.id == "c" || L.id == "cpp", js = L.id == "javascript" || L.id == "typescript";
        bool pre = mode == PreprocCont;
        if (mode == Block) {
            int d = 1;
            if (!blockComment(d, false)) return st;
            pre = data;
        } else if (mode == RawString) {
            std::string close = ")" + delims()[data] + "\"";
            size_t e = s.find(close);
            if (e == s.npos) { emit(0, s.size(), Tok::String); return st; }
            i = e + close.size();
            emit(0, i, Tok::String);
        } else if (mode == Template) {
            if (!quoted('`')) { emit(0, s.size(), Tok::String); return st; }
            emit(0, i, Tok::String);
        } else if (mode == LineCont) {
            emit(0, s.size(), Tok::Comment);
            return endsWith(s, "\\") ? st : 0;
        }
        bool first = i == 0 && !pre;
        bool include = false;
        while (i < s.size()) {
            char ch = s[i];
            if (ch == ' ' || ch == '\t') { i++; continue; }
            if (ch == '/' && at(i + 1) == '/') { emit(i, s.size(), Tok::Comment); return c && endsWith(s, "\\") ? LineCont : 0; }
            if (ch == '/' && at(i + 1) == '*') {
                size_t e = s.find("*/", i + 2);
                emit(i, e == s.npos ? s.size() : e + 2, Tok::Comment);
                if (e == s.npos) return Block | (pre ? 256 : 0);
                i = e + 2;
                continue;
            }
            if (first && ch == '#' && c) {
                size_t b = i++;
                while (at(i) == ' ') i++;
                size_t w = i;
                while (ident(at(i)) && i < s.size()) i++;
                auto word = s.substr(w, i - w);
                include = word == "include" || word == "import" || word == "embed";
                emit(b, i, Tok::Preproc);
                pre = true; first = false;
                continue;
            }
            first = false;
            if (include && ch == '<') {
                size_t b = i;
                quoted('>', false);
                emit(b, i, Tok::String);
                continue;
            }
            if (ch == '"' || ch == '\'' || (js && ch == '`')) {
                if (ch == '\'' && L.id == "rust" && at(i + 1) != '\\' && at(i + 2) != '\'') { i++; continue; }  // lifetime
                size_t b = i++;
                bool closed = quoted(ch);
                emit(b, i, Tok::String);
                if (!closed && ch == '`') return Template;
                continue;
            }
            if (isdigit((unsigned char)ch) || (ch == '.' && isdigit((unsigned char)at(i + 1)))) { number(); continue; }
            if (ident(ch) || ch == '@') {
                size_t b = i++;
                while (i < s.size() && ident(s[i])) i++;
                std::string w(s.substr(b, i - b));
                if (c && at(i) == '"' && (w == "R" || w == "u8R" || w == "LR" || w == "uR" || w == "UR")) {
                    size_t p = s.find('(', i);
                    if (p != s.npos) {
                        std::string d(s.substr(i + 1, p - i - 1)), close = ")" + d + "\"";
                        size_t e = s.find(close, p);
                        if (e == s.npos) { emit(b, s.size(), Tok::String); i = s.size(); return RawString | delimIndex(d) << 8; }
                        i = e + close.size();
                        emit(b, i, Tok::String);
                        continue;
                    }
                }
                size_t n = i;
                while (at(n) == ' ') n++;
                Tok k = Tok::Text;
                if (ch == '@') k = Tok::Preproc;
                else if (L.keywords.count(w)) k = Tok::Keyword;
                else if (L.constants.count(w)) k = Tok::Constant;
                else if (L.types.count(w)) {
                    // Types that are part of the language, unlike those of its library.
                    static const std::set<std::string> basic = {"void", "char", "short", "int", "long", "float", "double", "signed", "unsigned", "bool", "_Bool", "wchar_t", "char8_t", "char16_t", "char32_t"};
                    k = (L.id == "cpp" || L.id == "c") && basic.count(w) ? Tok::Builtin : Tok::Type;
                } else if (at(n) == '(' || (L.id == "rust" && at(n) == '!')) k = Tok::Function;
                else if (isupper((unsigned char)w[0])) {
                    bool caps = w.size() > 1;
                    for (char x : w) caps &= !islower((unsigned char)x);
                    k = caps ? Tok::Constant : Tok::Type;
                } else if (at(i) == ':' && at(i + 1) == ':') k = Tok::Type;
                emit(b, i, k);
                continue;
            }
            punct();
        }
        return pre && endsWith(s, "\\") ? PreprocCont : 0;
    }

    int python(int st) {
        if ((st & 255) == Triple) {
            char q = st >> 8 & 255; bool raw = st >> 16;
            if (!triple(q, raw)) { emit(0, s.size(), Tok::String); return st; }
            emit(0, i, Tok::String);
        } else if ((st & 255) == FString) {
            fstring(st >> 8 & 1 ? '"' : '\'', true, st >> 9 & 1, st >> 10 & 3, st >> 12 & 63, st >> 18 & 63);
            if (exit) return exit;
        }
        std::string prev;
        while (i < s.size() && !exit) token(prev);
        return exit;
    }
    int nested = 0;  // f-strings in f-strings
    int exit = 0;  // the state after the line, when it ends inside something
    void token(std::string& prev) {
        char ch = s[i];
        if (ch == ' ' || ch == '\t') { i++; return; }
        if (ch == '#') { emit(i, s.size(), Tok::Comment); i = s.size(); return; }
        size_t p = i;
        while (p < i + 2 && isalpha((unsigned char)at(p)) && strchr("rRbBuUfFtT", at(p))) p++;
        if (at(p) == '"' || at(p) == '\'') {
            size_t b = i;
            bool raw = false, code = false;
            for (size_t k = i; k < p; k++) { raw |= s[k] == 'r' || s[k] == 'R'; code |= strchr("fFtT", s[k]) != nullptr; }
            char q = s[p];
            prev.clear();
            if (code && nested < 16) {
                bool three = at(p + 1) == q && at(p + 2) == q;
                i = p + (three ? 3 : 1);
                emit(b, i, Tok::String);
                nested++;
                fstring(q, three, raw);
                nested--;
                return;
            }
            if (at(p + 1) == q && at(p + 2) == q) {
                i = p + 3;
                bool ok = triple(q, raw);
                emit(b, i, Tok::String);
                if (!ok) exit = Triple | (unsigned char)q << 8 | (int)raw << 16;
            } else { i = p + 1; quoted(q); emit(b, i, Tok::String); }
            return;
        }
        if (isdigit((unsigned char)ch) || (ch == '.' && isdigit((unsigned char)at(i + 1)))) { number(); return; }
        if (ch == '@' && s.find_first_not_of(" \t") == i) {
            size_t b = i++;
            while (i < s.size() && (ident(s[i]) || s[i] == '.')) i++;
            emit(b, i, Tok::Preproc);
            return;
        }
        if (ident(ch)) {
            size_t b = i;
            while (i < s.size() && ident(s[i])) i++;
            std::string w(s.substr(b, i - b));
            bool attr = b && s[b - 1] == '.';
            Tok k = Tok::Text;
            bool soft = w == "match" || w == "case" || w == "type";
            if (!attr && L.keywords.count(w) && !(soft && (s.find_first_not_of(" \t") != b || at(i) != ' ' || at(i + 1) == '='))) k = Tok::Keyword;
            else if (!attr && L.constants.count(w)) k = Tok::Constant;
            else if (prev == "def") k = Tok::Function;
            else if (prev == "class") k = Tok::Type;
            else if (!attr && L.types.count(w)) k = Tok::Type;
            else if (at(i) == '(') k = isupper((unsigned char)w[0]) ? Tok::Type : Tok::Function;
            else if (isupper((unsigned char)w[0])) {
                bool caps = w.size() > 1;
                for (char x : w) caps &= !islower((unsigned char)x);
                k = caps ? Tok::Constant : Tok::Type;
            }
            emit(b, i, k);
            prev = w;
            return;
        }
        punct();
    }
    // The rest of an f-string or t-string. What is in braces is code, up to a colon and the format after it,
    // which can have braces again. level: 0 text, 1 code, 2 format, 3 code in the format; deep: open brackets there.
    void fstring(char q, bool three, bool raw, int level = 0, int first = 0, int second = 0) {
        int deep[4] = {0, first, 0, second};
        std::string prev;
        auto ends = [&](size_t k) { return at(k) == q && (!three || (at(k + 1) == q && at(k + 2) == q)); };
        auto close = [&] { emit(i, i + (three ? 3 : 1), Tok::String); i += three ? 3 : 1; };
        while (i < s.size()) {
            char ch = s[i];
            if (level == 0 || level == 2) {
                if (ends(i)) return close();
                if (ch == '\\') {
                    size_t b = i++;
                    if (!raw && at(i) == 'N' && at(i + 1) == '{') { size_t e = s.find('}', i); i = e == s.npos ? s.size() : e + 1; }
                    else if (at(i) != '{' && at(i) != '}') i = std::min(i + 1, s.size());
                    emit(b, i, Tok::String);
                } else if (!level && (ch == '{' || ch == '}') && at(i + 1) == ch) { emit(i, i + 2, Tok::String); i += 2; }
                else if (ch == '{') { emit(i, i + 1, Tok::Bracket); i++; deep[++level] = 0; prev.clear(); }
                else if (ch == '}' && level) { emit(i, i + 1, Tok::Bracket); i++; level = 0; }
                else { emit(i, i + 1, Tok::String); i++; }
                continue;
            }
            int& d = deep[level];
            if (ch == '}' && !d) { emit(i, i + 1, Tok::Bracket); i++; level--; continue; }
            if (ch == ':' && !d && level == 1) { punct(); level = 2; continue; }
            if (ch == '!' && !d && isalpha((unsigned char)at(i + 1)) && (at(i + 2) == '}' || at(i + 2) == ':')) { emit(i, i + 2, Tok::Operator); i += 2; continue; }
            if (strchr("([{", ch)) d = std::min(d + 1, 63); else if (strchr(")]}", ch)) d = std::max(d - 1, 0);
            size_t p = i;
            while (p < i + 2 && isalpha((unsigned char)at(p)) && strchr("rRbBuUfFtT", at(p))) p++;
            if ((at(p) == '"' || at(p) == '\'') && !(p > i && i && ident(s[i - 1]))) {
                // The quote of the string itself can be used again since Python 3.12. Without the rest of the braces it is the end.
                size_t e = s.find(at(p), p + 1), z = e == s.npos ? e : s.find('}', e);
                bool inner = three ? !ends(p) : at(p) != q || (z != s.npos && s.find(q, z) != s.npos);
                if (!inner && p == i) return close();
                if (!inner) { emit(i, p, Tok::Text); i = p; continue; }
                if (e == s.npos) { emit(i, p + 1, Tok::String); i = p + 1; continue; }
            } else if (ch == '#') { punct(); continue; }
            token(prev);
            exit = 0;
        }
        if (three) exit = FString | (q == '"') << 8 | (int)raw << 9 | level << 10 | deep[1] << 12 | deep[3] << 18;
    }
    bool triple(char q, bool) {
        while (i < s.size()) {
            if (s[i] == '\\') { i += 2; continue; }
            if (s[i] == q && at(i + 1) == q && at(i + 2) == q) { i += 3; return true; }
            i++;
        }
        i = s.size();
        return false;
    }

    int lisp(int st) {
        int mode = st & 255;
        if (mode == Block) {
            int d = st >> 8;
            if (!blockComment(d, true)) return Block | d << 8;
        } else if (mode == LispString) {
            bool ok = quoted('"');
            emit(0, i, Tok::String);
            if (!ok) return st;
        }
        std::string prev, before;
        bool head = false;
        int depth = 0, plain = 0;  // inside a parameter or binding list, where a symbol after ( is no call
        while (i < s.size()) {
            char ch = s[i];
            if (ch == ' ' || ch == '\t') { i++; continue; }
            if (ch == ';') { emit(i, s.size(), Tok::Comment); return 0; }
            if (ch == '#' && at(i + 1) == '|') {
                int d = 0;
                if (!blockCommentFrom(d)) return Block | d << 8;
                continue;
            }
            if (ch == '#' && at(i + 1) == '\\') {
                size_t b = i;
                i += 2;
                if (i < s.size()) i = nextGrapheme(s, i);
                while (i < s.size() && (isalnum((unsigned char)s[i]) || s[i] == '-' || s[i] == '_')) i++;
                emit(b, i, Tok::String);
                continue;
            }
            if (ch == '"') {
                size_t b = i++;
                bool ok = quoted('"');
                emit(b, i, Tok::String);
                if (!ok) return LispString;
                head = false;
                continue;
            }
            if (ch == '(' || ch == ')') {
                emit(i, i + 1, Tok::Bracket);
                i++;
                static const std::set<std::string> binders = {"let", "let*", "do", "do*", "prog", "prog*", "symbol-macrolet"};
                bool list = !head && (prev == "lambda" || before == "defun" || before == "defmacro" || before == "defmethod" || before == "defgeneric" || before == "deftype" || binders.count(prev));
                depth += ch == '(' ? 1 : -1;
                if (ch == '(' && !plain && list) plain = depth;
                else if (ch == ')' && depth < plain) plain = 0;
                // In ((x (f 1))) the value is a call again.
                head = ch == '(' && (!plain || depth > plain + 1);
                if (ch == '(' && plain) before = prev = "(";
                continue;
            }
            if (strchr("'`,@", ch)) { emit(i, i + 1, Tok::Operator); i++; continue; }
            size_t b = i;
            while (i < s.size() && !strchr(" \t();\"'`,", s[i])) {
                if (s[i] == '\\') i++;
                else if (s[i] == '|') { i++; quoted('|'); continue; }
                i++;
            }
            i = std::min(std::max(i, b + 1), s.size());
            std::string w = lower(s.substr(b, i - b));
            Tok k = Tok::Text;
            bool num = isdigit((unsigned char)w[0]) || ((w[0] == '-' || w[0] == '+' || w[0] == '.') && w.size() > 1 && isdigit((unsigned char)w[1]));
            if (num) k = Tok::Number;
            else if (w[0] == ':' || w[0] == '&') k = Tok::Constant;
            else if (startsWith(w, "#")) k = Tok::Preproc;
            else if (L.constants.count(w)) k = Tok::Constant;
            else if (head && (L.keywords.count(w) || startsWith(w, "def") || startsWith(w, "with-"))) k = Tok::Keyword;
            else if (prev == "defclass" || prev == "defstruct" || prev == "deftype" || prev == "define-condition" || prev == "defpackage" || prev == "in-package") k = Tok::Type;
            else if (startsWith(prev, "def")) k = Tok::Function;
            else if (head) k = Tok::Function;
            else if (w.size() > 2 && w[0] == '*' && w.back() == '*') k = Tok::Type;
            emit(b, i, k);
            before = prev;
            prev = w;
            head = false;
        }
        return 0;
    }
    bool blockCommentFrom(int& depth) {
        size_t b = i;
        i += 2;
        depth = 1;
        while (i < s.size()) {
            if (s[i] == '|' && at(i + 1) == '#') { i += 2; if (--depth == 0) { emit(b, i, Tok::Comment); return true; } }
            else if (s[i] == '#' && at(i + 1) == '|') { i += 2; depth++; }
            else i++;
        }
        emit(b, s.size(), Tok::Comment);
        return false;
    }

    int json(int st) {
        if (st == Block) { int d = 1; if (!blockComment(d, false)) return Block; }
        while (i < s.size()) {
            char ch = s[i];
            if (ch == '/' && at(i + 1) == '/') { emit(i, s.size(), Tok::Comment); return 0; }
            if (ch == '/' && at(i + 1) == '*') {
                size_t e = s.find("*/", i + 2);
                emit(i, e == s.npos ? s.size() : e + 2, Tok::Comment);
                if (e == s.npos) return Block;
                i = e + 2;
            } else if (ch == '"') {
                size_t b = i++;
                quoted('"');
                size_t n = i;
                while (at(n) == ' ') n++;
                emit(b, i, at(n) == ':' ? Tok::Key : Tok::String);
            } else if (isdigit((unsigned char)ch)) number();
            else if (isalpha((unsigned char)ch)) {
                size_t b = i;
                while (i < s.size() && ident(s[i])) i++;
                emit(b, i, Tok::Constant);
            } else if (ch == ' ' || ch == '\t') i++;
            else punct();
        }
        return 0;
    }

    // LaTeX: the state says which kind of math or verbatim text a line starts in.
    static bool mathEnv(std::string n) {
        static const std::set<std::string> m = {"math", "displaymath", "equation", "align", "alignat", "flalign", "gather", "multline", "eqnarray"};
        if (!n.empty() && n.back() == '*') n.pop_back();
        return m.count(n);
    }
    static bool verbatimEnv(std::string n) {
        static const std::set<std::string> m = {"verbatim", "Verbatim", "lstlisting", "minted"};
        if (!n.empty() && n.back() == '*') n.pop_back();
        return m.count(n);
    }
    int tex(int st) {
        while (i < s.size()) {
            if (st == Verbatim) {
                size_t e = i;
                while ((e = s.find("\\end{", e)) != s.npos) {
                    size_t z = s.find('}', e);
                    if (z != s.npos && verbatimEnv(std::string(s.substr(e + 5, z - e - 5)))) break;
                    e += 5;
                }
                if (e == s.npos) { emit(i, s.size(), Tok::String); return st; }
                emit(i, e, Tok::String);
                i = e;
                st = 0;
            }
            char ch = s[i];
            if (ch == '%') { emit(i, s.size(), Tok::Comment); return st; }
            if (ch == '$') {
                size_t n = at(i + 1) == '$' && st != Dollar ? 2 : 1;
                emit(i, i + n, Tok::Constant);
                i += n;
                st = st == Dollar || st == Dollars ? 0 : st ? st : n == 2 ? Dollars : Dollar;
                continue;
            }
            if (ch == '\\') {
                size_t b = i++;
                char c = at(i);
                if (!isalpha((unsigned char)c) && c != '@') {
                    if (i < s.size()) i++;
                    bool delim = c && strchr("[]()", c);
                    if (c == '[' && !st) st = Bracketed; else if (c == '(' && !st) st = Parens;
                    else if ((c == ']' && st == Bracketed) || (c == ')' && st == Parens)) st = 0;
                    emit(b, i, delim ? Tok::Constant : Tok::Operator);
                    continue;
                }
                while (isalpha((unsigned char)at(i)) || at(i) == '@') i++;
                std::string w(s.substr(b + 1, i - b - 1));
                if (at(i) == '*') i++;
                if (w == "verb" || w == "lstinline") {
                    emit(b, i, Tok::Function);
                    size_t e = i < s.size() ? s.find(s[i] == '{' ? '}' : s[i], i + 1) : s.npos;
                    if (e != s.npos) { emit(i, e + 1, Tok::String); i = e + 1; }
                    continue;
                }
                emit(b, i, L.keywords.count(w) ? Tok::Keyword : st ? Tok::Constant : Tok::Function);
                if (w == "begin" || w == "end") {
                    size_t e = at(i) == '{' ? s.find('}', i) : s.npos;
                    if (e == s.npos) continue;
                    std::string n(s.substr(i + 1, e - i - 1));
                    emit(i, i + 1, Tok::Bracket); emit(i + 1, e, Tok::Type); emit(e, e + 1, Tok::Bracket);
                    i = e + 1;
                    if (w == "begin" && verbatimEnv(n)) st = Verbatim;
                    else if (mathEnv(n)) st = w == "begin" ? MathEnv : 0;
                    continue;
                }
                // Names rather than prose: labels, citations, files and packages.
                static const std::set<std::string> named = {"label", "input", "include", "includeonly", "includegraphics", "usepackage", "RequirePackage", "documentclass", "LoadClass", "bibliography", "bibliographystyle", "addbibresource", "url", "href", "nocite"};
                if (named.count(w) || w.find("cite") != w.npos || endsWith(w, "ref") || endsWith(w, "Ref")) {
                    while (at(i) == '[') {
                        size_t e = s.find(']', i);
                        if (e == s.npos) break;
                        emit(i, e + 1, Tok::Text);
                        i = e + 1;
                    }
                    if (at(i) == '{') {
                        emit(i, i + 1, Tok::Bracket);
                        size_t e = std::min(s.find('}', ++i), s.size());
                        emit(i, e, Tok::String);
                        i = e;
                    }
                }
                continue;
            }
            if (ch == '{' || ch == '}') { emit(i, i + 1, Tok::Bracket); i++; continue; }
            if (ch == '#' && (isdigit((unsigned char)at(i + 1)) || at(i + 1) == '#')) { size_t b = i; while (at(i) == '#') i++; while (isdigit((unsigned char)at(i))) i++; emit(b, i, Tok::Constant); continue; }
            if (ch == '&' || ch == '~' || (st && strchr("^_=+-*/<>|", ch))) { emit(i, i + 1, Tok::Operator); i++; continue; }
            if (st && isdigit((unsigned char)ch)) { size_t b = i; while (isdigit((unsigned char)at(i)) || (at(i) == '.' && isdigit((unsigned char)at(i + 1)))) i++; emit(b, i, Tok::Number); continue; }
            i++;
        }
        return st;
    }
    // BibTeX: the state counts braces inside a value.
    int bib(int st) {
        int mode = st & 255, depth = st >> 8;
        size_t f = s.find_first_not_of(" \t");
        if (!mode && at(f) == '%') { emit(f, s.size(), Tok::Comment); return 0; }
        while (i < s.size()) {
            if (mode) {
                size_t b = i;
                while (i < s.size()) {
                    char c = s[i++];
                    if (c == '\\') { i = std::min(i + 1, s.size()); continue; }
                    if (c == '{') depth++;
                    else if (c == '}' && --depth <= 0 && mode == BibBrace) { mode = 0; break; }
                    else if (c == '"' && mode == BibQuote && depth <= 0) { mode = 0; break; }
                }
                emit(b, i, Tok::String);
                if (!mode) depth = 0;
                continue;
            }
            char ch = s[i];
            if (ch == '@') {
                size_t b = i++;
                while (isalpha((unsigned char)at(i))) i++;
                emit(b, i, Tok::Keyword);
                size_t o = s.find_first_of("{(", i);
                if (o == s.npos) continue;
                emit(o, o + 1, Tok::Bracket);
                i = o + 1;
                size_t e = s.find(',', i);
                if (e != s.npos && s.substr(i, e - i).find('=') == s.npos) { emit(i, e, Tok::Function); i = e; }
                continue;
            }
            if (isalpha((unsigned char)ch)) {
                size_t b = i;
                while (isalnum((unsigned char)at(i)) || (at(i) && strchr("-_:", at(i)))) i++;
                size_t n = s.find_first_not_of(" \t", i);
                emit(b, i, at(n) == '=' ? Tok::Key : Tok::Constant);
                continue;
            }
            if (isdigit((unsigned char)ch)) { size_t b = i; while (isdigit((unsigned char)at(i))) i++; emit(b, i, Tok::Number); continue; }
            if (ch == '=' || ch == '#') { emit(i, i + 1, Tok::Operator); i++; if (ch == '=') { size_t n = s.find_first_not_of(" \t", i); if (at(n) == '{') { i = n; mode = BibBrace; } } continue; }
            if (ch == '"') { size_t b = i++; emit(b, i, Tok::String); mode = BibQuote; depth = 0; continue; }
            if (strchr("{}()", ch)) { emit(i, i + 1, Tok::Bracket); i++; continue; }
            i++;
        }
        return mode ? mode | std::max(0, depth) << 8 : 0;
    }
    int hash() {
        bool yaml = L.id == "yaml", toml = L.id == "toml", sh = L.id == "shellscript";
        size_t first = s.find_first_not_of(" \t");
        if ((toml && at(first) == '[')) { emit(first, s.size(), Tok::Type); return 0; }
        if (yaml || toml) {
            size_t k = first;
            while (k < s.size() && (at(k) == '-' || at(k) == ' ')) k++;
            size_t e = s.find(yaml ? ':' : '=', k);
            if (e != s.npos && at(k) != '#' && at(k) != '"' && s.substr(k, e - k).find('#') == s.npos) { emit(k, e, Tok::Key); i = e; }
        }
        while (i < s.size()) {
            char ch = s[i];
            if (ch == '#' && (i == 0 || isspace((unsigned char)s[i - 1]) || !sh)) { emit(i, s.size(), Tok::Comment); return 0; }
            if (ch == '"' || (ch == '\'' && (sh || i == 0 || !isalnum((unsigned char)s[i - 1])))) { size_t b = i++; quoted(ch, ch == '"'); emit(b, i, Tok::String); continue; }
            if (ch == '$') {
                size_t b = i++;
                if (at(i) == '{' || (at(i) == '(' && !sh)) { char c = at(i) == '{' ? '}' : ')'; quoted(c); }
                else while (i < s.size() && ident(s[i])) i++;
                emit(b, i, Tok::Constant);
                continue;
            }
            if (isdigit((unsigned char)ch)) { number(); continue; }
            if (ident(ch)) {
                size_t b = i;
                while (i < s.size() && (ident(s[i]) || s[i] == '-')) i++;
                std::string w(s.substr(b, i - b));
                Tok k = L.keywords.count(w) ? Tok::Keyword : L.constants.count(w) ? Tok::Constant
                        : (L.id == "cmake" && at(i) == '(') || (sh && b == first) ? Tok::Function : Tok::Text;
                emit(b, i, k);
                continue;
            }
            if (ch == ' ' || ch == '\t') { i++; continue; }
            punct();
        }
        return 0;
    }

    int markdown(int st) {
        if (startsWith(s, "```") || startsWith(s, "~~~")) { emit(0, s.size(), Tok::Preproc); return st == Fence ? 0 : Fence; }
        if (st == Fence) { emit(0, s.size(), Tok::String); return st; }
        if (startsWith(s, "#")) { emit(0, s.size(), Tok::Keyword); return 0; }
        if (startsWith(s, ">")) { emit(0, s.size(), Tok::Comment); return 0; }
        size_t f = s.find_first_not_of(" \t");
        if (f != s.npos && strchr("-*+", s[f]) && at(f + 1) == ' ') { emit(f, f + 1, Tok::Operator); i = f + 1; }
        while (i < s.size()) {
            char ch = s[i];
            if (ch == '`' || (ch == '*' && at(i + 1) == '*')) {
                size_t n = ch == '`' ? 1 : 2, e = s.find(s.substr(i, n), i + n);
                if (e != s.npos) { emit(i, e + n, ch == '`' ? Tok::String : Tok::Type); i = e + n; continue; }
            }
            if (ch == '[') {
                size_t m = s.find("](", i), e = m == s.npos ? m : s.find(')', m);
                if (e != s.npos) { emit(i, m + 1, Tok::Function); emit(m + 1, e + 1, Tok::Comment); i = e + 1; continue; }
            }
            i++;
        }
        return 0;
    }
};
}  // namespace

int lexLine(const Lang& L, std::string_view line, int state, std::vector<Token>* out) {
    Lexer x{L, line, out};
    switch (L.family) {
        case Lang::CLike: return x.clike(state);
        case Lang::Python: return x.python(state);
        case Lang::Lisp: return x.lisp(state);
        case Lang::JsonF: return x.json(state);
        case Lang::Hash: return x.hash();
        case Lang::Markdown: return x.markdown(state);
        case Lang::Tex: return x.tex(state);
        case Lang::Bib: return x.bib(state);
        default: return 0;
    }
}
