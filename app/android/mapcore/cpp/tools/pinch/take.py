#!/usr/bin/env python3
"""Noord-Holland's windows and levels from the Netherlands' published tiles, for the pinch tool, read as a phone reads them.

  python3 -I tools/pinch/take.py <latest> <out folder> [--id netherlands] [--box 8369,5315,8436,5399]

<latest> is the folder of the release that holds packs.json, packs-latest's
(https://github.com/<owner>/<repo>/releases/download/packs-latest). The list names each region's files and where they
lie. Of the region's (the Netherlands') it takes the tiles' index whole, held to the list's SHA-256, and of its tiles
file, by HTTP ranges of its parts: the L14 windows within the box (Noord-Holland's, x 8369 to 8436 by y 5315 to 5399,
the old Mac's set of 5 November: old-mac/notes/nh/README.md in the fleet's home) and the frame cells' levels' tiles over
it (L13 and L12, the lean levels). Each tile is held to the index's SHA-256, and its style is written back whole from
the country's, as the phone writes a pack it takes (app.atlas.tiles.CountryStyle.unpack), into
<out>/windows/14-<x>-<y>.atlas and <out>/levels/<z>-<x>-<y>.atlas, the folders ATLAS_PINCH_TILES names. A window with
nothing to draw (the sea, a lake's middle) has no file. Writes <out>/take.json: the release, the index's core version
and data's date, the box and the tiles taken.

The probe numbers-probe's (palette's jobs 0b and 0c), not for landing. Python 3's standard library only. Fails
(exit 1) when a file does not come after five tries, or is not as the list or the index says.
"""

import argparse
import hashlib
import json
import os
import struct
import sys
import time
import urllib.request
import zlib

TRIES = 5
CHUNK = 1 << 20
GAP = 1 << 20  # tiles this close in the tiles file come in one range
MOST = 64 << 20  # and a range takes at most this many bytes

# app.atlas.tiles.TilesIndex, format 3: little-endian
INDEX_MAGIC = b"ATTI"
INDEX_VERSION = 3
INDEX_HEAD = 30  # magic, version, level, 0, count, date, the tiles file's length, the version's length
INDEX_ENTRY = struct.Struct("<BIIQI32s")  # level, x, y, offset, length, SHA-256: 53 bytes

# app.atlas.tiles.CountryStyle: a pack's container, big-endian
PACK_MAGIC = b"ATLASPCK"
PACK_HEADER = 20  # the magic, a zero byte, the format, two zero bytes, the manifest's and the directory's lengths
PACK_ENTRY = 29  # after a section's name: offset, stored and raw lengths, CRC-32, method
COUNTRY_METHOD = 0x80  # a style held as what differs from the country's
STORED = 0


def fetch(url, first=None, length=None):
    """The bytes of `url`, or of its range [first, first + length)."""
    headers = {"User-Agent": "atlas-ci-pinch-take"}
    if first is not None:
        headers["Range"] = "bytes=%d-%d" % (first, first + length - 1)
    for attempt in range(1, TRIES + 1):
        try:
            request = urllib.request.Request(url, headers=headers)
            with urllib.request.urlopen(request, timeout=120) as response:
                if first is not None and response.status != 206:
                    raise OSError("HTTP %d, not a range" % response.status)
                kept = bytearray()
                while True:
                    chunk = response.read(CHUNK)
                    if not chunk:
                        break
                    kept += chunk
                if length is not None and len(kept) != length:
                    raise OSError("%d bytes of %d" % (len(kept), length))
                return bytes(kept)
        except OSError as e:  # urllib's errors, a short read, a broken connection
            print("%s: try %d of %d: %s" % (url, attempt, TRIES, e), file=sys.stderr)
            if attempt == TRIES:
                sys.exit("take.py: %s did not come" % url)
            time.sleep(5 * attempt)
    raise AssertionError


def parts_of(entry):
    """A list entry's parts, in order: (url, bytes)."""
    if entry.get("parts"):
        return [(p["url"], int(p["bytes"])) for p in entry["parts"]]
    return [(entry["url"], int(entry["bytes"]))]


