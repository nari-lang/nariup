#include "menu.hpp"
#include "cli.hpp"
#include "install.hpp"
#include "pathmgr.hpp"
#include "platform.hpp"
#include "status.hpp"
#include "uninstall.hpp"

#include <string>

static std::string trimStr(const std::string &s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) {
        return "";
    }
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

static void menuInstall(App &app, bool update) {
    CommonOptions opts = defaultOptions();

    std::string v = trimStr(app.prompt("Version to install [latest]: "));
    if (!v.empty()) {
        opts.nari_version = v;
    }
    std::string p = trimStr(app.prompt("Install prefix [" + opts.prefix + "]: "));
    if (!p.empty()) {
        auto expanded = expandPrefix(p);
        if (!expanded) {
            app.errf("cannot determine install prefix");
            return;
        }
        opts.prefix = *expanded;
    }
    if (!update) {
        opts.npkg = app.confirm("Install npkg (the Nari package manager)?", Choice::Yes);
    } else if (app.confirm("Also install/update npkg?", Choice::No) == Choice::Yes) {
        opts.npkg = Choice::Yes;
    }
    std::string platErr;
    if (auto platform = currentPlatform(platErr); platform && llvmSupported(*platform)) {
        if (!update) {
            opts.llvm = app.confirm("Install the LLVM AOT backend (needed for 'naric --aot')?", Choice::Yes);
        } else if (app.confirm("Also install/update the LLVM AOT backend?", Choice::No) == Choice::Yes) {
            opts.llvm = Choice::Yes;
        }
    }

    std::string error;
    if (!doInstall(app, opts, update ? InstallMode::Update : InstallMode::Install, error)) {
        app.errf("{}", error);
    }
}

static void menuNpkg(App &app) {
    CommonOptions opts = defaultOptions();
    std::string v = trimStr(app.prompt("npkg version [latest]: "));
    if (!v.empty()) {
        opts.npkg_version = v;
    }
    std::string error;
    if (!installNpkgOnly(app, opts, error)) {
        app.errf("{}", error);
        return;
    }
    ensurePath(app, opts.prefix);
    app.logf("npkg ready: try 'npkg search <query>'");
}

static void menuUninstall(App &app) {
    CommonOptions opts = defaultOptions();
    std::string p = trimStr(app.prompt("Install prefix [" + opts.prefix + "]: "));
    if (!p.empty()) {
        auto expanded = expandPrefix(p);
        if (!expanded) {
            app.errf("cannot determine install prefix");
            return;
        }
        opts.prefix = *expanded;
    }
    if (app.confirm("Also purge npkg package data under ~/.nari?", Choice::No) == Choice::Yes) {
        opts.purge = true;
    }
    std::string error;
    if (!doUninstall(app, opts, error)) {
        app.errf("{}", error);
    }
}

static void menuSelfUpdate(App &app) {
    if (app.confirm("Update nariup to the latest release?", Choice::Yes) == Choice::Yes) {
        cmdSelfUpdate(app, {});
    }
}

int runMenu(App &app) {
    while (true) {
        std::string menu = "\n" + app.styled("nariup - Nari installer / manager", App::Style::Bold) + "\n\n";
        auto item = [&](const char *key, const char *label) { menu += "  " + app.styled(key, App::Style::Cyan) + ") " + label + "\n"; };
        item("1", "Install Nari");
        item("2", "Update Nari to latest");
        item("3", "Install / update npkg");
        item("4", "Status");
        item("5", "Update nariup");
        item("6", "Uninstall Nari (keeps nariup)");
        item("7", "Quit");
        app.print(menu);

        std::string choice = trimStr(app.prompt(app.styled("Select an option [1-7]: ", App::Style::Bold)));
        // prompt() returns "" both for empty input and EOF
        if (app.eofSeen) {
            app.print("\n");
            return 0;
        }
        if (choice == "1") {
            menuInstall(app, false);
        } else if (choice == "2") {
            menuInstall(app, true);
        } else if (choice == "3") {
            menuNpkg(app);
        } else if (choice == "4") {
            cmdStatus(app, {});
        } else if (choice == "5") {
            menuSelfUpdate(app);
        } else if (choice == "6") {
            menuUninstall(app);
        } else if (choice == "7" || choice.empty()) {
            return 0;
        } else {
            app.errf("unknown option: {} (enter 1-7)", choice);
        }
    }
}
