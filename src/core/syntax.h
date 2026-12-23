#pragma once
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

enum class Tok : unsigned char { Text, Keyword, Type, Function, String, Number, Comment, Constant, Preproc, Operator, Bracket, Key, Builtin, Count };
struct Token {
    int start, len;
    Tok kind;
};
struct Lang {
    enum Family { Plain, CLike, Python, Lisp, Hash, JsonF, Markdown, Tex, Bib };
    std::string id, name;  // id is the language server identifier
    Family family = Plain;
    std::vector<std::string> extensions;
    std::unordered_set<std::string> keywords, types, constants;
    std::string lineComment, blockOpen, blockClose;
    int indent = 4;
};
const Lang* plainLang();
const Lang* langById(std::string_view id);
const Lang* langForFile(const std::string& path, std::string_view firstLine);
const std::vector<Lang>& allLangs();

// Lexes one line from the given entry state and returns the exit state.
int lexLine(const Lang& lang, std::string_view line, int state, std::vector<Token>* out);