def read_range(parts, first, length):
    """Bytes [first, first + length) of a file published in `parts`."""
    out = bytearray()
    at = 0
    for url, size in parts:
        lo = max(first, at)
        hi = min(first + length, at + size)
        if lo < hi:
            out += fetch(url, lo - at, hi - lo)
        at += size
    if len(out) != length:
        sys.exit("take.py: bytes %d to %d lie past the tiles file" % (first, first + length))
    return bytes(out)


def read_index(data):
    if data[:4] != INDEX_MAGIC:
        sys.exit("take.py: not a tiles index")
    version, level, _, count, date, tiles_bytes, text = struct.unpack_from("<HBBIqQH", data, 4)
    if version != INDEX_VERSION:
        sys.exit("take.py: a tiles index of version %d, this reader knows %d" % (version, INDEX_VERSION))
    core = data[INDEX_HEAD : INDEX_HEAD + text].decode("utf-8")
    at = INDEX_HEAD + text
    (style_length,) = struct.unpack_from("<I", data, at)
    at += 4
    style = data[at : at + style_length]
    at += style_length
    if len(data) - at != count * INDEX_ENTRY.size:
        sys.exit("take.py: a tiles index of %d bytes for a style of %d and %d tiles" % (len(data), style_length, count))
    tiles = [INDEX_ENTRY.unpack_from(data, at + i * INDEX_ENTRY.size) for i in range(count)]
    return {"level": level, "date": date, "tiles_bytes": tiles_bytes, "core": core, "style": style, "tiles": tiles}


def varint(b, at):
    v = 0
    shift = 0
    while True:
        if at >= len(b) or shift > 28:
            raise ValueError("a varint runs past its bytes")
        c = b[at]
        at += 1
        v |= (c & 0x7F) << shift
        if c < 0x80:
            return v, at
        shift += 7


def unpack(stored, template):
    """The pack the core reads from `stored`, as the country's tiles hold it: its style written back whole, stored."""
    if len(stored) < PACK_HEADER or stored[:8] != PACK_MAGIC:
        raise ValueError("not an Atlas pack")
    manifest, directory = struct.unpack_from(">II", stored, 12)
    end = PACK_HEADER + manifest + directory
    at = PACK_HEADER + manifest
    last = None
    while at < end:
        n, at = varint(stored, at)
        name = stored[at : at + n].decode("utf-8")
        e = at + n
        offset, size, raw = struct.unpack_from(">QQQ", stored, e)
        last = (name, e, offset, size, raw, stored[e + 28])
        at = e + PACK_ENTRY
    if last is None or last[0] != "style" or last[2] + last[3] != len(stored):
        raise ValueError("the style is not the pack's last section")
    _, e, offset, _, raw, method = last
    if method != COUNTRY_METHOD:
        raise ValueError("the style's method is %d, not a country's style" % method)
    difference = stored[offset:]
    p, i = varint(difference, 0)
    q, i = varint(difference, i)
    if p + q > len(template):
        raise ValueError("a style sharing %d and %d bytes with a country's of %d" % (p, q, len(template)))
    style = template[:p] + difference[i:] + template[len(template) - q :]
    if len(style) != raw:
        raise ValueError("the style comes back in %d bytes, its pack says %d" % (len(style), raw))
    out = bytearray(stored[:offset] + style)
    struct.pack_into(">Q", out, e + 8, len(style))
    struct.pack_into(">I", out, e + 24, zlib.crc32(style))
    out[e + 28] = STORED
    return bytes(out)


