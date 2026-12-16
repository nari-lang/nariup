#pragma once

#include <string>

bool extractTarGz(const std::string &archivePath, const std::string &dest, std::string &error);
bool extractZip(const std::string &archivePath, const std::string &dest, std::string &error);
bool extractArchive(const std::string &archivePath, const std::string &dest, const std::string &osName, std::string &error);
