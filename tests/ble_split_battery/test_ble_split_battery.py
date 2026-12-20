"""Host-only regression tests of the BLE split battery GATT translation unit."""

import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
HEADERS = (
    "zephyr/bluetooth/gatt.h",
    "zephyr/bluetooth/uuid.h",
    "zephyr/kernel.h",
    "zephyr/logging/log.h",
    "zephyr/sys/atomic.h",
    "zmk/event_manager.h",
    "zmk/events/split_battery_state_changed.h",
    "zmk/split_battery.h",
    "zmk/workqueue.h",
)


class BleSplitBatteryTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix="ble-split-battery-test-")
        cls.addClassCleanup(cls.temp.cleanup)
        cls.build = Path(cls.temp.name)
        for header in HEADERS:
            path = cls.build / header
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text('#include "stubs.h"\n')
        cls.exe = cls.build / "harness"
        command = shlex.split(os.environ.get("CC", "gcc")) + [
            "-std=c11",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-I",
            str(HERE),
            "-I",
            str(cls.build),
            str(HERE / "harness.c"),
            "-o",
            str(cls.exe),
        ]
        subprocess.run(command, check=True)

    def run_case(self, name: str) -> None:
        subprocess.run([str(self.exe), name], check=True)

    def test_service_metadata_and_encryption(self) -> None:
        self.run_case("metadata")

    def test_read_snapshots_and_unavailable_handling(self) -> None:
        self.run_case("reads")

    def test_notification_lifecycle_dedup_retry_and_resubscribe(self) -> None:
        self.run_case("notifications")

    def test_notify_usb_qi_usb_idle_and_disconnect_at_fixed_level(self) -> None:
        self.run_case("sources")

    def test_enabled_on_all_three_central_boards_only(self) -> None:
        for conf in (
            "config/hatsu_left.conf",
            "config/corneish_zen_left.conf",
            "config/tracktyl_left.conf",
        ):
            text = (ROOT / conf).read_text()
            self.assertIn("CONFIG_ZMK_BLE_SPLIT_BATTERY_REPORTING=y", text, conf)

        for conf in (
            "config/hatsu_right.conf",
            "config/corneish_zen.conf",
            "config/tracktyl.conf",
            "config/tracktyl_right.conf",
        ):
            text = (ROOT / conf).read_text()
            self.assertNotIn("CONFIG_ZMK_BLE_SPLIT_BATTERY_REPORTING", text, conf)

        kconfig = (ROOT / "Kconfig").read_text()
        self.assertIn("config ZMK_BLE_SPLIT_BATTERY_REPORTING", kconfig)
        self.assertIn(
            "depends on ZMK_BLE && ZMK_SPLIT_BATTERY_TELEMETRY && ZMK_SPLIT_ROLE_CENTRAL",
            kconfig,
        )

        cmake = (ROOT / "CMakeLists.txt").read_text()
        self.assertIn(
            "target_sources_ifdef(CONFIG_ZMK_BLE_SPLIT_BATTERY_REPORTING app PRIVATE src/ble_split_battery.c)",
            cmake,
        )


if __name__ == "__main__":
    unittest.main()
