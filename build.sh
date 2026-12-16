#!/usr/bin/env bash
set -euo pipefail

BUILD_TYPE=debug
for arg in "$@"; do
  case "$arg" in
    --release) BUILD_TYPE=release ;;
    *) echo "unknown argument: $arg" >&2; exit 2 ;;
  esac
done

BUILD_DIR="build/$BUILD_TYPE"
EXTRA=()
if [ "$BUILD_TYPE" = release ]; then
  EXTRA+=(-Db_ndebug=true)
fi

if [ ! -d "$BUILD_DIR" ]; then
  meson setup "$BUILD_DIR" --buildtype="$BUILD_TYPE" "${EXTRA[@]}"
fi

# Release is size-optimised, not speed-optimised: nariup is bound by
# network downloads, and -O3's inlining bloats the binary hugely
# (measured stripped: -O0 298 KB, -O3 466 KB, -Os 163 KB, -Os+LTO
# 138 KB). Re-applied on every run so existing build dirs pick this
# up without a re-setup.
if [ "$BUILD_TYPE" = release ]; then
  meson configure "$BUILD_DIR" -Doptimization=s -Db_lto=true >/dev/null
fi
meson compile -C "$BUILD_DIR"

# Keep build/compile_commands.json pointing at the most recent build
# (debug or release) so .clangd has one stable database location.
if [ -f "$BUILD_DIR/compile_commands.json" ]; then
  cp "$BUILD_DIR/compile_commands.json" build/compile_commands.json
fi

# Meson's strip option name changed across versions (b_strip -> strip);
# stripping the release binary directly is portable and sufficient.
if [ "$BUILD_TYPE" = release ] && command -v strip >/dev/null 2>&1; then
  strip "$BUILD_DIR/nariup" || true
fi
