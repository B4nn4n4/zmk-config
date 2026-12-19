"""Regression checks for the shipped layer positions and chord scopes."""

from pathlib import Path
import re
import unittest


CONFIG = Path(__file__).resolve().parents[1] / "config"


def layers(board):
    text = (CONFIG / f"{board}.keymap").read_text().split('compatible = "zmk,keymap";')[1]
    return [[key.strip() for key in re.findall(r"&[^&]+", row)]
            for row in re.findall(r"bindings\s*=\s*<([^>]+)>;", text)]


class KeymapTest(unittest.TestCase):
    def test_single_qwerty_base_and_layer_order(self):
        for board, count, selectors in (("hatsu_left", 52, (13, 14)), ("corneish_zen", 42, (2, 3)),
                                        ("tracktyl", 33, (0, 1))):
            with self.subTest(board=board):
                text = (CONFIG / f"{board}.keymap").read_text()
                keys = layers(board)
                labels = ["qwerty", "num", "raise", "system"]
                names = ["BASE_QWERTY", "LOWER", "RAISE", "SYSTEM"]
                if board == "tracktyl":
                    labels.append("mouse")
                    names.append("MOUSE")
                labels.extend(["gaming", "fusion"])
                names.extend(["GAMING", "FUSION"])
                self.assertEqual(re.findall(r'label = "([^"]+)"', text), labels)
                self.assertEqual(list(map(len, keys)), [count] * len(labels))
                for index, name in enumerate(names):
                    self.assertRegex(text, rf"(?m)^#define {name} {index}$")
                self.assertIn("&kp QW_R1L3", keys[0])
                self.assertTrue(any(key.startswith(("&mo SYSTEM", "&lt SYSTEM ")) for key in keys[0]))
                self.assertEqual([keys[3][pos] for pos in selectors], ["&trans", "&trans"])
                self.assertCountEqual(re.findall(r"&tog (\w+)", text), ["GAMING", "FUSION"])
                self.assertIn("&tog GAMING", keys[2])
                self.assertIn("&tog FUSION", keys[2])

    def test_umlauts_on_qwerty_and_fusion(self):
        text = (CONFIG / "combos/umlauts.dtsi").read_text()
        combos = re.findall(r"combo_\w+\s*\{([^}]+)\}", text)
        self.assertEqual(len(combos), 4)
        for body in combos:
            self.assertIn("layers = <BASE_QWERTY FUSION>;", body)
        self.assertCountEqual(re.findall(r"UML_X (UML_R\d\(\d\))>", text),
                              ["UML_R2(0)", "UML_R3(0)", "UML_R1(8)", "UML_R1(6)"])

    def test_keyboard_only_boards(self):
        shared = (CONFIG / "behaviors/homerow.dtsi").read_text()
        kconfig = (CONFIG.parent / "Kconfig").read_text()
        self.assertNotRegex(kconfig, r"(?m)^\s*select ZMK_POINTING\b")
        for pattern in ("hatsu*.conf", "corneish_zen*.conf"):
            for conf in CONFIG.glob(pattern):
                self.assertNotRegex(conf.read_text(), r"(?m)^CONFIG_ZMK_(POINTING|MOUSE)=y")
        for board, thumb in (("hatsu_left", 50), ("corneish_zen", 37)):
            with self.subTest(board=board):
                text = (CONFIG / f"{board}.keymap").read_text()
                self.assertNotRegex(text + shared, r"(?i)mouse|pointing|&(?:mkp|mmv|msc|bmm)\b")
                self.assertIn('#include "telemetry/split_battery.dtsi"', text)
                keys = layers(board)
                self.assertEqual(keys[5][13], "&bhm LSHIFT A")
                for layer in (0, 5):
                    self.assertEqual(keys[layer][thumb], "&none")

    def test_tractyl_keeps_pointing_bindings(self):
        text = (CONFIG / "tracktyl.keymap").read_text()
        self.assertIn("bindings = <&mkp>, <&kp>;", text.split("bmm:")[1])
        self.assertIn("&mlt LOWER MCLK", text)
        self.assertIn("&zip_temp_layer MOUSE 250", text)
        for axis, layer in (("h", "RAISE"), ("v", "LOWER")):
            self.assertRegex(text, rf"scroll_{axis} \{{\s+layers = <{layer}>;")
        keys = layers("tracktyl")
        self.assertIn("&mkp LCLK", keys[4])
        self.assertEqual(keys[6][10], "&bmm MCLK A")

    def test_hatsu_flash_studio_and_exit_keys(self):
        text = (CONFIG / "hatsu_left.keymap").read_text()
        self.assertIn("colors = <0x000000 0x00FFFF 0xFF8000 0x0000FF 0x00FF88 0xFF00FF>;", text)
        keys = layers("hatsu_left")
        self.assertEqual(keys[2][6], "&bootl")
        self.assertEqual([keys[3][pos] for pos in (3, 5, 8)], ["&bootl", "&studio_unlock", "&bootl"])
        self.assertEqual(keys[5][41], "&to BASE_QWERTY")
        self.assertEqual(keys[4][50], "&to BASE_QWERTY")

    def test_zen_thumb_controls(self):
        keys = layers("corneish_zen")
        self.assertEqual(keys[0][41], "&mo SYSTEM")
        self.assertEqual(keys[5][41], "&to BASE_QWERTY")
        self.assertEqual(keys[4][40], "&to BASE_QWERTY")

    def test_tractyl_gaming_only_has_deliberate_exit_chord(self):
        text = (CONFIG / "tracktyl.keymap").read_text() + (CONFIG / "combos/umlauts.dtsi").read_text()
        gaming = []
        for name, body in re.findall(r"(combo_\w+)\s*\{([^}]+)\}", text):
            scope = re.search(r"layers\s*=\s*<([^>]+)>", body)
            self.assertIsNotNone(scope, f"{name} must not be global")
            if "GAMING" in scope.group(1).split():
                gaming.append(name)
                self.assertIn("FUSION", scope.group(1).split())
                self.assertIn("key-positions = <30 32>;", body)
                self.assertIn("bindings = <&to BASE_QWERTY>;", body)
        self.assertEqual(gaming, ["combo_exit_mode"])
