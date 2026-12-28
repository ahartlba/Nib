#pragma once
#include <vector>
#include "document.h"

// A part of a document that is shown as its first line only.
struct Fold { int from = 0, to = 0; bool operator==(const Fold&) const = default; };  // hides the lines after from, up to and with to

// For every line the last one that goes away when it is folded, or the line itself. Brackets decide, then headings,
// environments and region marks, and otherwise the indentation, so every language has something to fold.
std::vector<int> foldEnds(Document& d);
