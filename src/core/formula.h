#pragma once
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include "document.h"

// LaTeX formulas in Markdown: $inline$, $$displayed$$ and \begin{align} and the like.

// The end of a formula that starts with a dollar at i, or npos. "$5 and $6" is none.
size_t formulaEnd(const std::string& t, size_t i);
bool formulaBlock(const std::string& line);  // begins with an environment of displayed maths
// What LaTeX is given for a formula, without its dollars. Empty when it cannot be set.
std::string formulaSource(const std::string& tex, bool display);
// \newcommand and the like count for all of a notebook, so they are set apart.
std::string formulaCommands(const std::string& text);
struct FormulaAt { Range range; std::string source; };  // source: empty when there is none
FormulaAt formulaAt(const Document& d, Pos p);

// Many formulas in one run of LaTeX, a page for each. Sizes are in TeX's points, for text of 10.
struct FormulaPage { int page = 0; float w = 0, up = 0, down = 0; std::string error; bool again = false; };  // again: LaTeX did not get to it, which may be the fault of another one
constexpr float kFormulaBorder = 2;
std::string formulaSheet(const std::vector<std::string>& sources, const std::string& commands);
std::vector<FormulaPage> formulaPages(const std::string& log, size_t count);
void compileFormulas(const std::vector<std::string>& sources, const std::string& commands, std::function<void(std::shared_ptr<std::string> pdf, std::vector<FormulaPage>)> done);
