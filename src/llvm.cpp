#include "llvm.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#if defined(__linux__) || defined(__APPLE__)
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
    std::vector<std::string> packages;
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

std::string findSystemMold() {
    for (const char *name : { "ld.mold", "mold" }) {
        if (std::string found = findCommand(name); !found.empty()) {
            return found;
        }
    }
    for (const char *path : { "/usr/bin/ld.mold", "/usr/bin/mold", "/usr/local/bin/mold" }) {
        if (::access(path, X_OK) == 0) {
            return path;
        }
    }
    return {};
}

bool hasCrtFiles(const fs::path &dir) {
    for (const char *name : { "crt1.o", "crti.o", "crtn.o" }) {
        if (::access((dir / name).string().c_str(), R_OK) != 0) {
            return false;
        }
    }
    return true;
}

bool hasGccCrtFiles(const fs::path &dir) {
    return ::access((dir / "crtbegin.o").string().c_str(), R_OK) == 0 && ::access((dir / "crtend.o").string().c_str(), R_OK) == 0;
}

bool findSystemCrt() {
    for (const char *rootName : { "/usr/lib", "/lib", "/usr/lib64", "/lib64", "/usr/local/lib" }) {
        const fs::path root(rootName);
        if (hasCrtFiles(root)) {
            return true;
        }
        std::error_code ec;
        fs::directory_iterator it(root, fs::directory_options::skip_permission_denied, ec);
        const fs::directory_iterator end;
        for (; !ec && it != end; it.increment(ec)) {
            std::error_code dirEc;
            if (it->is_directory(dirEc) && hasCrtFiles(it->path())) {
                return true;
            }
        }
    }
    for (const char *rootName : { "/usr/lib/gcc", "/usr/lib64/gcc", "/usr/lib/gcc-cross", "/usr/local/lib/gcc" }) {
        const fs::path root(rootName);
        std::error_code ec;
        if (!fs::is_directory(root, ec)) {
            continue;
        }
        fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec);
        const fs::recursive_directory_iterator end;
        for (; !ec && it != end; it.increment(ec)) {
            std::error_code fileEc;
            if (it->is_regular_file(fileEc) && it->path().filename() == "crtbegin.o" && hasGccCrtFiles(it->path().parent_path())) {
                return true;
            }
        }
    }
    return false;
}

void scanLlvmGoldDirectory(const fs::path &dir, std::string &out) {
    if (!out.empty()) {
        return;
    }
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) {
        return;
    }
    fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec);
    const fs::directory_iterator end;
    for (; !ec && it != end; it.increment(ec)) {
        std::error_code fileEc;
        if (!it->is_regular_file(fileEc)) {
            continue;
        }
        const std::string name = lowerCopy(it->path().filename().string());
        if (name.rfind("llvmgold", 0) == 0 && name.find(".so") != std::string::npos) {
            out = it->path().string();
            return;
        }
    }
}

std::string findSystemLlvmGold() {
    std::string found;
    for (const char *dir : { "/usr/lib", "/usr/lib64", "/usr/local/lib", "/usr/lib/bfd-plugins", "/usr/lib64/bfd-plugins" }) {
        scanLlvmGoldDirectory(dir, found);
    }
    for (const char *rootName : { "/usr/lib", "/usr/lib64" }) {
        const fs::path root(rootName);
        std::error_code ec;
        if (!fs::is_directory(root, ec)) {
            continue;
        }
        fs::directory_iterator it(root, fs::directory_options::skip_permission_denied, ec);
        const fs::directory_iterator end;
        for (; !ec && it != end; it.increment(ec)) {
            std::error_code dirEc;
            if (!it->is_directory(dirEc)) {
                continue;
            }
            if (lowerCopy(it->path().filename().string()).rfind("llvm-", 0) == 0) {
                scanLlvmGoldDirectory(it->path() / "lib", found);
            }
        }
    }
    return found;
}

std::string joinWords(const std::vector<std::string> &words) {
    std::string out;
    for (size_t i = 0; i < words.size(); ++i) {
        if (i) {
            out += " ";
        }
        out += words[i];
    }
    return out;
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
    error = "installing AOT prerequisites requires root, sudo, or doas";
    return {};
}

