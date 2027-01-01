#pragma once

#include <string>
#include <vector>

enum class Choice {
    Undecided,
    Yes,
    No
};

struct CommonOptions {
    std::string prefix;
    std::string nari_version; // requested Nari tag ("" = latest)
    std::string npkg_version; // requested npkg tag ("" = latest)
    Choice npkg = Choice::Undecided;
    std::string llvm_version; // requested LLVM backend tag ("" = latest)
    Choice llvm = Choice::Undecided;
    bool yes = false;
    bool quiet = false;
    bool purge = false;
    bool json = false;
    bool force = false;
    bool check = false;
    bool version_explicit = false;
};

CommonOptions defaultOptions();

// returns false with `error` set on unknown/malformed flags.
bool parseFlags(const std::vector<std::string> &args, CommonOptions &opts, bool &help, std::string &error);

std::string usageFor(const std::string &command);
extern const char *general_usage;
