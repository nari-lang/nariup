#include "extract.hpp"
#include "platform.hpp"

#include <zlib.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <vector>

namespace fs = std::filesystem;

namespace {

bool safeJoin(const std::string &dest, const std::string &entryName, std::string &targetOut, std::string &error) {
    if (entryName.empty()) {
        error = "empty archive entry name";
        return false;
    }
    if (entryName[0] == '/' || entryName[0] == '\\' ||
        (entryName.size() >= 2 && entryName[1] == ':' && entryName[0] >= 'A' && entryName[0] <= 'z')) {
        error = "archive entry escapes destination: " + entryName;
        return false;
    }
    std::error_code err;
    fs::path destAbs = fs::absolute(fs::path(dest), err).lexically_normal();
    if (err) {
        error = err.message();
        return false;
    }

    fs::path target = destAbs;
    std::string current;
    auto flushComponent = [&]() -> bool {
        if (current.empty() || current == ".") {
            current.clear();
            return true;
        }
        if (current == "..") {
            return false;
        }
        target /= current;
        current.clear();
        return true;
    };
    for (char c : entryName) {
        if (c == '/') {
            if (!flushComponent()) {
                error = "archive entry escapes destination: " + entryName;
                return false;
            }
        } else {
            current += c;
        }
    }
    if (!flushComponent()) {
        error = "archive entry escapes destination: " + entryName;
        return false;
    }
    targetOut = target.lexically_normal().string();
    return true;
}

void applyPerms(const std::string &path, unsigned mode) {
#ifdef _WIN32
    (void)path;
    (void)mode;
#else
    std::error_code ec;
    fs::perms p = fs::perms::none;
    if (mode & 0400) {
        p |= fs::perms::owner_read;
    }
    if (mode & 0200) {
        p |= fs::perms::owner_write;
    }
    if (mode & 0100) {
        p |= fs::perms::owner_exec;
    }
    if (mode & 0040) {
        p |= fs::perms::group_read;
    }
    if (mode & 0020) {
        p |= fs::perms::group_write;
    }
    if (mode & 0010) {
        p |= fs::perms::group_exec;
    }
    if (mode & 0004) {
        p |= fs::perms::others_read;
    }
    if (mode & 0002) {
        p |= fs::perms::others_write;
    }
    if (mode & 0001) {
        p |= fs::perms::others_exec;
    }
    fs::permissions(fs::path(path), p, fs::perm_options::replace, ec);
#endif
}

bool ensureParent(const std::string &target, std::string &error) {
    std::error_code err;
    fs::create_directories(fs::path(target).parent_path(), err);
    if (err) {
        error = "creating " + fs::path(target).parent_path().string() + ": " + err.message();
        return false;
    }
    return true;
}

// tar.gz via zlib gzread
bool gzReadFull(gzFile gz, void *buf, size_t len) {
    char *p = static_cast<char *>(buf);
    size_t done = 0;
    while (done < len) {
        int n = gzread(gz, p + done, unsigned(len - done));
        if (n <= 0) {
            return false;
        }
        done += size_t(n);
    }
    return true;
}

bool gzSkip(gzFile gz, uint64_t len) {
    char buf[8192];
    while (len > 0) {
        size_t chunk = len > sizeof(buf) ? sizeof(buf) : size_t(len);
        if (!gzReadFull(gz, buf, chunk)) {
            return false;
        }
        len -= chunk;
    }
    return true;
}

uint64_t parseOctal(const char *field, size_t len) {
    // treat anything non-octal as 0 and let the size/checksum validation show corruption.
    uint64_t v = 0;
    size_t i = 0;
    while (i < len && (field[i] == ' ' || field[i] == '\0')) {
        i++;
    }
    for (; i < len; i++) {
        char c = field[i];
        if (c < '0' || c > '7') {
            break;
        }
        v = v * 8 + uint64_t(c - '0');
    }
    return v;
}

std::string fieldString(const char *field, size_t len) {
    size_t n = 0;
    while (n < len && field[n] != '\0') {
        n++;
    }
    return std::string(field, n);
}

} // namespace

