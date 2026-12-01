#!/usr/bin/env python3
"""The Groeneveen seed made smaller where fuzz_load and fuzz_stage_t still reach the same code (gates2, d).

  reduce_seed.py reduce <seed> <out-dir> --target NAME BINARY BASE_DIR [--target ...] [--minutes M] [--jobs J]
  reduce_seed.py apply <seed> <recipe.json> <out>
  reduce_seed.py diff <binary> <base-dir> <whole-dir> <small-dir>

reduce: the bar is each target's coverage (libFuzzer's INITED cov, -runs=0) over its base corpus with the whole seed,
the median of three runs. The seed's ways are left out, then each kept way's tags, then its points, wherever every
target still reaches its bar (ddmin, J candidates at once). The size keeps its remainder by 16, so the region the
targets make of it is the whole seed's (fuzz/scenes.hpp picks it by the size). A candidate that crashes a target is
kept in <out-dir>/crashes and named. It prints the recipe (what is kept), the result's size and SHA-256, and writes
both to <out-dir>.
apply: the recipe applied to the seed, the same bytes. diff: what the small seed's corpus covers less than the whole
seed's (-print_coverage=1): each function with fewer edges, and its lines left uncovered.
"""
import argparse
import concurrent.futures as cf
import hashlib
import json
import os
import re
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

INITED = re.compile(rb"INITED cov: (\d+) ft: (\d+)")
T0 = time.time()
# each candidate's recipe by its bytes' SHA-256, so a crash names what it kept
MADE = {}


def log(*a):
    print(f"[{time.time() - T0:7.1f} s]", *a, flush=True)


def build(doc, keep, rem):
    """The seed's document with only what `keep` names: [[way index, tag keys or None, point indices or None], ...]."""
    els = doc["elements"]
    out = []
    for i, tags, points in keep:
        e = els[i]
        n = {}
        for k, v in e.items():
            if k == "tags" and tags is not None:
                want = set(tags)
                v = {t: x for t, x in v.items() if t in want}
            elif k in ("nodes", "geometry") and points is not None:
                v = [v[j] for j in points]
            elif k == "bounds" and points is not None:
                g = [e["geometry"][j] for j in points]
                v = {"minlat": min(p["lat"] for p in g), "minlon": min(p["lon"] for p in g),
                     "maxlat": max(p["lat"] for p in g), "maxlon": max(p["lon"] for p in g)}
            n[k] = v
        out.append(n)
    d = {k: (out if k == "elements" else v) for k, v in doc.items()}
    s = json.dumps(d, separators=(",", ":"), ensure_ascii=False).encode("utf-8")
    blob = s + b" " * ((rem - len(s) - 1) % 16) + b"\n"
    MADE[hashlib.sha256(blob).hexdigest()] = keep
    return blob


class Judge:
    def __init__(self, targets, jobs, work, crashes):
        self.targets, self.jobs, self.work, self.crashes = targets, jobs, work, crashes
        self.pool = cf.ThreadPoolExecutor(jobs)
        self.bar = {}
        self.seen = {}
        self.runs = 0

    def cov(self, target, blob):
        name, binary, base = target
        d = tempfile.mkdtemp(dir=self.work)
        try:
            with open(os.path.join(d, "seed"), "wb") as f:
                f.write(blob)
            r = subprocess.run([binary, "-runs=0", "-rss_limit_mb=4096", "-timeout=300", base, d],
                               capture_output=True, timeout=1200)
            self.runs += 1
            out = r.stdout + r.stderr
            m = INITED.findall(out)
            if m:
                return int(m[-1][0])
            full = hashlib.sha256(blob).hexdigest()
            h = full[:16]
            os.makedirs(self.crashes, exist_ok=True)
            with open(os.path.join(self.crashes, f"{name}-{h}"), "wb") as f:
                f.write(blob)
            log(f"CRASH {name} on a candidate of {len(blob)} B, SHA-256 {full}, exit {r.returncode}; its output's end:")
            for ln in out.decode("utf-8", "replace").splitlines()[-25:]:
                print(f"    {ln}", flush=True)
            if full in MADE:
                print(f"CRASHRECIPE {h} " + json.dumps(MADE[full], separators=(",", ":")), flush=True)
            return None
        finally:
            shutil.rmtree(d, ignore_errors=True)

    def test(self, blob):
        h = hashlib.sha256(blob).digest()
        if h not in self.seen:
            ok = True
            for t in self.targets:
                c = self.cov(t, blob)
                if c is None or c < self.bar[t[0]]:
                    ok = False
                    break
            self.seen[h] = ok
        return self.seen[h]

    def test_many(self, blobs):
        return list(self.pool.map(self.test, blobs))


