"""Compile the Hatsu charge controllers with simulated nRF GPIO, USB, timer and I2C."""

from pathlib import Path
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class HatsuChargeControlTest(unittest.TestCase):
    def test_retired_pulse_excluded_from_debug_builds(self):
        matrix = (ROOT / "build-hatsu-debug.yaml").read_text()
        self.assertNotIn("CONFIG_HATSU_P109_TEST=y", matrix)
        self.assertNotIn("hatsu-left-p109-debug", matrix)

    def test_voltage_diagnostics_are_read_only(self):
        source = (ROOT / "src/hatsu_ble_voltage.c").read_text()
        self.assertNotIn("BT_GATT_CHRC_WRITE", source)
        self.assertNotIn("i2c_reg_write_byte", source)

    def test_managed_charge(self):
        self.compile_and_run("hatsu_charger", "hatsu_charge_control")

    def test_auto_charge(self):
        matrix = (ROOT / "build-hatsu-debug.yaml").read_text()
        self.assertEqual(matrix.count("CONFIG_HATSU_USB_AUTO_CHARGE=y"), 4)
        self.assertIn("artifact-name: hatsu-left-auto-charge-debug", matrix)
        self.compile_and_run("hatsu_charger", "hatsu_charge_control",
                             "-DCONFIG_HATSU_USB_AUTO_CHARGE=1")

    def test_qi_test_build(self):
        matrix = (ROOT / "build-hatsu-debug.yaml").read_text()
        self.assertEqual(matrix.count("CONFIG_HATSU_QI_TEST=y"), 1)
        self.assertIn("artifact-name: hatsu-left-qi-test", matrix)
        self.assertNotIn("HATSU_QI_TEST", (ROOT / "build-hatsu.yaml").read_text())
        self.compile_and_run("hatsu_charger", "hatsu_charge_control",
                             "-DCONFIG_HATSU_USB_AUTO_CHARGE=1", "-DCONFIG_HATSU_QI_TEST=1")

    def test_auto_qi(self):
        matrix = (ROOT / "build-hatsu-debug.yaml").read_text()
        self.assertEqual(matrix.count("CONFIG_HATSU_QI_AUTO_CHARGE=y"), 2)
        self.assertNotIn("CONFIG_HATSU_QI_PIN_TRACE", (ROOT / "build-hatsu.yaml").read_text())
        self.compile_and_run("hatsu_charger", "hatsu_charge_control",
                             "-DCONFIG_HATSU_USB_AUTO_CHARGE=1", "-DCONFIG_HATSU_QI_AUTO_CHARGE=1")

    def test_limit_default_on(self):
        self.compile_and_run("hatsu_charger", "hatsu_charge_control",
                             "-DCONFIG_HATSU_USB_AUTO_CHARGE=1", "-DCONFIG_HATSU_QI_AUTO_CHARGE=1",
                             "-DCONFIG_HATSU_CHARGE_LIMIT_80=1")

    def test_indicator(self):
        self.compile_and_run("battery_indicator", "hatsu_indicator", "-DCONFIG_HATSU_USB_CHARGER=1",
                             "-DCONFIG_ZMK_SPLIT_ROLE_CENTRAL=1")
        self.compile_and_run("battery_indicator", "hatsu_indicator", "-DCONFIG_HATSU_USB_CHARGER=1",
                             "-DCONFIG_ZMK_SPLIT_ROLE_CENTRAL=1", "-DCONFIG_ZMK_BLE=0")
        self.compile_and_run("battery_indicator", "hatsu_indicator", "-DCONFIG_HATSU_USB_CHARGER=1")
        self.compile_and_run("battery_indicator", "hatsu_indicator")

    def test_pin_trace(self):
        self.compile_and_run("hatsu_qi_trace", "hatsu_qi_trace")

    def test_qi_wake(self):
        release = (ROOT / "build-hatsu.yaml").read_text()
        self.assertIn("CONFIG_HATSU_QI_WAKE=y", release)
        self.assertNotIn("CONFIG_HATSU_QI_WAKE_TEST", release)
        for extra in ([], ["-DCONFIG_HATSU_QI_WAKE_TEST=1"]):
            self.compile_and_run("hatsu_charger", "hatsu_charge_control",
                                 "-DCONFIG_HATSU_USB_AUTO_CHARGE=1", "-DCONFIG_HATSU_QI_AUTO_CHARGE=1",
                                 "-DCONFIG_HATSU_QI_WAKE=1", *extra)

    def compile_and_run(self, module, harness, *flags):
        with tempfile.TemporaryDirectory() as tmp:
            src = (ROOT / f"src/{module}.c").read_text()
            if module == "hatsu_charger":
                src += (ROOT / "src/hatsu_charge_limit.c").read_text()
                src += (ROOT / "src/hatsu_qi_activity.h").read_text()
            for header in re.findall(r'#include <((?:zephyr|hal|zmk|drivers)/[^>]+)>', src):
                if header == "zmk/hatsu_charger.h":
                    header = "zmk/event_manager.h"
                path = Path(tmp) / header
                path.parent.mkdir(parents=True, exist_ok=True)
                path.touch()
            binary = Path(tmp) / harness
            subprocess.run(["gcc", *flags, "-std=c11", "-Wall", "-Werror", "-Wno-unused-function",
                            "-I", tmp, "-I", ROOT, "-I", ROOT / "include",
                            ROOT / f"tests/{harness}.c", "-o", binary],
                           check=True)
            subprocess.run([binary], check=True)
