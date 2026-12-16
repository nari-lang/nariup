#pragma once

#include "app.hpp"

#include <string>
#include <vector>

// PATH management:
// a two-line marker block appended to the shell startup files nariup can identify, and removed again on uninstall.

struct PathResult {
    std::vector<std::string> edited; // rc files appended to
    std::string fish;                // fish snippet path, if used
};

PathResult ensurePath(App &app, const std::string &prefix);
void cleanAllRcFiles(App &app);
