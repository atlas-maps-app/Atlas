#!/usr/bin/env python3
"""packs.py's cases, each run as packs.yml runs it: the first step's refusals of the input allow_past (a value that is
not a whole number from 0 to 100000; over 0, a run that does not build exactly one region) and the country step's
report (a warning for each tile the allowance let through, and "allow_past N" with those tiles in the summary under
their region).

  python3 -I app/android/ci/packs_test.py

Python 3's standard library only; android.yml's unit-rest job runs it.
"""

import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
PACKS = HERE / "packs.py"
REGIONS = [r["id"] for r in json.loads((HERE.parent / "packs" / "regions.json").read_text())["regions"]]

WANT = "want a whole number from 0 to 100000, in digits alone (no sign, space, point or leading zero)"

# packer country's output, as CountryTiles.kt writes it (CountryTilesTest holds the words of the lines packs.py reads):
# one window not built, two the cleaning left counts in, two tiles let through, then the report
RUN = """windows: 6, data of 2026-11-01T00:00:00Z; 1 batches of up to 400 on 4 threads
  6 of 6 windows, 4 tiles of their cells' levels, 1 MiB of tiles (2 s); 1 not built
not built, left out: 14/8405/5384: the core's tool: a quay it cannot cut
the cleaning left counts that should be 0 in 2 windows
the cleaning left in 14/8403/5384: pairs 3, unsettled 1
the cleaning left in 14/8404/5384: unmeasured 1
can pass the 1048576 windows a frame draws, let through: 14/8403/5384: 1048577 windows
can pass the 1048576 windows a frame draws, let through: 14/8404/5384: 1048600 windows
nl.tiles: 6 windows (5 with a tile, 0 empty, listed with no bytes, 1 not built, left out), 123456 bytes from the 234567 \
the core wrote (52.6 %); 789 features; data of 2026-11-01T00:00:00Z
  the buildings: 40 footprints in the windows' scenes, each with the 200 m about its window (20 in the tiles), 3 \
overlapping pairs, 0 outlines uncovered, 1 unsettled, 1 unmeasured, 2 flat roofs, 0 hidden, 0 doubles; at most 1048600 \
windows in a tile (14/8404/5384), 2 tiles that can pass the 1048576 a frame draws
  the chunks 100000 bytes from 200000 of tiles, the styles 2000 (1.6 % of the file) from 30000, the rest 21456
  the levels: 4 tiles of the frame cells' L13 and L12, 5000 bytes (4.0 % of the file), built in 1 s
nl.tiles.idx: 4096 bytes with the country's style, the core's windows of version 37
time: 3 s (unzipping 0 s, building 2 s, compressing 1 s); 1 MiB of answers, at most 1 MiB at a time
"""

# the report's last four lines, as the summary gives them
TAIL = [
    "  -   the chunks 100000 bytes from 200000 of tiles, the styles 2000 (1.6 % of the file) from 30000, the rest 21456",
    "  -   the levels: 4 tiles of the frame cells' L13 and L12, 5000 bytes (4.0 % of the file), built in 1 s",
    "  - nl.tiles.idx: 4096 bytes with the country's style, the core's windows of version 37",
    "  - time: 3 s (unzipping 0 s, building 2 s, compressing 1 s); 1 MiB of answers, at most 1 MiB at a time",
]


def run(*args):
    """packs.py run as the workflow runs it: its status and the lines it printed."""
    p = subprocess.run([sys.executable, "-I", str(PACKS), *args], capture_output=True, text=True, timeout=60)
    return p.returncode, p.stdout.splitlines()


class AllowPast(unittest.TestCase):
    def test_a_whole_number_from_0_to_100000_is_taken_for_a_run_of_one_region(self):
        for value in ["0", "1", "7", "40", "100000"]:
            self.assertEqual((0, []), run("allow-past", value, "netherlands"), value)

    def test_0_is_taken_for_any_run(self):
        for regions in [[], ["netherlands"], ["netherlands", "belgium"], REGIONS]:
            self.assertEqual((0, []), run("allow-past", "0", *regions), regions)

    def test_a_value_that_is_not_a_whole_number_from_0_to_100000_is_refused(self):
        for value in ["", "-1", "+1", " 1", "1 ", "1.5", "1e3", "0x10", "1_000", "007", "00", "abc", "100001", "999999",
                      "1000000", "99999999999999999999", "１", "٣"]:
            self.assertEqual((1, [f"::error::allow_past is '{value}': {WANT}"]), run("allow-past", value, "netherlands"),
                             repr(value))
        self.assertEqual(1, run("allow-past", "1\n", "netherlands")[0])

    def test_an_allowance_over_0_is_refused_for_a_run_that_does_not_build_exactly_one_region(self):
        then = ": every region of a run takes it, so name exactly one in the input regions, or leave allow_past at 0"
        self.assertEqual((1, ["::error::allow_past 3 is for one region, and this run builds 2 (netherlands, belgium)" + then]),
                         run("allow-past", "3", "netherlands", "belgium"))
        # the input regions left empty: every region
        self.assertEqual((1, [f"::error::allow_past 1 is for one region, and this run builds {len(REGIONS)} "
                              f"({', '.join(REGIONS)})" + then]), run("allow-past", "1", *REGIONS))
        self.assertEqual((1, ["::error::allow_past 1 is for one region, and this run builds none" + then]),
                         run("allow-past", "1"))

    def test_a_call_without_a_value_is_a_usage_error(self):
        self.assertEqual(2, run("allow-past")[0])
        self.assertEqual(2, run()[0])


