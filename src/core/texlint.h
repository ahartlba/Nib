#pragma once
#include <functional>
#include <string>
#include <vector>
#include "document.h"

// Checks LaTeX with chktex. Results arrive on the main thread.
void lintTex(const std::string& chktex, const std::string& text, std::function<void(std::vector<Diagnostic>, std::string error)> done, const std::string& at = "");  // at: a path on the computer that does it
std::vector<Diagnostic> parseChktex(const std::string& report);
// Finds BibTeX entries that never end, and keys used twice.
std::vector<Diagnostic> lintBib(const Document& d);

// Labels and citation keys, looked up across a project.
struct TexName { std::string name, detail; Range at; bool cite; };
std::vector<TexName> texNames(const std::string& text, bool bib);
// Whether a position is inside the braces of \ref, \cite and the like.
enum class TexArg { None, Label, Cite };
TexArg texArgument(const std::string& line, int col);
