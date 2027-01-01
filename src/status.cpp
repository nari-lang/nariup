#include "status.hpp"
#include "manifest.hpp"
#include "platform.hpp"

#include <cstdio>
#include <filesystem>

namespace fs = std::filesystem;

namespace {

bool isExecutableFile(const std::string &path, bool windows) {
    std::error_code ec;
    auto st = fs::status(fs::path(path), ec);
    if (ec || !fs::is_regular_file(st)) {
        return false;
    }
    if (windows) {
        return true;
    }
    auto perms = st.permissions();
    return (perms & fs::perms::owner_exec) != fs::perms::none || (perms & fs::perms::group_exec) != fs::perms::none ||
           (perms & fs::perms::others_exec) != fs::perms::none;
}

// Runs `nari --version` and reports success. Used to check the installed
// binary actually executes in this environment. Nari >= v0.5.0 supports
// --version; older builds are unsupported by nariup.
bool probeNari(const std::string &prefix, const std::string &osName) {
    std::string bin = (fs::path(binDir(prefix)) / binaryName(osName, "nari")).string();
    std::string cmd;
#ifdef _WIN32
    cmd = "\"" + bin + "\" --version >NUL 2>&1";
#else
    std::string quoted = "'";
    for (char c : bin) {
        if (c == '\'') {
            quoted += "'\\''";
        } else {
            quoted += c;
        }
    }
    quoted += "'";
    cmd = quoted + " --version >/dev/null 2>&1";
#endif
    return std::system(cmd.c_str()) == 0;
}

} // namespace

int cmdStatus(App &app, const std::vector<std::string> &args) {
    CommonOptions opts;
    bool help = false;
    std::string error;
    if (!parseFlags(args, opts, help, error)) {
        app.errf("{}", error);
        app.printErr(usageFor("status"));
        return 2;
    }
    if (help) {
        app.print(usageFor("status"));
        return 0;
    }
    app.quiet = opts.quiet;

    std::string platErr;
    auto platformOpt = currentPlatform(platErr);
    Platform platform = platformOpt ? *platformOpt : Platform{ "unknown", "unknown" };
    bool windows = isWindows(platform.osName);

    struct Bin {
        std::string name, path;
        bool present = false, executable = false;
    };
    std::vector<Bin> bins;
    for (const char *name : { "nari", "naric", "nari-lsp", "npkg", "nariup" }) {
        Bin b;
        b.name = name;
        b.path = (fs::path(binDir(opts.prefix)) / binaryName(platform.osName, name)).string();
        b.present = fileExists(b.path);
        b.executable = b.present && isExecutableFile(b.path, windows);
        bins.push_back(b);
    }

    Manifest manifest;
    std::string manifestError;
    bool haveManifest = loadManifest(opts.prefix, manifest, manifestError);

    bool nariPresent = !bins.empty() && bins[0].present;
    bool installed = nariPresent && haveManifest && !manifest.nariVersion.empty();
    std::string message;
    if (!manifestError.empty()) {
        message = "manifest exists but could not be read";
    } else if (!nariPresent && !haveManifest) {
        message = "no Nari install found under " + opts.prefix + " (run 'nariup install')";
    } else if (!installed) {
        message = "install looks incomplete (missing binary or manifest)";
    }

    bool nariRuns = nariPresent && probeNari(opts.prefix, platform.osName);

    if (opts.json) {
        std::string o = "{\n";
        auto quoted = [](const std::string &v) { return "\"" + jsonEscape(v) + "\""; };
        o += "  \"prefix\": " + quoted(opts.prefix) + ",\n";
        o += "  \"platform\": " + quoted(platform.osName + "-" + platform.arch) + ",\n";
        o += std::string("  \"installed\": ") + (installed ? "true" : "false") + ",\n";
        o += "  \"manifestPath\": " + quoted(manifestPath(opts.prefix)) + ",\n";
        if (!manifestError.empty()) {
            o += "  \"manifestError\": " + quoted(manifestError) + ",\n";
        }
        if (haveManifest && !manifest.nariVersion.empty()) {
            o += "  \"nariVersion\": " + quoted(manifest.nariVersion) + ",\n";
        }
        if (haveManifest && !manifest.npkgVersion.empty()) {
            o += "  \"npkgVersion\": " + quoted(manifest.npkgVersion) + ",\n";
        }
        if (haveManifest && !manifest.llvmVersion.empty()) {
            o += "  \"llvmVersion\": " + quoted(manifest.llvmVersion) + ",\n";
        }
        o += "  \"binaries\": [\n";
        for (size_t i = 0; i < bins.size(); i++) {
            o += "    {\"name\": " + quoted(bins[i].name) + ", \"path\": " + quoted(bins[i].path) +
                 ", \"present\": " + (bins[i].present ? "true" : "false") + ", \"executable\": " + (bins[i].executable ? "true" : "false") +
                 "}" + (i + 1 < bins.size() ? "," : "") + "\n";
        }
        o += "  ]";
        if (nariPresent) {
            o += std::string(",\n  \"nariRuns\": ") + (nariRuns ? "true" : "false");
        }
        if (!message.empty()) {
            o += ",\n  \"message\": " + quoted(message);
        }
        o += "\n}\n";
        app.print(o);
    } else {
        app.logf("{}", app.styled("nariup status", App::Style::Bold));
        app.logf("  Prefix:    {}", opts.prefix);
        app.logf("  Platform:  {}-{}", platform.osName, platform.arch);
        if (haveManifest && !manifest.nariVersion.empty()) {
            app.logf("  Nari:      {} (per manifest)", manifest.nariVersion);
        }
        if (haveManifest && !manifest.npkgVersion.empty()) {
            app.logf("  npkg:      {} (per manifest)", manifest.npkgVersion);
        }
        if (haveManifest && !manifest.llvmVersion.empty()) {
            app.logf("  LLVM:      {} (per manifest)", manifest.llvmVersion);
        }
        for (const Bin &b : bins) {
            if (b.present && b.executable) {
                app.logf("  {:<8}   {}", b.name, app.styled("present, executable", App::Style::Green));
            } else if (b.present) {
                app.logf("  {:<8}   {}", b.name, app.styled("present, NOT executable", App::Style::Red));
            } else {
                app.logf("  {:<8}   {}", b.name, app.styled("missing", App::Style::Red));
            }
        }
        if (nariPresent) {
            app.logf("  nari runs: {}", app.styled(nariRuns ? "true" : "false", nariRuns ? App::Style::Green : App::Style::Red));
        }
        if (!manifestError.empty()) {
            app.logf("  Manifest:  error: {}", manifestError);
        }
        if (!message.empty()) {
            app.logf("  {}", app.styled(message, App::Style::Yellow));
        }
    }

    return (installed && nariPresent && nariRuns) ? 0 : 1;
}
