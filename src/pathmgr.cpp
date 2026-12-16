#include "pathmgr.hpp"
#include "platform.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>

namespace fs = std::filesystem;

static const char *marker = "# Added by nariup";

static bool pathContains(const std::string &rcPath, const std::string &bin) {
    std::string content;
    return readFile(rcPath, content) && content.find(bin) != std::string::npos;
}

static bool appendPathBlock(const std::string &rcPath, const std::string &prefix) {
    FILE *f = std::fopen(rcPath.c_str(), "a");
    if (!f) {
        return false;
    }
    std::string block = "\n" + std::string(marker) + "\nexport PATH=\"" + prefix + "/bin:$PATH\"\n";
    bool ok = std::fwrite(block.data(), 1, block.size(), f) == block.size();
    if (std::fclose(f) != 0) {
        ok = false;
    }
    return ok;
}

// Splits on '\n' like repeated getline.
// a trailing newline does not produce a final empty line.
static std::vector<std::string> splitLines(const std::string &content) {
    std::vector<std::string> lines;
    size_t pos = 0;
    while (pos < content.size()) {
        size_t nl = content.find('\n', pos);
        if (nl == std::string::npos) {
            lines.push_back(content.substr(pos));
            break;
        }
        lines.push_back(content.substr(pos, nl - pos));
        pos = nl + 1;
    }
    return lines;
}

static bool removePathBlocks(const std::string &rcPath) {
    std::string content;
    if (!readFile(rcPath, content)) {
        return false;
    }
    if (content.find(marker) == std::string::npos) {
        return false;
    }

    std::vector<std::string> lines = splitLines(content);
    bool trailingNewline = !content.empty() && content.back() == '\n';

    std::vector<std::string> out;
    bool skipNext = false;
    bool changed = false;
    for (const std::string &l : lines) {
        if (skipNext) {
            skipNext = false;
            changed = true;
            continue;
        }
        if (l == marker) {
            skipNext = true;
            changed = true;
            continue;
        }
        out.push_back(l);
    }
    if (!changed) {
        return false;
    }

    std::string result;
    for (size_t i = 0; i < out.size(); i++) {
        result += out[i];
        if (i + 1 < out.size() || trailingNewline) {
            result += "\n";
        }
    }
    return writeFile(rcPath, result);
}

PathResult ensurePath(App &app, const std::string &prefix) {
    PathResult res;
    auto homeOpt = homeDir();
    std::string bin = binDir(prefix);
    if (!homeOpt) {
        app.logf("Add this to your shell's startup file:");
        app.logf("  export PATH=\"{}/bin:$PATH\"", prefix);
        return res;
    }
    std::string home = *homeOpt;

    auto addToRc = [&](const std::string &rc) {
        if (!pathContains(rc, bin)) {
            if (appendPathBlock(rc, prefix)) {
                app.logf("Added {} to PATH in {}", bin, rc);
                res.edited.push_back(rc);
            } else {
                app.errf("could not update {}", rc);
            }
        }
    };

    std::string shell = shellBasename();
    if (shell == "bash") {
        addToRc((fs::path(home) / ".bashrc").string());
        if (fileExists((fs::path(home) / ".bash_profile").string())) {
            addToRc((fs::path(home) / ".bash_profile").string());
        }
    } else if (shell == "zsh") {
        const char *zd = std::getenv("ZDOTDIR");
        std::string dir = (zd && *zd) ? zd : home;
        addToRc((fs::path(dir) / ".zshrc").string());
    } else if (shell == "fish") {
        const char *xdg = std::getenv("XDG_CONFIG_HOME");
        fs::path confDir = (xdg && *xdg) ? fs::path(xdg) : fs::path(home) / ".config";
        fs::path snippet = confDir / "fish" / "conf.d" / "nari.fish";
        res.fish = snippet.string();
        if (!fileExists(snippet.string())) {
            std::error_code ec;
            fs::create_directories(snippet.parent_path(), ec);
            std::string content = "fish_add_path --global \"" + prefix + "/bin\"\n";
            if (writeFile(snippet.string(), content)) {
                app.logf("Added {} to PATH in {}", bin, snippet.string());
            } else {
                app.errf("could not write {}", snippet.string());
            }
        }
    } else if (shell == "sh" || shell == "dash" || shell == "ash") {
        addToRc((fs::path(home) / ".profile").string());
    } else {
        app.logf("Add this to your shell's startup file:");
        app.logf("  export PATH=\"{}/bin:$PATH\"", prefix);
    }
    return res;
}

void cleanAllRcFiles(App &app) {
    auto homeOpt = homeDir();
    if (!homeOpt) {
        return;
    }
    std::string home = *homeOpt;
    const char *zd = std::getenv("ZDOTDIR");
    std::string zdotdir = (zd && *zd) ? zd : home;
    for (const std::string &rc : {
             (fs::path(home) / ".bashrc").string(),
             (fs::path(home) / ".bash_profile").string(),
             (fs::path(zdotdir) / ".zshrc").string(),
             (fs::path(home) / ".profile").string(),
         }) {
        if (removePathBlocks(rc)) {
            app.logf("Removed PATH entry from {}", rc);
        }
    }
    const char *xdg = std::getenv("XDG_CONFIG_HOME");
    fs::path confDir = (xdg && *xdg) ? fs::path(xdg) : fs::path(home) / ".config";
    fs::path snippet = confDir / "fish" / "conf.d" / "nari.fish";
    std::error_code ec;
    if (fs::exists(snippet, ec) && fs::remove(snippet, ec)) {
        app.logf("Removed {}", snippet.string());
    }
}
