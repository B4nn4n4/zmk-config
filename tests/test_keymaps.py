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
    def test_selectors_and_fusion_gesture(self):
        behavior = (CONFIG / "behaviors/homerow.dtsi").read_text().split("bmm:")[1]
        self.assertIn("bindings = <&mkp>, <&kp>;", behavior)
        for board, count, a in (("hatsu_left", 52, 13), ("corneish_zen", 42, 13),
                                ("tracktyl", 33, 10)):
            with self.subTest(board=board):
                keys = layers(board)
                self.assertEqual(list(map(len, keys)), [count] * 8)
                for base in keys[:2]:
                    self.assertTrue(any(key.startswith(("&mo SYSTEM", "&lt SYSTEM ")) for key in base))
                self.assertIn("&to BASE_COLEMAK", keys[4])
                self.assertIn("&to BASE_QWERTY", keys[4])
                self.assertEqual(keys[7][a], "&bmm MCLK A")

    def test_hatsu_flash_studio_and_exit_keys(self):
        keys = layers("hatsu_left")
        self.assertEqual(keys[3][6], "&bootl")
        self.assertEqual([keys[4][pos] for pos in (3, 5, 8)], ["&bootl", "&studio_unlock", "&bootl"])
        self.assertEqual(keys[7][41], "&to BASE_COLEMAK")
        self.assertEqual(keys[6][50], "&to 0")

    def test_zen_thumb_controls(self):
        keys = layers("corneish_zen")
        for base in keys[:2]:
            self.assertEqual(base[37], "&mo MOUSE")
            self.assertEqual(base[41], "&mo SYSTEM")
        self.assertEqual(keys[7][41], "&to BASE_COLEMAK")
        self.assertEqual(keys[6][40], "&to 0")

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
                self.assertIn("bindings = <&to BASE_COLEMAK>;", body)
        self.assertEqual(gaming, ["combo_exit_mode"])
