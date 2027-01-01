#include "manifest.hpp"
#include "platform.hpp"

#include <cctype>
#include <cstdio>
#include <filesystem>
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;

static long processId() {
#ifdef _WIN32
    return static_cast<long>(::_getpid());
#else
    return static_cast<long>(::getpid());
#endif
}

std::string jsonEscape(const std::string &s) {
    std::string out;
    for (unsigned char c : s) {
        switch (c) {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\t':
                out += "\\t";
                break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    return out;
}

std::string manifestToJson(const Manifest &m) {
    std::string o = "{\n";
    auto strField = [&](const char *key, const std::string &v, bool comma) {
        if (!v.empty()) {
            o += "  \"";
            o += key;
            o += "\": \"";
            o += jsonEscape(v);
            o += "\"";
            if (comma) {
                o += ",";
            }
            o += "\n";
        }
    };
    o += "  \"schemaVersion\": " + std::to_string(m.schemaVersion) + ",\n";
    strField("prefix", m.prefix, true);
    strField("platform", m.platform, true);
    strField("nariVersion", m.nariVersion, true);
    strField("nariAsset", m.nariAsset, true);
    strField("nariSha256", m.nariSha256, true);
    strField("nariInstalledAt", m.nariInstalledAt, true);
    strField("npkgVersion", m.npkgVersion, true);
    strField("npkgAsset", m.npkgAsset, true);
    strField("npkgSha256", m.npkgSha256, true);
    strField("llvmVersion", m.llvmVersion, true);
    strField("llvmAsset", m.llvmAsset, true);
    strField("llvmSha256", m.llvmSha256, true);
    strField("nariupVersion", m.nariupVersion, !m.pathEntries.empty() || !m.fishSnippet.empty());
    if (!m.pathEntries.empty()) {
        o += "  \"pathEntries\": [";
        for (size_t i = 0; i < m.pathEntries.size(); i++) {
            if (i) {
                o += ", ";
            }
            o += "\"" + jsonEscape(m.pathEntries[i]) + "\"";
        }
        o += "]";
        if (!m.fishSnippet.empty()) {
            o += ",";
        }
        o += "\n";
    }
    strField("fishSnippet", m.fishSnippet, false);
    o += "}\n";
    return o;
}

namespace {

struct Parser {
    const std::string &s;
    size_t pos = 0;
    std::string error;

    void skipWs() {
        while (pos < s.size() && std::isspace(static_cast<unsigned char>(s[pos]))) {
            pos++;
        }
    }
    bool consume(char c) {
        skipWs();
        if (pos < s.size() && s[pos] == c) {
            pos++;
            return true;
        }
        return false;
    }
    static void appendUtf8(std::string &out, unsigned cp) {
        if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }
    bool parseString(std::string &out) {
        skipWs();
        if (pos >= s.size() || s[pos] != '"') {
            error = "expected string";
            return false;
        }
        pos++;
        out.clear();
        while (pos < s.size()) {
            char c = s[pos++];
            if (c == '"') {
                return true;
            }
            if (c == '\\') {
                if (pos >= s.size()) {
                    break;
                }
                char e = s[pos++];
                switch (e) {
                    case '"':
                        out += '"';
                        break;
                    case '\\':
                        out += '\\';
                        break;
                    case '/':
                        out += '/';
                        break;
                    case 'b':
                        out += '\b';
                        break;
                    case 'f':
                        out += '\f';
                        break;
                    case 'n':
                        out += '\n';
                        break;
                    case 'r':
                        out += '\r';
                        break;
                    case 't':
                        out += '\t';
                        break;
                    case 'u': {
                        if (pos + 4 > s.size()) {
                            error = "bad \\u escape";
                            return false;
                        }
                        unsigned cp = 0;
                        for (int i = 0; i < 4; i++) {
                            char h = s[pos++];
                            cp <<= 4;
                            if (h >= '0' && h <= '9') {
                                cp += unsigned(h - '0');
                            } else if (h >= 'a' && h <= 'f') {
                                cp += unsigned(h - 'a' + 10);
                            } else if (h >= 'A' && h <= 'F') {
                                cp += unsigned(h - 'A' + 10);
                            } else {
                                error = "bad \\u escape";
                                return false;
                            }
                        }
                        // Surrogate pair: combine when present.
                        if (cp >= 0xD800 && cp <= 0xDBFF && pos + 6 <= s.size() && s[pos] == '\\' && s[pos + 1] == 'u') {
                            size_t save = pos;
                            pos += 2;
                            unsigned lo = 0;
                            bool ok = true;
                            for (int i = 0; i < 4; i++) {
                                char h = s[pos++];
                                lo <<= 4;
                                if (h >= '0' && h <= '9') {
                                    lo += unsigned(h - '0');
                                } else if (h >= 'a' && h <= 'f') {
                                    lo += unsigned(h - 'a' + 10);
                                } else if (h >= 'A' && h <= 'F') {
                                    lo += unsigned(h - 'A' + 10);
                                } else {
                                    ok = false;
                                    break;
                                }
                            }
                            if (ok && lo >= 0xDC00 && lo <= 0xDFFF) {
                                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            } else {
                                pos = save;
                            }
                        }
                        appendUtf8(out, cp);
                        break;
                    }
                    default:
                        error = "bad escape";
                        return false;
                }
            } else {
                out += c;
            }
        }
        error = "unterminated string";
        return false;
    }
    bool parseNumber(long &out) {
        skipWs();
        size_t start = pos;
        if (pos < s.size() && s[pos] == '-') {
            pos++;
        }
        while (pos < s.size() && std::isdigit(static_cast<unsigned char>(s[pos]))) {
            pos++;
        }
        if (pos == start) {
            error = "expected number";
            return false;
        }
        out = std::stol(s.substr(start, pos - start));
        return true;
    }
    bool skipValue() {
        skipWs();
        if (pos >= s.size()) {
            error = "unexpected end";
            return false;
        }
        char c = s[pos];
        if (c == '"') {
            std::string tmp;
            return parseString(tmp);
        }
        if (c == '{') {
            pos++;
            if (consume('}')) {
                return true;
            }
            while (true) {
                std::string key;
                if (!parseString(key) || !consume(':') || !skipValue()) {
                    return false;
                }
                if (consume('}')) {
                    return true;
                }
                if (!consume(',')) {
                    error = "expected ',' in object";
                    return false;
                }
            }
        }
        if (c == '[') {
            pos++;
            if (consume(']')) {
                return true;
            }
            while (true) {
                if (!skipValue()) {
                    return false;
                }
                if (consume(']')) {
                    return true;
                }
                if (!consume(',')) {
                    error = "expected ',' in array";
                    return false;
                }
            }
        }
        // number / true / false / null: read to delimiter.
        size_t start = pos;
        while (pos < s.size() && s[pos] != ',' && s[pos] != '}' && s[pos] != ']' && !std::isspace(static_cast<unsigned char>(s[pos]))) {
            pos++;
        }
        if (pos == start) {
            error = "bad value";
            return false;
        }
        return true;
    }
    bool parseStringArray(std::vector<std::string> &out) {
        if (!consume('[')) {
            error = "expected array";
            return false;
        }
        out.clear();
        if (consume(']')) {
            return true;
        }
        while (true) {
            std::string v;
            if (!parseString(v)) {
                return false;
            }
            out.push_back(v);
            if (consume(']')) {
                return true;
            }
            if (!consume(',')) {
                error = "expected ',' in array";
                return false;
            }
        }
    }
};

} // namespace

bool manifestFromJson(const std::string &text, Manifest &out, std::string &error) {
    Parser p{ text, 0, "" };
    out = Manifest{};
    if (!p.consume('{')) {
        error = "manifest: expected '{'";
        return false;
    }
    if (!p.consume('}')) {
        while (true) {
            std::string key;
            if (!p.parseString(key)) {
                error = "manifest: " + p.error;
                return false;
            }
            if (!p.consume(':')) {
                error = "manifest: expected ':'";
                return false;
            }
            bool ok = true;
            if (key == "schemaVersion") {
                long v = 0;
                ok = p.parseNumber(v);
                out.schemaVersion = int(v);
            } else if (key == "prefix") {
                ok = p.parseString(out.prefix);
            } else if (key == "platform") {
                ok = p.parseString(out.platform);
            } else if (key == "nariVersion") {
                ok = p.parseString(out.nariVersion);
            } else if (key == "nariAsset") {
                ok = p.parseString(out.nariAsset);
            } else if (key == "nariSha256") {
                ok = p.parseString(out.nariSha256);
            } else if (key == "nariInstalledAt") {
                ok = p.parseString(out.nariInstalledAt);
            } else if (key == "npkgVersion") {
                ok = p.parseString(out.npkgVersion);
            } else if (key == "npkgAsset") {
                ok = p.parseString(out.npkgAsset);
            } else if (key == "npkgSha256") {
                ok = p.parseString(out.npkgSha256);
            } else if (key == "llvmVersion") {
                ok = p.parseString(out.llvmVersion);
            } else if (key == "llvmAsset") {
                ok = p.parseString(out.llvmAsset);
            } else if (key == "llvmSha256") {
                ok = p.parseString(out.llvmSha256);
            } else if (key == "nariupVersion") {
                ok = p.parseString(out.nariupVersion);
            } else if (key == "fishSnippet") {
                ok = p.parseString(out.fishSnippet);
            } else if (key == "pathEntries") {
                ok = p.parseStringArray(out.pathEntries);
            } else {
                ok = p.skipValue();
            }
            if (!ok) {
                error = "manifest: " + p.error;
                return false;
            }
            if (p.consume('}')) {
                break;
            }
            if (!p.consume(',')) {
                error = "manifest: expected ','";
                return false;
            }
        }
    }
    if (out.schemaVersion == 0) {
        out.schemaVersion = kManifestSchemaVersion;
    }
    return true;
}

bool loadManifest(const std::string &prefix, Manifest &out, std::string &error) {
    std::string path = manifestPath(prefix);
    if (!fileExists(path)) {
        return false; // missing is not an error
    }
    std::string text;
    if (!readFile(path, text)) {
        error = "reading manifest " + path;
        return false;
    }
    if (!manifestFromJson(text, out, error)) {
        error = "parsing manifest " + path + ": " + error;
        return false;
    }
    return true;
}

bool saveManifest(const std::string &prefix, const Manifest &m, std::string &error) {
    std::string path = manifestPath(prefix);
    fs::path dir = fs::path(path).parent_path();
    std::error_code err;
    fs::create_directories(dir, err);
    if (err) {
        error = "creating " + dir.string() + ": " + err.message();
        return false;
    }

    fs::path tmp = dir / (".manifest-" + std::to_string(processId()) + ".tmp");
    if (!writeFile(tmp.string(), manifestToJson(m))) {
        error = "writing manifest " + path;
        return false;
    }
    fs::rename(tmp, fs::path(path), err);
    if (err) {
        // Windows rename may refuse to replace, remove and retry once.
        fs::remove(fs::path(path), err);
        err.clear();
        fs::rename(tmp, fs::path(path), err);
        if (err) {
            error = "writing manifest " + path + ": " + err.message();
            fs::remove(tmp, err);
            return false;
        }
    }
    return true;
}
