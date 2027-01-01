#include "cli.hpp"
#include "platform.hpp"

#include <cctype>
#include <cstdlib>

CommonOptions defaultOptions() {
    CommonOptions opts;
    if (auto p = defaultPrefix()) {
        opts.prefix = *p;
    }
    if (const char *v = std::getenv("NARI_VERSION")) {
        opts.nari_version = v;
    }
    if (const char *v = std::getenv("NPKG_VERSION")) {
        opts.npkg_version = v;
    }
    if (const char *v = std::getenv("NARI_LLVM_VERSION")) {
        opts.llvm_version = v;
    }
    return opts;
}

static bool parseBoolValue(const std::string &s, bool &out) {
    std::string v;
    for (char c : s) {
        v += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    if (v == "true" || v == "1" || v == "yes" || v == "y" || v == "on") {
        out = true;
        return true;
    }
    if (v == "false" || v == "0" || v == "no" || v == "n" || v == "off") {
        out = false;
        return true;
    }
    return false;
}

bool parseFlags(const std::vector<std::string> &args, CommonOptions &opts, bool &help, std::string &error) {
    opts = defaultOptions();
    help = false;

    auto applyBoolFlag = [](CommonOptions &opt, const std::string &name) -> bool {
        if (name == "--with-npkg") {
            opt.npkg = Choice::Yes;
        } else if (name == "--no-npkg") {
            opt.npkg = Choice::No;
        } else if (name == "--with-llvm") {
            opt.llvm = Choice::Yes;
        } else if (name == "--no-llvm") {
            opt.llvm = Choice::No;
        } else if (name == "--yes" || name == "-y") {
            opt.yes = true;
        } else if (name == "--quiet" || name == "-q") {
            opt.quiet = true;
        } else if (name == "--purge") {
            opt.purge = true;
        } else if (name == "--json") {
            opt.json = true;
        } else if (name == "--force") {
            opt.force = true;
        } else if (name == "--check") {
            opt.check = true;
        } else {
            return false;
        }
        return true;
    };
    auto applyValueFlag = [](CommonOptions &opt, const std::string &name, const std::string &val) -> bool {
        if (name == "--version") {
            opt.nari_version = val;
            opt.version_explicit = true;
        } else if (name == "--npkg-version") {
            opt.npkg_version = val;
        } else if (name == "--llvm-version") {
            opt.llvm_version = val;
        } else if (name == "--prefix") {
            opt.prefix = val;
        } else {
            return false;
        }
        return true;
    };

    for (size_t i = 0; i < args.size(); i++) {
        std::string arg = args[i];
        std::string name = arg;
        std::string value;
        bool hasValue = false;
        if (arg.rfind("--", 0) == 0) {
            size_t eq = arg.find('=');
            if (eq != std::string::npos) {
                name = arg.substr(0, eq);
                value = arg.substr(eq + 1);
                hasValue = true;
            }
        }
        if (name == "-h" || name == "--help") {
            help = true;
            return true;
        }
        if (applyBoolFlag(opts, name)) {
            if (hasValue) {
                bool b;
                if (!parseBoolValue(value, b)) {
                    error = "invalid value '" + value + "' for " + name;
                    return false;
                }
                if (b) {
                    applyBoolFlag(opts, name);
                }
            } else {
                applyBoolFlag(opts, name);
            }
            continue;
        }
        if (name == "--version" || name == "--npkg-version" || name == "--llvm-version" || name == "--prefix") {
            if (!hasValue) {
                if (i + 1 >= args.size()) {
                    error = "flag " + name + " needs a value";
                    return false;
                }
                value = args[++i];
            }
            applyValueFlag(opts, name, value);
            continue;
        }
        error = "unknown option: " + arg;
        return false;
    }

    auto expanded = expandPrefix(opts.prefix);
    if (!expanded) {
        error = "cannot determine install prefix (set NARI_HOME or --prefix)";
        return false;
    }
    opts.prefix = *expanded;
    return true;
}

const char *general_usage = R"(nariup - Nari installer and manager

Usage:
  nariup                        Interactive menu (terminal only)
  nariup menu                   Interactive menu
  nariup install [options]      Install Nari (optionally npkg and LLVM AOT backend)
  nariup update [options]       Update Nari to the latest release
  nariup status [--json]        Show install status report
  nariup uninstall [options]    Remove the Nari toolchain
  nariup self-install           Install this binary into <prefix>/bin
  nariup self-update            Update nariup itself
  nariup version                Print version
  nariup help [command]         Show help

Run 'nariup help <command>' for per-command options.
)";

