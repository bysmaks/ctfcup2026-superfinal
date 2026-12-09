#!/usr/bin/env python3

from pathlib import Path
import os
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
LINUX = ROOT / "l2/linux"


def build(binary, sources):
    subprocess.run([
        *shlex.split(os.environ.get("CC", "cc")), "-std=c11", "-O2",
        "-Wall", "-Wextra", "-Wpedantic", "-Werror",
        "-I", str(ROOT / "common"), "-I", str(LINUX),
        *(str(path) for path in sources), "-o", str(binary),
    ], check=True)


def main():
    with tempfile.TemporaryDirectory(prefix="handout-support-") as directory:
        output = Path(directory)
        build(output / "test_support", [ROOT / "tests/test_support.c",
                                        LINUX / "modem_client.c", LINUX / "serial_port.c"])
        result = subprocess.run([str(output / "test_support")], capture_output=True, text=True)
        if result.returncode:
            raise SystemExit(result.stdout + result.stderr)
        print(result.stdout.strip())
        for name, sources in (
            ("tun_radio", ["tun_radio.c", "tun_bridge.c", "modem_client.c", "serial_port.c", "tun.c"]),
            ("tun_dump", ["tun_dump.c", "tun.c"]),
        ):
            build(output / name, [LINUX / source for source in sources])
            subprocess.run([str(output / name), "--help"], capture_output=True, check=True)
            print(name + " build/CLI: OK")


if __name__ == "__main__":
    main()
