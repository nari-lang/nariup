#include "fetch.hpp"
#include "platform.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <curl/curl.h>
#include <filesystem>
#include <optional>

namespace fs = std::filesystem;

static std::string trimRightSlash(std::string s) {
    while (!s.empty() && s.back() == '/') {
        s.pop_back();
    }
    return s;
}

Fetcher::Fetcher() {
    const char *env = std::getenv("NARIUP_DOWNLOAD_BASE_URL");
    allowGithubFallback = !(env && *env);
    base = (env && *env) ? trimRightSlash(env) : "https://nari-lang.org";
}

bool Fetcher::isLoopbackBase() const {
    return base.rfind("http://127.0.0.1", 0) == 0 || base.rfind("http://localhost", 0) == 0 || base.rfind("http://[::1]", 0) == 0;
}

bool Fetcher::isPrivateLanBase() const {
    // plain http is tolerated for private LANs
    size_t schemeEnd = base.find("://");
    if (schemeEnd == std::string::npos) {
        return false;
    }
    std::string rest = base.substr(schemeEnd + 3);
    std::string host = rest.substr(0, rest.find_first_of(":/["));
    if (host.rfind("192.168.", 0) == 0 || host.rfind("10.", 0) == 0) {
        return true;
    }
    if (host.rfind("172.", 0) == 0) {
        size_t dot = host.find('.', 4);
        if (dot != std::string::npos) {
            int second = std::atoi(host.substr(4, dot - 4).c_str());
            return second >= 16 && second <= 31;
        }
    }
    return false;
}

bool Fetcher::allowed(const std::string &url) const {
    if (url.rfind("https://", 0) == 0) {
        return true;
    }
    return allowHttpBase() && url.rfind("http://", 0) == 0;
}

std::string Fetcher::projectURL(const std::string &project) const {
    return base + "/download/" + project;
}

std::string Fetcher::releaseDownloadURL(const std::string &project, const std::string &version, const std::string &asset) const {
    std::string u = base + "/download/" + project + "/" + version;
    if (!asset.empty()) {
        u += "/" + asset;
    }
    return u;
}

namespace {

std::string githubRepoFor(const std::string &project) {
    return "nari-lang/" + project;
}

// Maps a dist-server URL to its GitHub equivalent
std::optional<std::string> githubFallbackURL(const std::string &base, const std::string &url) {
    std::string prefix = base + "/download/";
    if (url.rfind(prefix, 0) != 0) {
        return std::nullopt;
    }
    std::string rest = url.substr(prefix.size());
    size_t s1 = rest.find('/');
    size_t s2 = s1 == std::string::npos ? s1 : rest.find('/', s1 + 1);
    if (s2 == std::string::npos || rest.find('/', s2 + 1) != std::string::npos) {
        return std::nullopt;
    }
    std::string project = rest.substr(0, s1);
    std::string version = rest.substr(s1 + 1, s2 - s1 - 1);
    std::string asset = rest.substr(s2 + 1);
    if (project.empty() || version.empty() || version == "latest" || asset.empty()) {
        return std::nullopt;
    }
    return "https://github.com/" + githubRepoFor(project) + "/releases/download/" + version + "/" + asset;
}

// Extracts the "version" string from a latest.json document:
// {"project":"nari","version":"v0.4.2","assets":[...]}
std::optional<std::string> parseVersionField(const std::string &json) {
    size_t key = json.find("\"version\"");
    if (key == std::string::npos) {
        return std::nullopt;
    }
    size_t colon = json.find(':', key);
    if (colon == std::string::npos) {
        return std::nullopt;
    }
    size_t open = json.find('"', colon);
    if (open == std::string::npos) {
        return std::nullopt;
    }
    size_t close = json.find('"', open + 1);
    if (close == std::string::npos) {
        return std::nullopt;
    }
    return json.substr(open + 1, close - open - 1);
}

} // namespace