bool detectPackagePlan(PackagePlan &plan, bool needLlvm, bool needMold, bool needCrt, bool needGold, int llvmMajor, std::string &error) {
    const std::string aptGet = findCommand("apt-get");
    const std::string aptCache = findCommand("apt-cache");
    if (!aptGet.empty() && (!needLlvm || !aptCache.empty())) {
        plan.manager = "apt-get";
        std::string llvmPackage;
        if (needLlvm) {
            llvmPackage = newestAptLibllvmPackage();
            if (llvmPackage.empty()) {
                error = "no libllvm18+ package is available via apt";
                return false;
            }
        }
        plan.packages = linuxAotPackages(plan.manager, llvmPackage, llvmMajor, needLlvm, needMold, needCrt, needGold);
        if (plan.packages.empty()) {
            error = "no missing AOT prerequisite package could be selected via apt";
            return false;
        }
        plan.command = { aptGet, "install", "-y", "--no-install-recommends" };
        plan.command.insert(plan.command.end(), plan.packages.begin(), plan.packages.end());
        return true;
    }
    auto planFor = [&](const char *managerName, const char *exe, std::initializer_list<const char *> args, const char *llvmPackage) {
        plan.manager = managerName;
        plan.packages = linuxAotPackages(plan.manager, llvmPackage, llvmMajor, needLlvm, needMold, needCrt, needGold);
        plan.command = { findCommand(exe) };
        plan.command.insert(plan.command.end(), args.begin(), args.end());
        plan.command.insert(plan.command.end(), plan.packages.begin(), plan.packages.end());
    };
    if (!findCommand("dnf").empty()) {
        planFor("dnf", "dnf", { "install", "-y" }, "llvm-libs");
        return true;
    }
    if (!findCommand("yum").empty()) {
        planFor("yum", "yum", { "install", "-y" }, "llvm-libs");
        return true;
    }
    if (!findCommand("pacman").empty()) {
        planFor("pacman", "pacman", { "-S", "--needed", "--noconfirm" }, "llvm-libs");
        return true;
    }
    if (!findCommand("apk").empty()) {
        planFor("apk", "apk", { "add", "--no-cache" }, "llvm-libs");
        return true;
    }
    error = "no supported package manager found (apt, dnf, yum, pacman, apk), install LLVM 18+ manually!";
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

#ifdef __APPLE__
namespace {

struct MacLlvm {
    int major = -1;
    bool unversioned = false;
    std::string path;
};

std::string lowerCopyMac(std::string s) {
    for (char &c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

int parseLeadingNumberMac(const std::string &s, size_t pos) {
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

int versionFromMacPath(const fs::path &path) {
    int best = -1;
    std::error_code ec;
    fs::path canonical = fs::weakly_canonical(path, ec);
    std::string rawPaths[2] = { path.string(), ec ? std::string() : canonical.string() };
    for (const std::string &raw : rawPaths) {
        if (raw.empty()) {
            continue;
        }
        std::vector<std::string> parts;
        for (const fs::path &part : fs::path(raw)) {
            parts.push_back(lowerCopyMac(part.string()));
        }
        for (size_t i = 0; i < parts.size(); ++i) {
            const std::string &part = parts[i];
            if (part.rfind("llvm@", 0) == 0 || part.rfind("llvm-", 0) == 0) {
                best = std::max(best, parseLeadingNumberMac(part, 5));
            } else if (part == "llvm" && i + 1 < parts.size()) {
                const int major = parseLeadingNumberMac(parts[i + 1], 0);
                if (major >= 0) {
                    best = std::max(best, major);
                }
            }
        }
        if (!parts.empty()) {
            const std::string &name = parts.back();
            if (name.rfind("libllvm-", 0) == 0 || name.rfind("libllvm.", 0) == 0) {
                best = std::max(best, parseLeadingNumberMac(name, 8));
            }
        }
    }
    return best;
}

bool isLlvmDylib(const std::string &name) {
    const std::string lower = lowerCopyMac(name);
    return lower.rfind("libllvm", 0) == 0 && lower.find(".dylib") != std::string::npos;
}

void scanMacLlvmDirectory(const fs::path &dir, MacLlvm &best) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) {
        return;
    }
    fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec);
    const fs::directory_iterator end;
    for (; !ec && it != end; it.increment(ec)) {
        const fs::directory_entry &entry = *it;
        if (!isLlvmDylib(entry.path().filename().string())) {
            continue;
        }
        std::error_code fileEc;
        if (!entry.is_regular_file(fileEc)) {
            continue;
        }
        const int version = versionFromMacPath(entry.path());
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

void scanMacLlvmSubdirs(const fs::path &root, const std::string &prefix, const std::string &tail, MacLlvm &best) {
    std::error_code ec;
    if (!fs::is_directory(root, ec)) {
        return;
    }
    fs::directory_iterator it(root, fs::directory_options::skip_permission_denied, ec);
    const fs::directory_iterator end;
    for (; !ec && it != end; it.increment(ec)) {
        std::error_code dirEc;
        if (!it->is_directory(dirEc)) {
            continue;
        }
        const std::string name = lowerCopyMac(it->path().filename().string());
        if (name.rfind(prefix, 0) != 0) {
            continue;
        }
        scanMacLlvmDirectory(it->path() / tail, best);
    }
}

MacLlvm scanMacSystemLlvm() {
    MacLlvm best;
    for (const char *dir : {
             "/opt/homebrew/opt/llvm/lib",
             "/opt/homebrew/lib",
             "/usr/local/opt/llvm/lib",
             "/usr/local/lib",
             "/opt/local/lib",
             "/usr/lib",
             "/Library/Developer/CommandLineTools/usr/lib",
             "/Applications/Xcode.app/Contents/Developer/Toolchains/XcodeDefault.xctoolchain/usr/lib",
         }) {
        scanMacLlvmDirectory(dir, best);
    }
    scanMacLlvmSubdirs("/opt/homebrew/opt", "llvm", "lib", best);
    scanMacLlvmSubdirs("/usr/local/opt", "llvm", "lib", best);
    scanMacLlvmSubdirs("/opt/local/libexec", "llvm", "lib", best);
    for (const char *rootName : { "/opt/homebrew/Cellar", "/usr/local/Cellar" }) {
        const fs::path root(rootName);
        std::error_code ec;
        if (!fs::is_directory(root, ec)) {
            continue;
        }
        fs::directory_iterator it(root, fs::directory_options::skip_permission_denied, ec);
        const fs::directory_iterator end;
        for (; !ec && it != end; it.increment(ec)) {
            std::error_code dirEc;
            if (!it->is_directory(dirEc)) {
                continue;
            }
            const std::string name = lowerCopyMac(it->path().filename().string());
            if (name.rfind("llvm", 0) != 0) {
                continue;
            }
            std::error_code verEc;
            fs::directory_iterator vit(it->path(), fs::directory_options::skip_permission_denied, verEc);
            const fs::directory_iterator vend;
            for (; !verEc && vit != vend; vit.increment(verEc)) {
                std::error_code entryEc;
                if (!vit->is_directory(entryEc)) {
                    continue;
                }
                scanMacLlvmDirectory(vit->path() / "lib", best);
            }
        }
    }
    return best;
}

std::string captureMacCommand(const std::string &command) {
    FILE *pipe = ::popen(command.c_str(), "r");
    if (!pipe) {
        return {};
    }
    std::string out;
    char buffer[4096];
    while (std::fgets(buffer, sizeof(buffer), pipe)) {
        out += buffer;
    }
    const int rc = ::pclose(pipe);
    if (rc != 0) {
        return {};
    }
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' ' || out.back() == '\t')) {
        out.pop_back();
    }
    return out;
}

bool findMacSdkRoot(std::string &sdkRoot, std::string &error) {
    if (const char *env = std::getenv("NARI_AOT_SDKROOT")) {
        if (*env) {
            std::error_code ec;
            if (fs::is_directory(env, ec)) {
                sdkRoot = env;
                return true;
            }
        }
    }
    if (::access("/usr/bin/xcrun", X_OK) == 0) {
        std::string out = captureMacCommand("/usr/bin/xcrun --sdk macosx --show-sdk-path 2>/dev/null");
        std::error_code ec;
        if (!out.empty() && fs::is_directory(out, ec)) {
            sdkRoot = out;
            return true;
        }
    }
    for (const char *candidate : {
             "/Library/Developer/CommandLineTools/SDKs/MacOSX.sdk",
             "/Applications/Xcode.app/Contents/Developer/Platforms/MacOSX.platform/Developer/SDKs/MacOSX.sdk",
         }) {
        std::error_code ec;
        if (fs::is_directory(candidate, ec)) {
            sdkRoot = candidate;
            return true;
        }
    }
    error = "macOS SDK not found (install Xcode Command Line Tools with 'xcode-select --install')";
    return false;
}

} // namespace
#endif

std::vector<std::string> linuxAotPackages(
    const std::string &manager, const std::string &llvmPackage, int llvmMajor, bool needLlvm, bool needMold, bool needCrt, bool needGold
) {
    std::vector<std::string> packages;
    if (needLlvm && !llvmPackage.empty()) {
        packages.push_back(llvmPackage);
    }
    if (needMold) {
        packages.push_back("mold");
    }
    if (needCrt) {
        if (manager == "apt-get") {
            packages.push_back("gcc");
            packages.push_back("libc6-dev");
        } else if (manager == "dnf" || manager == "yum") {
            packages.push_back("gcc");
            packages.push_back("glibc-devel");
        } else if (manager == "pacman") {
            packages.push_back("gcc");
        } else if (manager == "apk") {
            packages.push_back("gcc");
            packages.push_back("musl-dev");
        }
    }
    if (needGold && manager == "apt-get") {
        int major = llvmMajor;
        if (major < 0 && llvmPackage.rfind("libllvm", 0) == 0) {
            size_t pos = 7;
            while (pos < llvmPackage.size() && std::isdigit(static_cast<unsigned char>(llvmPackage[pos]))) {
                if (major < 0) {
                    major = 0;
                }
                major = major * 10 + (llvmPackage[pos] - '0');
                ++pos;
            }
            if (pos == 7) {
                major = -1;
            }
        }
        if (major >= 0) {
            packages.push_back("llvm-" + std::to_string(major) + "-linker-tools");
        }
    }
    return packages;
}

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
#elif defined(__APPLE__)
    if (const char *env = std::getenv("NARI_LLVM_DYLIB")) {
        if (*env) {
            std::error_code ec;
            if (fs::is_regular_file(env, ec)) {
                versionOut = "system";
                pathOut = env;
                return true;
            }
        }
    }
    const MacLlvm found = scanMacSystemLlvm();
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

bool macosAotPrereqsAvailable(std::string &error) {
#ifdef __APPLE__
    if (::access("/usr/bin/ld", X_OK) != 0) {
        error = "macOS AOT linking needs Xcode Command Line Tools (run 'xcode-select --install')";
        return false;
    }
    std::string sdkRoot;
    if (!findMacSdkRoot(sdkRoot, error)) {
        return false;
    }
    return true;
#else
    (void)error;
    return true;
#endif
}

bool installLinuxLlvm(App &app, const CommonOptions &opts, std::string &versionOut, std::string &error) {
#ifdef __linux__
    std::string path;
    const bool haveLlvm = findSystemLlvm(versionOut, path);
    const std::string moldPath = findSystemMold();
    const bool haveMold = !moldPath.empty();
    const bool haveCrt = findSystemCrt();
    const std::string goldPath = findSystemLlvmGold();
    const bool haveGold = !goldPath.empty();
    const int llvmMajor = haveLlvm && versionOut.size() > 1 && versionOut[0] == 'v' ? parseLeadingNumber(versionOut, 1) : -1;
    if (haveLlvm && haveMold && haveCrt && haveGold) {
        app.logf("Using system LLVM {}", path);
        app.logf("Using system AOT linker {}", moldPath);
        return true;
    }
    if (haveLlvm) {
        app.logf("Using system LLVM {}", path);
    }
    if (haveMold) {
        app.logf("Using system AOT linker {}", moldPath);
    }

    PackagePlan plan;
    if (!detectPackagePlan(plan, !haveLlvm, !haveMold, !haveCrt, !haveGold, llvmMajor, error)) {
        return false;
    }
    const std::string elevation = privilegePrefix(error);
    if (!elevation.empty()) {
        plan.command.insert(plan.command.begin(), elevation);
    } else if (!error.empty()) {
        return false;
    }

    const std::string packageList = joinWords(plan.packages);
    const std::string display = joinCommand(plan.command);
    if (app.interactive && !opts.yes) {
        if (app.confirm("Missing AOT prerequisites (" + packageList + "). Install using '" + display + "'?", Choice::Yes) != Choice::Yes) {
            error = "AOT prerequisite installation declined";
            return false;
        }
    } else {
        app.logf("Installing AOT prerequisites: {}", display);
    }
    const int rc = runCommand(plan.command);
    if (rc != 0) {
        error = "AOT prerequisite package installation failed (exit code " + std::to_string(rc) + ")";
        return false;
    }
    if (!findSystemLlvm(versionOut, path)) {
        error = "AOT prerequisite packages installed, but no compatible LLVM 18+ shared library was found";
        return false;
    }
    const std::string newMold = findSystemMold();
    if (newMold.empty()) {
        error = "AOT prerequisite packages installed, but mold was not found";
        return false;
    }
    if (!findSystemCrt()) {
        error = "AOT prerequisite packages installed, but C runtime startup objects were not found";
        return false;
    }
    if (findSystemLlvmGold().empty()) {
        error = "AOT prerequisite packages installed, but LLVMgold.so was not found (install LLVM linker tools or use lld)";
        return false;
    }
    app.logf("Installed system LLVM {}", path);
    app.logf("AOT linker {}", newMold);
    return true;
#else
    (void)app;
    (void)opts;
    (void)versionOut;
    error = "system LLVM installation is only supported on Linux";
    return false;
#endif
}
