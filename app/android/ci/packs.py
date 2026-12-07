#!/usr/bin/env python3
"""packs.yml's check of a run's allowance, in its first step, and its report of a region's country tiles. Their cases
are packs_test.py's (python3 -I app/android/ci/packs_test.py), which android.yml's unit-rest job runs.

  python3 -I app/android/ci/packs.py allow-past <value> [<region>...]
      the input allow_past (packer country's --allow-past: how many tiles whose buildings can have more windows than
      the 1048576 a frame draws the country's gate lets through) for a run that builds the regions named; refused, with
      an ::error:: line and status 1, unless it is a whole number from 0 to 100000 in digits alone and, over 0, the run
      builds exactly one region: every region of a run takes the input, so an allowance meant for one region would let
      as many tiles past in each of the others. The plan job's first step runs it, before anything is built.
  python3 -I app/android/ci/packs.py country <id> <country.txt> <allow_past> <summary>
      the country step's report of region <id> from packer country's output (<country.txt>, of a run its gate passed):
      an ::warning:: line for each window not built and for each tile the allowance let through, and appended to
      <summary> (the step's summary) the region's lines: the windows not built, the cleaning's counts, the buildings'
      line, "allow_past N" with the tiles it let through, and the run's last four lines.

Python 3's standard library only (CI's and a Mac's).
"""

import re
import sys

# packer country's --allow-past takes 0 to 100000 (CountryTiles.kt)
MOST = 100_000

# The lines of packer country's this report reads (CountryTiles.kt, build's log and report; CountryTilesTest holds their
# words): each tile its gate let through, and the buildings' line, whose count of the tiles past is held to theirs.
LET_THROUGH = re.compile(r"can pass the ([0-9]+) windows a frame draws, let through: (.+)")
BUILDINGS = re.compile(r"  the buildings: .*, ([0-9]+) tiles that can pass the [0-9]+ a frame draws")


def allow_past(value, regions):
    """The allowance <value> for a run that builds <regions>: (the number, None), or (None, why it is refused)."""
    if not re.fullmatch(r"0|[1-9][0-9]{0,5}", value) or int(value) > MOST:
        return None, (f"allow_past is '{value}': want a whole number from 0 to {MOST}, in digits alone (no sign, space, "
                      "point or leading zero)")
    n = int(value)
    if n > 0 and len(regions) != 1:
        built = f"{len(regions)} ({', '.join(regions)})" if regions else "none"
        return None, (f"allow_past {n} is for one region, and this run builds {built}: every region of a run takes it, "
                      "so name exactly one in the input regions, or leave allow_past at 0")
    return n, None


def country(region, lines, allowance):
    """Region <region>'s warnings and summary lines, from packer country's output <lines> under <allowance>."""
    not_built = [line for line in lines if line.startswith("not built")]
    let = [m for m in map(LET_THROUGH.fullmatch, lines) if m]
    warnings = not_built + [f"allow_past {allowance} let through {m[2]}, past the {m[1]} windows a frame draws" for m in let]
    counted = next((m for m in map(BUILDINGS.fullmatch, lines) if m), None)
    if counted and int(counted[1]) != len(let):
        warnings.append(f"packer country counts {counted[1]} tiles past the windows a frame draws and names {len(let)} let "
                        "through: app/android/ci/packs.py reads its lines as CountryTiles.kt writes them")
    summary = [f"- {region}: the country's tiles"]
    summary += ["  - " + line for line in not_built]
    summary += ["  - " + line.lstrip(" ") for line in lines if line.startswith(("  the buildings: ", "the cleaning left "))]
    if let:
        summary.append(f"  - allow_past {allowance}: {len(let)} tile{'s' if len(let) > 1 else ''} let through, past the "
                       f"{let[0][1]} windows a frame draws")
        summary += ["    - " + m[2] for m in let]
    else:
        summary.append(f"  - allow_past {allowance}: none let through")
    summary += ["  - " + line for line in lines[-4:]]
    return warnings, summary


def main(argv):
    command, args = (argv[1], argv[2:]) if len(argv) > 1 else ("", [])
    if command == "allow-past" and args:
        _, why = allow_past(args[0], args[1:])
        if why:
            print(f"::error::{why}")
            return 1
        return 0
    if command == "country" and len(args) == 4:
        region, report, value, summary = args
        allowance, why = allow_past(value, [region])
        if why:
            print(f"::error::{why}")
            return 1
        with open(report, encoding="utf-8", errors="replace") as f:
            lines = f.read().splitlines()
        warnings, block = country(region, lines, allowance)
        for warning in warnings:
            print(f"::warning::{warning}")
        with open(summary, "a", encoding="utf-8") as f:
            f.write("".join(line + "\n" for line in block))
        return 0
    print(__doc__, file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