namespace {

struct CurlGuard {
    CURL *handle = nullptr;
    CurlGuard() : handle(curl_easy_init()) {
    }
    ~CurlGuard() {
        if (handle) {
            curl_easy_cleanup(handle);
        }
    }
    CurlGuard(const CurlGuard &) = delete;
    CurlGuard &operator=(const CurlGuard &) = delete;
};

size_t discardWrite(void *, size_t size, size_t nmemb, void *) {
    return size * nmemb;
}

struct FileSink {
    FILE *file = nullptr;
    bool failed = false;
};
size_t fileWrite(void *ptr, size_t size, size_t nmemb, void *userdata) {
    auto *sink = static_cast<FileSink *>(userdata);
    size_t n = size * nmemb;
    if (std::fwrite(ptr, 1, n, sink->file) != n) {
        sink->failed = true;
        return 0;
    }
    return n;
}

struct BufferSink {
    std::string *out = nullptr;
    size_t limit = 0;
};
size_t bufferWrite(void *ptr, size_t size, size_t nmemb, void *userdata) {
    auto *sink = static_cast<BufferSink *>(userdata);
    size_t n = size * nmemb;
    if (sink->out->size() + n > sink->limit) {
        return 0; // abort: too large
    }
    sink->out->append(static_cast<char *>(ptr), n);
    return n;
}

struct DownloadState {
    Fetcher *self = nullptr;
    std::chrono::steady_clock::time_point started;
    bool aborted = false;
};

int xferProgressCallback(void *userdata, curl_off_t dltotal, curl_off_t dlnow, curl_off_t /*ultotal*/, curl_off_t /*ulnow*/) {
    auto *state = static_cast<DownloadState *>(userdata);
    if (!state) {
        return 0;
    }
    if (state->self && state->self->progress) {
        state->self->progress(state->self->progressCtx, uint64_t(dlnow), dltotal > 0 ? uint64_t(dltotal) : 0);
    }
    return 0;
}

bool performSetup(bool allowHttp, CURL *curl, const std::string &url, long timeoutSecs) {
    if (!curl) {
        return false;
    }
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 10L);
    // don't silently downgrade https -> http on redirect.
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, allowHttp ? "http,https" : "https");
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, allowHttp ? "http,https" : "https");
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 30L);
    if (timeoutSecs > 0) {
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeoutSecs);
    }
    curl_easy_setopt(curl, CURLOPT_USERAGENT, ("nariup/" + std::string(nariup_ver)).c_str());
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    return true;
}

std::string curlError(CURL *curl, CURLcode rc, const std::string &what) {
    long httpCode = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
    std::string msg = what + ": " + curl_easy_strerror(rc);
    if (httpCode > 0) {
        msg += " (HTTP " + std::to_string(httpCode) + ")";
    }
    return msg;
}

} // namespace

bool Fetcher::latestRelease(const std::string &project, std::string &versionOut, std::string &error) {
    std::string url = projectURL(project) + "/latest.json";
    std::string body;
    std::string distError;
    if (downloadBytesOnce(url, body, distError)) {
        if (auto tag = parseVersionField(body)) {
            if (auto normalized = normalizeVersion(*tag)) {
                versionOut = *normalized;
                return true;
            }
        }
        distError = "unexpected latest.json from " + url;
    }

    if (!allowGithubFallback) {
        error = "resolving latest release for " + project + ": " + distError;
        return false;
    }

    // Fallback: GitHub releases/latest redirect trick.
    std::string repo = githubRepoFor(project);
    std::string ghUrl = "https://github.com/" + repo + "/releases/latest";
    CurlGuard guard;
    if (!performSetup(false, guard.handle, ghUrl, 30)) {
        error = "resolving latest release for " + project + ": " + distError;
        return false;
    }
    curl_easy_setopt(guard.handle, CURLOPT_WRITEFUNCTION, &discardWrite);
    CURLcode rc = curl_easy_perform(guard.handle);
    if (rc != CURLE_OK) {
        error = "resolving latest release for " + project + ": " + distError +
                "; github fallback failed: " + curlError(guard.handle, rc, "GET " + ghUrl);
        return false;
    }
    char *effective = nullptr;
    curl_easy_getinfo(guard.handle, CURLINFO_EFFECTIVE_URL, &effective);
    std::string finalUrl = effective ? effective : "";
    size_t slash = finalUrl.find_last_of('/');
    std::string tag = (slash == std::string::npos) ? finalUrl : finalUrl.substr(slash + 1);
    if (tag.empty() || tag == "releases" || tag == "latest") {
        error = "no published releases found for " + project + ": " + distError;
        return false;
    }
    auto normalized = normalizeVersion(tag);
    if (!normalized) {
        error = "unexpected release tag: " + tag;
        return false;
    }
    versionOut = *normalized;
    return true;
}

bool Fetcher::resolveVersion(const std::string &project, const std::string &requested, std::string &versionOut, std::string &error) {
    // Trim whitespace like normalizeVersion does.
    std::string req;
    for (char c : requested) {
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') {
            req += c;
        }
    }
    if (!req.empty()) {
        auto normalized = normalizeVersion(requested);
        if (!normalized) {
            error = "invalid version: " + requested;
            return false;
        }
        versionOut = *normalized;
        return true;
    }
    return latestRelease(project, versionOut, error);
}