def ddmin(units, make, judge, deadline, label):
    """The fewest units ddmin finds whose make() still passes (complements only), until the deadline."""
    n = 2
    tests = 0
    while len(units) >= 2 and time.time() < deadline:
        size = len(units)
        chunks = [units[i * size // n:(i + 1) * size // n] for i in range(n)]
        cands = [[u for u in units if u not in set(c)] for c in chunks if c]
        found = None
        for k in range(0, len(cands), judge.jobs):
            batch = cands[k:k + judge.jobs]
            oks = judge.test_many([make(c) for c in batch])
            tests += len(batch)
            for c, ok in zip(batch, oks):
                if ok:
                    found = c
                    break
            if found is not None or time.time() >= deadline:
                break
        if found is not None:
            units = found
            n = max(n - 1, 2)
        elif n >= size:
            break
        else:
            n = min(size, 2 * n)
    log(f"{label}: {len(units)} kept, {tests} candidates tried" + ("" if time.time() < deadline else " (out of time)"))
    return units


def reduce(a):
    raw = open(a.seed, "rb").read()
    doc = json.loads(raw)
    rem = len(raw) % 16
    els = doc["elements"]
    keep = [[i, None, None] for i in range(len(els))]
    assert build(doc, keep, rem) == raw, "the seed does not write back byte for byte"
    os.makedirs(a.out, exist_ok=True)
    work = tempfile.mkdtemp(dir=a.out)
    judge = Judge([tuple(t) for t in a.target], a.jobs, work, os.path.join(a.out, "crashes"))
    for t in judge.targets:
        runs = [judge.cov(t, raw) for _ in range(3)]
        base = judge.cov(t, b"")
        assert all(r is not None for r in runs), f"{t[0]} fails on the whole seed"
        judge.bar[t[0]] = int(statistics.median(runs))
        log(f"{t[0]}: cov with the whole seed {runs} (bar {judge.bar[t[0]]}), with an empty one {base}")
    assert judge.test(raw)
    deadline = T0 + a.minutes * 60

    def blob():
        return build(doc, keep, rem)

    # 1. the ways
    def by_ways(sub):
        return build(doc, [[i, None, None] for i in sub], rem)
    ways = ddmin(list(range(len(els))), by_ways, judge, deadline, "ways")
    keep = [[i, None, None] for i in ways]
    log(f"after the ways: {len(blob())} B, {judge.runs} target runs")
    # 2. each kept way's tags, the most tags first
    for slot in sorted(range(len(keep)), key=lambda s: -len(els[keep[s][0]].get("tags") or {})):
        i = keep[slot][0]
        tags = list((els[i].get("tags") or {}).keys())
        if len(tags) < 2 or time.time() >= deadline:
            continue

        def by_tags(sub, slot=slot):
            k = [list(x) for x in keep]
            k[slot][1] = sub
            return build(doc, k, rem)
        kept = ddmin(tags, by_tags, judge, deadline, f"way {els[i]['id']}'s {len(tags)} tags")
        if len(kept) < len(tags):
            keep[slot][1] = kept
    log(f"after the tags: {len(blob())} B, {judge.runs} target runs")
    # 3. each kept way's points (its ends kept: a ring stays closed), the most points first
    for slot in sorted(range(len(keep)), key=lambda s: -len(els[keep[s][0]].get("nodes") or [])):
        i = keep[slot][0]
        nodes = els[i].get("nodes") or []
        inner = list(range(1, len(nodes) - 1))
        if len(inner) < 3 or time.time() >= deadline:
            continue

        def by_points(sub, slot=slot, last=len(nodes) - 1):
            k = [list(x) for x in keep]
            k[slot][2] = [0] + sub + [last]
            return build(doc, k, rem)
        kept = ddmin(inner, by_points, judge, deadline, f"way {els[i]['id']}'s {len(nodes)} points")
        if len(kept) < len(inner):
            keep[slot][2] = [0] + kept + [len(nodes) - 1]
    small = blob()
    assert judge.test(small)
    for t in judge.targets:
        log(f"{t[0]}: cov with the small seed {[judge.cov(t, small) for _ in range(3)]} (bar {judge.bar[t[0]]})")
    recipe = {"seed_sha256": hashlib.sha256(raw).hexdigest(), "keep": keep}
    text = json.dumps(recipe, separators=(",", ":"))
    open(os.path.join(a.out, "recipe.json"), "w").write(text + "\n")
    open(os.path.join(a.out, os.path.basename(a.seed)), "wb").write(small)
    shutil.rmtree(work, ignore_errors=True)
    log(f"the small seed: {len(small)} B (the whole {len(raw)} B), SHA-256 {hashlib.sha256(small).hexdigest()}, "
        f"{len(keep)} of {len(els)} ways, {judge.runs} target runs")
    for i, tags, points in keep:
        e = els[i]
        t = e.get("tags") or {}
        what = t.get("building") and f"building={t['building']}" or f"building:part={t.get('building:part')}"
        log(f"  way {e['id']} {what}: points {len(points) if points else len(e['nodes'])}/{len(e['nodes'])}, "
            f"tags {len(tags) if tags is not None else len(t)}/{len(t)}")
    step = 2000
    parts = [text[k:k + step] for k in range(0, len(text), step)]
    for n, p in enumerate(parts, 1):
        print(f"RECIPE {n}/{len(parts)} {p}")


def apply(a):
    raw = open(a.seed, "rb").read()
    recipe = json.load(open(a.recipe))
    assert hashlib.sha256(raw).hexdigest() == recipe["seed_sha256"], "not the seed the recipe was made from"
    small = build(json.loads(raw), recipe["keep"], len(raw) % 16)
    open(a.out, "wb").write(small)
    print(f"{a.out}: {len(small)} B, SHA-256 {hashlib.sha256(small).hexdigest()}")


FUNC = re.compile(r"^(?:UN)?COVERED_FUNC: hits: (\d+) edges: (\d+)/(\d+) (.*)$")


def coverage(binary, dirs):
    r = subprocess.run([binary, "-runs=0", "-print_coverage=1", *dirs], capture_output=True, timeout=1800)
    funcs, pcs, cur = {}, {}, None
    for ln in (r.stdout + r.stderr).decode("utf-8", "replace").splitlines():
        m = FUNC.match(ln)
        if m:
            cur = m.group(4)
            funcs[cur] = int(m.group(2))
            pcs[cur] = set()
        elif ln.startswith("  UNCOVERED_PC: ") and cur is not None:
            pcs[cur].add(ln.split(": ", 1)[1])
    return funcs, pcs


def diff(a):
    wf, wp = coverage(a.binary, [a.base, a.whole])
    sf, sp = coverage(a.binary, [a.base, a.small])
    lost = [(f, wf[f], sf.get(f, 0)) for f in wf if sf.get(f, 0) < wf[f]]
    won = [(f, wf[f], sf.get(f, 0)) for f in wf if sf.get(f, 0) > wf[f]]
    print(f"{os.path.basename(a.binary)}: {len(wf)} functions; the small seed covers fewer edges in {len(lost)}, "
          f"more in {len(won)}; edges {sum(wf.values())} with the whole seed, {sum(sf.values())} with the small one")
    for f, w, s in sorted(lost, key=lambda x: x[2] - x[1])[:60]:
        print(f"  LOST {w - s} of {w} edges: {f}")
        for pc in sorted(sp.get(f, set()) - wp.get(f, set()))[:8]:
            print(f"      uncovered now: {pc}")
    for f, w, s in won[:20]:
        print(f"  WON {s - w}: {f}")


def main():
    p = argparse.ArgumentParser()
    sub = p.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("reduce")
    r.add_argument("seed")
    r.add_argument("out")
    r.add_argument("--target", nargs=3, action="append", required=True, metavar=("NAME", "BINARY", "BASE"))
    r.add_argument("--minutes", type=float, default=60)
    r.add_argument("--jobs", type=int, default=os.cpu_count() or 2)
    ap = sub.add_parser("apply")
    ap.add_argument("seed")
    ap.add_argument("recipe")
    ap.add_argument("out")
    d = sub.add_parser("diff")
    d.add_argument("binary")
    d.add_argument("base")
    d.add_argument("whole")
    d.add_argument("small")
    a = p.parse_args()
    {"reduce": reduce, "apply": apply, "diff": diff}[a.cmd](a)


if __name__ == "__main__":
    sys.exit(main())
