#include "platform.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>

namespace fs = std::filesystem;

#ifdef _WIN32
#include <VersionHelpers.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

#ifndef _WIN32
static bool stdStreamsAreTty() {
    return isatty(STDIN_FILENO) != 0 && isatty(STDOUT_FILENO) != 0;
}
#else
static bool envEquals(const char *name, const char *value) {
    const char *env = std::getenv(name);
    return env && std::strcmp(env, value) == 0;
}

static bool stdStreamsAreTty() {
    return _isatty(_fileno(stdin)) != 0 && _isatty(_fileno(stdout)) != 0;
}
#endif

bool supportsAnsiOutput() {
#ifndef _WIN32
    return stdStreamsAreTty();
#else
    if (!stdStreamsAreTty()) {
        return false;
    }
    if (envEquals("NARI_COLOR", "0")) {
        return false;
    }
    if (envEquals("NARI_COLOR", "1")) {
        return true;
    }
    if (envEquals("ConEmuANSI", "ON")) {
        return true;
    }
    if (std::getenv("WT_SESSION") != nullptr) {
        return true;
    }
    if (const char *term = std::getenv("TERM")) {
        if (*term != '\0' && std::strcmp(term, "dumb") != 0) {
            return true;
        }
    }
    if (!IsWindows10OrGreater()) {
        return false;
    }
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (out == INVALID_HANDLE_VALUE || out == nullptr) {
        return false;
    }
    DWORD mode = 0;
    if (!GetConsoleMode(out, &mode)) {
        return false;
    }
    if ((mode & ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0) {
        return true;
    }
    return SetConsoleMode(out, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0;
#endif
}

int compareVersions(const std::string &a, const std::string &b) {
    auto split = [](const std::string &raw) {
        std::string s = raw;
        if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) {
            s.erase(s.begin());
        }
        std::string core = s;
        std::string pre;
        size_t cut = s.find_first_of("-+");
        if (cut != std::string::npos) {
            core = s.substr(0, cut);
            pre = s.substr(cut + 1);
        }
        return std::pair<std::string, std::string>{ core, pre };
    };
    auto [coreA, preA] = split(a);
    auto [coreB, preB] = split(b);
    auto nextPart = [](const std::string &s, size_t &pos) -> unsigned long long {
        while (pos < s.size() && s[pos] == '.') {
            ++pos;
        }
        size_t start = pos;
        while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
            ++pos;
        }
        if (start == pos) {
            return 0;
        }
        return std::strtoull(s.substr(start, pos - start).c_str(), nullptr, 10);
    };
    size_t pa = 0;
    size_t pb = 0;
    for (int i = 0; i < 8; ++i) {
        unsigned long long va = nextPart(coreA, pa);
        unsigned long long vb = nextPart(coreB, pb);
        if (va != vb) {
            return va < vb ? -1 : 1;
        }
        if (pa >= coreA.size() && pb >= coreB.size()) {
            break;
        }
    }
    if (preA.empty() && !preB.empty()) {
        return 1;
    }
    if (!preA.empty() && preB.empty()) {
        return -1;
    }
    if (preA != preB) {
        return preA < preB ? -1 : 1;
    }
    return 0;
}

#ifndef NARIUP_VERSION
#define NARIUP_VERSION "0.1.0-dev"
#endif
const char *nariup_ver = NARIUP_VERSION;

std::optional<Platform> platformFor(const std::string &goos, const std::string &goarch, std::string &error) {
    Platform p;
    if (goos == "linux") {
        p.osName = "linux";
    } else if (goos == "android") {
        p.osName = "android";
    } else if (goos == "darwin") {
        p.osName = "macos";
    } else if (goos == "windows") {
        p.osName = "windows";
    } else {
        error = "unsupported OS: " + goos + " (linux, macos, windows and android only)";
        return std::nullopt;
    }
    if (goarch == "amd64") {
        p.arch = "x86_64";
    } else if (goarch == "arm64") {
        p.arch = "arm64";
    } else {
        error = "unsupported architecture: " + goarch + " (x86_64 and arm64 only)";
        return std::nullopt;
    }
    return p;
}

std::optional<Platform> currentPlatform(std::string &error) {
#if defined(__ANDROID__)
    const char *goos = "android";
#elif defined(_WIN32)
    const char *goos = "windows";
#elif defined(__APPLE__)
    const char *goos = "darwin";
#elif defined(__linux__)
    const char *goos = "linux";
#else
    const char *goos = "unknown";
#endif
#if defined(_M_X64) || defined(__x86_64__) || defined(__amd64__)
    const char *goarch = "amd64";
#elif defined(_M_ARM64) || defined(__aarch64__)
    const char *goarch = "arm64";
#else
    const char *goarch = "unknown";
#endif
    return platformFor(goos, goarch, error);
}