bool Fetcher::downloadOnce(const std::string &url, const std::string &destPath, std::string &error) {
    if (!allowed(url)) {
        error = "refusing non-https URL: " + url;
        return false;
    }
    std::error_code ec;
    fs::create_directories(fs::path(destPath).parent_path(), ec);

    for (int attempt = 0; attempt < 3; attempt++) {
        FILE *file = std::fopen(destPath.c_str(), "wb");
        if (!file) {
            error = "cannot create " + destPath;
            return false;
        }

        FileSink sink{ file, false };
        DownloadState state{ this, std::chrono::steady_clock::now(), false };
        CurlGuard guard;
        bool ok = performSetup(allowHttpBase(), guard.handle, url, 0) &&
                  (curl_easy_setopt(guard.handle, CURLOPT_WRITEFUNCTION, &fileWrite), true) &&
                  (curl_easy_setopt(guard.handle, CURLOPT_WRITEDATA, &sink), true);
        CURLcode rc = CURLE_FAILED_INIT;
        if (ok) {
            // abort a stalled transfer.
            curl_easy_setopt(guard.handle, CURLOPT_LOW_SPEED_LIMIT, 1024L);
            curl_easy_setopt(guard.handle, CURLOPT_LOW_SPEED_TIME, 30L);
            curl_easy_setopt(guard.handle, CURLOPT_NOPROGRESS, 0L);
            curl_easy_setopt(guard.handle, CURLOPT_XFERINFODATA, &state);
            curl_easy_setopt(guard.handle, CURLOPT_XFERINFOFUNCTION, &xferProgressCallback);
            rc = curl_easy_perform(guard.handle);
        }
        std::fclose(file);
        if (ok && rc == CURLE_OK && !sink.failed) {
            return true;
        }

        bool retryable = state.aborted || rc == CURLE_OPERATION_TIMEDOUT;
        if (retryable && attempt < 2) {
            continue; // fresh connection, file truncated
        }

        if (sink.failed) {
            error = "writing download to " + destPath;
        } else if (state.aborted) {
            error = "download too slow (connection throttled): " + url;
        } else if (rc == CURLE_OPERATION_TIMEDOUT) {
            error = "download timed out (connection stalled or too slow): " + url + " - check your network connection and retry";
        } else {
            error = "downloading " + url + " (does the release exist for this platform?): " + curlError(guard.handle, rc, "GET " + url);
        }
        std::error_code rec;
        fs::remove(fs::path(destPath), rec);
        return false;
    }
    return false; // unreachable: loop always returns
}

bool Fetcher::downloadBytesOnce(const std::string &url, std::string &bytesOut, std::string &error) {
    if (!allowed(url)) {
        error = "refusing non-https URL: " + url;
        return false;
    }
    bytesOut.clear();
    BufferSink sink{ &bytesOut, 1 << 20 };
    CurlGuard guard;
    if (!performSetup(allowHttpBase(), guard.handle, url, 30)) {
        error = "curl init failed";
        return false;
    }
    curl_easy_setopt(guard.handle, CURLOPT_WRITEFUNCTION, &bufferWrite);
    curl_easy_setopt(guard.handle, CURLOPT_WRITEDATA, &sink);
    CURLcode rc = curl_easy_perform(guard.handle);
    if (rc != CURLE_OK) {
        error = curlError(guard.handle, rc, "GET " + url);
        return false;
    }
    return true;
}

bool Fetcher::download(const std::string &url, const std::string &destPath, std::string &error) {
    if (downloadOnce(url, destPath, error)) {
        return true;
    }
    if (!allowGithubFallback) {
        return false;
    }
    auto fallback = githubFallbackURL(base, url);
    if (!fallback) {
        return false;
    }
    std::string firstError = error;
    if (downloadOnce(*fallback, destPath, error)) {
        return true;
    }
    error = firstError;
    return false;
}

bool Fetcher::downloadBytes(const std::string &url, std::string &bytesOut, std::string &error) {
    if (downloadBytesOnce(url, bytesOut, error)) {
        return true;
    }
    if (!allowGithubFallback) {
        return false;
    }
    auto fallback = githubFallbackURL(base, url);
    if (!fallback) {
        return false;
    }
    std::string firstError = error;
    if (downloadBytesOnce(*fallback, bytesOut, error)) {
        return true;
    }
    error = firstError;
    return false;
}
