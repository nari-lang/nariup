# nariup on Android (Termux)

`nariup` has a native Android build (`nariup-android-arm64`, built
with the NDK for `aarch64-linux-android24`, statically linked
libcurl/OpenSSL + static libstdc++, only system `libz/libm/libdl/libc`
needed at runtime). The bootstrap script detects Termux and installs
it into `$PREFIX/bin` (already on `PATH`).

## Testing against a local dist server

From the dev machine (same Wi-Fi/LAN as the phone):

```bash
# stage a dist tree (nariup binary, script, and any nari/npkg assets)
mkdir -p /tmp/android-dist/nariup/v0.1.0-dev
cp install-nariup.sh /tmp/android-dist/
cp <nariup-android-arm64> /tmp/android-dist/nariup/v0.1.0-dev/

# serve it on the LAN (nari-dist-server checkout)
../nari-dist-server/nari-dist-server -dist /tmp/android-dist -addr 0.0.0.0:18097
```

On the phone, in Termux:

```bash
export NARIUP_DIST_BASE=http://<dev-machine-lan-ip>:18097
curl -fsSL $NARIUP_DIST_BASE/install-nariup.sh | sh
export NARIUP_DOWNLOAD_BASE_URL=$NARIUP_DIST_BASE
nariup            # menu: install / update / status should all work
nariup status
```

To update nariup itself later:

```bash
nariup self-update --check   # report only
nariup self-update           # download, verify, atomically replace $PREFIX/bin/nariup
nariup self-update --force   # reinstall the same version (local dev builds)
```

Setting `NARIUP_DOWNLOAD_BASE_URL` to a plain-`http://` private-LAN
address is explicitly allowed (operator opt-in); payloads are still
SHA-256 verified. Note this disables the GitHub fallback in nariup.

## Building the Android binary

With the Android NDK installed (`~/Android/Sdk/ndk/<ver>`):

1. Build OpenSSL static for `android-arm64`
   (`ANDROID_API=24`, NDK `clang` first on `PATH`,
   `./Configure android-arm64 no-shared no-tests`).
2. Build curl static against it
   (`--host=aarch64-linux-android --with-ssl=<deps> --enable-static
   --disable-shared --with-ca-bundle=/data/data/com.termux/files/usr/etc/tls/cert.pem
   --without-libpsl --without-brotli --without-zstd --without-nghttp2
   --without-libidn2 --disable-ldap`).
3. Compile nariup with the NDK clang++ wrapper, same size flags as
   release (`-Oz -fno-exceptions -fno-rtti
   -fno-asynchronous-unwind-tables -static-libstdc++`), linking
   `-lcurl -lssl -lcrypto -lz`, then `llvm-strip`.

## Nari itself: native Bionic build

Nari has a native Android build via the Meson cross file
`nari/toolchain/android-aarch64.txt` (NDK clang/clang++ wrappers,
static libstdc++, `needs_exe_wrapper`):

```bash
export PATH=$PWD/scripts:$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/linux-x86_64/bin:$PATH
export ANDROID_NDK=$ANDROID_NDK_HOME ANDROID_NDK_ROOT=$ANDROID_NDK_HOME
# static OpenSSL/curl/zlib deps are built by nari's scripts/build-android-deps.sh;
# toolchain/android-aarch64.txt pins pkg-config to them via scripts/android-pkg-config.sh
meson setup build/android \
  --cross-file toolchain/android-aarch64.txt \
  --buildtype=release -Dsystem_deps=true -Ddefault_library=static \
  -Dmimalloc=disabled -Db_lto=true -Db_ndebug=true
meson compile -C build/android
```

Notes:

- Dependencies (curl+c-ares+mbedtls, libffi, libarchive, zlib) come
  from Meson's `--system-deps` wrap fallbacks, statically linked;
  the resulting `nari`/`naric`/`nari-lsp` are Bionic PIEs needing
  only system `libz/libm/libdl/libc`.
- JIT **and** REPL are enabled. replxx builds via its CMake
  subproject and works over Termux's terminal (termios/ioctl are fine
  on Bionic).
- Android's SELinux denies anonymous `PROT_EXEC` mappings to app
  processes (`execmem`), which is what asmjit's default allocator
  uses on Linux. asmjit upstream only enables its memfd-based dual
  mapping (RW memfd + separate RX mapping) for `__linux__`, which
  Bionic does not define, so `subprojects/asmjit.wrap` carries a small
  `diff_files` patch (`asmjit-android-memfd.patch`) enabling that path
  on `__ANDROID__`. It is applied automatically by Meson on setup.
  If a device still refuses the mapping, JIT compile failure deopts
  to the interpreter rather than crashing.
- The asmjit fallback subproject is built with `ASMJIT_STATIC=ON` so
  the binary has no `libasmjit.so` runtime dependency.
- The AArch64 JIT backend needed three arch-layer helpers in
  `src/jit/jit_arch.h` (`test`, `jo`, `sub_imm` at call sites that
  used x86-only instructions); those are arch-neutral now and the x86
  path is unchanged (full language test suite passes on x86).
- FFI/HTTP are built in; FFI closure allocation on-device is
  untested at runtime.
- Put `scripts/` on `PATH` for every meson invocation (including
  `meson compile` regens): the cross file's pkg-config wrapper
  restricts the search to the Android deps. Without it, Meson finds
  the *host* x86_64 libcares/libcurl pkg-config entries and the
  cross build breaks.
- Stage the stripped binaries as
  `nari-<version>-android-arm64.tar.gz` with top directory
  `nari-<version>-android-arm64/bin/{nari,naric,nari-lsp}` and the
  normal `nariup install` flow handles the rest.
