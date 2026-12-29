#!/usr/bin/env bash
# Builds the Zephyr SDK's ESP32-S3 GNU ld with the linear literal placement of
# espressif/binutils-gdb#5 (not merged yet), next to the SDK, which stays untouched.
# Stock Xtensa ld spends ~45 s per S3 link pass placing literals; this one ~8 s,
# with byte-identical output (scripts/verify_xtensa_ld.py checks a build tree).
# Needs gcc, make, bison, flex and git. Prints the directory for GAUGE_XTENSA_LD_DIR.
set -euo pipefail

usage() {
    echo "Usage: $0 [--sdk SDK_DIR] [--prefix DIR]" >&2
    exit 2
}

sdk=${ZEPHYR_SDK_INSTALL_DIR:-}
prefix=${XDG_CACHE_HOME:-$HOME/.cache}/rt_gauge/xtensa-ld
while (($#)); do
    case "$1" in
        --sdk) sdk=${2:?}; shift 2 ;;
        --prefix) prefix=${2:?}; shift 2 ;;
        *) usage ;;
    esac
done
if [[ -z $sdk ]]; then
    candidates=("$HOME"/zephyr-sdk-*/sdk_version)
    if [[ ${#candidates[@]} != 1 || ! -f ${candidates[0]} ]]; then
        echo "Pass --sdk or set ZEPHYR_SDK_INSTALL_DIR: found ${#candidates[@]} SDKs in $HOME." >&2
        exit 1
    fi
    sdk=$(dirname "${candidates[0]}")
fi
sdk=$(cd "$sdk" && pwd)
sdk_version=$(<"$sdk/sdk_version")

# Each SDK release pins its binutils commit (sdk-ng submodule) and the ESP32-S3 core
# overlay; a new SDK needs its values here, and the patch rebased if it no longer applies.
case "$sdk_version" in
    1.0.1)
        binutils_rev=471493f6b7f688d9fa570403b7a08db73bfdfcde
        ld_version=2.43.1
        xtensa_config_h=6218120455ec68b8d198874fc9b5461190ea90393afe6be5a3ba9a790a9a16ea
        xtensa_modules_c=a54135d8e85996f7aac0e31b10b021ee26d4db1b6cf893eef081560a816c4f7a
        ;;
    *) echo "No pinned binutils for Zephyr SDK $sdk_version" >&2; exit 1 ;;
esac

target=xtensa-espressif_esp32s3_zephyr-elf
toolchain=$sdk/gnu/$target
sdk_ld=$toolchain/bin/$target-ld.bfd
if [[ $("$sdk_ld" --version | head -1) != "GNU ld (Zephyr SDK $sdk_version) $ld_version" ]]; then
    echo "Unexpected $sdk_ld: $("$sdk_ld" --version | head -1)" >&2
    exit 1
fi

patch=$(cd "$(dirname "$0")" && pwd)/patches/binutils/0001-ld-xtensa-make-literal-placement-linear.patch
patch_sha=$(sha256sum "$patch" | cut -c1-64)
dest=$prefix/$sdk_version-${patch_sha:0:12}
stamp="sdk_version=$sdk_version
binutils_rev=$binutils_rev
patch_sha256=$patch_sha"
if [[ -x $dest/bin/ld.bfd && -f $dest/stamp && $(<"$dest/stamp") == "$stamp" ]]; then
    ln -sfn "${dest##*/}" "$prefix/current"
    echo "Already installed. GAUGE_XTENSA_LD_DIR=$prefix/current/bin"
    exit 0
fi
for tool in gcc make bison flex git; do
    command -v "$tool" >/dev/null || { echo "$tool is required" >&2; exit 1; }
done

mkdir -p "$prefix"
work=$(mktemp -d "$prefix/.build.XXXXXX")
trap 'rm -rf -- "$work"' EXIT

git init -q "$work/src"
git -C "$work/src" fetch -q --depth 1 https://github.com/zephyrproject-rtos/binutils-gdb.git "$binutils_rev"
git -C "$work/src" checkout -q FETCH_HEAD
git -C "$work/src" apply "$patch"
overlay=https://raw.githubusercontent.com/zephyrproject-rtos/sdk-ng/v$sdk_version/overlays/xtensa_espressif_esp32s3/binutils
curl -fsSL --retry 3 "$overlay/include/xtensa-config.h" -o "$work/src/include/xtensa-config.h"
curl -fsSL --retry 3 "$overlay/bfd/xtensa-modules.c" -o "$work/src/bfd/xtensa-modules.c"
sha256sum --check --quiet <<EOF
$xtensa_config_h  $work/src/include/xtensa-config.h
$xtensa_modules_c  $work/src/bfd/xtensa-modules.c
EOF

# Same target, core overlay and options as the SDK's crosstool-ng build. The sysroot is the
# SDK's (absolute, as this ld lives outside it); the prefix only names the default script
# directory, which links to the SDK's below. The version string must not contain a comma.
mkdir "$work/obj"
(
    cd "$work/obj"
    ../src/configure --target=$target --prefix="$dest" --with-sysroot="$toolchain/$target" \
        --with-pkgversion="Zephyr SDK $sdk_version + rt_gauge linear literal placement" \
        --disable-werror --disable-nls --disable-multilib --disable-gdb --disable-gdbserver \
        --disable-sim --disable-readline --disable-libdecnumber --disable-gprofng --disable-gold \
        --enable-ld=default --enable-plugins --disable-warn-rwx-segments MAKEINFO=true >configure.log
    make -j"$(nproc)" MAKEINFO=true all-ld >make.log
) || { echo "Build failed; logs in $work/obj (kept)" >&2; trap - EXIT; exit 1; }

rm -rf -- "$dest.new"
install -Dm755 "$work/obj/ld/ld-new" "$dest.new/bin/ld.bfd"
ln -s ld.bfd "$dest.new/bin/ld"
mkdir -p "$dest.new/$target"
ln -s "$toolchain/$target/lib" "$dest.new/$target/lib"
echo "$stamp" >"$dest.new/stamp"
rm -rf -- "$dest"
mv "$dest.new" "$dest"
# A stable path for GAUGE_XTENSA_LD_DIR; the build checks the stamp against its SDK.
ln -sfn "${dest##*/}" "$prefix/current"

# GCC runs ld.bfd from the first -B directory, which is how the build selects this ld.
probe=$work/probe
echo 'int main(void) { return 0; }' >"$probe.c"
used=$("$toolchain/bin/$target-gcc" -B"$prefix/current/bin/" -fuse-ld=bfd -Wl,-v "$probe.c" -o "$probe.elf" 2>&1)
if [[ $used != *"rt_gauge linear literal placement"* ]]; then
    echo "GCC did not run the patched ld:" >&2
    echo "$used" >&2
    exit 1
fi
echo "Installed. GAUGE_XTENSA_LD_DIR=$prefix/current/bin"
