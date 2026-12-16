#pragma once

#include <cstdint>
#include <string>

extern const char *nariup_ver;

// Fetches release artifacts from the dist server (https://nari-lang.org).
// Falls back to GitHub Releases when the dist server is unreachable.
class Fetcher {
  public:
    Fetcher();
    std::string base; // no trailing slash

    // progress cb
    using ProgressFn = void (*)(void *ctx, uint64_t downloaded, uint64_t total);
    ProgressFn progress = nullptr;
    void *progressCtx = nullptr;

    std::string projectURL(const std::string &project) const;
    std::string releaseDownloadURL(const std::string &project, const std::string &version, const std::string &asset) const;

    bool latestRelease(const std::string &project, std::string &versionOut, std::string &error);
    bool resolveVersion(const std::string &project, const std::string &requested, std::string &versionOut, std::string &error);

    bool download(const std::string &url, const std::string &destPath, std::string &error);
    bool downloadBytes(const std::string &url, std::string &bytesOut, std::string &error);

  private:
    bool allowed(const std::string &url) const;
    bool isLoopbackBase() const;
    bool isPrivateLanBase() const;
    bool allowHttpBase() const {
        return isLoopbackBase() || isPrivateLanBase();
    }
    bool downloadOnce(const std::string &url, const std::string &destPath, std::string &error);
    bool downloadBytesOnce(const std::string &url, std::string &bytesOut, std::string &error);
    bool allowGithubFallback = false;
};
