"""Stage F with libc++'s hardening (B) against without (A), by the pinch audit's default pinch, on one machine.

pinch-ab.py <A's build> <B's build> <work folder>: one run of A warms the caches and builds the windows (left out of the
numbers); two A/A pairs give the spread; then five pairs A and B, which goes first alternating. Of each run: the pinch's
frames' stage F, whole and part by part, each one's median and 95th percentile. The table gives the medians over a
side's runs, B over A, the A/A pairs' ratio and the range of every A run; below it each run's own numbers."""
import json
import os
import re
import statistics as st
import subprocess
import sys
import time

BUILD = {"A": sys.argv[1], "B": sys.argv[2]}
WORK = sys.argv[3]
FRAME = re.compile(r"MESSAGE: in +\d+ +\d+ m: .*\(stage F ([\d.]+), record ([\d.]+)\).*?; stage F: ([^;]+);")


def p95(v):
    v = sorted(v)
    return v[min(len(v) - 1, (95 * len(v) + 99) // 100 - 1)]


def run(side, name):
    out = os.path.join(WORK, name)
    os.makedirs(out, exist_ok=True)
    env = {**os.environ, "ATLAS_PINCH_OUT": out, "ATLAS_PINCH_WINDOWS": os.path.join(WORK, "windows")}
    since = time.time()
    r = subprocess.run([BUILD[side] + "/atlas_tests", "-tc=pinch audit: the app's pinch*", "--no-colors=true"],
                       cwd=BUILD[side], env=env, capture_output=True, text=True, errors="replace")
    text = r.stdout + r.stderr
    frames = []
    for m in FRAME.finditer(text):
        parts = {"stage F": float(m[1]), "(record)": float(m[2])}
        for part in m[3].split(", "):
            key, _, value = part.rpartition(" ")
            parts[key] = float(value)
        frames.append(parts)
    print(f"{name}: side {side}, exit {r.returncode}, {len(frames)} frames, {time.time() - since:.0f} s", flush=True)
    if r.returncode or len(frames) < 80:
        print(text[-6000:])
        raise SystemExit(f"{name}: the pinch did not run to its end")
    keys = sorted({k for f in frames for k in f})
    got = {}
    for k in keys:
        v = [f.get(k, 0.0) for f in frames]
        got[k + " median"], got[k + " p95"] = st.median(v), p95(v)
    print("  " + json.dumps(got), flush=True)
    return got


run("A", "warm")
runs = {"A1": [], "A2": [], "A": [], "B": []}
for x, y, n in (("A1", "A2", 2), ("A", "B", 5)):
    for i in range(n):
        for name in ((x, y) if i % 2 == 0 else (y, x)):
            runs[name].append(run(name[0], f"{name}-{i + 1}"))


def med(side, k):
    return st.median(r.get(k, 0.0) for r in runs[side])


rows = ["| ms | A | B | B/A | A/A | range of A's runs |", "|---|---|---|---|---|---|"]
keys = [k for k in runs["A"][0] if med("A", k) >= 0.05]
for k in sorted(keys, key=lambda k: (not k.startswith("stage F"), not k.endswith("median"), -med("A", k))):
    every = [r.get(k, 0.0) for s in ("A1", "A2", "A") for r in runs[s]]
    spread = f"{100 * (max(every) / min(every) - 1):.1f} %" if min(every) > 0 else "-"
    again = f"{100 * (med('A2', k) / med('A1', k) - 1):+.1f} %" if med("A1", k) > 0 else "-"
    rows.append(f"| {k} | {med('A', k):.3f} | {med('B', k):.3f} | {100 * (med('B', k) / med('A', k) - 1):+.1f} % | {again} | {spread} |")
print("\n".join(rows))
with open(os.environ.get("GITHUB_STEP_SUMMARY", os.devnull), "a", encoding="utf-8") as f:
    f.write("\n".join(rows) + "\n")
