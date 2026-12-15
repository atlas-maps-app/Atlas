"""Where the buildings' part of stage F spends its time, with libc++'s hardening (B) against without (A).

pinch-profile.py <A's build> <B's build> <work folder>: the pinch audit's default pinch under perf (the CPU's clock), one
run of A first for the windows (left out), then four a side, alternating. Prints each of the core's functions' samples a
side, summed over its runs, and the lines of the buildings' hottest ones on B's last run."""
import collections
import os
import re
import subprocess
import sys

BUILD = {"A": sys.argv[1], "B": sys.argv[2]}
WORK = sys.argv[3]
ROW = re.compile(r"^\s*[\d.]+%\s+(\d+)\s+\[\.\]\s+(.*?)\s*$")


def record(side, name):
    out = os.path.join(WORK, name)
    os.makedirs(out, exist_ok=True)
    env = {**os.environ, "ATLAS_PINCH_OUT": out, "ATLAS_PINCH_WINDOWS": os.path.join(WORK, "windows")}
    data = os.path.join(WORK, name + ".perf")
    r = subprocess.run(["perf", "record", "-q", "-e", "cpu-clock", "-F", "10000", "-o", data, "./atlas_tests",
                        "-tc=pinch audit: the app's pinch*", "--no-colors=true"], cwd=BUILD[side], env=env,
                       capture_output=True, text=True, errors="replace")
    frames = len(re.findall(r"MESSAGE: in +\d+ +\d+ m: ", r.stdout))
    print(f"{name}: side {side}, exit {r.returncode}, {frames} frames, {os.path.getsize(data) >> 20} MB", flush=True)
    return data


def perf(*args):
    return subprocess.run(["perf", *args], capture_output=True, text=True, errors="replace").stdout


os.remove(record("A", "warm"))
sums = {"A": collections.Counter(), "B": collections.Counter()}
last = {}
for i in range(4):
    for side in "AB" if i % 2 == 0 else "BA":
        data = record(side, f"{side}-{i + 1}")
        for line in perf("report", "-i", data, "--stdio", "--no-children", "-n", "--sort", "symbol").splitlines():
            m = ROW.match(line)
            if m and "atlas::" in m[2]:
                sums[side][m[2]] += int(m[1])
        if side in last:
            os.remove(last[side])
        last[side] = data
wanted = [s for s, _ in (sums["A"] + sums["B"]).most_common(400)]
mine = [s for s in wanted if re.search(r"Buildings::|near_tiles|near_cells|Ranks::|hours_|OpenHours|first_item", s)]
print("| function | A's samples | B's | B/A |\n|---|---|---|---|")
for s in mine[:30]:
    a, b = sums["A"][s], sums["B"][s]
    print(f"| {s[:150]} | {a} | {b} | {f'{100 * (b / a - 1):+.0f} %' if a else '-'} |")
group = [s for s in mine if "Buildings::" in s or "near_" in s]
print(f"| all of Buildings | {sum(sums['A'][s] for s in group)} | {sum(sums['B'][s] for s in group)} | |")
for s in [s for s in mine if "Buildings::" in s][:3]:
    print(f"== B, the lines of {s[:120]}")
    lines = perf("annotate", "-i", last["B"], "--stdio", "-l", s).splitlines()
    hot = [x for x in lines if re.match(r"^\s+\d+\.\d+\s+\S", x) and float(x.split()[0]) >= 1.5]
    print("\n".join(sorted(set(hot), key=lambda x: -float(x.split()[0]))[:30]), flush=True)
