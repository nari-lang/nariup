#pragma once

#include "app.hpp"
#include "cli.hpp"

#include <string>

// copies src to dest via a temp file in dest's directory + rename.
bool copyFileAtomic(const std::string &src, const std::string &dest, std::string &error);
bool copyTree(const std::string &srcDir, const std::string &dstDir, std::string &error);

// copies the running binary into <prefix>/bin (no-op if already there).
bool selfInstall(App &app, const std::string &prefix, std::string &error);

// copies an arbitrary nariup binary into <prefix>/bin (used by self-update).
bool installBinaryFromFile(App &app, const std::string &src, const std::string &prefix, std::string &error);

int cmdSelfInstall(App &app, const std::vector<std::string> &args);
