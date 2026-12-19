"""No hardware access. Only the listed commands and local mocks are on PATH."""

import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


class HostToolsTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.directory = Path(temp.name)
        self.env = {"PATH": temp.name}
        for tool in ("bash", "dirname", "sha256sum", "shasum", "jq"):
            if path := shutil.which(tool):
                (self.directory / tool).symlink_to(path)

    def mock(self, name, script):
        path = self.directory / name
        path.write_text("#!/usr/bin/env bash\nset -eu\n" + script)
        path.chmod(0o700)

    @unittest.skipUnless(shutil.which("jq"), "requires jq")
    def test_waybar_keeps_name_and_state_together_and_escapes_json(self):
        self.mock("busctl", """
case "$4" in
    /) printf '%s' "$OBJECTS" ;;
    /hatsu/bls) printf '{"data":[[0,%s,0]]}' "$HATSU_STATE" ;;
    /zen/bls) echo '{"data":[[0,64,0]]}' ;;
    *) exit 1 ;;
esac
""")
        names = {"/hatsu": "Hatsu", "/zen": 'Zen "XL"\tA\nB\\C'}
        objects = {}
        for path, name in names.items():
            objects[path] = {"org.bluez.Device1": {
                "Connected": {"data": True}, "Name": {"data": name},
            }}
            objects[path + "/bls"] = {"org.bluez.GattCharacteristic1": {
                "UUID": {"data": "00002bed-0000-1000-8000-00805f9b34fb"},
            }}

        def read(filter_name):
            self.env["OBJECTS"] = json.dumps({"data": [objects]})
            return json.loads(subprocess.check_output(
                [ROOT / "host/waybar-zmk-charging.sh", filter_name], env=self.env, timeout=5))

        self.env["HATSU_STATE"] = "32"
        self.assertEqual(read("")["tooltip"], "Hatsu: charging")
        objects = dict(reversed(objects.items()))
        self.assertEqual(read("")["tooltip"], "Hatsu: charging")
        self.assertEqual(read("ZEN")["tooltip"], names["/zen"] + ": on battery")
        self.assertEqual(read("missing")["class"], "absent")
        self.env["HATSU_STATE"] = "115"  # USB connected, discharging inactive
        self.assertEqual(read("")["tooltip"], names["/zen"] + ": on battery")
        self.assertEqual(read("hatsu")["text"], "")
        self.env["ZMK_SHOW_IDLE"] = "1"
        powered = read("hatsu")
        self.assertEqual(powered["tooltip"], "Hatsu: plugged in, not charging")
        self.assertEqual(powered["class"], "plugged")
        self.assertTrue(powered["text"])
        self.env["HATSU_STATE"] = "81"  # USB disconnected, discharging active
        self.assertEqual(read("hatsu")["class"], "discharging")

    def test_installer_checks_image_before_openocd_from_another_directory(self):
        self.mock("openocd", 'echo "$PWD $*"')
        install = self.directory / "boot loader"
        install.mkdir()
        script = shutil.copy(ROOT / "bootloader/flash.sh", install)
        image = next((ROOT / "bootloader").glob("*.hex"))
        target = install / image.name

        def run():
            return subprocess.run(["bash", script, "jlink"], env=self.env, cwd=self.directory,
                                  capture_output=True, text=True, timeout=5)

        for data in (None, b"wrong image"):
            if data:
                target.write_bytes(data)
            result = run()
            self.assertNotEqual(result.returncode, 0)
            self.assertEqual(result.stdout, "")
        shutil.copy(image, target)
        result = run()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(result.stdout.startswith(str(install) + " "))
        self.assertIn("flash_bootloader " + image.name, result.stdout)

    @unittest.skipUnless(shutil.which("tclsh"), "requires Tcl")
    def test_openocd_stops_before_recovery_or_reset_on_image_failure(self):
        script = """
source bootloader/angry_miao.cfg
proc echo args {}
foreach cmd {test_image nrf52_recover halt flash verify_image reset shutdown} {
    proc $cmd args {
        set name [lindex [info level 0] 0]
        puts $name
        if {$name eq $::env(FAIL)} {error failed}
    }
}
catch {flash_bootloader test.hex}
"""
        commands = ["test_image", "nrf52_recover", "halt", "flash", "verify_image", "reset", "shutdown"]
        for stop in ("test_image", "flash", "verify_image", "shutdown"):
            output = subprocess.check_output(
                ["tclsh"], input=script, text=True, cwd=ROOT, timeout=5, env={**os.environ, "FAIL": stop})
            self.assertEqual(output.splitlines(), commands[:commands.index(stop) + 1])
