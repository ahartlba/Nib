#pragma once
#include <string>
#include <vector>

// What the desktop does for Nib. Nothing here waits for the other program.
namespace desktop {
bool start(const std::vector<std::string>& argv);  // on its own, so that it stays when Nib ends
void reveal(const std::string& path);              // in the file manager, chosen if it can do that
bool trash(const std::string& path);               // as freedesktop.org describes it. False if it cannot be moved there.
}
