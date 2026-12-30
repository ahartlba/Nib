#pragma once
#include <functional>
#include <string>
#include <vector>
#include "document.h"

// Lints Lisp text with SBCL in a sandbox. Results arrive on the main thread.
void lintLisp(const std::string& sbcl, const std::string& script, const std::string& text, std::function<void(std::vector<Diagnostic>, std::string error)> done, const std::string& at = "");  // at: a path on the computer that does it
std::vector<Diagnostic> parseLispReport(const std::string& report, const std::string& text);
