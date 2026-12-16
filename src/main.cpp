#include "app.hpp"
#include "cli.hpp"
#include "install.hpp"
#include "menu.hpp"
#include "platform.hpp"
#include "selfinstall.hpp"
#include "status.hpp"
#include "uninstall.hpp"

#include <cstdio>
#include <string>
#include <vector>

static int runHelp(App &app, const std::vector<std::string> &args) {
    if (args.empty()) {
        app.print(general_usage);
        return 0;
    }
    const std::string &cmd = args[0];
    if (cmd == "install" || cmd == "update" || cmd == "status" || cmd == "uninstall" || cmd == "self-install" || cmd == "self-update" ||
        cmd == "menu") {
        app.print(usageFor(cmd));
        return 0;
    }
    app.errf("unknown command: {}", cmd);
    app.printErr(general_usage);
    return 2;
}

static int run(const std::vector<std::string> &args, App &app) {
    if (args.empty()) {
        if (!app.interactive) {
            app.printErr(general_usage);
            return 2;
        }
        return runMenu(app);
    }
    const std::string &cmd = args[0];
    std::vector<std::string> rest(args.begin() + 1, args.end());

    if (cmd == "help" || cmd == "-h" || cmd == "--help") {
        return runHelp(app, rest);
    }
    if (cmd == "version" || cmd == "--version" || cmd == "-v" || cmd == "-version") {
        std::string err;
        auto p = currentPlatform(err);
        std::string plat = p ? (p->osName + "/" + p->arch) : "unknown";
        app.print(std::format("nariup {} ({})\n", nariup_ver, plat));
        return 0;
    }
    if (cmd == "install") {
        return cmdInstall(app, rest, false);
    }
    if (cmd == "update" || cmd == "upgrade") {
        return cmdInstall(app, rest, true);
    }
    if (cmd == "status" || cmd == "doctor") {
        return cmdStatus(app, rest);
    }
    if (cmd == "uninstall" || cmd == "remove") {
        return cmdUninstall(app, rest);
    }
    if (cmd == "self-install") {
        return cmdSelfInstall(app, rest);
    }
    if (cmd == "self-update") {
        return cmdSelfUpdate(app, rest);
    }
    if (cmd == "menu") {
        if (!app.interactive) {
            app.errf("menu requires a terminal");
            return 2;
        }
        return runMenu(app);
    }
    app.errf("unknown command: {}", cmd);
    app.printErr(general_usage);
    return 2;
}

int main(int argc, char **argv) {
    App app(stdin, stdout, stderr, stdinIsTerminal(), supportsAnsiOutput());
    std::vector<std::string> args;
    for (int i = 1; i < argc; i++) {
        args.emplace_back(argv[i]);
    }
    return run(args, app);
}
