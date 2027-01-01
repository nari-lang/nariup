#pragma once

#include <string>
#include <vector>

// nariup's record of what it installed under a prefix, stored at <prefix>/nariup/manifest.json
struct Manifest {
    int schemaVersion = 1;
    std::string prefix;
    std::string platform; // e.g. linux-x86_64
    std::string nariVersion;
    std::string nariAsset;
    std::string nariSha256;
    std::string nariInstalledAt;
    std::string npkgVersion;
    std::string npkgAsset;
    std::string npkgSha256;
    std::string llvmVersion;
    std::string llvmAsset;
    std::string llvmSha256;
    std::string nariupVersion;
    std::vector<std::string> pathEntries; // rc files nariup edited
    std::string fishSnippet;
};

inline constexpr int kManifestSchemaVersion = 1;

// `error` is set when a manifest exists but could not be read/parsed.
bool loadManifest(const std::string &prefix, Manifest &out, std::string &error);
bool saveManifest(const std::string &prefix, const Manifest &m, std::string &error);

std::string jsonEscape(const std::string &s);
std::string manifestToJson(const Manifest &m);
bool manifestFromJson(const std::string &text, Manifest &out, std::string &error);
