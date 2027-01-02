# nariup

`nariup` is the manager for the [Nari](https://github.com/nari-lang/nari) toolchain.

```bash
curl -fsSL https://nari-lang.org/install-nariup.sh | sh
nariup # opens the menu
```

The initial script installs `nariup` itself (into `~/.nari/bin`, added to PATH)
everything after that is done through `nariup`.

## Usage

Run `nariup` with no args (or `nariup menu`) for the selection menu

```
1) Install Nari
2) Update Nari to latest
3) Install / update npkg
4) Status
5) Update nariup
6) Uninstall Nari (keeps nariup)
7) Quit
```

Non-interactive subcommands:

| Command | Purpose |
|---|---|
| `nariup install [--version <tag>] [--with-npkg\|--no-npkg] [--npkg-version <tag>] [--with-llvm\|--no-llvm] [--llvm-version <tag>] [--prefix <dir>] [--yes] [--quiet]` | Install Nari (defaults to latest release) |
| `nariup update [same options]` | Update Nari. npkg and LLVM are left alone unless their `--with-*`/`--no-*` flags are given |
| `nariup status [--prefix <dir>] [--json]` | Report status, non-zero exit code if something is wrong |
| `nariup uninstall [--prefix <dir>] [--purge] [--yes]` | Remove the toolchain + PATH entries (keeps `nariup` and npkg data. `--purge` removes both) |
| `nariup self-install [--prefix <dir>]` | Copy the running binary into `<prefix>/bin` and fix `PATH` |
| `nariup self-update [--version <tag>] [--prefix <dir>] [--check] [--force]` | Download, verify and atomically replace nariup itself. `--check` reports without changing anything |
| `nariup version` | Print version |

## Building from source

Requires a C++20 compiler, Meson, Ninja, libcurl and zlib

```bash
# Debian/Ubuntu:
sudo apt install meson ninja-build libcurl4-openssl-dev zlib1g-dev
# macOS (with Xcode Command Line Tools installed):
# curl and zlib are provided by Apple's SDK.
python3 -m venv .venv
source .venv/bin/activate
python -m pip install --only-binary=:all: meson ninja

./build.sh                  # debug build in build/debug/
./build.sh --release        # stripped release build in build/release/
meson test -C build/release # unit tests (tests/run_tests.cpp)
```

## LLVM AOT backend

`nariup install --with-llvm` (or the interactive prompt) enables `naric --aot`.

- **Linux:** nariup checks for an installed LLVM 18+ shared library, the
  `mold` linker, `LLVMgold.so` linker plugin, and C runtime startup objects.
  Missing prerequisites are installed through `apt-get`/`dnf`/`yum`/`pacman`/`apk`
  (`libLLVM`, `mold`, linker tools, and the distro's gcc/libc development
  packages). It invokes the installer through `sudo` or `doas` (or directly
  when running as root).
- **Windows:** nariup downloads the LLVM runtime archive from the
  nariup CDN (`llvm-<version>-windows-<arch>.zip`) and extracts into `<prefix>/lib/llvm`.
  the latest `llvm` release is grabbed, with GitHub Releases as fallback. 
  `NARI_LLVM_VERSION` sets the default version.
- **macOS:** nariup verifies Xcode Command Line Tools and the macOS SDK, then
  uses an installed LLVM 18+ `libLLVM.dylib` from `NARI_LLVM_DYLIB`, Homebrew,
  MacPorts, or the system paths. If none is found, it attempts to download the
  LLVM runtime archive from the nariup CDN
  (`llvm-<version>-macos-<arch>.tar.gz`, falling back to `v20.1.7`) into
  `<prefix>/lib/llvm`. The macOS archives are built by the `nari-lang/llvm`
  `Release` workflow and mirrored to the CDN with `scripts/sync-llvm.sh`. If
  the archive is unavailable, install Homebrew LLVM or set
  `NARI_LLVM_DYLIB`.

## Notes

nariup supports Nari v0.5.0 and newer only.

Windows is not in CI yet. It will be soon, but I need to make a proper windows installer for it.

## License

GPL-3.0 (see [LICENSE](LICENSE))
