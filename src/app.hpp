#pragma once

#include "cli.hpp"
#include <cctype>
#include <cstdio>
#include <format>
#include <string>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

struct App {
    FILE *in;
    FILE *out;
    FILE *err;
    bool interactive = false;
    bool quiet = false;
    bool color = false;
    bool eofSeen = false; // set when readLine hits EOF with no input

    App(FILE *i, FILE *o, FILE *e, bool interactive_, bool color_ = false)
        : in(i), out(o), err(e), interactive(interactive_), color(color_) {
    }

    enum class Style {
        Reset,
        Bold,
        Dim,
        Red,
        Green,
        Yellow,
        Blue,
        Cyan,
        Magenta
    };

    static const char *ansi(Style style) {
        switch (style) {
            case Style::Reset:
                return "\x1b[0m";
            case Style::Bold:
                return "\x1b[1m";
            case Style::Dim:
                return "\x1b[2m";
            case Style::Red:
                return "\x1b[31m";
            case Style::Green:
                return "\x1b[32m";
            case Style::Yellow:
                return "\x1b[33m";
            case Style::Blue:
                return "\x1b[34m";
            case Style::Cyan:
                return "\x1b[36m";
            case Style::Magenta:
                return "\x1b[35m";
        }
        return "";
    }

    std::string styled(const std::string &text, Style style) const {
        if (!color) {
            return text;
        }
        return std::string(ansi(style)) + text + "\x1b[0m";
    }

    template <typename... Args> void logf(std::format_string<Args...> fmt, Args &&...args) {
        if (quiet) {
            return;
        }
        std::string msg = std::format(fmt, std::forward<Args>(args)...);
        std::fwrite(msg.data(), 1, msg.size(), out);
        std::fputc('\n', out);
    }

    template <typename... Args> void errf(std::format_string<Args...> fmt, Args &&...args) {
        std::string msg = std::format(fmt, std::forward<Args>(args)...);
        if (color) {
            std::fputs("\x1b[31mnariup:\x1b[0m ", err);
        } else {
            std::fputs("nariup: ", err);
        }
        std::fwrite(msg.data(), 1, msg.size(), err);
        std::fputc('\n', err);
    }

    template <typename... Args> void warnf(std::format_string<Args...> fmt, Args &&...args) {
        errf("{}", styled(std::format("warning: {}", std::format(fmt, std::forward<Args>(args)...)), Style::Yellow));
    }

    void print(const std::string &s) {
        if (!s.empty()) {
            std::fwrite(s.data(), 1, s.size(), out);
        }
    }
    void printErr(const std::string &s) {
        if (!s.empty()) {
            std::fwrite(s.data(), 1, s.size(), err);
        }
    }

    // Reads one line (without the newline).
    // Returns false only when EOF is hit before any character
    bool readLine(std::string &line) {
        line.clear();
        eofSeen = false;
        bool any = false;
        int c;
        while ((c = std::fgetc(in)) != EOF) {
            any = true;
            if (c == '\n') {
                break;
            }
            if (c != '\r') {
                line += static_cast<char>(c);
            }
        }
        if (!any) {
            eofSeen = true;
        }
        return any;
    }

    std::string prompt(const std::string &label) {
        print(label);
        std::fflush(out);
        std::string line;
        if (!readLine(line)) {
            return "";
        }
        return line;
    }

    Choice confirm(const std::string &question, Choice choice) {
        if (!interactive) {
            return Choice::No;
        }
        std::string ans = prompt(question + (choice == Choice::Yes ? " [Y/n] " : " [y/N] "));
        std::string lower;
        for (char c : ans) {
            lower += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        size_t b = lower.find_first_not_of(" \t\r\n");
        size_t e = lower.find_last_not_of(" \t\r\n");
        lower = (b == std::string::npos) ? "" : lower.substr(b, e - b + 1);
        if (lower == "y" || lower == "yes") {
            return Choice::Yes;
        }
        if (lower == "n" || lower == "no") {
            return Choice::No;
        }
        return choice;
    }
};

inline bool stdinIsTerminal() {
#ifdef _WIN32
    return _isatty(_fileno(stdin)) != 0;
#else
    return isatty(STDIN_FILENO) != 0;
#endif
}