bool extractTarGz(const std::string &archivePath, const std::string &dest, std::string &error) {
    gzFile gz = gzopen(archivePath.c_str(), "rb");
    if (!gz) {
        error = "cannot open archive " + archivePath;
        return false;
    }

    std::string pendingLongName;
    char header[512];
    while (true) {
        if (!gzReadFull(gz, header, sizeof(header))) {
            gzclose(gz);
            error = "truncated tar archive " + archivePath;
            return false;
        }
        bool allZero = true;
        for (char c : header) {
            if (c != '\0') {
                allZero = false;
                break;
            }
        }
        if (allZero) {
            break; // end-of-archive blocks
        }

        std::string name = fieldString(header, 100);
        uint64_t mode = parseOctal(header + 100, 8);
        uint64_t size = parseOctal(header + 124, 12);
        char typeflag = header[156];
        std::string prefix = fieldString(header + 345, 155);
        if (!pendingLongName.empty()) {
            name = pendingLongName;
            pendingLongName.clear();
        } else if (!prefix.empty()) {
            name = prefix + "/" + name;
        }

        uint64_t padded = (size + 511) & ~uint64_t(511);

        // GNU longname.
        if (typeflag == 'L') {
            std::string longName;
            longName.resize(size_t(size));
            if (size > 0 && !gzReadFull(gz, longName.data(), size_t(size))) {
                gzclose(gz);
                error = "truncated tar archive";
                return false;
            }
            while (!longName.empty() && longName.back() == '\0') {
                longName.pop_back();
            }
            pendingLongName = longName;
            uint64_t pad = padded - size;
            if (pad && !gzSkip(gz, pad)) {
                gzclose(gz);
                error = "truncated tar archive";
                return false;
            }
            continue;
        }

        if (typeflag == '1' || typeflag == '2') {
            gzclose(gz);
            error = "archive entry " + name + " is a link. Refusing to extract links";
            return false;
        }

        std::string target;
        if (typeflag == '5') {
            if (!safeJoin(dest, name, target, error)) {
                gzclose(gz);
                return false;
            }
            std::error_code ec;
            fs::create_directories(fs::path(target), ec);
            if (ec) {
                gzclose(gz);
                error = "creating directory " + target + ": " + ec.message();
                return false;
            }
            if (!gzSkip(gz, padded)) {
                gzclose(gz);
                error = "truncated tar archive";
                return false;
            }
            continue;
        }

        if (typeflag == '0' || typeflag == '\0' || typeflag == '7') {
            if (!safeJoin(dest, name, target, error)) {
                gzclose(gz);
                return false;
            }
            if (!ensureParent(target, error)) {
                gzclose(gz);
                return false;
            }
            FILE *out = std::fopen(target.c_str(), "wb");
            if (!out) {
                gzclose(gz);
                error = "cannot create " + target;
                return false;
            }
            uint64_t remaining = size;
            char buf[32768];
            while (remaining > 0) {
                size_t chunk = remaining > sizeof(buf) ? sizeof(buf) : size_t(remaining);
                if (!gzReadFull(gz, buf, chunk)) {
                    std::fclose(out);
                    gzclose(gz);
                    error = "truncated tar archive";
                    return false;
                }
                if (std::fwrite(buf, 1, chunk, out) != chunk) {
                    std::fclose(out);
                    gzclose(gz);
                    error = "writing " + target;
                    return false;
                }
                remaining -= chunk;
            }
            std::fclose(out);
            applyPerms(target, mode == 0 ? 0644 : unsigned(mode & 0777));
            uint64_t pad = padded - size;
            if (pad && !gzSkip(gz, pad)) {
                gzclose(gz);
                error = "truncated tar archive";
                return false;
            }
            continue;
        }

        // pax headers ('x'/'g'), devices, fifos, ...: skip their data.
        if (!gzSkip(gz, padded)) {
            gzclose(gz);
            error = "truncated tar archive";
            return false;
        }
    }
    gzclose(gz);
    return true;
}

namespace {

uint16_t readU16(const std::vector<char> &data, size_t off) {
    return uint16_t(static_cast<unsigned char>(data[off])) | (uint16_t(static_cast<unsigned char>(data[off + 1])) << 8);
}
uint32_t readU32(const std::vector<char> &data, size_t off) {
    return uint32_t(static_cast<unsigned char>(data[off])) | (uint32_t(static_cast<unsigned char>(data[off + 1])) << 8) |
           (uint32_t(static_cast<unsigned char>(data[off + 2])) << 16) | (uint32_t(static_cast<unsigned char>(data[off + 3])) << 24);
}

} // namespace

