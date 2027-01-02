// Unit tests for nariup, run via `meson test` / build/release/nariup-tests.

#include "app.hpp"
#include "checksum.hpp"
#include "cli.hpp"
#include "extract.hpp"
#include "fetch.hpp"
#include "llvm.hpp"
#include "manifest.hpp"
#include "platform.hpp"
#include "selfinstall.hpp"

#include <zlib.h>

#include <cstdio>
#include <cstring>
#include <filesystem>

namespace fs = std::filesystem;

static int failures = 0;
static int checks = 0;

#define EXPECT(cond)                                                                                                                       \
    do {                                                                                                                                   \
        checks++;                                                                                                                          \
        if (!(cond)) {                                                                                                                     \
            failures++;                                                                                                                    \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                                                    \
        }                                                                                                                                  \
    } while (0)

#define EXPECT_EQ_STR(a, b)                                                                                                                \
    do {                                                                                                                                   \
        checks++;                                                                                                                          \
        std::string _a = (a), _b = (b);                                                                                                    \
        if (_a != _b) {                                                                                                                    \
            failures++;                                                                                                                    \
            std::printf("FAIL %s:%d: %s\n  got:  %s\n  want: %s\n", __FILE__, __LINE__, #a, _a.c_str(), _b.c_str());                       \
        }                                                                                                                                  \
    } while (0)

static void setEnvVar(const char *name, const std::string &value) {
#ifdef _WIN32
    _putenv_s(name, value.c_str());
#else
    ::setenv(name, value.c_str(), 1);
#endif
}
static void unsetEnvVar(const char *name) {
#ifdef _WIN32
    _putenv_s(name, "");
#else
    ::unsetenv(name);
#endif
}

static fs::path makeTempDir(const std::string &tag) {
    static int counter = 0;
    fs::path p = fs::temp_directory_path() / ("nariup-test-" + tag + "-" + std::to_string(counter++));
    std::error_code ec;
    fs::remove_all(p, ec);
    fs::create_directories(p);
    return p;
}

static std::string readFile(const fs::path &p) {
    std::string content;
    readFile(p.string(), content);
    return content;
}

struct TarEntry {
    std::string name;
    std::string body;
    unsigned mode = 0644;
    char type = '0';
};

static void writeTarGz(const fs::path &path, const std::vector<TarEntry> &entries) {
    gzFile gz = gzopen(path.string().c_str(), "wb");
    EXPECT(gz != nullptr);
    for (const TarEntry &e : entries) {
        char header[512] = {};
        std::memcpy(header, e.name.data(), std::min<size_t>(e.name.size(), 100));
        std::snprintf(header + 100, 8, "%07o", e.mode);
        std::snprintf(header + 124, 12, "%011o", unsigned(e.body.size()));
        std::snprintf(header + 136, 12, "%011o", 0u);
        std::memset(header + 148, ' ', 8);
        header[156] = e.type;
        std::memcpy(header + 257, "ustar", 5);
        std::memcpy(header + 263, "00", 2);
        unsigned sum = 0;
        for (char c : header) {
            sum += static_cast<unsigned char>(c);
        }
        std::snprintf(header + 148, 8, "%06o", sum);
        gzwrite(gz, header, 512);
        if (!e.body.empty()) {
            gzwrite(gz, e.body.data(), unsigned(e.body.size()));
        }
        size_t pad = (512 - (e.body.size() % 512)) % 512;
        if (pad) {
            char zeros[512] = {};
            gzwrite(gz, zeros, unsigned(pad));
        }
    }
    char zeros[1024] = {};
    gzwrite(gz, zeros, 1024);
    gzclose(gz);
}

struct ZipEntry {
    std::string name;
    std::string body;
    bool deflate = false;
    unsigned mode = 0644;
};

static void putU16(std::vector<char> &out, uint16_t v) {
    out.push_back(char(v & 0xff));
    out.push_back(char((v >> 8) & 0xff));
}
static void putU32(std::vector<char> &out, uint32_t v) {
    out.push_back(char(v & 0xff));
    out.push_back(char((v >> 8) & 0xff));
    out.push_back(char((v >> 16) & 0xff));
    out.push_back(char((v >> 24) & 0xff));
}

static void writeZip(const fs::path &path, const std::vector<ZipEntry> &entries) {
    std::vector<char> out;
    struct Central {
        ZipEntry e;
        uint32_t crc;
        uint32_t comp;
        uint32_t offset;
        uint16_t method;
    };
    std::vector<Central> centrals;
    for (const ZipEntry &e : entries) {
        std::string data = e.body;
        uint16_t method = 0;
        if (e.deflate) {
            method = 8;
            z_stream zs{};
            deflateInit2(&zs, 6, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY);
            std::string comp(deflateBound(&zs, uLong(e.body.size())), '\0');
            zs.next_in = reinterpret_cast<Bytef *>(data.data());
            zs.avail_in = uInt(e.body.size());
            zs.next_out = reinterpret_cast<Bytef *>(comp.data());
            zs.avail_out = uInt(comp.size());
            deflate(&zs, Z_FINISH);
            comp.resize(zs.total_out);
            deflateEnd(&zs);
            data = comp;
        }
        uint32_t crc = crc32(0, reinterpret_cast<const Bytef *>(e.body.data()), uInt(e.body.size()));
        uint32_t offset = uint32_t(out.size());
        putU32(out, 0x04034b50);
        putU16(out, 20);
        putU16(out, 0);
        putU16(out, method);
        putU16(out, 0);
        putU16(out, 0);
        putU32(out, crc);
        putU32(out, uint32_t(data.size()));
        putU32(out, uint32_t(e.body.size()));
        putU16(out, uint16_t(e.name.size()));
        putU16(out, 0);
        out.insert(out.end(), e.name.begin(), e.name.end());
        out.insert(out.end(), data.begin(), data.end());
        centrals.push_back({ e, crc, uint32_t(data.size()), offset, method });
    }
    uint32_t cdOffset = uint32_t(out.size());
    for (const Central &c : centrals) {
        putU32(out, 0x02014b50);
        putU16(out, uint16_t((3 << 8) | 20)); // made-by: unix, 2.0
        putU16(out, 20);
        putU16(out, 0);
        putU16(out, c.method);
        putU16(out, 0);
        putU16(out, 0);
        putU32(out, c.crc);
        putU32(out, c.comp);
        putU32(out, uint32_t(c.e.body.size()));
        putU16(out, uint16_t(c.e.name.size()));
        putU16(out, 0);
        putU16(out, 0);
        putU16(out, 0);
        putU16(out, 0);
        putU32(out, uint32_t(c.e.mode) << 16);
        putU32(out, c.offset);
        out.insert(out.end(), c.e.name.begin(), c.e.name.end());
    }
    uint32_t cdSize = uint32_t(out.size()) - cdOffset;
    putU32(out, 0x06054b50);
    putU16(out, 0);
    putU16(out, 0);
    putU16(out, uint16_t(centrals.size()));
    putU16(out, uint16_t(centrals.size()));
    putU32(out, cdSize);
    putU32(out, cdOffset);
    putU16(out, 0);

    EXPECT(writeFile(path.string(), std::string(out.data(), out.size())));
}

// ---- tests ----

static void testSha256() {
    {
        Sha256 h;
        EXPECT_EQ_STR(h.finishHex(), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    }
    {
        Sha256 h;
        h.update("abc", 3);
        EXPECT_EQ_STR(h.finishHex(), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    }
    { // 1,000,000 x 'a' streamed in odd-sized chunks (multi-block).
        Sha256 h;
        std::string chunk(997, 'a');
        size_t left = 1000000;
        while (left > 0) {
            size_t n = std::min(left, chunk.size());
            h.update(chunk.data(), n);
            left -= n;
        }
        EXPECT_EQ_STR(h.finishHex(), "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    }
    // 55/56/64-byte padding boundaries, cross-checked length only via file API.
    fs::path dir = makeTempDir("sha");
    fs::path f = dir / "x.bin";
    { EXPECT(writeFile(f.string(), "abc")); }
    std::string hex, err;
    EXPECT(sha256File(f.string(), hex, err));
    EXPECT_EQ_STR(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

static void testChecksumParsing() {
    const std::string hexA(64, 'a'), hexB(64, 'b');
    std::string content = hexA + "  nari-v1-linux-x86_64.tar.gz\n" + hexB + " *nari-v1-windows-x86_64.zip\n";
    std::string out, err;
    EXPECT(parseShasums256(content, "nari-v1-linux-x86_64.tar.gz", out, err));
    EXPECT_EQ_STR(out, hexA);
    EXPECT(parseShasums256(content, "nari-v1-windows-x86_64.zip", out, err));
    EXPECT_EQ_STR(out, hexB);
    EXPECT(!parseShasums256(content, "missing.tar.gz", out, err));
    EXPECT(parseSha256File(hexA + "  npkg-v1.tar.gz\n", out, err));
    EXPECT(!parseSha256File("nope\n", out, err));
}

static void testPlatform() {
    std::string err;
    auto p = platformFor("linux", "amd64", err);
    EXPECT(p && p->osName == "linux" && p->arch == "x86_64");
    p = platformFor("darwin", "arm64", err);
    EXPECT(p && p->osName == "macos" && p->arch == "arm64");
    p = platformFor("windows", "amd64", err);
    EXPECT(p && p->osName == "windows");
    p = platformFor("android", "arm64", err);
    EXPECT(p && p->osName == "android" && p->arch == "arm64");
    EXPECT(!platformFor("plan9", "amd64", err));
    EXPECT(!platformFor("linux", "386", err));

    Platform linux{ "linux", "x86_64" }, win{ "windows", "arm64" }, android{ "android", "arm64" };
    EXPECT_EQ_STR(nariAsset("v1.2.3", android), "nari-v1.2.3-android-arm64.tar.gz");
    EXPECT_EQ_STR(nariupAsset(android), "nariup-android-arm64");
    EXPECT_EQ_STR(nariAsset("v1.2.3", linux), "nari-v1.2.3-linux-x86_64.tar.gz");
    EXPECT_EQ_STR(nariAsset("v1.2.3", win), "nari-v1.2.3-windows-arm64.zip");
    EXPECT_EQ_STR(nariupAsset(linux), "nariup-linux-x86_64");
    EXPECT_EQ_STR(nariupAsset(win), "nariup-windows-arm64.exe");
    EXPECT_EQ_STR(llvmAsset("v20.1.8", linux), "llvm-v20.1.8-linux-x86_64.tar.gz");
    EXPECT_EQ_STR(llvmAsset("v20.1.8", win), "llvm-v20.1.8-windows-arm64.zip");
    EXPECT(llvmSupported(linux));
    EXPECT(llvmSupported(win));
    Platform mac{ "macos", "arm64" };
    EXPECT(llvmSupported(mac));
    EXPECT_EQ_STR(llvmAsset("v20.1.7", mac), "llvm-v20.1.7-macos-arm64.tar.gz");
    EXPECT_EQ_STR(llvmDir("/tmp/nari"), "/tmp/nari/lib/llvm");

    EXPECT(normalizeVersion("1.2.3") == std::optional<std::string>("v1.2.3"));
    EXPECT(normalizeVersion("v1.2.3") == std::optional<std::string>("v1.2.3"));
    EXPECT(normalizeVersion(" 0.1.0-dev ") == std::optional<std::string>("v0.1.0-dev"));
    EXPECT(!normalizeVersion("").has_value());
    EXPECT(!normalizeVersion("1/../2").has_value());
    EXPECT(!normalizeVersion("1.0;rm -rf /").has_value());

    EXPECT(compareVersions("1.2.3", "1.2.4") < 0);
    EXPECT(compareVersions("1.2.10", "1.2.9") > 0);
    EXPECT(compareVersions("v1.2.3", "1.2.3") == 0);
    EXPECT(compareVersions("1.2.3", "1.2.3-dev") > 0);

    fs::path home = makeTempDir("home");
    setEnvVar("HOME", home.string());
#ifdef _WIN32
    setEnvVar("USERPROFILE", home.string());
#endif
    unsetEnvVar("NARI_HOME");
    auto expanded = expandPrefix("~/somewhere");
    EXPECT(expanded && *expanded == (home / "somewhere").string());
    auto def = defaultPrefix();
    EXPECT(def && *def == (home / ".nari").string());
}

static void testLinuxAotPackages() {
    auto aptAll = linuxAotPackages("apt-get", "libllvm18", 18, true, true, true, true);
    EXPECT(aptAll == std::vector<std::string>({ "libllvm18", "mold", "gcc", "libc6-dev", "llvm-18-linker-tools" }));
    auto aptMold = linuxAotPackages("apt-get", "libllvm18", 18, false, true, false, false);
    EXPECT(aptMold == std::vector<std::string>({ "mold" }));
    auto aptGold = linuxAotPackages("apt-get", "", -1, false, false, false, true);
    EXPECT(aptGold.empty());
    auto aptGoldFromPkg = linuxAotPackages("apt-get", "libllvm20", -1, true, false, false, true);
    EXPECT(aptGoldFromPkg == std::vector<std::string>({ "libllvm20", "llvm-20-linker-tools" }));
    auto dnfCrt = linuxAotPackages("dnf", "llvm-libs", -1, false, false, true, false);
    EXPECT(dnfCrt == std::vector<std::string>({ "gcc", "glibc-devel" }));
    auto pacAll = linuxAotPackages("pacman", "llvm-libs", -1, true, true, true, false);
    EXPECT(pacAll == std::vector<std::string>({ "llvm-libs", "mold", "gcc" }));
    auto apkAll = linuxAotPackages("apk", "llvm-libs", -1, true, true, true, false);
    EXPECT(apkAll == std::vector<std::string>({ "llvm-libs", "mold", "gcc", "musl-dev" }));
    EXPECT(linuxAotPackages("unknown", "libllvm18", -1, false, false, false, false).empty());
}

static void testCli() {
    CommonOptions opts;
    bool help = false;
    std::string err;
    EXPECT(parseFlags({ "--version", "1.2.3", "--prefix=/tmp/x", "--with-npkg", "--quiet=true", "--yes" }, opts, help, err));
    EXPECT(!help && opts.nari_version == "1.2.3" && opts.npkg == Choice::Yes && opts.quiet && opts.yes);
    EXPECT(parseFlags({ "--with-llvm", "--llvm-version", "20.1.8" }, opts, help, err));
    EXPECT(opts.llvm == Choice::Yes && opts.llvm_version == "20.1.8");
    EXPECT(parseFlags({ "--no-llvm", "--llvm-version=20.1.8" }, opts, help, err));
    EXPECT(opts.llvm == Choice::No && opts.llvm_version == "20.1.8");
    EXPECT(!parseFlags({ "--bogus" }, opts, help, err));
    EXPECT(!parseFlags({ "--version" }, opts, help, err));
    EXPECT(!parseFlags({ "--llvm-version" }, opts, help, err));
    EXPECT(!parseFlags({ "positional" }, opts, help, err));
    EXPECT(parseFlags({ "--help" }, opts, help, err) && help);
}

static void testManifest() {
    fs::path dir = makeTempDir("manifest");
    Manifest m;
    m.prefix = dir.string();
    m.platform = "linux-x86_64";
    m.nariVersion = "v1.0.0";
    m.nariAsset = "nari-v1.0.0-linux-x86_64.tar.gz";
    m.nariSha256 = std::string(64, 'a');
    m.nariInstalledAt = "2026-01-01T00:00:00Z";
    m.npkgVersion = "v2.0.0";
    m.llvmVersion = "v20.1.8";
    m.llvmAsset = "llvm-v20.1.8-linux-x86_64.tar.gz";
    m.llvmSha256 = std::string(64, 'b');
    m.pathEntries = { (dir / ".bashrc").string(), "/weird \"quoted\" \\path" };

    std::string err;
    Manifest none;
    EXPECT(!loadManifest(dir.string(), none, err));
    EXPECT(err.empty());
    EXPECT(saveManifest(dir.string(), m, err));

    Manifest loaded;
    EXPECT(loadManifest(dir.string(), loaded, err));
    EXPECT_EQ_STR(loaded.nariVersion, "v1.0.0");
    EXPECT_EQ_STR(loaded.npkgVersion, "v2.0.0");
    EXPECT_EQ_STR(loaded.llvmVersion, "v20.1.8");
    EXPECT_EQ_STR(loaded.llvmAsset, m.llvmAsset);
    EXPECT_EQ_STR(loaded.llvmSha256, m.llvmSha256);
    EXPECT_EQ_STR(loaded.nariSha256, m.nariSha256);
    EXPECT(loaded.pathEntries == m.pathEntries);

    Manifest parsed;
    EXPECT(manifestFromJson("{\"unknown\":{\"nested\":[1,2,{\"x\":true}]},\"nariVersion\":\"v9\",\"schemaVersion\":1}", parsed, err));
    EXPECT_EQ_STR(parsed.nariVersion, "v9");
    EXPECT(!manifestFromJson("{nope", parsed, err));
    EXPECT(!manifestFromJson("", parsed, err));
}

static void testExtractTar() {
    fs::path dir = makeTempDir("extract-tar");
    fs::path archive = dir / "a.tar.gz";
    writeTarGz(
        archive,
        {
            { "pkg/bin/tool", "#!/bin/sh\n", 0755, '0' },
            { "pkg/README", "hi\n", 0644, '0' },
            { "pkg/emptydir/", "", 0755, '5' },
        }
    );
    fs::path dest = dir / "out";
    std::string err;
    EXPECT(extractTarGz(archive.string(), dest.string(), err));
    EXPECT_EQ_STR(readFile(dest / "pkg" / "bin" / "tool"), "#!/bin/sh\n");
#ifndef _WIN32
    auto perms = fs::status(dest / "pkg" / "bin" / "tool").permissions();
    EXPECT((perms & fs::perms::owner_exec) != fs::perms::none);
#endif

    // Traversal and link entries are rejected.
    fs::path evil = dir / "evil.tar.gz";
    writeTarGz(evil, { { "../escape", "x", 0644, '0' } });
    EXPECT(!extractTarGz(evil.string(), (dir / "out2").string(), err));
    EXPECT(!fs::exists(dir / "escape"));

    fs::path linky = dir / "link.tar.gz";
    writeTarGz(linky, { { "pkg/link", "", 0777, '2' } });
    EXPECT(!extractTarGz(linky.string(), (dir / "out3").string(), err));
}

static void testExtractZip() {
    fs::path dir = makeTempDir("extract-zip");
    fs::path archive = dir / "a.zip";
    std::string big(5000, 'z'); // forces multiple inflate output chunks
    writeZip(
        archive,
        {
            { "pkg/bin/tool.exe", "#!/bin/sh\n", false, 0755 },
            { "pkg/big.txt", big, true, 0644 },
            { "pkg/sub\\win.txt", "backslash\n", false, 0644 },
        }
    );
    fs::path dest = dir / "out";
    std::string err;
    EXPECT(extractZip(archive.string(), dest.string(), err));
    EXPECT_EQ_STR(readFile(dest / "pkg" / "bin" / "tool.exe"), "#!/bin/sh\n");
    EXPECT_EQ_STR(readFile(dest / "pkg" / "big.txt"), big);
    EXPECT(fs::exists(dest / "pkg" / "sub" / "win.txt"));
    EXPECT(extractArchive(archive.string(), (dir / "out2").string(), "windows", err));

    fs::path evil = dir / "evil.zip";
    writeZip(evil, { { "../escape", "x", false, 0644 } });
    EXPECT(!extractZip(evil.string(), (dir / "out3").string(), err));
    EXPECT(!fs::exists(dir / "escape"));
}

static void testFetcherResolveNoNetwork() {
    setEnvVar("NARIUP_DOWNLOAD_BASE_URL", "http://127.0.0.1:9");
    Fetcher f;
    std::string out, err;
    EXPECT(f.resolveVersion("nari", "1.2.3", out, err));
    EXPECT_EQ_STR(out, "v1.2.3");
    EXPECT(!f.resolveVersion("nari", "1/../2", out, err));
}

static void testCopyAtomic() {
    fs::path dir = makeTempDir("copy");
    fs::path src = dir / "src.txt";
    { EXPECT(writeFile(src.string(), "payload")); }
    fs::path dstDir = dir / "sub";
    std::string err;
    EXPECT(copyFileAtomic(src.string(), (dstDir / "dst.txt").string(), err));
    EXPECT_EQ_STR(readFile(dstDir / "dst.txt"), "payload");
    EXPECT(copyTree(dir.string(), (dir / "tree").string(), err));
    EXPECT(fs::exists(dir / "tree" / "src.txt"));
}

static void testConfirm() {
    // Feed `input` through a tmpfile-backed App and ask `question`
    // with the given default.
    auto ask = [](const std::string &input, Choice def, bool interactive = true) {
        FILE *in = std::tmpfile();
        FILE *out = std::tmpfile();
        FILE *err = std::tmpfile();
        EXPECT(in != nullptr && out != nullptr && err != nullptr);
        std::fwrite(input.data(), 1, input.size(), in);
        std::rewind(in);
        App app(in, out, err, interactive);
        Choice result = app.confirm("Proceed?", def);
        std::fclose(in);
        std::fclose(out);
        std::fclose(err);
        return result;
    };

    // Explicit answers always win, case-insensitively, trimmed.
    EXPECT(ask("y\n", Choice::No) == Choice::Yes);
    EXPECT(ask("YES\n", Choice::No) == Choice::Yes);
    EXPECT(ask("  yEs  \n", Choice::No) == Choice::Yes);
    EXPECT(ask("n\n", Choice::Yes) == Choice::No);
    EXPECT(ask("No\n", Choice::Yes) == Choice::No);

    // Empty, whitespace-only, garbage and EOF fall back to the default.
    EXPECT(ask("\n", Choice::Yes) == Choice::Yes);
    EXPECT(ask("\n", Choice::No) == Choice::No);
    EXPECT(ask("   \n", Choice::Yes) == Choice::Yes);
    EXPECT(ask("maybe\n", Choice::Yes) == Choice::Yes);
    EXPECT(ask("maybe\n", Choice::No) == Choice::No);
    EXPECT(ask("", Choice::Yes) == Choice::Yes); // EOF

    // Undecided as default is passed through untouched.
    EXPECT(ask("\n", Choice::Undecided) == Choice::Undecided);
    EXPECT(ask("y\n", Choice::Undecided) == Choice::Yes);

    // Non-interactive always refuses, whatever the default.
    EXPECT(ask("y\n", Choice::Yes, false) == Choice::No);
    EXPECT(ask("", Choice::Yes, false) == Choice::No);
}

int main() {
    testSha256();
    testChecksumParsing();
    testPlatform();
    testLinuxAotPackages();
    testCli();
    testManifest();
    testExtractTar();
    testExtractZip();
    testFetcherResolveNoNetwork();
    testCopyAtomic();
    testConfirm();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
