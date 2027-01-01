#pragma once

#include <optional>
#include <string>

inline constexpr const char *kProjectNari = "nari";
inline constexpr const char *kProjectNpkg = "npkg";
inline constexpr const char *kProjectUp = "nariup";
inline constexpr const char *kProjectLlvm = "llvm";

// nariup only supports Nari releases from this version onwards.
inline constexpr const char *kMinimumNariVersion = "v0.5.0";

// set from meson.project_version() at build time.
extern const char *nariup_ver;

struct Platform {
    std::string osName; // linux | macos | windows | android
    std::string arch;   // x86_64 | arm64
};

// Maps compiler GOOS/GOARCH spellings onto release-asset names.
std::optional<Platform> platformFor(const std::string &goos, const std::string &goarch, std::string &error);
std::optional<Platform> currentPlatform(std::string &error);

bool isWindows(const std::string &osName);
std::string exeSuffix(const std::string &osName);
std::string archiveExt(const std::string &osName);
std::string nariAsset(const std::string &version, const Platform &p);
std::string nariupAsset(const Platform &p);
std::string llvmAsset(const std::string &version, const Platform &p);
bool llvmSupported(const Platform &p);
std::string binaryName(const std::string &osName, const std::string &name);

std::optional<std::string> normalizeVersion(const std::string &v);
std::optional<std::string> homeDir();
std::optional<std::string> defaultPrefix();
std::optional<std::string> expandPrefix(const std::string &p);

std::string binDir(const std::string &prefix);
std::string libDir(const std::string &prefix);
std::string npkgLibDir(const std::string &prefix);
std::string llvmDir(const std::string &prefix);
std::string manifestPath(const std::string &prefix);
std::string shellBasename();
bool fileExists(const std::string &path);

// Terminal colour support
bool supportsAnsiOutput();

// Semver-ish comparison of release tags ("v1.2.3", "1.2.3-dev").
// Returns -1/0/1, A release outranks pre-release
int compareVersions(const std::string &a, const std::string &b);

bool readFile(const std::string &path, std::string &content);
bool writeFile(const std::string &path, const std::string &content);
