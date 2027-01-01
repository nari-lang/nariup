#include "llvm.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#ifdef __linux__
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

#ifdef __linux__
namespace {

struct SystemLlvm {
    int major = -1;
    std::string path;
    bool unversioned = false;
};

struct PackagePlan {
    std::string manager;
    std::string package;
    std::vector<std::string> command;
};

std::string lowerCopy(std::string s) {
    for (char &c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

int parseLeadingNumber(const std::string &s, size_t pos) {
    if (pos >= s.size() || !std::isdigit(static_cast<unsigned char>(s[pos]))) {
        return -1;
    }
    long value = 0;
    while (pos < s.size() && std::isdigit(static_cast<unsigned char>(s[pos]))) {
        value = value * 10 + (s[pos] - '0');
        if (value > 10000) {
            break;
        }
        ++pos;
    }
    return static_cast<int>(value);
}

int versionFromPath(const fs::path &path) {
    int best = -1;
    std::error_code ec;
    fs::path canonical = fs::weakly_canonical(path, ec);
    std::string paths[2] = { path.string(), ec ? std::string() : canonical.string() };
    for (const std::string &raw : paths) {
        if (raw.empty()) {
            continue;
        }
        fs::path p(raw);
        for (const fs::path &component : p) {
            const std::string name = lowerCopy(component.string());
            if (name.rfind("llvm-", 0) == 0) {
                best = std::max(best, parseLeadingNumber(name, 5));
            }
        }
        const std::string filename = lowerCopy(p.filename().string());
        if (filename.rfind("libllvm-", 0) == 0) {
            best = std::max(best, parseLeadingNumber(filename, 8));
        }
        const size_t so = filename.find("libllvm.so.");
        if (so != std::string::npos) {
            best = std::max(best, parseLeadingNumber(filename, so + 11));
        }
    }
    return best;
}

bool isLlvmSharedObject(const std::string &name) {
    const std::string lower = lowerCopy(name);
    return lower.rfind("libllvm", 0) == 0 && lower.find(".so") != std::string::npos;
}

void scanDirectory(const fs::path &dir, SystemLlvm &best) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) {
        return;
    }
    fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec);
    const fs::directory_iterator end;
    for (; !ec && it != end; it.increment(ec)) {
        const fs::directory_entry &entry = *it;
        if (!isLlvmSharedObject(entry.path().filename().string())) {
            continue;
        }
        std::error_code fileEc;
        if (!entry.is_regular_file(fileEc)) {
            continue;
        }
        const int version = versionFromPath(entry.path());
        if (version < 0) {
            if (!best.unversioned || best.major < 0) {
                best.unversioned = true;
                best.path = entry.path().string();
            }
            continue;
        }
        if (version > best.major) {
            best.major = version;
            best.path = entry.path().string();
        }
    }
}

SystemLlvm scanSystemLlvm() {
    SystemLlvm best;
    for (const char *rootName : { "/usr/lib", "/usr/lib64", "/usr/local/lib", "/lib", "/lib64" }) {
        fs::path root(rootName);
        scanDirectory(root, best);
        std::error_code ec;
        if (!fs::is_directory(root, ec)) {
            continue;
        }
        fs::directory_iterator it(root, fs::directory_options::skip_permission_denied, ec);
        const fs::directory_iterator end;
        for (; !ec && it != end; it.increment(ec)) {
            const fs::directory_entry &entry = *it;
            std::error_code dirEc;
            if (!entry.is_directory(dirEc)) {
                continue;
            }
            const std::string name = lowerCopy(entry.path().filename().string());
            if (name.rfind("llvm-", 0) == 0) {
                scanDirectory(entry.path() / "lib", best);
            } else if (name.find("-linux-gnu") != std::string::npos) {
                scanDirectory(entry.path(), best);
            }
        }
    }
    return best;
}

std::string findCommand(const char *name) {
    const char *pathEnv = std::getenv("PATH");
    if (!pathEnv || !*pathEnv) {
        return {};
    }
    const std::string value(pathEnv);
    size_t start = 0;
    while (start <= value.size()) {
        const size_t end = value.find(':', start);
        const std::string dir = value.substr(start, end == std::string::npos ? std::string::npos : end - start);
        if (!dir.empty()) {
            const fs::path candidate = fs::path(dir) / name;
            if (::access(candidate.string().c_str(), X_OK) == 0) {
                return candidate.string();
            }
        }
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }
    return {};
}

std::string captureCommand(const std::string &command) {
    std::string output;
    FILE *pipe = ::popen(command.c_str(), "r");
    if (!pipe) {
        return output;
    }
    char buffer[4096];
    while (std::fgets(buffer, sizeof(buffer), pipe)) {
        output += buffer;
    }
    ::pclose(pipe);
    return output;
}

