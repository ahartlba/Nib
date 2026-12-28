#pragma once
#include <string>

// What the system calls things, and the keys lists react to.
namespace words {
#ifdef _WIN32
inline const std::string kTrash = "Recycle Bin", kReveal = "Show in Explorer", kCommitHint = "Message (Ctrl+Enter commits)";
inline const std::string kDeleteKey = "delete", kCommitKey = "ctrl+enter", kOpenFolder = "workbench.action.files.openFolder";
#elif !defined(__APPLE__)
inline const std::string kTrash = "Trash", kReveal = "Show in File Manager", kCommitHint = "Message (Ctrl+Enter commits)";
inline const std::string kDeleteKey = "delete", kCommitKey = "ctrl+enter", kOpenFolder = "workbench.action.files.openFolder";
#else
inline const std::string kTrash = "Trash", kReveal = "Reveal in Finder", kCommitHint = "Message (\u2318\u21a9 commits)";
inline const std::string kDeleteKey = "cmd+backspace", kCommitKey = "cmd+enter", kOpenFolder = "workbench.action.files.openFileFolder";
#endif
inline const std::string kMoveToTrash = "Move to " + kTrash;
}
