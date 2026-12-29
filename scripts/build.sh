#!/usr/bin/env bash
# One west build tree per profile. Passing CMake arguments on every edit forces a reconfigure.
set -euo pipefail
cd "$(dirname "$0")/.."

usage() {
    echo "Usage: $0 {s3[-bench|-display-bench][-fast-link]|p4|native|qemu-a9} [--pristine]" >&2
    exit 2
}

profile=${1:-}
case "$profile" in
    s3|s3-bench|s3-display-bench|s3-fast-link|s3-bench-fast-link|s3-display-bench-fast-link)
        board=esp32s3_touch_amoled_1_75/esp32s3/procpu ;;
    p4) board=esp32p4_wifi6_touch_lcd_5/esp32p4/hpcore ;;
    native) board=native_sim ;;
    qemu-a9) board=qemu_cortex_a9 ;;
    *) usage ;;
esac
pristine=never
if (( $# > 1 )); then
    [[ $# == 2 && $2 == --pristine ]] || usage
    pristine=always
fi

dir=build/$profile
args=(-d "$dir" -p "$pristine" -b "$board")
if [[ $board == esp32* ]]; then
    args+=(--sysbuild ./app)
    if [[ $pristine == always || ! -f $dir/build.ninja ]]; then
        openocd=/home/ubuntu/zephyr/workspace/utilities/openocd-esp32
        args+=(-- -DOPENOCD="$openocd/bin/openocd" -DOPENOCD_DEFAULT_PATH="$openocd/share/openocd/scripts")
        if [[ $profile == *-fast-link ]]; then
            args+=(-Dapp_GAUGE_S3_FAST_LINK=ON)
        fi
        case "${profile%-fast-link}" in
            s3-bench) args+=(-DEXTRA_CONF_FILE=bench.conf) ;;
            s3-display-bench) args+=("-DEXTRA_CONF_FILE=bench.conf;display_bench.conf") ;;
        esac
    elif [[ ! -f $dir/mcuboot/CMakeCache.txt || ! -f $dir/app/CMakeCache.txt ]]; then
        echo "$dir is not a gauge sysbuild. Run scripts/build.sh $profile --pristine." >&2
        exit 1
    fi
else
    args+=(--no-sysbuild ./app)
fi
exec west build "${args[@]}"
