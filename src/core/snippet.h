#pragma once
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include "json.h"

// Text with places to fill in, in the notation of VS Code and the language servers: $1, ${2:text}, ${3|a,b|}, $0, ${NAME}.
struct Snippet {
    struct Stop { int number, from, to; };  // bytes of text; a number can come more than once
    std::string text;
    std::vector<Stop> stops;                // in the order of the text; 0 is always there and comes last
    std::vector<std::pair<int, std::vector<std::string>>> choices;
};
using SnippetVars = std::function<std::optional<std::string>(const std::string& name)>;
Snippet parseSnippet(const std::string& body, const SnippetVars& vars = {});

struct SnippetEntry { std::string prefix, name, detail, body; };
// A file of snippets as in VS Code. Entries with a scope count only for the languages it names.
std::vector<SnippetEntry> readSnippets(const Json& file, const std::string& lang);
