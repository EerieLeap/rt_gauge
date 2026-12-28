#!/usr/bin/env bash
# Ubuntu 24.04's ccache predates Zephyr's 4.12 minimum for GCC -specs.
set -euo pipefail

bindir=${1:?Usage: install_ccache.sh BIN_DIR}
version=4.12.3
arch=$(uname -m)
case "$arch" in
    x86_64)  sha256=a99aa455873c978f6905f07e3176cfdf48bb610990c23ce0e1b718da0f38faa7 ;;
    aarch64) sha256=3ac9c7dc17414aa3b731a8c3bf9a3f785153048efbb597656e2827edb5eac936 ;;
    *) echo "No pinned Linux ccache binary for $arch" >&2; exit 1 ;;
esac

package=ccache-$version-linux-$arch
tmp=$(mktemp -d)
trap 'rm -f -- "$tmp/archive.tar.xz" "$tmp/ccache"; rmdir -- "$tmp"' EXIT
curl -fsSL --retry 3 "https://github.com/ccache/ccache/releases/download/v$version/$package.tar.xz" \
    -o "$tmp/archive.tar.xz"
echo "$sha256  $tmp/archive.tar.xz" | sha256sum --check
tar -xJf "$tmp/archive.tar.xz" -C "$tmp" --strip-components=1 "$package/ccache"
install -Dm755 "$tmp/ccache" "$bindir/ccache"
"$bindir/ccache" --version
