#pragma once

#include "app.hpp"
#include "cli.hpp"

#include <string>
#include <vector>

enum class InstallMode {
    Install,
    Update
};

int cmdInstall(App &app, const std::vector<std::string> &args, bool update);
bool doInstall(App &app, const CommonOptions &opts, InstallMode mode, std::string &error);
bool installNpkgOnly(App &app, const CommonOptions &opts, std::string &error);
int cmdSelfUpdate(App &app, const std::vector<std::string> &args);
