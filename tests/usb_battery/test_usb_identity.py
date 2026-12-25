"""Check central USB settings against the Linux 6.19 naming constraint.

Linux v6.19 drivers/hid/hid-input.c uses `hid-%s-battery`. USB interfaces
share the device serial in HID_UNIQ. With an empty serial, hidinput_setup_battery()
uses dev_name(), which can change on re-enumeration.
"""

import ast
from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[2]
CENTRAL_CONFIGS = (
    "config/hatsu_left.conf",
    "config/corneish_zen_left.conf",
    "config/tracktyl_left.conf",
)


def config_values(path):
    """Read explicit assignments only; this does not evaluate Kconfig defaults."""
    values = {}
    for key, value in re.findall(r"^(CONFIG_\w+)=(.*)$", path.read_text(), re.MULTILINE):
        if key in values:
            raise AssertionError(f"Duplicate assignment for {key} in {path}")
        values[key] = value.strip()
    return values


class UsbBatteryIdentityTests(unittest.TestCase):
    def test_every_two_battery_central_config_uses_an_empty_usb_serial(self):
        for relative in CENTRAL_CONFIGS:
            with self.subTest(config=relative):
                values = config_values(ROOT / relative)
                self.assertEqual(values["CONFIG_ZMK_USB_BATTERY_REPORTING"], "y")
                self.assertEqual(values["CONFIG_USB_HID_DEVICE_COUNT"], "3")
                # This is the intentional history/path trade-off, not a stable device ID.
                self.assertEqual(ast.literal_eval(values["CONFIG_USB_DEVICE_SN"]), "")
                # Removing only the USB string must not turn off existing BLE reporting.
                self.assertEqual(values["CONFIG_ZMK_CHARGE_STATE_REPORTING"], "y")


if __name__ == "__main__":
    unittest.main()