std::string usageFor(const std::string &command) {
    if (command == "install") {
        return R"(nariup install

Usage:
  nariup install [--version <tag>] [--with-npkg|--no-npkg]
                 [--npkg-version <tag>] [--with-llvm|--no-llvm]
                 [--llvm-version <tag>] [--prefix <dir>]
                 [--yes] [--quiet]

Options:
  --version <tag>       Install a specific Nari release (default: latest).
  --with-npkg           Install the npkg package manager without prompting.
  --no-npkg             Skip npkg without prompting.
  --npkg-version <tag>  Install a specific npkg release (default: latest).
  --with-llvm           Install the LLVM AOT backend without prompting.
  --no-llvm             Skip/remove the LLVM AOT backend without prompting.
  --llvm-version <tag>  Install a specific LLVM backend release (default: latest).
  --prefix <dir>        Install into <dir> instead of $NARI_HOME (~/.nari).
  --yes                 Do not prompt (optional components default to no).
  --quiet               Suppress non-error output.
)";
    }
    if (command == "update") {
        return R"(nariup update

Usage:
  nariup update [--version <tag>] [--with-npkg|--no-npkg]
                [--npkg-version <tag>] [--with-llvm|--no-llvm]
                [--llvm-version <tag>] [--prefix <dir>]
                [--yes] [--quiet]

Like install, but npkg and the LLVM backend are left untouched unless --with-npkg/--no-npkg or --with-llvm/--no-llvm is given.
)";
    }
    if (command == "status") {
        return R"(nariup status

Usage:
  nariup status [--prefix <dir>] [--json] [--quiet]

Reports current install status.
--json causes the report is emitted as a JSON object.
exit status is non-zero when no complete install is found.
)";
    }
    if (command == "uninstall") {
        return R"(nariup uninstall

Usage:
  nariup uninstall [--prefix <dir>] [--purge] [--yes] [--quiet]

Removes bin/nari, bin/naric, bin/nari-lsp, bin/npkg, lib/npkg, lib/llvm, the
manifest and the PATH entries nariup added, but keeps bin/nariup and any npkg package data.
--purge removes bin/nariup itself and the npkg data directories.
)";
    }
    if (command == "self-install") {
        return R"(nariup self-install

Usage:
  nariup self-install [--prefix <dir>] [--quiet]

Copies the running nariup binary into <prefix>/bin and adds that
directory to PATH in the user's shell startup files.
)";
    }
    if (command == "self-update") {
        return R"(nariup self-update

Usage:
  nariup self-update [--version <tag>] [--prefix <dir>] [--check] [--force] [--quiet]

Downloads the matching nariup release, verifies its SHA-256 sidecar, and
atomically replaces <prefix>/bin/nariup. On Termux the default prefix is
$PREFIX (where the bootstrap installs it).

Options:
  --version <tag>  Update to a specific nariup release (default: latest).
  --prefix <dir>   Install into <dir> instead of $NARI_HOME / ~/.nari.
  --check          Print whether an update is available; change nothing.
  --force          Reinstall even when the version is already current.
  --quiet          Suppress non-error output.
)";
    }
    if (command == "menu") {
        return R"(nariup menu

Opens the main installer menu
Requires a terminal.
)";
    }
    return general_usage;
}
