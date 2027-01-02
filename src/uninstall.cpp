#include "uninstall.hpp"
#include "manifest.hpp"
#include "pathmgr.hpp"
#include "platform.hpp"

#include <filesystem>

namespace fs = std::filesystem;

bool doUninstall(App &app, const CommonOptions &opts, std::string &error) {
    const std::string &prefix = opts.prefix;
    std::string platErr;
    auto platformOpt = currentPlatform(platErr);
    std::string osName = platformOpt ? platformOpt->osName : "";

    std::vector<std::string> targets;
    for (const char *name : { "nari", "naric", "nari-lsp", "npkg" }) {
        std::string p = (fs::path(binDir(prefix)) / binaryName(osName, name)).string();
        if (fileExists(p)) {
            targets.push_back(p);
        }
    }
    if (fileExists(npkgLibDir(prefix))) {
        targets.push_back(npkgLibDir(prefix));
    }
    if (fileExists(llvmDir(prefix))) {
        targets.push_back(llvmDir(prefix));
    }
    {
        std::error_code dirEc;
        const fs::path libRoot(libDir(prefix));
        if (fs::is_directory(libRoot, dirEc)) {
            for (const auto &entry : fs::directory_iterator(libRoot, dirEc)) {
                if (dirEc) {
                    break;
                }
                std::error_code fileEc;
                if (entry.is_regular_file(fileEc)) {
                    targets.push_back(entry.path().string());
                }
            }
        }
    }
    if (fileExists(manifestPath(prefix))) {
        targets.push_back(manifestPath(prefix));
    }

    auto homeOpt = homeDir();
    std::vector<std::string> dataDirs;
    if (opts.purge && homeOpt) {
        for (const std::string &d : {
                 (fs::path(*homeOpt) / ".nari" / "store").string(),
                 (fs::path(*homeOpt) / ".nari" / "cache" / "npkg").string(),
                 (fs::path(*homeOpt) / ".nari" / "npkg").string(),
             }) {
            if (fileExists(d)) {
                dataDirs.push_back(d);
            }
        }
    }
    std::string selfPath = (fs::path(binDir(prefix)) / binaryName(osName, "nariup")).string();
    std::string selfTarget = (opts.purge && fileExists(selfPath)) ? selfPath : "";

    if (targets.empty() && dataDirs.empty() && selfTarget.empty()) {
        app.logf("Nothing to remove (no Nari install found under {}).", prefix);
        return true;
    }

    app.logf("The following will be removed:");
    for (const std::string &t : targets) {
        app.logf("  {}", t);
    }
    for (const std::string &t : dataDirs) {
        app.logf("  {}", t);
    }
    if (!selfTarget.empty()) {
        app.logf("  {}", selfTarget);
    }
    app.logf("  PATH entries added by nariup (shell rc files)");

    // Confirm on a terminal unless --yes
    if (!opts.yes && app.interactive && app.confirm("Proceed?", Choice::No) != Choice::Yes) {
        error = "aborted";
        return false;
    }

    std::error_code err;
    for (const std::string &t : targets) {
        fs::remove_all(fs::path(t), err);
        if (err) {
            error = "removing " + t + ": " + err.message();
            return false;
        }
    }
    for (const std::string &d : dataDirs) {
        fs::remove_all(fs::path(d), err);
        if (err) {
            error = "removing " + d + ": " + err.message();
            return false;
        }
    }
    if (!selfTarget.empty()) {
        std::error_code remove_err;
        if (!fs::remove(fs::path(selfTarget), remove_err)) {
            app.warnf("could not remove {}; remove it manually", selfTarget);
        }
    }

    cleanAllRcFiles(app);

    // Drop now-empty directories, never a non-empty prefix.
    fs::remove(fs::path(binDir(prefix)), err);
    fs::remove(fs::path(libDir(prefix)), err);
    fs::remove(fs::path(prefix) / "nariup", err);
    fs::remove(fs::path(prefix), err);
    if (opts.purge && homeOpt) {
        fs::remove(fs::path(*homeOpt) / ".nari" / "cache", err);
        fs::remove(fs::path(*homeOpt) / ".nari", err);
    }

    app.logf("");
    app.logf("{}", app.styled("Nari uninstalled.", App::Style::Green));
    if (!opts.purge && homeOpt && fileExists((fs::path(*homeOpt) / ".nari" / "store").string())) {
        app.logf("The npkg package store and credentials under ~/.nari were kept.");
        app.logf("Run with --purge to remove them too.");
    }
    app.logf("Open a new terminal for the PATH change to take effect.");
    return true;
}

int cmdUninstall(App &app, const std::vector<std::string> &args) {
    CommonOptions opts;
    bool help = false;
    std::string error;
    if (!parseFlags(args, opts, help, error)) {
        app.errf("{}", error);
        app.printErr(usageFor("uninstall"));
        return 2;
    }
    if (help) {
        app.print(usageFor("uninstall"));
        return 0;
    }
    app.quiet = opts.quiet;
    if (!doUninstall(app, opts, error)) {
        app.errf("{}", error);
        return 1;
    }
    return 0;
}
