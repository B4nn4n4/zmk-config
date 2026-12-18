"""Compile the actual one-shot code with simulated nRF GPIO, USB, timer and I2C."""

from pathlib import Path
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class HatsuPulseTest(unittest.TestCase):
    def test_retired_pulse_excluded_from_debug_builds(self):
        matrix = (ROOT / "build-hatsu-debug.yaml").read_text()
        self.assertNotIn("CONFIG_HATSU_P109_TEST=y", matrix)
        self.assertNotIn("hatsu-left-p109-debug", matrix)

    def test_interlocks(self):
        with tempfile.TemporaryDirectory() as tmp:
            src = (ROOT / "src/hatsu_ble_voltage.c").read_text()
            for header in re.findall(r'#include <((?:zephyr|hal|zmk)/[^>]+)>', src):
                path = Path(tmp) / header
                path.parent.mkdir(parents=True, exist_ok=True)
                path.touch()
            binary = Path(tmp) / "p109"
            subprocess.run(["gcc", "-std=c11", "-Wall", "-Werror", "-Wno-unused-function",
                            "-I", tmp, "-I", ROOT, ROOT / "tests/hatsu_p109.c", "-o", binary],
                           check=True)
            subprocess.run([binary], check=True)
