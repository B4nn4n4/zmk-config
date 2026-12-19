"""Exercise the BlueZ reader with synthetic busctl replies. Requires bash and jq."""

import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


READER = Path(__file__).resolve().parents[1] / "host/hatsu-voltage.sh"
# MiaoBreak i2c.sal register snapshot, excluding the latched fault byte.
SAMPLE = [1, 0x14, 0x54, 0x80, 0x64, 0x16, 0x59, 0x74, 0x7F, 0x82, 0x77, 0x48]


class HatsuChargerTest(unittest.TestCase):
    def read(self, data, *args):
        device = "/org/bluez/hci0/dev_TEST"
        objects = {device: {"org.bluez.Device1": {"Connected": {"data": True}}}}
        for name, uuid in [
            ("voltage", "319219d2-ce0e-4ef0-9b1e-c2f31e8986be"),
            ("charger", "ec27a97a-0b27-4dee-897b-9162841f97b9"),
            ("faults", "4399354c-c656-4491-aa48-6ab6b8f9de77"),
            ("control", "122b16e4-2904-40d1-973e-ab0d508967fd"),
            ("pulse", "82a1058f-3ac8-4dcb-b50b-0a84fdfbd159"),
        ]:
            objects[f"{device}/service1/{name}"] = {
                "org.bluez.GattCharacteristic1": {"UUID": {"data": uuid}}
            }
        with tempfile.TemporaryDirectory() as tmp:
            stub = Path(tmp) / "busctl"
            stub.write_text("""#!/usr/bin/env bash
case "$*" in
    *GetManagedObjects*) echo "$OBJECTS" ;;
    *service1/voltage*ReadValue*) echo '{"data":[[205,12]]}' ;;
    *service1/charger*ReadValue*) echo "$CHARGER" ;;
    *service1/control*ReadValue*) echo "$CHARGER" ;;
    *service1/control*WriteValue*) echo "$*" ;;
    *service1/pulse*ReadValue*) echo "$CHARGER" ;;
    *service1/faults*ReadValue*)
        if mkdir "$0.pending" 2>/dev/null; then
            echo '{"data":[[1,0,0]]}'
        else
            echo "$CHARGER"
        fi ;;
    *) exit 1 ;;
esac
""")
            stub.chmod(0o755)
            env = dict(os.environ, PATH=tmp + os.pathsep + os.environ["PATH"],
                       OBJECTS=json.dumps({"data": [objects]}), CHARGER=json.dumps({"data": [data]}))
            return subprocess.run([READER, *args], env=env, text=True, capture_output=True)

    def test_control(self):
        data = [5, 0, 0, 85, 128, 26, 3, 133, 0, 88, 159, 128, 0, 85, 205, 12, 45, 0, 6, 1]
        result = self.read(data, "--control")
        self.assertIn("charging 45s reason=ok P1.09=0 valid=1 3277 mV", result.stdout)
        self.assertIn("REG00-05=03/1A/85/00/58/9F", result.stdout)
        self.assertNotEqual(self.read(data[:-1], "--control").returncode, 0)
        self.assertNotIn("mV", self.read([*data[:-1], 0], "--control").stdout)
        for option, value in [("--verify-stop", b"verify"), ("--charge", b"charge"), ("--stop", b"stop")]:
            result = self.read([], option)
            self.assertIn("WriteValue aya{sv} " + str(len(value)) + " " +
                          " ".join(map(str, value)) + " 1 type s request", result.stdout)

    def test_control_fault_capture_validity(self):
        frame = [8, 7, 1, 69, 128, 10, 0, 133, 0, 88, 159, 0x20, 0x04, 0x55,
                 205, 12, 0, 0, 1, 1]
        for suffix in ([], [4], [0x80, 0]):
            for bits, capture in [(0, "unknown"), (0x80, "unavailable"),
                                  (0x20, "20/unavailable"), (0xa0, "20/04")]:
                result = self.read(frame[:13] + [frame[13] | bits] + frame[14:] + suffix,
                                   "--control")
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn(f"REG09 capture={capture} probe=55", result.stdout)
        frame[11:14] = [0, 0, 0xa0]
        self.assertIn("REG09 capture=00/00 probe=00", self.read(frame, "--control").stdout)

    def test_control_voltage_io_distinguished_from_low_cell(self):
        frame = [8, 1, 1] + [0] * 16 + [0]
        result = self.read(frame, "--control")
        self.assertIn("reason=io P1.09=1 valid=0", result.stdout)
        self.assertNotIn("mV", result.stdout)
        frame[1], frame[19] = 4, 1
        self.assertIn("reason=cell P1.09=1 valid=1 0 mV", self.read(frame, "--control").stdout)

    def test_automatic_control_states(self):
        for state, name in enumerate(("armed", "settling", "replug"), start=9):
            result = self.read([state, 0, 1] + [0] * 17, "--control")
            self.assertTrue(result.stdout.startswith(name + " 0s reason=ok"), result.stdout)

    def test_voltage_unchanged(self):
        self.assertEqual(self.read([]).stdout, "3277 mV\n")

    def test_qi_test(self):
        frame = [12, 0, 1] + [0] * 17
        result = self.read(frame + [4], "--control")
        self.assertIn("qi-present", result.stdout)
        self.assertIn("VBUS=0 P0.05=0 Qi-source=1 Qi-auto=0", result.stdout)
        self.assertIn("Qi-source=1 Qi-auto=1", self.read(frame + [12], "--control").stdout)
        self.assertNotIn("Qi-awake", self.read(frame + [12], "--control").stdout)
        self.assertIn("Qi-awake=1 idle=1", self.read(frame + [0xbc], "--control").stdout)
        self.assertNotIn("Qi-source", self.read(frame, "--control").stdout)
        self.assertNotEqual(self.read(frame + [4, 0, 0], "--control").returncode, 0)
        self.assertIn("WriteValue aya{sv} 7 113 105 45 116 101 115 116",
                      self.read([], "--qi-test").stdout)

    def test_limit_policy(self):
        frame = [7, 0, 1] + [0] * 17 + [0xfc]
        self.assertIn("green80=1 limit80=1 policy=on default=0 pending=0 save-error=0 capped=1",
                      self.read(frame + [0x43], "--control").stdout)
        for policy, value, flags in [("default", 0, 0), ("on", 1, 3), ("off", 2, 4)]:
            result = self.read(frame + [flags], "--limit-80", policy)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn(f"WriteValue aya{{sv}} 7 108 105 109 105 116 58 {value} ", result.stdout)
            self.assertIn(f"Saved 80% limit policy: {policy}", result.stdout)
        self.assertNotEqual(self.read(frame + [35], "--limit-80", "on").returncode, 0)
        self.assertNotEqual(self.read(frame + [0], "--limit-80", "on").returncode, 0)
        self.assertNotEqual(self.read(frame + [0], "--limit-80", "typo").returncode, 0)

    def test_pulse_status(self):
        data = [2, 69, 69, 85, 85, 69, 128, 20, 0, 129, 2, 1, 189, 12, 190, 12, 189, 12, 8, 7]
        result = self.read(data, "--p109")
        self.assertEqual(result.returncode, 0)
        self.assertIn("active=55 last=55 after=45", result.stdout)
        self.assertIn("restored=1 samples=20 elapsed=1800 ms", result.stdout)
        self.assertIn("before=3261 low=3262 after=3261", result.stdout)
        self.assertNotEqual(self.read([6, *data[1:]], "--p109").returncode, 0)

    def test_fault_history_and_current(self):
        result = self.read([2, 0xFE, 0x05], "--faults")
        self.assertEqual(result.returncode, 0, result.stderr)
        history, current = result.stdout.splitlines()
        self.assertIn("History REG09=0xFE | WATCHDOG_FAULT=1 boost fault=1", history)
        self.assertIn("safety timer expired battery overvoltage=1 NTC at read=hot", history)
        self.assertIn("REG09=0x05 | WATCHDOG_FAULT=0 boost fault=0", current)
        self.assertIn("charge fault=none battery overvoltage=0 NTC at read=cold", current)

    def test_fault_read_errors(self):
        for data in ([3, 0, 0], [4, 0, 0], [2, 0], [2, -1, 0]):
            result = self.read(data, "--faults")
            self.assertNotEqual(result.returncode, 0)
            self.assertFalse(result.stdout)
        partial = self.read([5, 0x20, 0], "--faults")
        self.assertNotEqual(partial.returncode, 0)
        self.assertIn("thermal shutdown", partial.stdout)
        self.assertNotIn("At capture", partial.stdout)

    def test_capture(self):
        result = self.read(SAMPLE, "--charger")
        self.assertEqual(result.returncode, 0, result.stderr)
        for field in ("fast charge (CC/CV)", "Power good=1", "VBUS good=1", "input limit 500 mA",
                      "4600 mV", "1500 mA", "4352 mV", "300 mA",
                      "64 16 59 74 7F 82 77 48 54 80 14"):
            self.assertIn(field, result.stdout)

    def test_pin_trace(self):
        marked = SAMPLE + [81, 5, 2, 1, 0, 1, 4, 0, 255, 255]
        self.assertEqual(self.read(marked, "--charger").stdout, self.read(SAMPLE, "--charger").stdout)
        self.assertEqual(self.read(marked, "--pins").stdout,
                         "P0.04=1 edges=258 low_us=256 P0.25=0 edges=4 low_us=65535\n")
        for value in (SAMPLE, marked[:-1], SAMPLE + [0] * 10, marked + [0]):
            self.assertNotEqual(self.read(value, "--pins").returncode, 0)
        for flags in (0, 8, 16, 36):
            marked[13] = flags
            self.assertNotEqual(self.read(marked, "--pins").returncode, 0)

    def test_wake_report(self):
        frame = SAMPLE + [87, 47, 0, 0, 1, 0, 2, 1, 0, 0]
        self.assertEqual(self.read(frame, "--wake").stdout,
                         "reset=0x00010000 marker=1 latch04=1 accepted=1 P0.04=1 "
                         "eligible=0 test-build=1 short=0 uptime=258s\n")
        self.assertEqual(self.read(frame, "--charger").stdout, self.read(SAMPLE, "--charger").stdout)
        self.assertNotEqual(self.read(frame, "--pins").returncode, 0)
        self.assertNotEqual(self.read(SAMPLE, "--wake").returncode, 0)
        self.assertNotEqual(self.read(SAMPLE + [81, 4] + [0] * 8, "--wake").returncode, 0)
        self.assertIn("WriteValue aya{sv} 10 115 108 101 101 112 45 116 101 115 116",
                      self.read([], "--sleep-test").stdout)

    def test_capture_requires_battery_qi_and_rearm(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)
            script = path / "capture"
            script.write_bytes(READER.with_name("hatsu-qi-capture.sh").read_bytes())
            reader = path / READER.name
            reader.write_text("""#!/usr/bin/env bash
case "$1" in
    --pins) echo 'P0.04=1 edges=2 low_us=245 P0.25=1 edges=0 low_us=0' ;;
    --control) read -r line < states || exit 1; sed -i '1d' states; echo "$line" ;;
    *) exit 2 ;;
esac
""")
            reader.chmod(0o755)
            battery = "armed reason=ok P1.09=1 VBUS=0 P0.05=0 Qi-source=0 Qi-awake=0 idle=1"
            qi = "settling reason=ok P1.09=1 VBUS=0 P0.05=0 Qi-source=1 Qi-awake=1 idle=1"
            for frames, success in [([battery, qi, battery], True), ([qi, battery], False),
                                    ([battery, qi, battery.replace("armed", "locked")], False)]:
                (path / "states").write_text("\n".join(frames) + "\n")
                run = subprocess.run(["bash", script], cwd=path, capture_output=True, timeout=5)
                self.assertEqual(run.returncode == 0, success, run.stderr)

    def test_status_bits_and_clamps(self):
        data = SAMPLE.copy()
        data[1:4] = [0x17, 0x3B, 0x6C]
        data[6] = data[8] = 0xFF
        output = self.read(data, "--charger").stdout
        for field in ("terminated", "USB SDP", "Power good=0", "VBUS good=0", "overvoltage=1",
                      "input voltage=1 input current=1 thermal=1", "3000 mA", "4624 mV"):
            self.assertIn(field, output)

    def test_errors_never_decode_partial_data(self):
        for data in ([2, *SAMPLE[1:]], [3, *SAMPLE[1:]], [4, *SAMPLE[1:]], [1, 0, *SAMPLE[2:]],
                     SAMPLE[:-1], [1, 256, *SAMPLE[2:]], [0] * 12):
            with self.subTest(data=data):
                result = self.read(data, "--charger")
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(result.stdout, "")
                self.assertTrue(result.stderr)