def over(z, x, y, box, level):
    """Whether tile (z, x, y) lies over any of the box's windows (level `level`)."""
    s = 1 << (level - z)
    x0, y0, x1, y1 = box
    return x * s <= x1 and (x + 1) * s - 1 >= x0 and y * s <= y1 and (y + 1) * s - 1 >= y0


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("latest")
    p.add_argument("out")
    p.add_argument("--id", default="netherlands")
    p.add_argument("--box", default="8369,5315,8436,5399", help="the windows' x0,y0,x1,y1 (L14)")
    a = p.parse_args()
    latest = a.latest.rstrip("/") + "/"
    box = tuple(int(v) for v in a.box.split(","))

    listing = json.loads(fetch(latest + "packs.json"))
    pack = next((q for q in listing.get("packs", []) if q.get("id") == a.id), None)
    if pack is None:
        sys.exit("take.py: packs.json lists no %s" % a.id)
    files = {f.get("kind"): f for f in pack.get("files", [])}
    if "tiles-index" not in files or "tiles" not in files:
        sys.exit("take.py: %s has no tiles and index in packs.json" % a.id)
    index_entry, tiles_entry = files["tiles-index"], files["tiles"]

    data = read_range(parts_of(index_entry), 0, int(index_entry["bytes"]))
    if index_entry.get("sha256") and hashlib.sha256(data).hexdigest() != index_entry["sha256"].lower():
        sys.exit("take.py: the tiles' index is not the SHA-256 packs.json gives")
    index = read_index(data)
    if index["tiles_bytes"] != int(tiles_entry["bytes"]):
        sys.exit("take.py: the index says %d bytes of tiles, packs.json %s" % (index["tiles_bytes"], tiles_entry["bytes"]))
    level = index["level"]

    wanted = []
    for z, x, y, offset, length, sha in index["tiles"]:
        if length == 0:
            continue
        if (z == level and box[0] <= x <= box[2] and box[1] <= y <= box[3]) or (z in (12, 13) and over(z, x, y, box, level)):
            wanted.append((offset, length, sha, z, x, y))
    wanted.sort()

    os.makedirs(os.path.join(a.out, "windows"), exist_ok=True)
    os.makedirs(os.path.join(a.out, "levels"), exist_ok=True)
    parts = parts_of(tiles_entry)
    counts = {}
    taken_bytes = 0
    ranges = 0
    i = 0
    started = time.monotonic()
    while i < len(wanted):
        j = i + 1
        while j < len(wanted) and wanted[j][0] - (wanted[j - 1][0] + wanted[j - 1][1]) <= GAP and wanted[j][0] + wanted[j][1] - wanted[i][0] <= MOST:
            j += 1
        first = wanted[i][0]
        block = read_range(parts, first, wanted[j - 1][0] + wanted[j - 1][1] - first)
        ranges += 1
        for offset, length, sha, z, x, y in wanted[i:j]:
            stored = block[offset - first : offset - first + length]
            if hashlib.sha256(stored).digest() != sha:
                sys.exit("take.py: tile %d/%d/%d is not the SHA-256 the index gives" % (z, x, y))
            try:
                whole = unpack(stored, index["style"])
            except ValueError as e:
                sys.exit("take.py: tile %d/%d/%d: %s" % (z, x, y, e))
            folder = "windows" if z == level else "levels"
            with open(os.path.join(a.out, folder, "%d-%d-%d.atlas" % (z, x, y)), "wb") as f:
                f.write(whole)
            counts[z] = counts.get(z, 0) + 1
            taken_bytes += len(whole)
        i = j

    summary = {
        "release": pack.get("release"),
        "id": a.id,
        "osm_timestamp": pack.get("osm_timestamp"),
        "core": index["core"],
        "data_date": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(index["date"])),
        "box": list(box),
        "tiles": {str(z): n for z, n in sorted(counts.items(), reverse=True)},
        "bytes": taken_bytes,
        "ranges": ranges,
    }
    with open(os.path.join(a.out, "take.json"), "w") as f:
        json.dump(summary, f, indent=1)
    print(
        "take.py: %s of %s (core %s, its data of %s): %d windows and levels' tiles %s, %.1f MB in %d ranges, %.0f s"
        % (a.id, summary["release"], index["core"], summary["data_date"], counts.get(level, 0),
           ", ".join("L%d %d" % (z, n) for z, n in sorted(counts.items(), reverse=True) if z != level),
           taken_bytes / 1e6, ranges, time.monotonic() - started)
    )
    if counts.get(level, 0) == 0:
        sys.exit("take.py: no window of the box has anything to draw")


if __name__ == "__main__":
    main()
