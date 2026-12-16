#!/bin/sh
# nariup bootstrap.
#   curl -fsSL https://nari-lang.org/install-nariup.sh | sh
#
# Downloads the nariup binary for this platform, verifies its SHA256
# sidecar, and runs `nariup self-install`, which copies it into
# $NARI_HOME/bin (~/.nari/bin) and adds that directory to PATH. After
# that, running `nariup` opens the menu used to install/manage Nari.
set -eu

REPO="nari-lang/nariup"
TERMUX_PREFIX="${PREFIX:-}"
IS_TERMUX=0
case "$TERMUX_PREFIX" in *com.termux*) IS_TERMUX=1 ;; esac
if [ -n "${TERMUX_VERSION:-}" ]; then IS_TERMUX=1; fi
case "$(uname -o 2>/dev/null)" in Android) IS_TERMUX=1 ;; esac
PREFIX="${NARI_HOME:-$HOME/.nari}"
if [ "$IS_TERMUX" -eq 1 ] && [ -z "${NARI_HOME:-}" ]; then
    # Termux: install straight into $PREFIX/bin, already on PATH.
    PREFIX="${TERMUX_PREFIX:-$HOME/.nari}"
fi
VERSION="${NARIUP_VERSION:-}"
DIST_BASE="${NARIUP_DIST_BASE:-https://nari-lang.org}"

usage() {
    cat <<EOF
nariup bootstrap installer

Usage:
  install-nariup.sh [--version <tag>] [--prefix <dir>] [--help]

Options:
  --version <tag>   Install a specific nariup release (default: latest).
  --prefix <dir>    Install into <dir> instead of \$NARI_HOME (~/.nari).
  --help            Show this message.

Environment:
  NARI_HOME         Same as --prefix.
  NARIUP_VERSION    Same as --version.
  NARIUP_DIST_BASE  Download origin (default: https://nari-lang.org).
                    GitHub Releases is used as a fallback if the dist
                    server cannot be reached.

On Termux the native Android binary is installed into $PREFIX/bin
unless --prefix is given.

This script only installs nariup itself. Run 'nariup' afterwards to
install and manage the Nari toolchain. It never uses sudo.
EOF
}

err() { printf 'install-nariup.sh: %s\n' "$*" >&2; }
die() { err "$*"; exit 1; }

while [ $# -gt 0 ]; do
    case "$1" in
        --version) VERSION="$2"; shift 2 ;;
        --version=*) VERSION="${1#*=}"; shift ;;
        --prefix) PREFIX="$2"; shift 2 ;;
        --prefix=*) PREFIX="${1#*=}"; shift ;;
        --help|-h) usage; exit 0 ;;
        *) err "unknown option: $1"; usage >&2; exit 2 ;;
    esac
done

if command -v curl >/dev/null 2>&1; then
    HAVE_CURL=1
elif command -v wget >/dev/null 2>&1; then
    HAVE_CURL=0
else
    die "neither curl nor wget is available"
fi

download() {
    if [ "$HAVE_CURL" -eq 1 ]; then
        case "$1" in
            http://*) curl -fsSL "$1" -o "$2" ;;
            *) curl --proto '=https' --tlsv1.2 -fsSL "$1" -o "$2" ;;
        esac
    else
        wget -q -O "$2" "$1"
    fi
}

sha256_of() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum "$1" | awk '{print $1}'
    elif command -v shasum >/dev/null 2>&1; then
        shasum -a 256 "$1" | awk '{print $1}'
    else
        die "no sha256 tool available (need sha256sum or shasum)"
    fi
}

case "$(uname -s)" in
    Linux) if [ "$IS_TERMUX" -eq 1 ]; then OS=android; else OS=linux; fi; EXE="" ;;
    Darwin) OS=macos; EXE="" ;;
    CYGWIN*|MINGW*|MSYS*) OS=windows; EXE=.exe ;;
    *) die "unsupported OS: $(uname -s) (linux, macos, windows and android only)" ;;
esac
case "$(uname -m)" in
    x86_64|amd64) ARCH=x86_64 ;;
    aarch64|arm64) ARCH=arm64 ;;
    *) die "unsupported architecture: $(uname -m) (x86_64 and arm64 only)" ;;
esac
printf 'Detected platform: %s-%s\n' "$OS" "$ARCH"

fetch_stdout() {
    if [ "$HAVE_CURL" -eq 1 ]; then
        case "$1" in
            http://*) curl -fsSL "$1" ;;
            *) curl --proto '=https' --tlsv1.2 -fsSL "$1" ;;
        esac
    else
        wget -q -O - "$1"
    fi
}

resolve_latest_dist() {
    fetch_stdout "${DIST_BASE}/download/nariup/latest.json" \
        | sed -n 's/.*"version"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' | head -1
}

resolve_latest_github() {
    if [ "$HAVE_CURL" -eq 1 ]; then
        final=$(curl --proto '=https' --tlsv1.2 -fsSLI -o /dev/null -w '%{url_effective}' \
            "https://github.com/${REPO}/releases/latest") || return 1
        printf '%s' "${final##*/}"
    else
        wget -q -O - "https://api.github.com/repos/${REPO}/releases/latest" \
            | sed -n 's/.*"tag_name": *"\([^"]*\)".*/\1/p' | head -1
    fi
}

if [ -z "$VERSION" ]; then
    VERSION=$(resolve_latest_dist) || VERSION=""
    if [ -z "$VERSION" ]; then
        VERSION=$(resolve_latest_github) || VERSION=""
    fi
    case "$VERSION" in
        ""|releases) die "no published releases found for nariup" ;;
    esac
fi
case "$VERSION" in
    v*) ;;
    *) VERSION="v${VERSION}" ;;
esac

ASSET="nariup-${OS}-${ARCH}${EXE}"
BASE_URL="${DIST_BASE}/download/nariup/${VERSION}"

tmpdir=$(mktemp -d 2>/dev/null || mktemp -d -t nariup-install)
trap 'rm -rf "$tmpdir"' EXIT INT TERM

printf 'Downloading %s/%s\n' "$BASE_URL" "$ASSET"
if ! download "${BASE_URL}/${ASSET}" "$tmpdir/${ASSET}"; then
    BASE_URL="https://github.com/${REPO}/releases/download/${VERSION}"
    printf 'Dist server download failed; falling back to GitHub %s/%s\n' "$BASE_URL" "$ASSET"
    download "${BASE_URL}/${ASSET}" "$tmpdir/${ASSET}" \
        || die "download failed: ${BASE_URL}/${ASSET} (does the release exist for this platform?)"
fi

printf 'Verifying checksum\n'
download "${BASE_URL}/${ASSET}.sha256" "$tmpdir/${ASSET}.sha256" \
    || die "could not fetch ${BASE_URL}/${ASSET}.sha256"
expected=$(awk '{print $1; exit}' "$tmpdir/${ASSET}.sha256")
actual=$(sha256_of "$tmpdir/${ASSET}")
[ "$actual" = "$expected" ] \
    || die "checksum mismatch for $ASSET (expected $expected, got $actual)"
printf 'Checksum OK\n'

chmod +x "$tmpdir/${ASSET}"

# The binary does the rest: copies itself into $PREFIX/bin and fixes PATH.
exec "$tmpdir/${ASSET}" self-install --prefix "$PREFIX"