// zip via raw inflate
bool extractZip(const std::string &archivePath, const std::string &dest, std::string &error) {
    std::string bytes;
    if (!readFile(archivePath, bytes)) {
        error = "cannot open archive " + archivePath;
        return false;
    }
    std::vector<char> data(bytes.begin(), bytes.end());
    if (data.size() < 22) {
        error = "truncated zip archive " + archivePath;
        return false;
    }

    // Locate End Of Central Directory record.
    size_t eocd = std::string::npos;
    size_t scanStart = data.size() > 65557 ? data.size() - 65557 : 0;
    for (size_t i = data.size() - 22;; i--) {
        if (readU32(data, i) == 0x06054b50) {
            eocd = i;
            break;
        }
        if (i == scanStart) {
            break;
        }
    }
    if (eocd == std::string::npos) {
        error = "zip end of central-directory not found";
        return false;
    }
    uint32_t total = readU16(data, eocd + 10);
    size_t cd = readU32(data, eocd + 16);

    for (uint32_t entry = 0; entry < total; entry++) {
        if (cd + 46 > data.size() || readU32(data, cd) != 0x02014b50) {
            error = "corrupt zip central directory";
            return false;
        }
        uint16_t flags = readU16(data, cd + 8);
        uint16_t method = readU16(data, cd + 10);
        uint32_t compSize = readU32(data, cd + 20);
        uint32_t extAttrs = readU32(data, cd + 38);
        uint32_t localOff = readU32(data, cd + 42);
        uint16_t nameLen = readU16(data, cd + 28);
        uint16_t extraLen = readU16(data, cd + 30);
        uint16_t commentLen = readU16(data, cd + 32);
        if (cd + 46 + nameLen > data.size()) {
            error = "corrupt zip entry name";
            return false;
        }
        std::string name(data.data() + cd + 46, nameLen);
        for (char &c : name) {
            if (c == '\\') {
                c = '/';
            }
        }
        size_t nextCd = cd + 46 + nameLen + extraLen + commentLen;

        if (flags & 0x1) {
            error = "encrypted zip entry not supported: " + name;
            return false;
        }

        bool isDir = !name.empty() && name.back() == '/';
        std::string target;
        if (!safeJoin(dest, name, target, error)) {
            return false;
        }

        if (isDir) {
            std::error_code ec;
            fs::create_directories(fs::path(target), ec);
            if (ec) {
                error = "creating directory " + target + ": " + ec.message();
                return false;
            }
            cd = nextCd;
            continue;
        }

        if (localOff + 30 > data.size() || readU32(data, localOff) != 0x04034b50) {
            error = "corrupt zip local header for " + name;
            return false;
        }
        uint16_t localNameLen = readU16(data, localOff + 26);
        uint16_t localExtraLen = readU16(data, localOff + 28);
        size_t dataOff = localOff + 30 + localNameLen + localExtraLen;
        if (dataOff + compSize > data.size()) {
            error = "truncated zip entry " + name;
            return false;
        }

        if (!ensureParent(target, error)) {
            return false;
        }
        FILE *out = std::fopen(target.c_str(), "wb");
        if (!out) {
            error = "cannot create " + target;
            return false;
        }
        auto failOut = [&](const std::string &msg) {
            std::fclose(out);
            error = msg;
            return false;
        };

        if (method == 0) {
            if (compSize > 0 && std::fwrite(data.data() + dataOff, 1, compSize, out) != compSize) {
                return failOut("writing " + target);
            }
        } else if (method == 8) {
            z_stream zs{};
            zs.next_in = reinterpret_cast<Bytef *>(data.data() + dataOff);
            zs.avail_in = compSize;
            if (inflateInit2(&zs, -15) != Z_OK) {
                return failOut("inflate init failed for " + name);
            }
            char buf[32768];
            int zrc;
            do {
                zs.next_out = reinterpret_cast<Bytef *>(buf);
                zs.avail_out = sizeof(buf);
                zrc = inflate(&zs, Z_NO_FLUSH);
                if (zrc != Z_OK && zrc != Z_STREAM_END && zrc != Z_BUF_ERROR) {
                    inflateEnd(&zs);
                    return failOut("inflate failed for " + name);
                }
                size_t produced = sizeof(buf) - zs.avail_out;
                if (produced && std::fwrite(buf, 1, produced, out) != produced) {
                    inflateEnd(&zs);
                    return failOut("writing " + target);
                }
            } while (zrc != Z_STREAM_END);
            inflateEnd(&zs);
        } else {
            return failOut("unsupported zip compression method " + std::to_string(method) + " for " + name);
        }
        std::fclose(out);
        unsigned mode = (extAttrs >> 16) & 0777;
        applyPerms(target, mode == 0 ? 0644 : mode);
        cd = nextCd;
    }
    return true;
}

bool extractArchive(const std::string &archivePath, const std::string &dest, const std::string &osName, std::string &error) {
    if (isWindows(osName)) {
        return extractZip(archivePath, dest, error);
    }
    return extractTarGz(archivePath, dest, error);
}
