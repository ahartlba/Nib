#pragma once
#include <functional>
#include <string>
#include <vector>
#include "document.h"

// The formula, drawing, table or image file at a position in a LaTeX document.
struct TexShot {
    enum Kind { None, Math, Figure, Image } kind = None;
    Range range;
    std::string source;  // LaTeX to compile, or the file name for an image
};
TexShot texShotAt(const Document& d, Pos p);

// How to compile a piece of a document: the preamble of its main file, and where that file lives.
struct TexSetup {
    std::string preamble, folder;
    std::string engine = "pdflatex";
};
std::string texPreamble(const std::string& text);                               // empty without \documentclass
std::string texRootHint(const std::string& text);                               // from "% !TeX root = ..."
bool texIncludes(const std::string& text, const std::string& name);             // \input, \include or \subfile of that file
TexSetup texSetup(const std::string& text, const std::string& folder);
std::vector<std::string> texImageCandidates(const TexSetup& s, const std::string& docFolder, const std::string& name);
std::string texSource(const TexSetup& s, const TexShot& shot, const std::string& hexColor);

// The same for any source; log is what LaTeX printed.
void runTex(const std::string& source, const TexSetup& s, std::function<void(std::string pdf, std::string error, const std::string& log)> done);
// Compiles in a sandbox. done gets the PDF (removed when done returns) and the first error, either may be empty.
void compileTex(const std::string& source, const TexSetup& s, std::function<void(std::string pdf, std::string error)> done);
