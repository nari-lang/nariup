#include "install.hpp"
#include "checksum.hpp"
#include "cli.hpp"
#include "extract.hpp"
#include "fetch.hpp"
#include "llvm.hpp"
#include "manifest.hpp"
#include "pathmgr.hpp"
#include "platform.hpp"
#include "selfinstall.hpp"

#include <chrono>
#include <ctime>
#include <filesystem>
#include <random>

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

extern const char *nariup_ver;

namespace {

struct TempDir {
    fs::path path;
    bool ok = false;
    TempDir() {
        std::error_code ec;
        fs::path base = fs::temp_directory_path(ec);
        if (ec) {
            return;
        }
        std::mt19937 rng(std::chrono::steady_clock::now().time_since_epoch().count() ^ static_cast<unsigned long>(processId()));
        for (int attempt = 0; attempt < 100; attempt++) {
            fs::path candidate = base / ("nariup-" + std::to_string(processId()) + "-" + std::to_string(rng()));
            if (fs::create_directory(candidate, ec)) {
                path = candidate;
                ok = true;
                return;
            }
        }
    }
    ~TempDir() {
        if (ok) {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    }
    TempDir(const TempDir &) = delete;
    TempDir &operator=(const TempDir &) = delete;
};

std::string nowUtc() {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buf;
}

std::vector<std::string> mergeStrings(std::vector<std::string> existing, const std::vector<std::string> &extra) {
    for (const std::string &s : extra) {
        bool seen = false;
        for (const std::string &e : existing) {
            if (e == s) {
                seen = true;
                break;
            }
        }
        if (!seen) {
            existing.push_back(s);
        }
    }
    return existing;
}

// Throttled one-line progress on stdout (using \r), so a large or slow
// download is visibly alive instead of looking hung.
struct ProgressReporter {
    App &app;
    long long lastPct = -1;
    uint64_t prevDownloaded = 0;
    std::chrono::steady_clock::time_point lastPrint{};
    bool printed = false;