class Country(unittest.TestCase):
    def report(self, out, value, region="netherlands"):
        """The country step's report of <out> under the allowance <value>: status, warnings, the summary's lines."""
        with tempfile.TemporaryDirectory() as d:
            (Path(d) / "country.txt").write_text(out)
            summary = Path(d) / "summary.md"
            summary.write_text("- the plan's lines\n")
            status, printed = run("country", region, str(Path(d) / "country.txt"), value, str(summary))
            lines = summary.read_text().splitlines()
        self.assertEqual("- the plan's lines", lines[0], "appended to the summary")
        return status, printed, lines[1:]

    def test_each_tile_let_through_is_a_warning_and_the_summary_names_the_allowance_and_them_under_their_region(self):
        status, printed, summary = self.report(RUN, "3")
        self.assertEqual(0, status)
        self.assertEqual([
            "::warning::not built, left out: 14/8405/5384: the core's tool: a quay it cannot cut",
            "::warning::allow_past 3 let through 14/8403/5384: 1048577 windows, past the 1048576 windows a frame draws",
            "::warning::allow_past 3 let through 14/8404/5384: 1048600 windows, past the 1048576 windows a frame draws",
        ], printed)
        self.assertEqual([
            "- netherlands: the country's tiles",
            "  - not built, left out: 14/8405/5384: the core's tool: a quay it cannot cut",
            "  - the cleaning left counts that should be 0 in 2 windows",
            "  - the cleaning left in 14/8403/5384: pairs 3, unsettled 1",
            "  - the cleaning left in 14/8404/5384: unmeasured 1",
            "  - the buildings: 40 footprints in the windows' scenes, each with the 200 m about its window (20 in the "
            "tiles), 3 overlapping pairs, 0 outlines uncovered, 1 unsettled, 1 unmeasured, 2 flat roofs, 0 hidden, 0 "
            "doubles; at most 1048600 windows in a tile (14/8404/5384), 2 tiles that can pass the 1048576 a frame draws",
            "  - allow_past 3: 2 tiles let through, past the 1048576 windows a frame draws",
            "    - 14/8403/5384: 1048577 windows",
            "    - 14/8404/5384: 1048600 windows",
        ] + TAIL, summary)

    def test_a_run_that_let_none_through_says_its_allowance_and_warns_of_nothing_else(self):
        out = "\n".join(line for line in RUN.splitlines()
                        if not line.startswith(("can pass", "not built", "the cleaning"))).replace(
            ", 2 tiles that can pass", ", 0 tiles that can pass") + "\n"
        for value in ["0", "5"]:
            status, printed, summary = self.report(out, value)
            self.assertEqual((0, []), (status, printed), value)
            self.assertEqual("  - allow_past " + value + ": none let through", summary[2], value)
            self.assertEqual(["- netherlands: the country's tiles"], summary[:1])
            self.assertTrue(summary[1].startswith("  - the buildings: 40 footprints"), summary[1])
            self.assertEqual(TAIL, summary[3:], value)

    def test_one_tile_let_through_is_named_alone(self):
        out = "\n".join(line for line in RUN.splitlines() if "14/8404/5384: 1048600" not in line).replace(
            ", 2 tiles that can pass", ", 1 tiles that can pass") + "\n"
        status, printed, summary = self.report(out, "1")
        self.assertEqual(0, status)
        self.assertEqual(["::warning::allow_past 1 let through 14/8403/5384: 1048577 windows, past the 1048576 windows a frame draws"],
                         [p for p in printed if "let through" in p])
        self.assertIn("  - allow_past 1: 1 tile let through, past the 1048576 windows a frame draws", summary)
        self.assertIn("    - 14/8403/5384: 1048577 windows", summary)

    def test_a_count_of_the_tiles_past_that_differs_from_those_named_is_a_warning(self):
        out = RUN.replace(", 2 tiles that can pass", ", 3 tiles that can pass")
        status, printed, _ = self.report(out, "3")
        self.assertEqual(0, status)
        self.assertEqual("::warning::packer country counts 3 tiles past the windows a frame draws and names 2 let through: "
                         "app/android/ci/packs.py reads its lines as CountryTiles.kt writes them", printed[-1])

    def test_an_allowance_that_is_not_a_whole_number_from_0_to_100000_is_refused_here_too(self):
        status, printed, summary = self.report(RUN, "-1")
        self.assertEqual((1, [f"::error::allow_past is '-1': {WANT}"], []), (status, printed, summary))


if __name__ == "__main__":
    unittest.main()