bool isWindows(const std::string &osName) {
    return osName == "windows";
}

std::string exeSuffix(const std::string &osName) {
    return isWindows(osName) ? ".exe" : "";
}

std::string archiveExt(const std::string &osName) {
    return isWindows(osName) ? "zip" : "tar.gz";
}

std::string nariAsset(const std::string &version, const Platform &p) {
    return "nari-" + version + "-" + p.osName + "-" + p.arch + "." + archiveExt(p.osName);
}

std::string nariupAsset(const Platform &p) {
    return "nariup-" + p.osName + "-" + p.arch + exeSuffix(p.osName);
}

std::string llvmAsset(const std::string &version, const Platform &p) {
    return "llvm-" + version + "-" + p.osName + "-" + p.arch + "." + archiveExt(p.osName);
}

bool llvmSupported(const Platform &p) {
    return p.osName == "linux" || p.osName == "windows" || p.osName == "macos";
}

std::string binaryName(const std::string &osName, const std::string &name) {
    return name + exeSuffix(osName);
}

static std::string trim(const std::string &s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) {
        return "";
    }
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

std::optional<std::string> normalizeVersion(const std::string &raw) {
    std::string v = trim(raw);
    if (!v.empty() && v[0] == 'v') {
        v = v.substr(1);
    }
    if (v.empty()) {
        return std::nullopt;
    }
    for (char c : v) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_';
        if (!ok) {
            return std::nullopt;
        }
    }
    return "v" + v;
}

std::optional<std::string> homeDir() {
    const char *home = nullptr;
#ifdef _WIN32
    home = std::getenv("USERPROFILE");
    if (!home || !*home) {
        home = std::getenv("HOME");
    }
#else
    home = std::getenv("HOME");
#endif
    if (!home || !*home) {
        return std::nullopt;
    }
    return std::string(home);
}

std::optional<std::string> defaultPrefix() {
    const char *env = std::getenv("NARI_HOME");
    if (env && !trim(env).empty()) {
        return expandPrefix(env);
    }
    auto home = homeDir();
    if (!home) {
        return std::nullopt;
    }
    return (*home / fs::path(".nari")).string();
}

std::optional<std::string> expandPrefix(const std::string &raw) {
    std::string p = trim(raw);
    if (p.empty()) {
        return defaultPrefix();
    }
    if (p == "~" || p.rfind("~/", 0) == 0 || p.rfind("~\\", 0) == 0) {
        auto home = homeDir();
        if (!home) {
            return std::nullopt;
        }
        p = (p == "~") ? *home : (*home / fs::path(p.substr(2))).string();
    }
    std::error_code ec;
    fs::path abs = fs::absolute(fs::path(p), ec);
    if (ec) {
        return std::nullopt;
    }
    return abs.lexically_normal().string();
}

std::string binDir(const std::string &prefix) {
    return (fs::path(prefix) / "bin").string();
}
std::string libDir(const std::string &prefix) {
    return (fs::path(prefix) / "lib").string();
}
std::string npkgLibDir(const std::string &prefix) {
    return (fs::path(prefix) / "lib" / "npkg").string();
}
std::string llvmDir(const std::string &prefix) {
    return (fs::path(prefix) / "lib" / "llvm").string();
}
std::string manifestPath(const std::string &prefix) {
    return (fs::path(prefix) / "nariup" / "manifest.json").string();
}

std::string shellBasename() {
    const char *shell = std::getenv("SHELL");
    if (!shell || !*shell) {
        return "sh";
    }
    return fs::path(shell).filename().string();
}

bool fileExists(const std::string &path) {
    std::error_code ec;
    return fs::exists(fs::path(path), ec);
}

bool readFile(const std::string &path, std::string &content) {
    FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) {
        return false;
    }
    content.clear();
    char buf[16384];
    size_t n;
    bool ok = true;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) {
        content.append(buf, n);
    }
    if (std::ferror(f)) {
        ok = false;
    }
    std::fclose(f);
    return ok;
}

bool writeFile(const std::string &path, const std::string &content) {
    FILE *f = std::fopen(path.c_str(), "wb");
    if (!f) {
        return false;
    }
    bool ok = content.empty() || std::fwrite(content.data(), 1, content.size(), f) == content.size();
    if (std::fclose(f) != 0) {
        ok = false;
    }
    return ok;
}
