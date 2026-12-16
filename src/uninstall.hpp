#pragma once

#include "app.hpp"
#include "cli.hpp"

#include <string>
#include <vector>

int cmdUninstall(App &app, const std::vector<std::string> &args);
bool doUninstall(App &app, const CommonOptions &opts, std::string &error);
