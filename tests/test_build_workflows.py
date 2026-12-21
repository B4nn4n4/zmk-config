"""Local routing regression tests. Requires PyYAML; no GitHub access needed."""

import fnmatch
from itertools import combinations
from pathlib import Path
import unittest

import yaml


ROOT = Path(__file__).resolve().parents[1]
BOARDS = {"hatsu", "zen", "tractyl"}


def load_yaml(path):
    # BaseLoader preserves the GitHub Actions key `on` instead of treating it as
    # a YAML 1.1 boolean, and keeps all scalar values as strings.
    return yaml.load((ROOT / path).read_text(), Loader=yaml.BaseLoader)


class BuildWorkflowsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.filters = load_yaml(".github/build-filters.yml")
        cls.workflow = load_yaml(".github/workflows/build-all.yml")

    def selected_boards(self, *paths):
        # These filters use only literals, * and ** (no picomatch extensions).
        matches = {
            group
            for group, patterns in self.filters.items()
            if any(fnmatch.fnmatchcase(path, pattern)
                   for path in paths for pattern in patterns)
        }
        return BOARDS if "shared" in matches else BOARDS & matches

    def test_hatsu_charging_on_both_normal_images_only(self):
        images = load_yaml("build-hatsu.yaml")["include"]
        standard = [item for item in images if "shield" not in item]
        self.assertCountEqual([item["board"] for item in standard],
                              ["hatsu_left//zmk", "hatsu_right//zmk"])
        for image in images:
            flags = image.get("cmake-args", "")
            self.assertNotIn("HATSU_P109_TEST", flags)
            if image not in standard:
                self.assertNotIn("HATSU_USB_", flags)
                self.assertNotIn("HATSU_QI_", flags)
                self.assertNotIn("HATSU_BLE_VOLTAGE_DEBUG", flags)
                continue
            for flag in ("HATSU_USB_CHARGER=y", "HATSU_USB_AUTO_CHARGE=y",
                         "HATSU_QI_AUTO_CHARGE=y", "HATSU_QI_WAKE=y", "USB_MAX_POWER=250",
                         "ZMK_LOW_PRIORITY_THREAD_STACK_SIZE=2048"):
                self.assertIn("-DCONFIG_" + flag, flags.split())
            self.assertNotIn("-DCONFIG_ZMK_USB_LOGGING=y", flags)
            if image["board"] == "hatsu_left//zmk":
                self.assertEqual(image["snippet"], "studio-rpc-usb-uart")
                self.assertIn("-DCONFIG_HATSU_BLE_VOLTAGE_DEBUG=y", flags.split())
            else:
                self.assertNotIn("snippet", image)
                self.assertNotIn("HATSU_BLE_VOLTAGE_DEBUG", flags)

    def test_board_only_changes(self):
        cases = {
            "hatsu": ["config/hatsu_left.keymap", "config/hatsu_right.conf",
                      "drivers/led/aw20216s.c", "src/battery_indicator.c",
                      "src/behaviors/behavior_bootloader.c",
                      "boards/angry_miao/hatsu_left/board.yml", "build-hatsu.yaml"],
            "zen": ["config/corneish_zen.keymap", "config/corneish_zen_left.conf",
                    "build-zen.yaml"],
            "tractyl": ["config/tracktyl.keymap", "config/tracktyl_left.keymap",
                        "config/tracktyl_right.conf", "build-tractyl.yaml",
                        "config/boards/shields/tracktyl/tracktyl.dtsi"],
        }
        for board, paths in cases.items():
            for path in paths:
                with self.subTest(path=path):
                    self.assertEqual(self.selected_boards(path), {board})

    def test_shared_changes(self):
        for path in ["config/layouts/alphas.h", "config/behaviors/homerow.dtsi",
                     "config/combos/umlauts.dtsi", "config/west.yml",
                     "src/charge_state.c", "src/ble_split_battery.c",
                     "src/usb_battery.c", "src/split_battery.c",
                     "src/split_battery_activity.h",
                     "src/behaviors/behavior_split_battery.c",
                     "config/telemetry/split_battery.dtsi", "include/zmk/split_battery.h",
                     "include/zmk/events/split_battery_state_changed.h",
                     "dts/bindings/zmk,split-battery-source.yaml",
                     "dts/bindings/behaviors/zmk,behavior-split-battery-session.yaml",
                     "Kconfig", "CMakeLists.txt",
                     "zephyr/module.yml", "build.yaml", ".github/build-filters.yml",
                     ".github/workflows/build-zen.yml"]:
            with self.subTest(path=path):
                self.assertEqual(self.selected_boards(path), BOARDS)

    def test_mixed_shared_and_board_changes(self):
        self.assertEqual(self.selected_boards(
            "config/layouts/alphas.h", "config/hatsu_left.keymap",
            "config/corneish_zen.keymap", "config/tracktyl.keymap"), BOARDS)

    def test_multiple_boards_without_shared_changes(self):
        self.assertEqual(self.selected_boards(
            "config/hatsu_left.keymap", "config/tracktyl.keymap"),
            {"hatsu", "tractyl"})

    def test_unrelated_and_manual_only_inputs(self):
        for path in ["README.md", "docs/keymap-hatsu.svg", "host/example.sh",
                     "build-reset.yaml", "build-hatsu-debug.yaml"]:
            with self.subTest(path=path):
                self.assertEqual(self.selected_boards(path), set())

    def test_single_automatic_entry_point(self):
        automatic = []
        for path in (ROOT / ".github/workflows").glob("*.yml"):
            events = load_yaml(path.relative_to(ROOT))["on"]
            if "push" in events or "pull_request" in events:
                automatic.append(path.name)
        self.assertEqual(automatic, ["build-all.yml"])
        self.assertEqual(set(self.workflow["on"]),
                         {"push", "pull_request", "workflow_dispatch"})

    def test_exactly_one_job_per_board(self):
        jobs = self.workflow["jobs"]
        self.assertEqual(set(jobs), BOARDS | {"changes"})
        for board in BOARDS:
            with self.subTest(board=board):
                job = jobs[board]
                needs = job["needs"]
                self.assertIn("changes", [needs] if isinstance(needs, str) else needs)
                # A status function overrides GitHub's implicit success() check:
                # otherwise skipping Hatsu would also skip a Zen-only build.
                self.assertEqual(" ".join(job["if"].split()),
                                 "!cancelled() && "
                                 "needs.changes.result == 'success' && "
                                 "!contains(needs.*.result, 'failure') && "
                                 "(needs.changes.outputs.shared == 'true' || "
                                 f"needs.changes.outputs.{board} == 'true')")
                path = f".github/workflows/build-{board}.yml"
                self.assertEqual(job["uses"], f"./{path}")
                child = load_yaml(path)
                self.assertEqual(set(child["on"]),
                                 {"workflow_call", "workflow_dispatch"})
                self.assertEqual(child["jobs"]["build"]["with"]["build_matrix_path"],
                                 f"build-{board}.yaml")

    def test_board_pipelines_cannot_overlap(self):
        jobs = self.workflow["jobs"]

        def ancestors(board, visited=None):
            visited = set() if visited is None else visited
            self.assertNotIn(board, visited, "Workflow dependency cycle")
            needs = jobs[board].get("needs", [])
            needs = [needs] if isinstance(needs, str) else needs
            result = set(needs)
            for dependency in needs:
                result.update(ancestors(dependency, visited | {board}))
            return result

        for first, second in combinations(sorted(BOARDS), 2):
            with self.subTest(first=first, second=second):
                self.assertTrue(first in ancestors(second) or second in ancestors(first),
                                "Each board must wait for the other's full pipeline")
        self.assertEqual(jobs["zen"]["needs"], ["changes", "hatsu"])
        self.assertEqual(jobs["tractyl"]["needs"], ["changes", "hatsu", "zen"])

    def test_manual_all_and_push_comparison(self):
        changes = self.workflow["jobs"]["changes"]
        self.assertEqual(changes["outputs"]["shared"],
                         "${{ github.event_name == 'workflow_dispatch' || "
                         "steps.filter.outputs.shared == 'true' }}")
        filter_step = next(step for step in changes["steps"]
                           if step.get("id") == "filter")
        self.assertEqual(filter_step["with"]["base"], "${{ github.ref }}")
        self.assertEqual(filter_step["with"]["filters"], ".github/build-filters.yml")


if __name__ == "__main__":
    unittest.main()
