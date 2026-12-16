#include "selfinstall.hpp"
#include "pathmgr.hpp"
#include "platform.hpp"

#include <cstdio>
#include <filesystem>
#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace fs = std::filesystem;

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

static long processId() {
#ifdef _WIN32
    return static_cast<long>(::_getpid());
#else
    return static_cast<long>(::getpid());
#endif
}

bool copyFileAtomic(const std::string &src, const std::string &dest, std::string &error) {
    std::error_code ec;
    fs::path destPath(dest);
    fs::create_directories(destPath.parent_path(), ec);
    if (ec) {
        error = "creating " + destPath.parent_path().string() + ": " + ec.message();
        return false;
    }

    fs::path tmp = destPath.parent_path() / (".nariup-" + destPath.filename().string() + "." + std::to_string(processId()) + ".tmp");
    {
        FILE *in = std::fopen(src.c_str(), "rb");
        if (!in) {
            error = "cannot open " + src;
            return false;
        }
        FILE *out = std::fopen(tmp.string().c_str(), "wb");
        if (!out) {
            std::fclose(in);
            error = "cannot create " + tmp.string();
            return false;
        }
        unsigned char buf[65536];
        size_t n;
        bool ok = true;
        while ((n = std::fread(buf, 1, sizeof(buf), in)) > 0) {
            if (std::fwrite(buf, 1, n, out) != n) {
                ok = false;
                break;
            }
        }
        if (std::ferror(in)) {
            ok = false;
        }
        std::fclose(in);
        if (std::fclose(out) != 0) {
            ok = false;
        }
        if (!ok) {
            error = "writing " + tmp.string();
            return false;
        }
    }
#ifndef _WIN32
    fs::permissions(tmp, fs::perms::owner_all | fs::perms::group_read | fs::perms::others_read, fs::perm_options::replace, ec);
#endif
    fs::rename(tmp, destPath, ec);
    if (ec) {
#ifdef _WIN32
        // Rename over an existing executable can fail; retry after remove.
        std::error_code rec;
        fs::remove(destPath, rec);
        ec.clear();
        fs::rename(tmp, destPath, ec);
        if (!ec) {
            return true;
        }
#endif
        error = "installing " + dest + ": " + ec.message();
        std::error_code rec;
        fs::remove(tmp, rec);
        return false;
    }
    return true;
}

bool copyTree(const std::string &srcDir, const std::string &dstDir, std::string &error) {
    std::error_code ec;
    for (const auto &entry : fs::recursive_directory_iterator(fs::path(srcDir), ec)) {
        if (ec) {
            error = ec.message();
            return false;
        }
        fs::path rel = fs::relative(entry.path(), fs::path(srcDir), ec);
        fs::path target = fs::path(dstDir) / rel;
        if (entry.is_directory()) {
            fs::create_directories(target, ec);
            if (ec) {
                error = ec.message();
                return false;
            }
        } else if (entry.is_regular_file()) {
            if (!copyFileAtomic(entry.path().string(), target.string(), error)) {
                return false;
            }
        }
    }
    return true;
}

static bool samePath(const std::string &a, const std::string &b) {
    std::error_code ec;
    fs::path pa = fs::weakly_canonical(fs::absolute(fs::path(a), ec));
    fs::path pb = fs::weakly_canonical(fs::absolute(fs::path(b), ec));
    return pa == pb;
}

static bool runningExecutablePath(std::string &out, std::string &error) {
#ifdef _WIN32
    char buf[MAX_PATH];
    DWORD len = GetModuleFileNameA(nullptr, buf, MAX_PATH);
    if (len == 0 || len == MAX_PATH) {
        error = "locating running binary failed";
        return false;
    }
    out.assign(buf, len);
    return true;
#elif defined(__APPLE__)
    char buf[4096];
    uint32_t size = sizeof(buf);
    if (_NSGetExecutablePath(buf, &size) != 0) {
        error = "locating running binary failed";
        return false;
    }
    std::error_code err;
    out = fs::canonical(fs::path(buf), err).string();
    return !err;
#else
    std::error_code err;
    fs::path exe = fs::read_symlink(fs::path("/proc/self/exe"), err);
    if (err) {
        error = "locating running binary failed";
        return false;
    }
    out = exe.string();
    return true;
#endif
}

bool installBinaryFromFile(App &app, const std::string &src, const std::string &prefix, std::string &error) {
    std::string platErr;
    auto platform = currentPlatform(platErr);
    std::string osName = platform ? platform->osName : "";
    std::string dest = (fs::path(binDir(prefix)) / binaryName(osName, "nariup")).string();
    if (samePath(src, dest)) {
        app.logf("nariup already installed at {}", dest);
        return true;
    }
    if (!copyFileAtomic(src, dest, error)) {
        error = "installing nariup into " + dest + ": " + error;
        return false;
    }
    app.logf("Installed nariup to {}", dest);
    return true;
}

bool selfInstall(App &app, const std::string &prefix, std::string &error) {
    std::string exePath;
    if (!runningExecutablePath(exePath, error)) {
        return false;
    }
    return installBinaryFromFile(app, exePath, prefix, error);
}

int cmdSelfInstall(App &app, const std::vector<std::string> &args) {
    CommonOptions opts;
    bool help = false;
    std::string error;
    if (!parseFlags(args, opts, help, error)) {
        app.errf("{}", error);
        app.printErr(usageFor("self-install"));
        return 2;
    }
    if (help) {
        app.print(usageFor("self-install"));
        return 0;
    }
    app.quiet = opts.quiet;
    if (!selfInstall(app, opts.prefix, error)) {
        app.errf("{}", error);
        return 1;
    }
    ensurePath(app, opts.prefix);
    app.logf("");
    app.logf("nariup installed. Open a new terminal (or source your shell rc),");
    app.logf("then run 'nariup' to install and manage Nari.");
    return 0;
}
