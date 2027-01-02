#pragma once

#include "app.hpp"
#include "cli.hpp"

#include <string>
#include <vector>

// Detect an installed LLVM 18+ shared library on Linux or macOS.
bool findSystemLlvm(std::string &versionOut, std::string &pathOut);

// Verify the macOS SDK and linker are available for AOT linking.
bool macosAotPrereqsAvailable(std::string &error);

// Build the distro package list for the missing Linux AOT prerequisites.
std::vector<std::string> linuxAotPackages(
    const std::string &manager, const std::string &llvmPackage, int llvmMajor, bool needLlvm, bool needMold, bool needCrt, bool needGold
);

// Install or detect LLVM and the AOT linker toolchain on Linux using the distro package manager.
bool installLinuxLlvm(App &app, const CommonOptions &opts, std::string &versionOut, std::string &error);
