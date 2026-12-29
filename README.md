# Eerie Leap Round Gauge

This project is the firmware implementation for a round gauge display device, designed to be used as part of the [EerieLeap](https://github.com/pavllick/EerieLeapRT) sensor monitoring system. Built with Zephyr RTOS, this firmware provides the necessary functionality for the gauge display to integrate seamlessly with the EerieLeap ecosystem.

## Getting Started

Development uses [Docker](https://www.docker.com/). Copy `example.docker-compose.yml` to `docker-compose.yml`
or open the VS Code dev container. For an existing Compose setup, merge the `ccache` volume and rebuild the image.

### Hardware Access From Container

By default, the container will be run with `privileged` mode enabled and `pid` mode set to `host`, to allow access to devices connected to the host. Device have to be connected to the host before running the container.

If using Docker for Windows with Docker using WSL2 engine, make sure to attach device to WSL container. It can be done with help of [usbipd-win](https://github.com/dorssel/usbipd-win) tool. Example:

```shell
usbipd attach --wsl --busid <busid>
```

Where `<busid>` is the bus id of the device that can be found with `usbipd list` command.

Connected device should be visible in the container as `/dev/ttyACM0`. Test presence of the device in the container with `ls /dev/ttyACM0` command.

### Building

[west.yml](west.yml) tracks Zephyr `main`. The hardware drivers use the display and input APIs introduced after
Zephyr 4.5 (tested with `6543a9572473`, version 4.5.99). To update an existing west workspace with the Git submodules
initialized, run `tools/update_zephyr.sh` from the repository root. It removes the project's patches, updates Zephyr,
its modules and the Espressif blobs, then reapplies the patches. Use `tools/update_zephyr.sh --check` to check the
patches without updating.

#### Incremental builds

Run [scripts/build.sh](scripts/build.sh) from the repository root. It configures each profile once,
then reuses that directory without passing the OpenOCD paths or extra CMake arguments again.
Those arguments force reconfiguration even if nothing changed.

```shell
scripts/build.sh s3                 # build/s3, MCUboot + signed S3 application
scripts/build.sh p4                 # build/p4, MCUboot + signed P4 application
scripts/build.sh native             # build/native
scripts/build.sh qemu-a9            # build/qemu-a9
scripts/build.sh s3-bench           # build/s3-bench, console SMP and shell
scripts/build.sh s3-display-bench   # build/s3-display-bench, also ui_bench
scripts/build.sh s3 --pristine      # reconfigure and rebuild only this profile
```

Keep `build/tidy` for lint. Never clean or configure `build` itself: it is now the parent of all
profiles. If migrating from a single `build` tree, retire that tree before creating the profiles.
Use `--pristine` on the affected profile after changing toolchains, cache launchers or configuration
arguments. After initial setup `west build -d build/s3` is enough. A compile-only shortcut is
`ninja -C build/s3/app app`; this builds the app archive, **not** all of rt_core or a flashable image.

For VS Code, copy the [example tasks](.vscode_example/tasks.json) and [launch configurations](.vscode_example/launch.json)
into `.vscode` on first use. For existing files, compare with `code --diff .vscode/tasks.json .vscode_example/tasks.json`
and the equivalent for `launch.json`. Merge the build tasks, `inputs`, task references and executable paths;
keep personal settings. Replace any legacy hardware task missing `--sysbuild` before flashing.

#### Faster ESP32-S3 links (patched Xtensa ld)

The SDK's Xtensa ld spends most of an S3 build placing literals, with an algorithm quadratic in the
number of input sections: about 45 s for each of the two link passes. [scripts/install_xtensa_ld.sh](scripts/install_xtensa_ld.sh)
builds the SDK's own binutils (the pinned commit and ESP32-S3 core of the installed SDK) with the
[linear literal placement](scripts/patches/binutils/0001-ld-xtensa-make-literal-placement-linear.patch) of
[espressif/binutils-gdb#5](https://github.com/espressif/binutils-gdb/pull/5) (not merged yet), outside the SDK. Its
output is **byte-identical**: same ELF files and maps, for both passes. A one-file S3 rebuild took 19 s instead of
101 s locally, a warm-cache pristine one 42 s instead of 123 s (SDK 1.0.1).

The dev container installs it and sets `GAUGE_XTENSA_LD_DIR`, so its S3 builds use it; configuration prints
`Linking with the patched Xtensa ld`. Elsewhere (needs `bison`, `flex`, `gcc`, `make` and `git`, about a minute),
export the variable in your shell profile, since every CMake run reads it:

```shell
scripts/install_xtensa_ld.sh            # prints GAUGE_XTENSA_LD_DIR=<dir>
export GAUGE_XTENSA_LD_DIR=<dir>
scripts/build.sh s3 --pristine          # the variable is read when CMake configures
scripts/verify_xtensa_ld.py build/s3    # relinks with the other ld and compares
```

Only the S3 application uses it (GCC takes `ld.bfd` from `-B<dir>`); MCUboot, the P4 and the simulators keep their
linkers. A build whose SDK does not match the installed ld warns and uses the SDK's; `-Dapp_GAUGE_XTENSA_LD_DIR=`
turns it off for one build directory. CI and releases link with the SDK's ld, and CI's S3 job relinks its build with
the patched one and fails unless both passes are byte-identical. A new SDK needs its binutils commit and overlay
checksums in the installer, and the patch rebased if it no longer applies.

#### Experimental ESP32-S3 fast link

For shorter edit/build cycles, append `-fast-link` to an S3 profile or choose **Build S3 (experimental fast link)**
in VS Code. These builds have their own directories and are **not hardware-qualified**.

```shell
scripts/build.sh s3-fast-link
scripts/build.sh s3-bench-fast-link
scripts/build.sh s3-display-bench-fast-link
```

The first build passes `-Dapp_GAUGE_S3_FAST_LINK=ON` to sysbuild. The [linker helper](cmake/s3_fast_link.cmake)
groups flash code and literals by archive in a build-local copy of Zephyr's S3 application template.
This reduces Xtensa ld's placement work in both link passes. A one-file rebuild took 51 s instead of
101 s locally with the SDK's ld, and 16.5 s instead of 19 s with the patched one (median of three, SDK 1.0.1).
Code addresses change; use the ELF from the matching profile.
MCUboot, signing and partition checks are unchanged. The regular profiles and releases keep the stock layout.
To switch back, use the original profile without `-fast-link`.

After a Zephyr update, rebuild the fast profile. Configuration stops if the expected insertion point has
changed. Do not edit the SDK or generated linker scripts to work around that check.

#### Compiler cache

The Docker image and test CI use the same [verified ccache release](scripts/install_ccache.sh).
Both Compose examples persist the 20 GiB local cache across container rebuilds. Outside Docker,
install into a directory on `PATH` before the distro binary, for example in the active west virtualenv:

```shell
scripts/install_ccache.sh "${VIRTUAL_ENV:?Activate the west virtualenv first}/bin"
export CCACHE_MAXSIZE=20Gi
ccache --version
scripts/build.sh native --pristine
ccache -s
```

Zephyr selects the launcher automatically. Look for `Found Ccache` with a suitable version, not just
Picolibc's `Using ccache`. Zephyr requires 4.12 or newer for GCC `-specs`; do not ignore those options.
Repeat the pristine build to check **hits**;
a no-change incremental build should not invoke the compiler at all. The cache does not skip linking.
CI keeps clean build trees and restores only compiler entries by platform, profile and toolchain.

Currently, the following boards are supported:

#### Simulated boards:
- `native_sim`
- `qemu_cortex_a9`

#### SoC boards:
- `esp32s3_touch_amoled_1_75/esp32s3/procpu` (Waveshare ESP32-S3-Touch-AMOLED-1.75)
- `esp32p4_wifi6_touch_lcd_5/esp32p4/hpcore` (Waveshare ESP32-P4-WIFI6-Touch-LCD-5)

**Hardware builds always use `--sysbuild`.** MCUboot sits in front of the application on both SoC boards: the flash holds
two image slots, the application is linked for the first and signed, and only MCUboot starts it. A plain `west build` of
a SoC board (without `--sysbuild`) builds an ESP simple-boot image instead, linked for and flashed at 0x0: it boots, but it
overwrites MCUboot and ignores the slot layout, so no update can follow. To get MCUboot back, flash a sysbuild build with
`west flash -d build/s3 --erase` (substitute `build/p4` for the P4; see below). A sysbuild directory holds
the two images in `mcuboot/` and `app/` (e.g. `build/s3/app/zephyr/zephyr.elf` and `build/s3/app/zephyr/zephyr.signed.bin`).
Simulated boards build without it (sysbuild on them builds only the application, since only the Waveshare boards select
MCUboot), so do not make `--sysbuild` a default with `west config build.sysbuild true`.

```shell
west build -d build/s3 -p auto -b esp32s3_touch_amoled_1_75/esp32s3/procpu --sysbuild ./app
west build -d build/p4 -p auto -b esp32p4_wifi6_touch_lcd_5/esp32p4/hpcore --sysbuild ./app
```

The bench build (shell, SMP over the console, stack reports; see [tools/README.md](tools/README.md)) adds `app/bench.conf`
to the application image only:

```shell
west build -d build/s3-bench -p auto -b esp32s3_touch_amoled_1_75/esp32s3/procpu --sysbuild ./app -- -DEXTRA_CONF_FILE=bench.conf
west build -d build/s3-display-bench -p auto -b esp32s3_touch_amoled_1_75/esp32s3/procpu --sysbuild ./app -- '-DEXTRA_CONF_FILE=bench.conf;display_bench.conf'
```

(`-Dapp_EXTRA_CONF_FILE=bench.conf` addresses the application image by name and does the same. Do not give MCUboot a
`-Dmcuboot_EXTRA_CONF_FILE`: it replaces `app/sysbuild/mcuboot.conf`.)

On S3 the console bench builds ThorVG's Lottie sources at `-Os` to keep the existing heaps and features.
Use the display bench for performance comparisons: it retains production's `-O2` for Lottie.

#### Flash layout, signing and size checks

Each board's partition table is one file, `app/boards/partitions/<board>.dtsi`: two 4 MB image slots (`slot0` runs,
`slot1` takes the update and then holds the previous image as the backup), LittleFS for the unit's files, and the NVS
partition with the settings and the BLE bonds. The application's overlay includes it and `app/sysbuild.cmake` hands the
same file to MCUboot, so the two cannot disagree. MCUboot swaps the slots in "swap using move" mode and verifies an
ECDSA P-256 signature before every swap (`app/sysbuild.conf`). `app/sysbuild/mcuboot.conf` switches off the display,
MSPI, input and the other board drivers that MCUboot does not need, which it must fit into 64 KB (S3) or 56 KB (P4).

Every sysbuild build ends with `scripts/check_image_sizes.py`, which fails the build when MCUboot outgrows its boot
partition or the signed application outgrows `slot0` minus the swap trailer, and prints both margins. It also compares
the two images' partition tables. Run it by hand with e.g. `scripts/check_image_sizes.py build/s3`.

Images are signed with the development key, `modules/eerie_leap_rt_core/keys/dev-ec-p256.pem`. It is public and protects
nothing: it only keeps a bench unit from accepting images that were not built for this project. Release images are built
by `.github/workflows/release.yml` with the release key, which lives in a GitHub Actions secret and never in the
repository. A unit trusts the key its MCUboot was built with, so a unit flashed with release artifacts accepts release
images only; changing the key, the mode or the partition table takes a USB flash. To sign a local build with another key,
pass an absolute path, quoted because it is a Kconfig string: `-- '-DSB_CONFIG_BOOT_SIGNATURE_KEY_FILE="/path/to/key.pem"'`.

### Running and Debugging in a Simulator

Running and debugging in a simulator can be more convenient and time-efficient. To run the compiled application in a simulator, use:

```shell
west build -d build/native -t run
# Or, for QEMU:
west build -d build/qemu-a9 -t run
```

For VS Code debugging setup examples, refer to `.vscode_example/launch.json`.

### Flashing

Once the application is built, flash it to the target board with:

```shell
west flash -d build/s3   # or build/p4, build/s3-bench or build/s3-display-bench
```

For a sysbuild directory this writes MCUboot and then the application into `slot0` (`--domain mcuboot` or `--domain app`
writes one of them). esptool erases only the sectors it writes, so the swap state MCUboot keeps at the end of `slot0`
survives a plain `west flash`. If a freshly flashed image is swapped back or treated as an update, erase the chip first, as
in the next section.

#### Moving a unit from simple boot to MCUboot

Units built before MCUboot ran the application straight from the ROM bootloader, with the file system at another
offset. Moving a unit to the new layout is a one-time USB flash that erases the file system, so back up first and restore
afterwards. Updates after that go over the air.

1. Back up every configuration and the uploaded assets with the bench client (`tools/smp_can_client.py`; on CAN, with
   `--target`, or on the console of a bench build, with `--serial`):

   ```shell
   python3 tools/smp_can_client.py --serial /dev/ttyACM0 config-list
   python3 tools/smp_can_client.py --serial /dev/ttyACM0 config-read <type> backup/<type>.cbor    # for every type listed
   python3 tools/smp_can_client.py --serial /dev/ttyACM0 assets ls images                         # and animations
   python3 tools/smp_can_client.py --serial /dev/ttyACM0 assets get images <name> backup/<name>   # for every file
   ```

2. Erase the chip and flash the new layout. The old file system's blocks sit inside the new `slot` and `intfs0`
   partitions, and a leftover block must not be taken for a file system or an image. `--erase` runs once, before the
   first image, and then MCUboot and the application are written:

   ```shell
   west flash -d build/s3 --erase   # use the directory for the connected board
   ```

   The erase also removes the BLE bonds, so the configurator app pairs again.

3. Restore: `config-write <type> backup/<type>.cbor` for every type, and `assets put <kind> <name> <file>` for the files.
   The gauge's UI configuration is restored the same way, as type 6.

### Board-Specific Commands

<details>
<summary>
    Native Simulator
    <a href="https://docs.zephyrproject.org/latest/boards/native/native_sim/doc/index.html">(Reference Docs)</a>
</summary>
<br>

**Build:**  
```shell
west build -d build/native -p auto -b native_sim ./app
```

</details>


<details>
<summary>
    QEMU Cortex A9
    <a href="https://docs.zephyrproject.org/latest/boards/qemu/cortex_a9/doc/index.html">(Reference Docs)</a>
</summary>
<br>

**Build:**  
```shell
west build -d build/qemu-a9 -p auto -b qemu_cortex_a9 ./app
west build -d build/qemu-a9 -t debugserver
```

</details>


<details>
<summary>
    Waveshare ESP32S3 Touch AMOLED 1.75
    <a href="https://www.waveshare.com/wiki/ESP32-S3-Touch-AMOLED-1.75">(Reference Docs)</a>
</summary>
<br>

**Build:**  
```shell
scripts/build.sh s3
```

**Serial Monitor:**  
```shell
(cd build/s3 && west espressif monitor)
```

**Debugging**

Debugging works to some extent <a href="https://github.com/Marus/cortex-debug">Cortex-Debug</a> extension for <a href="https://marketplace.visualstudio.com/items?itemName=marus25.cortex-debug">VS Code</a> can be used for that purpose, config example set up for Docker container can be found in [.vscode_example/launch.json](.vscode_example/launch.json).

For manual GDB use `west debug -d build/s3 --domain app` or run OpenOCD in one terminal:
```shell
/home/ubuntu/zephyr/workspace/utilities/openocd-esp32/bin/openocd \
-f /home/ubuntu/zephyr/workspace/utilities/openocd-esp32/share/openocd/scripts/board/esp32s3-builtin.cfg \
-c "set ESP32_ONLYCPU 1; set ESP_FLASH_SIZE 0; set ESP_RTOS Zephyr" \
-c "init; halt; esp appimage_offset 0x20000" \
-c "esp32s3.cpu0 configure -rtos Zephyr" \
-c "init" \
-c "reset init"
```

And GDB in another:
```shell
/home/ubuntu/zephyr-sdk-1.0.1/gnu/xtensa-espressif_esp32s3_zephyr-elf/bin/xtensa-espressif_esp32s3_zephyr-elf-gdb \
-ex 'target extended-remote :3333' \
-ex 'symbol-file build/s3/app/zephyr/zephyr.elf' \
-ex 'mon reset halt'   -ex 'maintenance flush register-cache' \
-ex 'break main' \
-ex 'continue'
```

</details>

<details>
<summary>
    Waveshare ESP32-P4-WIFI6-Touch-LCD-5
    <a href="https://www.waveshare.com/wiki/ESP32-P4-WIFI6-Touch-LCD-5">(Reference Docs)</a>
</summary>
<br>

**Build:**  
```shell
scripts/build.sh p4
```

**Serial Monitor:**  
```shell
(cd build/p4 && west espressif monitor)
```

</details>

## Development

### Tests

`--aggressive-no-clean` keeps Twister's output and runs only Ninja in each build directory **before running the
tests**; Ninja re-runs CMake itself when a CMake file or Kconfig fragment changes. Twister's own CMake arguments are
not re-applied, so after changing a `testcase.yaml`, the toolchain or the configuration, run once with `-c` to start
clean. Use distinct directories for the gauge and rt_core. CI still uses `-c`.

A scenario's Kconfig goes in a fragment under its suite's `conf/`, listed in `extra_conf_files`, not in
`extra_configs`: Twister rewrites the `extra_configs` file before every build, which makes every rerun re-run CMake.

```shell
west twister --aggressive-no-clean --disable-warnings-as-errors -j 4 -p native_sim -O twister-out-native -T ./tests/functional/views
west twister --aggressive-no-clean --disable-warnings-as-errors -j 4 -p native_sim -O twister-out-core-native -T modules/eerie_leap_rt_core/tests
west twister -c --disable-warnings-as-errors -j 4 -O twister-out -T ./tests
```

### Widget Appearance

See [Widget appearance](app/docs/ui/WIDGET_APPEARANCE.md) for RGBA colors,
whole-widget opacity, activity/visibility compatibility, live-binding examples,
and the reproducible native simulator gallery.

### Bench tools

`tools/smp_can_client.py` reads and writes a unit's stored configurations over SMP, and lists, downloads,
uploads and deletes its asset files (images, animations, scripts, logs), on CAN or on the console of a unit
built with `app/bench.conf` (shell, SMP over the console, stack reports). See [tools/README.md](tools/README.md).

### Formatting

C and C++ sources follow [`.clang-format`](.clang-format), a copy of rt_core's, written for clang-format 23.1.1
(`pip install clang-format==23.1.1`, already in the dev container; older majors reject the configuration).
[`.clang-format-ignore`](.clang-format-ignore) lists what is never formatted: the zcbor codecs, LVGL font and image
converter output, and the Zephyr drivers, boards and bindings, which keep Zephyr's style.

```shell
scripts/format.sh                     # list the files that need formatting
scripts/format.sh --fix               # reformat them in place
scripts/format.sh --changed [BASE]    # only files changed since the merge base with BASE (default origin/main)
scripts/format.sh PATH...             # only these files or directories
git clang-format                      # only the changed lines of staged files
```

The script exits 0 when clean, 1 when files need formatting and 2 on a setup error, such as a clang-format of another
major. To keep a hand-aligned block as written, wrap it in `// clang-format off` … `// clang-format on` with a comment
saying why. CI fails on unformatted code and when `.clang-format` differs from rt_core's.

`git config blame.ignoreRevsFile .git-blame-ignore-revs` hides the reformat commit from `git blame`; GitHub reads the
file by itself.

### Linting

[`.clang-tidy`](.clang-tidy), a copy of rt_core's, is written for clang-tidy 23 (`clang-tidy-23` from LLVM's apt
repository, already in the dev container); [`tests/.clang-tidy`](tests/.clang-tidy) relaxes what ztest's macros make
wrong. clang-tidy needs `native_sim` compile databases: the app's in `build/tidy`, the test suites' in a twister output
directory.

```shell
scripts/tidy.sh --build                                  # build ./app for native_sim into build/tidy, lint app/src
west twister -p native_sim --build-only -j 4 -O twister-out-tidy -T ./tests
scripts/tidy.sh -p build/tidy -p twister-out-tidy        # lint app/src and tests/ (each -p adds a database)
scripts/tidy.sh --changed [BASE] -p build/tidy           # only sources changed since the merge base with BASE
scripts/tidy.sh --fix PATH...                            # apply clang-tidy's fixes, then review git diff
```

The script exits 0 without warnings, 1 with warnings and 2 on a setup error. Generated sources and rt_core's files are
left out. Waive a finding only with a named check and a reason, `// NOLINT(check-name): reason` (also
`NOLINTNEXTLINE`, `NOLINTBEGIN`/`NOLINTEND`), never a bare `NOLINT` or a wildcard. CI fails on any warning.

### Required tools

#### CBOR

CMake uses [zcbor](https://github.com/NordicSemiconductor/zcbor) to generate CBOR helpers from schemas and expects to find it in the system path. To install zcbor:

```shell
pip install zcbor
```

To generate ZCBOR classes use helpers defined in `app/CMakeLists.txt`, new classes will be placed in `app/src/configuration/generated/` directory.