    void operator()(uint64_t downloaded, uint64_t total) {
        if (app.quiet) {
            return;
        }
        if (downloaded + 65536 < prevDownloaded) {
            // Fetcher restarted on a fresh connection after aborting
            // a drip-fed one.
            app.print("\nDownload too slow - retrying on a new connection...\n");
            lastPct = -1;
        }
        prevDownloaded = downloaded;
        long long pct = total > 0 ? static_cast<long long>(downloaded * 100 / total) : -1;
        auto now = std::chrono::steady_clock::now();
        if (pct == lastPct && now - lastPrint < std::chrono::seconds(1)) {
            return;
        }
        lastPct = pct;
        lastPrint = now;
        printed = true;
        double downMiB = double(downloaded) / 1048576.0;
        if (total > 0) {
            app.print(std::format("\r  {}% ({:.1f} / {:.1f} MiB)", pct, downMiB, double(total) / 1048576.0));
        } else {
            app.print(std::format("\r  {:.1f} MiB downloaded", downMiB));
        }
        std::fflush(app.out);
    }
    void finish() {
        if (printed && !app.quiet) {
            app.print("\n");
        }
        printed = false;
        lastPct = -1;
        prevDownloaded = 0;
    }
};

void progressTrampoline(void *ctx, uint64_t downloaded, uint64_t total) {
    (*static_cast<ProgressReporter *>(ctx))(downloaded, total);
}

Choice chooseNpkg(App &app, const CommonOptions &opts) {
    if (opts.yes || !app.interactive) {
        return Choice::No;
    }
    return app.confirm("Install npkg (the Nari package manager)?", Choice::Yes);
}

Choice chooseLlvm(App &app, const CommonOptions &opts, const Platform &platform) {
    if (!llvmSupported(platform) || opts.yes || !app.interactive) {
        return Choice::No;
    }
    return app.confirm("Install the LLVM AOT backend (needed for 'naric --aot')?", Choice::Yes);
}

bool installNpkg(
    App &app, Fetcher &fetcher, const CommonOptions &opts, const std::string &tmpDir, const Platform &platform, std::string &versionOut,
    std::string &assetOut, std::string &shaOut, std::string &error
) {
    std::string ver;
    if (!fetcher.resolveVersion(kProjectNpkg, opts.npkg_version, ver, error)) {
        return false;
    }
    std::string asset = "npkg-" + ver + ".tar.gz";
    std::string baseUrl = fetcher.releaseDownloadURL(kProjectNpkg, ver, "");

    fs::path archivePath = fs::path(tmpDir) / asset;
    app.logf("Downloading npkg {}", ver);
    ProgressReporter progress{ app };
    fetcher.progress = &progressTrampoline;
    fetcher.progressCtx = &progress;
    bool downloaded = fetcher.download(baseUrl + "/" + asset, archivePath.string(), error);
    progress.finish();
    if (!downloaded) {
        return false;
    }

    shaOut.clear();
    std::string sums;
    if (fetcher.downloadBytes(baseUrl + "/" + asset + ".sha256", sums, error)) {
        std::string expected;
        if (!parseSha256File(sums, expected, error)) {
            return false;
        }
        std::string actual;
        if (!sha256File(archivePath.string(), actual, error)) {
            return false;
        }
        if (actual != expected) {
            error = "npkg checksum mismatch (expected " + expected + ", got " + actual + ")";
            return false;
        }
        shaOut = actual;
        app.logf("npkg checksum OK");
    } else {
        error.clear();
        app.warnf("no npkg checksum published; skipping verification");
    }

    fs::path extractDir = fs::path(tmpDir) / "npkg-extract";
    std::error_code ec;
    fs::create_directories(extractDir, ec);
    if (ec) {
        error = ec.message();
        return false;
    }
    // npkg tarballs are tar.gz on every platform.
    if (!extractArchive(archivePath.string(), extractDir.string(), "linux", error)) {
        return false;
    }

    fs::path srcDir = extractDir / ("npkg-" + ver);
    fs::path srcLib = srcDir / "lib" / "npkg";
    fs::path srcBin = srcDir / "bin" / "npkg";
    if (!fileExists(srcBin.string()) || !fileExists(srcLib.string())) {
        error = "unexpected npkg tarball layout (want bin/npkg and lib/npkg)";
        return false;
    }

    fs::remove_all(fs::path(npkgLibDir(opts.prefix)), ec);
    if (!copyTree(srcLib.string(), npkgLibDir(opts.prefix), error)) {
        error = "installing npkg library: " + error;
        return false;
    }
    std::string dest = (fs::path(binDir(opts.prefix)) / binaryName(platform.osName, "npkg")).string();
    if (!copyFileAtomic(srcBin.string(), dest, error)) {
        error = "installing npkg: " + error;
        return false;
    }
    versionOut = ver;
    assetOut = asset;
    return true;
}

bool installLlvm(
    App &app, Fetcher &fetcher, const CommonOptions &opts, const std::string &tmpDir, const Platform &platform, std::string &versionOut,
    std::string &assetOut, std::string &shaOut, std::string &error
) {
    std::string ver;
    if (!fetcher.resolveVersion(kProjectLlvm, opts.llvm_version, ver, error)) {
        return false;
    }
    std::string asset = llvmAsset(ver, platform);
    std::string baseUrl = fetcher.releaseDownloadURL(kProjectLlvm, ver, "");

    fs::path archivePath = fs::path(tmpDir) / asset;
    app.logf("Downloading LLVM {}", ver);
    ProgressReporter progress{ app };
    fetcher.progress = &progressTrampoline;
    fetcher.progressCtx = &progress;
    bool downloaded = fetcher.download(baseUrl + "/" + asset, archivePath.string(), error);
    progress.finish();
    if (!downloaded) {
        return false;
    }

    std::string sums;
    if (!fetcher.downloadBytes(baseUrl + "/" + asset + ".sha256", sums, error)) {
        error = "could not fetch LLVM checksum: " + error;
        return false;
    }
    std::string expected;
    if (!parseSha256File(sums, expected, error)) {
        return false;
    }
    std::string actual;
    if (!sha256File(archivePath.string(), actual, error)) {
        return false;
    }
    if (actual != expected) {
        error = "LLVM checksum mismatch (expected " + expected + ", got " + actual + ")";
        return false;
    }
    app.logf("LLVM checksum OK");

    fs::path extractDir = fs::path(tmpDir) / "llvm-extract";
    std::error_code ec;
    fs::create_directories(extractDir, ec);
    if (ec) {
        error = ec.message();
        return false;
    }
    if (!extractArchive(archivePath.string(), extractDir.string(), platform.osName, error)) {
        return false;
    }

    fs::path srcDir = extractDir / ("llvm-" + ver + "-" + platform.osName + "-" + platform.arch);
    fs::path srcLib = srcDir / "lib";
    const char *libName = platform.osName == "windows" ? "LLVM-C.dll" : "libLLVM.dylib";
    if (!fileExists((srcLib / libName).string())) {
        error = std::string("unexpected LLVM archive layout (want lib/") + libName + ")";
        return false;
    }

    fs::remove_all(fs::path(llvmDir(opts.prefix)), ec);
    if (!copyTree(srcLib.string(), llvmDir(opts.prefix), error)) {
        error = "installing LLVM backend: " + error;
        return false;
    }
    versionOut = ver;
    assetOut = asset;
    shaOut = actual;
    return true;
}

} // namespace

bool doInstall(App &app, const CommonOptions &opts, InstallMode mode, std::string &error) {
    auto platformOpt = currentPlatform(error);
    if (!platformOpt) {
        return false;
    }
    Platform platform = *platformOpt;
    std::string platformName = platform.osName + "-" + platform.arch;
    if (opts.llvm == Choice::Yes && !llvmSupported(platform)) {
        error = "the LLVM AOT backend is not supported on " + platformName;
        return false;
    }
    const bool nariVersionRequested = !opts.nari_version.empty();
    app.logf("Detected platform: {}", platformName);

    Fetcher fetcher;
    const std::string &prefix = opts.prefix;

    std::string ver;
    if (!fetcher.resolveVersion(kProjectNari, opts.nari_version, ver, error)) {
        return false;
    }
    // nariup only supports Nari v0.5.0 onwards
    if (compareVersions(ver, "v0.5.0") < 0) {
        error = std::format("unsupported Nari version {}: nariup requires Nari {} or newer", ver, kMinimumNariVersion);
        return false;
    }
    app.logf("{} Nari {}", mode == InstallMode::Update ? "Updating to" : "Installing", ver);

    std::string asset = nariAsset(ver, platform);
    std::string baseUrl = fetcher.releaseDownloadURL(kProjectNari, ver, "");

    TempDir tmp;
    if (!tmp.ok) {
        error = "cannot create temporary directory";
        return false;
    }

    fs::path archivePath = tmp.path / asset;
    app.logf("Downloading {}/{}", baseUrl, asset);
    {
        ProgressReporter progress{ app };
        fetcher.progress = &progressTrampoline;
        fetcher.progressCtx = &progress;
        bool downloaded = fetcher.download(baseUrl + "/" + asset, archivePath.string(), error);
        progress.finish();
        if (!downloaded) {
            return false;
        }
    }

    app.logf("Verifying checksum");
    std::string sums;
    if (!fetcher.downloadBytes(baseUrl + "/SHASUMS256.txt", sums, error)) {
        error = "could not fetch " + baseUrl + "/SHASUMS256.txt: " + error;
        return false;
    }
    std::string expected;
    if (!parseShasums256(sums, asset, expected, error)) {
        return false;
    }
    std::string actual;
    if (!sha256File(archivePath.string(), actual, error)) {
        return false;
    }
    if (actual != expected) {
        error = "checksum mismatch for " + asset + " (expected " + expected + ", got " + actual + ")";
        return false;
    }
    app.logf("{}", app.styled("Checksum OK", App::Style::Green));

    fs::path extractDir = tmp.path / "extract";
    std::error_code ec;
    fs::create_directories(extractDir, ec);
    if (ec) {
        error = ec.message();
        return false;
    }
    if (!extractArchive(archivePath.string(), extractDir.string(), platform.osName, error)) {
        return false;
    }

    fs::path srcDir = extractDir / ("nari-" + ver + "-" + platformName);
    fs::path srcBin = srcDir / "bin";
    std::string nariSrc = (srcBin / binaryName(platform.osName, "nari")).string();
    if (!fileExists(nariSrc)) {
        error = "archive did not contain expected binary: " + nariSrc;
        return false;
    }

    if (fileExists((fs::path(binDir(prefix)) / binaryName(platform.osName, "nari")).string())) {
        app.logf("Replacing existing install at {}", prefix);
    }

    std::string selfErr;
    if (!selfInstall(app, prefix, selfErr)) {
        app.warnf("{}", selfErr);
    }

    app.logf("Installing into {}", prefix);
    for (const char *name : { "nari", "naric", "nari-lsp" }) {
        std::string src = (srcBin / binaryName(platform.osName, name)).string();
        if (!fileExists(src)) {
            error = std::string("missing binary in release archive: ") + src;
            return false;
        }
        std::string dest = (fs::path(binDir(prefix)) / binaryName(platform.osName, name)).string();
        if (!copyFileAtomic(src, dest, error)) {
            error = std::string("installing ") + name + ": " + error;
            return false;
        }
    }

    fs::path srcLib = srcDir / "lib";
    std::error_code libEc;
    if (fs::is_directory(srcLib, libEc)) {
        std::error_code rec;
        fs::path destLib(libDir(prefix));
        if (fs::is_directory(destLib, rec)) {
            for (const auto &entry : fs::directory_iterator(destLib, rec)) {
                if (rec) {
                    break;
                }
                std::error_code fileEc;
                const std::string ext = entry.path().extension().string();
                if (entry.is_regular_file(fileEc) && (ext == ".a" || ext == ".lib")) {
                    fs::remove(entry.path(), rec);
                }
            }
        }
        if (!copyTree(srcLib.string(), destLib.string(), error)) {
            error = "installing AOT runtime archives: " + error;
            return false;
        }
    }

    Manifest prev;
    std::string prevErr;
    bool havePrev = loadManifest(prefix, prev, prevErr);

    Manifest manifest;
    manifest.schemaVersion = kManifestSchemaVersion;
    manifest.prefix = prefix;
    manifest.platform = platformName;
    manifest.nariVersion = ver;
    manifest.nariAsset = asset;
    manifest.nariSha256 = actual;
    manifest.nariInstalledAt = nowUtc();
    manifest.nariupVersion = nariup_ver;
    if (havePrev) {
        manifest.pathEntries = prev.pathEntries;
        manifest.fishSnippet = prev.fishSnippet;
    }

    Choice choice = opts.npkg;
    bool explicitChoice = choice != Choice::Undecided;
    if (choice == Choice::Undecided && mode == InstallMode::Install && !havePrev) {
        choice = chooseNpkg(app, opts);
    }

    std::string npkgErr;
    if (choice == Choice::Yes) {
        app.logf("Installing npkg");
        std::string nv, nasset, nsha, nerr;
        if (installNpkg(app, fetcher, opts, tmp.path.string(), platform, nv, nasset, nsha, nerr)) {
            manifest.npkgVersion = nv;
            manifest.npkgAsset = nasset;
            manifest.npkgSha256 = nsha;
        } else if (explicitChoice) {
            npkgErr = nerr; // still saved to manifest below
        } else {
            app.warnf("npkg install failed ({}); continuing without npkg", nerr);
        }
    } else if (choice == Choice::No) {
        if (mode == InstallMode::Install || explicitChoice) {
            std::error_code rec;
            fs::remove(fs::path(binDir(prefix)) / binaryName(platform.osName, "npkg"), rec);
            fs::remove_all(fs::path(npkgLibDir(prefix)), rec);
        }
    } else if (havePrev) {
        manifest.npkgVersion = prev.npkgVersion;
        manifest.npkgAsset = prev.npkgAsset;
        manifest.npkgSha256 = prev.npkgSha256;
    }

    Choice llvmChoice = opts.llvm;
    bool explicitLlvm = llvmChoice != Choice::Undecided;
    if (llvmChoice == Choice::Undecided && mode == InstallMode::Install && !havePrev && llvmSupported(platform)) {
        llvmChoice = chooseLlvm(app, opts, platform);
    }

    std::string llvmErr;
    if (llvmChoice == Choice::Yes) {
        app.logf("Installing LLVM AOT backend");
        std::string lv, lasset, lsha, lerr;
        bool llvmOk = false;
        if (platform.osName == "linux") {
            llvmOk = installLinuxLlvm(app, opts, lv, lerr);
            lasset.clear();
            lsha.clear();
        } else if (platform.osName == "macos") {
            std::string prereqErr;
            if (!macosAotPrereqsAvailable(prereqErr)) {
                lerr = prereqErr;
            } else {
                std::string systemPath;
                if (findSystemLlvm(lv, systemPath)) {
                    app.logf("Using system LLVM {}", systemPath);
                    llvmOk = true;
                    lasset.clear();
                    lsha.clear();
                } else {
                    llvmOk = installLlvm(app, fetcher, opts, tmp.path.string(), platform, lv, lasset, lsha, lerr);
                    const bool missingLatestArchive = lerr.find("HTTP 404") != std::string::npos ||
                                                      lerr.find("malformed .sha256") != std::string::npos ||
                                                      lerr.find("does the release exist") != std::string::npos;
                    if (!llvmOk && opts.llvm_version.empty() && missingLatestArchive) {
                        app.warnf("latest LLVM release has no macOS archive, trying v20.1.7");
                        CommonOptions fallbackOpts = opts;
                        fallbackOpts.llvm_version = "v20.1.7";
                        lerr.clear();
                        llvmOk = installLlvm(app, fetcher, fallbackOpts, tmp.path.string(), platform, lv, lasset, lsha, lerr);
                    }
                }
            }
        } else {
            llvmOk = installLlvm(app, fetcher, opts, tmp.path.string(), platform, lv, lasset, lsha, lerr);
        }
        if (llvmOk) {
            manifest.llvmVersion = lv;
            manifest.llvmAsset = lasset;
            manifest.llvmSha256 = lsha;
        } else if (explicitLlvm) {
            llvmErr = lerr;
        } else {
            app.warnf("LLVM backend install failed ({}); continuing without LLVM", lerr);
        }
    } else if (llvmChoice == Choice::No) {
        if (mode == InstallMode::Install || explicitLlvm) {
            std::error_code rec;
            fs::remove_all(fs::path(llvmDir(prefix)), rec);
        }
    } else if (havePrev) {
        manifest.llvmVersion = prev.llvmVersion;
        manifest.llvmAsset = prev.llvmAsset;
        manifest.llvmSha256 = prev.llvmSha256;
    }

    PathResult pathRes = ensurePath(app, prefix);
    manifest.pathEntries = mergeStrings(manifest.pathEntries, pathRes.edited);
    if (!pathRes.fish.empty()) {
        manifest.fishSnippet = pathRes.fish;
    }
    if (!saveManifest(prefix, manifest, error)) {
        return false;
    }

    app.logf("");
    app.logf("{}", app.styled(std::format("Nari {} installed to {}", ver, prefix), App::Style::Green));
    if (!manifest.npkgVersion.empty()) {
        app.logf("npkg {} installed: try 'npkg search <query>' once your shell reloads", manifest.npkgVersion);
    }
    if (!manifest.llvmVersion.empty()) {
        app.logf("LLVM {} AOT backend installed: 'naric --aot' is ready", manifest.llvmVersion);
    }
    if (isWindows(platform.osName)) {
        app.logf("Add {} to your PATH (System Properties > Environment Variables),", binDir(prefix));
        app.logf("open a new terminal, then run: nari --help");
    } else {
        app.logf("Open a new terminal (or source your shell rc) and run: nari --help");
    }

    if (nariVersionRequested) {
        std::string latest;
        std::string checkErr;
        if (fetcher.resolveVersion(kProjectNari, "", latest, checkErr) && compareVersions(latest, ver) > 0) {
            app.logf(
                "{}", app.styled(
                          std::format("note: Nari {} is available (installed {}); run 'nariup update' to upgrade.", latest, ver),
                          App::Style::Yellow
                      )
            );
        }
    }

    if (!npkgErr.empty()) {
        error = npkgErr;
        return false;
    }
    if (!llvmErr.empty()) {
        error = llvmErr;
        return false;
    }
    return true;
}

bool installNpkgOnly(App &app, const CommonOptions &opts, std::string &error) {
    auto platformOpt = currentPlatform(error);
    if (!platformOpt) {
        return false;
    }
    Fetcher fetcher;
    TempDir tmp;
    if (!tmp.ok) {
        error = "cannot create temporary directory";
        return false;
    }
    std::string nv, nasset, nsha;
    if (!installNpkg(app, fetcher, opts, tmp.path.string(), *platformOpt, nv, nasset, nsha, error)) {
        return false;
    }
    Manifest manifest;
    std::string loadErr;
    if (!loadManifest(opts.prefix, manifest, loadErr)) {
        manifest = Manifest{};
        manifest.prefix = opts.prefix;
        manifest.platform = platformOpt->osName + "-" + platformOpt->arch;
    }
    manifest.schemaVersion = kManifestSchemaVersion;
    manifest.npkgVersion = nv;
    manifest.npkgAsset = nasset;
    manifest.npkgSha256 = nsha;
    manifest.nariupVersion = nariup_ver;
    return saveManifest(opts.prefix, manifest, error);
}

int cmdInstall(App &app, const std::vector<std::string> &args, bool update) {
    CommonOptions opts;
    bool help = false;
    std::string error;
    if (!parseFlags(args, opts, help, error)) {
        app.errf("{}", error);
        app.printErr(usageFor(update ? "update" : "install"));
        return 2;
    }
    if (help) {
        app.print(usageFor(update ? "update" : "install"));
        return 0;
    }
    app.quiet = opts.quiet;
    if (!doInstall(app, opts, update ? InstallMode::Update : InstallMode::Install, error)) {
        app.errf("{}", error);
        return 1;
    }
    return 0;
}

int cmdSelfUpdate(App &app, const std::vector<std::string> &args) {
    CommonOptions opts;
    bool help = false;
    std::string error;
    if (!parseFlags(args, opts, help, error)) {
        app.errf("{}", error);
        app.printErr(usageFor("self-update"));
        return 2;
    }
    if (help) {
        app.print(usageFor("self-update"));
        return 0;
    }
    app.quiet = opts.quiet;
    if (!opts.version_explicit) {
        opts.nari_version.clear(); // NARI_VERSION is for Nari, not nariup
    }

    auto platformOpt = currentPlatform(error);
    if (!platformOpt) {
        app.errf("{}", error);
        return 1;
    }

    Fetcher fetcher;
    std::string ver;
    if (!fetcher.resolveVersion(kProjectUp, opts.nari_version, ver, error)) {
        app.errf("{}", error);
        return 1;
    }

    const std::string current = nariup_ver;
    auto currentNorm = normalizeVersion(current);
    const bool upToDate = currentNorm && *currentNorm == ver;

    if (opts.check) {
        if (upToDate) {
            app.logf("{}", app.styled(std::format("nariup is up to date ({})", ver), App::Style::Green));
        } else {
            app.logf("{}", app.styled(std::format("nariup {} is available (current {})", ver, current), App::Style::Yellow));
        }
        return 0;
    }
    if (upToDate && !opts.force) {
        if (app.interactive && !app.quiet) {
            if (app.confirm(std::format("nariup is already up to date ({}). Reinstall anyway?", ver), Choice::No) != Choice::Yes) {
                app.logf("{}", app.styled("nariup left unchanged.", App::Style::Dim));
                return 0;
            }
        } else {
            app.logf("{}", app.styled(std::format("nariup is already up to date ({}) - use --force to reinstall", ver), App::Style::Green));
            return 0;
        }
    }

    std::string asset = nariupAsset(*platformOpt);
    std::string base = fetcher.releaseDownloadURL(kProjectUp, ver, "");
    TempDir tmp;
    if (!tmp.ok) {
        app.errf("cannot create temporary directory");
        return 1;
    }
    fs::path archivePath = tmp.path / asset;

    app.logf("Downloading {}/{}", base, asset);
    {
        ProgressReporter progress{ app };
        fetcher.progress = &progressTrampoline;
        fetcher.progressCtx = &progress;
        bool downloaded = fetcher.download(base + "/" + asset, archivePath.string(), error);
        progress.finish();
        if (!downloaded) {
            app.errf("{}", error);
            return 1;
        }
    }

    app.logf("Verifying checksum");
    std::string sums;
    if (!fetcher.downloadBytes(base + "/" + asset + ".sha256", sums, error)) {
        app.errf("{}", error);
        return 1;
    }
    std::string expected;
    std::string actual;
    if (!parseSha256File(sums, expected, error) || !sha256File(archivePath.string(), actual, error)) {
        app.errf("{}", error);
        return 1;
    }
    if (actual != expected) {
        app.errf("checksum mismatch for {} (expected {}, got {})", asset, expected, actual);
        return 1;
    }
    app.logf("{}", app.styled("Checksum OK", App::Style::Green));

    if (!installBinaryFromFile(app, archivePath.string(), opts.prefix, error)) {
        app.errf("{}", error);
        return 1;
    }
    if (!upToDate) {
        app.logf("{}", app.styled(std::format("nariup updated: {} -> {}", current, ver), App::Style::Green));
    } else {
        app.logf("{}", app.styled(std::format("nariup reinstalled ({})", ver), App::Style::Green));
    }
    return 0;
}
