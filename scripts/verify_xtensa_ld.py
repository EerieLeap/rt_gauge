#!/usr/bin/env python3
"""Relinks an ESP32-S3 build with the other GNU ld and compares the results.

The application's ELF is brought up to date first. A tree linked by the SDK's ld is relinked
with the patched one (scripts/install_xtensa_ld.sh), a tree linked by the patched ld with the
SDK's. Both link passes must produce byte-identical ELF files and maps (apart from the map's
OUTPUT line). The relinks go to a temporary directory.
"""

import argparse
import os
import re
import shlex
import subprocess
import sys
import tempfile
import time
from pathlib import Path

PASSES = (("zephyr_pre0", "zephyr_pre0.map"), ("zephyr", "zephyr_final.map"))


def link_command(app: Path, target: str) -> str:
    commands = subprocess.run(
        ["ninja", "-C", str(app), "-t", "commands", f"zephyr/{target}.elf"],
        capture_output=True, text=True, check=True,
    ).stdout.strip().splitlines()
    return commands[-1]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path, help="sysbuild directory (build/s3) or its app/")
    parser.add_argument("--ld-dir", default=os.environ.get("GAUGE_XTENSA_LD_DIR"),
                        help="directory holding the patched ld.bfd (default: $GAUGE_XTENSA_LD_DIR)")
    args = parser.parse_args()

    app = args.build / "app" if (args.build / "app" / "build.ninja").is_file() else args.build
    app = app.resolve()
    if not (app / "build.ninja").is_file():
        sys.exit(f"{args.build}: no build.ninja")
    # A dry run always reports a CMake rerun for CONFIGURE_DEPENDS globs, so build instead.
    built = subprocess.run(["ninja", "-C", str(app), "zephyr/zephyr.elf"], capture_output=True, text=True)
    if built.returncode != 0:
        sys.exit(f"Building {app} failed\n{built.stdout}{built.stderr}")

    with tempfile.TemporaryDirectory(prefix="verify_xtensa_ld.") as tmp:
        failures = 0
        for target, map_name in PASSES:
            command = link_command(app, target)
            if "xtensa-espressif_esp32s3_zephyr-elf-g++ " not in command:
                sys.exit(f"{app} is not an ESP32-S3 build linked with the Zephyr SDK")
            used_patched = re.search(r" -B(\S+)/ ", command)
            if used_patched:
                command = command.replace(used_patched.group(0), " ", 1)
                other = "SDK ld"
            else:
                if not args.ld_dir:
                    sys.exit("Pass --ld-dir or set GAUGE_XTENSA_LD_DIR")
                ld_dir = Path(args.ld_dir).resolve()
                if not (ld_dir / "ld.bfd").is_file():
                    sys.exit(f"{ld_dir}/ld.bfd does not exist")
                command = command.replace(
                    "xtensa-espressif_esp32s3_zephyr-elf-g++ ",
                    f"xtensa-espressif_esp32s3_zephyr-elf-g++ -B{shlex.quote(str(ld_dir))}/ ", 1)
                other = "patched ld"

            elf = Path(tmp) / f"{target}.elf"
            map_file = Path(tmp) / map_name
            command = re.sub(r"\S*/ccache ", "", command, count=1)
            command = command.replace(f" -o zephyr/{target}.elf ", f" -o {elf} ", 1)
            command = command.replace(f"-Map={app}/zephyr/{map_name}", f"-Map={map_file}", 1)
            if str(elf) not in command or str(map_file) not in command:
                sys.exit(f"Unexpected link command for {target}: {command[:300]}")

            start = time.monotonic()
            result = subprocess.run(["bash", "-c", command], cwd=app, capture_output=True, text=True)
            elapsed = time.monotonic() - start
            if result.returncode != 0:
                sys.exit(f"{target}: {other} failed\n{result.stdout}{result.stderr}")

            def map_text(path: Path) -> list[str]:
                return [line for line in path.read_text(errors="replace").splitlines()
                        if not line.startswith("OUTPUT(")]

            same_elf = elf.read_bytes() == (app / "zephyr" / f"{target}.elf").read_bytes()
            same_map = map_text(map_file) == map_text(app / "zephyr" / map_name)
            verdict = "identical" if same_elf and same_map else (
                f"DIFFERS ({'elf' if not same_elf else ''}{' map' if not same_map else ''})")
            print(f"{target}.elf relinked with the {other} in {elapsed:.1f} s: {verdict}")
            failures += not (same_elf and same_map)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
