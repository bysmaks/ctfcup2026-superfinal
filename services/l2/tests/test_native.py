from pathlib import Path
import os
import shlex
import subprocess
import tempfile
import unittest

L2 = Path(__file__).resolve().parents[1]
L1 = L2.parent / "l1"


class NativeTests(unittest.TestCase):
    def build_and_run(self, test, *sources):
        with tempfile.TemporaryDirectory(prefix="players-test-") as directory:
            binary = Path(directory) / test
            command = [*shlex.split(os.environ.get("CC", "cc")), "-std=c11", "-O2",
                       "-Wall", "-Wextra", "-Wpedantic", "-Werror",
                       "-I", str(L2 / "common"), "-I", str(L1 / "l1/src"),
                       "-I", str(L2 / "l2"), "-I", str(L2 / "tests/stubs"),
                       str(L2 / "tests" / (test + ".c")),
                       *(str(source) for source in sources), "-o", str(binary)]
            subprocess.run(command, check=True)
            result = subprocess.run([str(binary)], capture_output=True, text=True, check=False)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_protocol(self):
        self.build_and_run("test_protocol")

    def test_modem_client(self):
        self.build_and_run("test_modem_client", L2 / "l2/modem_client.c", L2 / "l2/serial_port.c")

    def test_turn_scheduler(self):
        self.build_and_run("test_turn_scheduler", L1 / "l1/src/turn_scheduler.c")

    def test_radio_tx(self):
        self.build_and_run("test_radio_tx", L1 / "l1/src/nrf24_radio.c",
                           L1 / "l1/src/radio_link.c")


if __name__ == "__main__":
    unittest.main()
