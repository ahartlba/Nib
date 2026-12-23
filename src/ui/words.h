#pragma once
#include <string>

// What the system calls things.
namespace words {
#ifdef _WIN32
inline const std::string kTrash = "Recycle Bin", kReveal = "Show in Explorer";
#else
inline const std::string kTrash = "Trash", kReveal = "Reveal in Finder";
#endif
inline const std::string kMoveToTrash = "Move to " + kTrash;
}