std::string newestAptLibllvmPackage() {
    const std::string output = captureCommand("LC_ALL=C apt-cache pkgnames libllvm 2>/dev/null");
    std::string best;
    int bestMajor = -1;
    size_t pos = 0;
    while (pos < output.size()) {
        size_t end = output.find('\n', pos);
        std::string line = output.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
        pos = end == std::string::npos ? output.size() : end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
            line.pop_back();
        }
        if (line.rfind("libllvm", 0) != 0) {
            continue;
        }
        int major = parseLeadingNumber(line, 7);
        if (major < 0) {
            continue;
        }
        bool numeric = true;
        for (size_t i = 7; i < line.size(); ++i) {
            if (!std::isdigit(static_cast<unsigned char>(line[i]))) {
                numeric = false;
                break;
            }
        }
        if (numeric && major >= 18 && major > bestMajor) {
            best = line;
            bestMajor = major;
        }
    }
    return best;
}

std::string privilegePrefix(std::string &error) {
    if (::geteuid() == 0) {
        return {};
    }
    if (!findCommand("sudo").empty()) {
        return "sudo";
    }
    if (!findCommand("doas").empty()) {
        return "doas";
    }
    error = "installing LLVM requires root, sudo, or doas";
    return {};
}

bool detectPackagePlan(PackagePlan &plan, std::string &error) {
    const std::string aptGet = findCommand("apt-get");
    const std::string aptCache = findCommand("apt-cache");
    if (!aptGet.empty() && !aptCache.empty()) {
        plan.manager = "apt-get";
        plan.package = newestAptLibllvmPackage();
        if (plan.package.empty()) {
            error = "no libllvm18+ package is available via apt";
            return false;
        }
        plan.command = { aptGet, "install", "-y", "--no-install-recommends", plan.package };
        return true;
    }
    if (!findCommand("dnf").empty()) {
        plan.manager = "dnf";
        plan.package = "llvm-libs";
        plan.command = { findCommand("dnf"), "install", "-y", plan.package };
        return true;
    }
    if (!findCommand("yum").empty()) {
        plan.manager = "yum";
        plan.package = "llvm-libs";
        plan.command = { findCommand("yum"), "install", "-y", plan.package };
        return true;
    }
    if (!findCommand("pacman").empty()) {
        plan.manager = "pacman";
        plan.package = "llvm-libs";
        plan.command = { findCommand("pacman"), "-S", "--needed", "--noconfirm", plan.package };
        return true;
    }
    if (!findCommand("apk").empty()) {
        plan.manager = "apk";
        plan.package = "llvm-libs";
        plan.command = { findCommand("apk"), "add", "--no-cache", plan.package };
        return true;
    }
    error = "no supported package manager found (apt, dnf, yum, pacman, apk); install LLVM 18+ manually";
    return false;
}

std::string joinCommand(const std::vector<std::string> &command) {
    std::string out;
    for (size_t i = 0; i < command.size(); ++i) {
        if (i) {
            out += " ";
        }
        out += command[i];
    }
    return out;
}

int runCommand(const std::vector<std::string> &command) {
    const std::string line = joinCommand(command);
    std::fflush(stdout);
    std::fflush(stderr);
    const int status = std::system(line.c_str());
    if (status == -1) {
        return -1;
    }
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    return 1;
}

} // namespace
#endif

bool findSystemLlvm(std::string &versionOut, std::string &pathOut) {
#ifdef __linux__
    const SystemLlvm found = scanSystemLlvm();
    if (found.major >= 18) {
        versionOut = "v" + std::to_string(found.major);
        pathOut = found.path;
        return true;
    }
    if (found.unversioned && found.major < 0) {
        versionOut = "system";
        pathOut = found.path;
        return true;
    }
#else
    (void)versionOut;
    (void)pathOut;
#endif
    return false;
}

bool installLinuxLlvm(App &app, const CommonOptions &opts, std::string &versionOut, std::string &error) {
#ifdef __linux__
    std::string path;
    if (findSystemLlvm(versionOut, path)) {
        app.logf("Using system LLVM {}", path);
        return true;
    }

    PackagePlan plan;
    if (!detectPackagePlan(plan, error)) {
        return false;
    }
    const std::string elevation = privilegePrefix(error);
    if (!elevation.empty()) {
        plan.command.insert(plan.command.begin(), elevation);
    } else if (!error.empty()) {
        return false;
    }

    const std::string display = joinCommand(plan.command);
    if (app.interactive && !opts.yes) {
        if (app.confirm("No LLVM found. Install " + plan.package + " using '" + display + "'?", Choice::Yes) != Choice::Yes) {
            error = "LLVM installation declined";
            return false;
        }
    } else {
        app.logf("Installing LLVM: {}", display);
    }
    const int rc = runCommand(plan.command);
    if (rc != 0) {
        error = "LLVM package installation failed (exit code " + std::to_string(rc) + ")";
        return false;
    }
    if (!findSystemLlvm(versionOut, path)) {
        error = "LLVM package installed, but no compatible LLVM 18+ shared library was found";
        return false;
    }
    app.logf("Installed system LLVM {}", path);
    return true;
#else
    (void)app;
    (void)opts;
    (void)versionOut;
    error = "system LLVM installation is only supported on Linux";
    return false;
#endif
}
