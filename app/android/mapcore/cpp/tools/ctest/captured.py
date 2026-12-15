#!/usr/bin/env python3
"""The captured values (tests/gpu/captured.hpp) taken from a run of the tests into tests/gpu/captured.tsv.

  captured.py (--run <Core run's id> | --junit <dir>) [--into <captured.tsv>] [--dry]

Each frame a test holds to a value prints it, "captured <16 hex digits> <platform> <frame's name>", passing or not.
This reads those lines from a Core run's host jobs (their JUnit files, in the run's artifacts ctest-host-...: fetched
with gh, read in memory, nothing saved) or from the JUnit files under a folder (ctest --output-junit), and writes the
file again. A frame's jobs on one platform must agree; where they do not, nothing is written. Where CI's two
platforms, lavapipe-x86_64 and lavapipe-arm64, draw a frame alike, one line holds for both (platform lavapipe).

A test's group is its frames' names up to the colon ("trees: home ..." is of the group trees). The run's values take
the place of every value its platforms had in the groups it drew, so a frame no longer drawn leaves the file; the
other groups' values and the other platforms' stay. It prints what is new, what changed and what is gone: look at the
pictures of what changed (the artifacts' folder captured/) before committing it, and name the run in the commit.

Python 3's standard library only.
"""

import argparse
import collections
import io
import json
import re
import subprocess
import sys
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path

REPOSITORY = "atlas-maps-app/Atlas"
FILE = Path(__file__).resolve().parents[2] / "tests/gpu/captured.tsv"
LINE = re.compile(r": MESSAGE: captured ([0-9a-f]{16}) (\S+) (.*\S)\s*$")
SHARED = "lavapipe"  # what both of CI's platforms draw alike
CI = ("lavapipe-arm64", "lavapipe-x86_64")


def gh(*arguments):
    return subprocess.run(["gh", *arguments], capture_output=True, check=True).stdout


def junit_of_run(run):
    """(job and shard, JUnit text) of each of the run's host shards, the first run of their entries."""
    listed = gh("api", "--paginate", f"repos/{REPOSITORY}/actions/runs/{run}/artifacts?per_page=100",
                "--jq", ".artifacts[] | {id, name, expired}").decode()
    for artifact in map(json.loads, listed.splitlines()):
        if not artifact["name"].startswith("ctest-host-") or artifact["expired"]:
            continue
        box = zipfile.ZipFile(io.BytesIO(gh("api", f"repos/{REPOSITORY}/actions/artifacts/{artifact['id']}/zip")))
        for name in box.namelist():
            if name.endswith("/tests.xml") or name == "tests.xml":
                yield artifact["name"].removeprefix("ctest-"), box.read(name)


def junit_under(folder):
    for path in sorted(folder.rglob("*.xml")):
        yield str(path.relative_to(folder)), path.read_bytes()


def drawn_in(files):
    """{(platform, name): {value: {where it was printed}}}"""
    drawn = collections.defaultdict(lambda: collections.defaultdict(set))
    for where, text in files:
        for entry in ET.fromstring(text).iter("testcase"):
            for line in "".join(entry.itertext()).splitlines():
                said = LINE.search(line)
                if said is not None:
                    drawn[(said.group(2), said.group(3))][said.group(1)].add(where)
    return drawn


def group_of(name):
    return name.split(":")[0]


def read(path):
    """The file's head (its # lines) and its values, {(platform, name): value}: a shared one on both of CI's, where the
    platform has none of its own."""
    head, values = [], {}
    for line in path.read_text(encoding="utf-8").splitlines():
        if line.startswith("#"):
            head.append(line)
        elif line:
            platform, name, value = line.split("\t")
            if platform != SHARED:
                values[(platform, name)] = value
            else:
                for each in CI:
                    values.setdefault((each, name), value)
    return head, values


def text_of(head, values):
    lines = set()
    for (platform, name), value in values.items():
        if platform in CI and all(values.get((each, name)) == value for each in CI):
            platform = SHARED
        lines.add(f"{platform}\t{name}\t{value}")
    return "\n".join([*head, *sorted(lines)]) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--run", help="a Core run's id")
    source.add_argument("--junit", type=Path, help="a folder of ctest's JUnit files")
    parser.add_argument("--into", type=Path, default=FILE)
    parser.add_argument("--dry", action="store_true", help="say what would change, write nothing")
    args = parser.parse_args()
    drawn = drawn_in(junit_of_run(args.run) if args.run else junit_under(args.junit))
    if not drawn:
        sys.exit("captured.py: no captured value was printed")
    apart = {key: values for key, values in drawn.items() if len(values) > 1}
    for (platform, name), values in sorted(apart.items()):
        print(f"apart on {platform}: {name}")
        for value, where in sorted(values.items()):
            print(f"    {value}: {', '.join(sorted(where))}")
    if apart:
        sys.exit(f"captured.py: {len(apart)} frames came out apart on one platform; nothing written")

    now = {key: next(iter(values)) for key, values in drawn.items()}
    head, before = read(args.into)
    platforms = {platform for platform, _ in now}
    groups = {group_of(name) for _, name in now}
    after = {key: value for key, value in before.items() if key[0] not in platforms or group_of(key[1]) not in groups}
    after.update(now)
    for what, keys in (("new", after.keys() - before.keys()), ("gone", before.keys() - after.keys()),
                       ("changed", {key for key in after.keys() & before.keys() if after[key] != before[key]})):
        for platform, name in sorted(keys):
            print(f"{what} on {platform}: {name}")
    same = sum(after[key] == before[key] for key in now.keys() & before.keys())
    print(f"captured.py: {len(now)} values drawn ({', '.join(f'{p} {sum(k[0] == p for k in now)}' for p in sorted(platforms))}), "
          f"{same} of them as kept", file=sys.stderr)
    if not args.dry:
        args.into.write_text(text_of(head, after), encoding="utf-8")


if __name__ == "__main__":
    main()
