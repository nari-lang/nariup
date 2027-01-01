#pragma once

#include "app.hpp"
#include "cli.hpp"

#include <string>

// Detect an installed LLVM 18+ shared library on Linux.
bool findSystemLlvm(std::string &versionOut, std::string &pathOut);

// Install or detect LLVM on Linux using the distro package manager.
bool installLinuxLlvm(App &app, const CommonOptions &opts, std::string &versionOut, std::string &error);
