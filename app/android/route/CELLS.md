# Routing cells

A country's routing data, published beside its map: BRouter's own data, cut to the country by BRouter's own cells, in two files a phone reads a cell at a time. `CellCutter` (`src/main/kotlin/app/atlas/route/cells/`) makes them from BRouter's 5° files; `CellStore` reads them and answers the vendored BRouter's `btools.mapaccess.CellSource`. This is format 1. While Atlas is alpha there is one format: a reader refuses any other number, and a region it refuses has no routing data on the phone, which is never an error to show.

## What it is for, and what follows from that

- **A route takes the cells it needs, not 263 MB.** BRouter's file of a 5° square (`E5_N50.rd5`, 183 MB) holds Belgium, the Netherlands and north-west Germany. A cell is 1/32° (about 3.5 by 2.1 km in the Netherlands), 10.6 KB on average of the Netherlands' cells that hold data, 152 KB the largest; the whole country is about 60 MB. A phone asks for a cell's bytes by HTTP range and keeps them.
- **A cell's bytes are BRouter's, unchanged,** its own checksum at its end. Nothing here decodes a cell, so BRouter decodes it as it decodes one of its file's.
- **A cell is listed or it is not.** A listed cell lies inside the cut: it may be empty (the sea, a field), and that is an answer, "no way here". A cell that is not listed is unknown to this region's files: the reader treats it as BRouter treats a file it lacks, as a border. The two are never confused.
- **What the phone cannot have, it never reads as empty.** A listed cell that is not on the phone, or whose checksum is wrong when it arrives, stops the search: an empty answer would give a worse route without a word.
- **A whole 5° file on the phone answers first,** for every cell in it: it knows the neighbour's roads too. The cells answer only for a square no 5° file holds.
- **The cut loses the way through the neighbour.** A long route whose best way leaves the country comes out longer on the cells alone (Terneuzen to Maastricht on foot: 166 km through Belgium, 273 km inside the border). That is accepted (the user, 17 Nov 2026) and not hidden: with the neighbour's cells on the phone too, the way is there again.

## Words

| Word | Means |
|---|---|
| 5° file | BRouter's `.rd5`, named by its south-west corner (`E5_N50.rd5`), 25 squares |
| square | 1° by 1°, at BRouter's `lonDegree` (longitude + 180, 0 to 359) and `latDegree` (latitude + 90, 0 to 179); 1,024 cells |
| cell | 1/32° by 1/32°; in its square at `subIdx = latStep * 32 + lonStep`, rows of latitude from the south, cells of a row from the west |
| listed | inside the cut: the index knows the cell, empty or not |
| region | a published country: one id (`netherlands`), one cut, the two files |
| source | a 5° file a region was cut from |

## The two files

`<region>.routing` and `<region>.routing.idx`, in the region's pack beside its tiles.

### `<region>.routing`

The listed cells' bytes, exactly as they are in the source files, one after another and nothing else: squares in order of `latDegree`, then `lonDegree`; a square's listed cells in `subIdx` order. An empty cell has no bytes. A box on the map is then few ranges. Each non-empty cell ends in its own checksum: the CRC-32 of all its other bytes as `btools.util.Crc32` computes it (start `0xFFFFFFFF`, no final xor), xor 2, big-endian. A cell is at least four bytes.

### `<region>.routing.idx`

Everything a phone needs to find and read a cell without the 5° file. All integers are **big-endian**, as BRouter's are. A string is a `u16` count of bytes, then the bytes in UTF-8 (Java's `DataOutputStream.writeUTF`; no name here holds a NUL).

| Bytes | What |
|---|---|
| 4 | magic `ARCI` (`41 52 43 49`) |
| 4 | format: `1` |
| 2 | lookup version of the sources (the top 16 bits of an rd5's first long: `11` today, as the vendored `profiles2/lookups.dat` says) |
| 2 | minor version of the sources (the top 16 bits of an rd5's second long: `2` today) |
| 8 | the `.routing` file's size in bytes |
| string | the region's id |
| 2 | the number of sources, S |
| S × | a source: its file name (string), its creation time (8: milliseconds since 1970, from the rd5's trailer), its elevation type (1: the trailer's last byte) |
| 4 | the number of squares, Q |
| Q × | a square, in the `.routing`'s order: `lonDegree` (2), `latDegree` (2), its source (2: from 0 in the list above), where its first cell starts in `.routing` (8), the listed cells (128: 1,024 bits, bit `subIdx` in byte `subIdx >> 3`, the high bit first), then each listed cell's size (4 each, in `subIdx` order, 0 for an empty one) |
| 4 | the CRC-32 of every byte before it (`java.util.zip.CRC32`, the usual one, as `zlib.crc32`) |

A square that has no listed cell is not there. A square is there only for a source the cut was given: a square the outline meets in a 5° file the cutter was not given has no listed cells (the summary names those files `absent`). A square of a source with no bytes in it (the sea) is there with its listed cells empty.

The Netherlands' index is 34,667 bytes: 17 squares, 8,042 listed cells.

### What a reader checks

`CellIndex.read` refuses, as a `CellFormatException`: another magic or format, a wrong checksum, bytes too few or too many, a square outside the grid or of a source not listed, squares whose cells are not one after another from 0, cells that end elsewhere than the `.routing`'s size. `CellStore` then counts a region only where its lookup version is the vendored BRouter's and its minor version no newer (`LookupVersion.refusal`, against `LookupVersion.vendored`, read from `lookups.dat`): the version as BRouter's `PhysicalFile` checks it for a 5° file; the minor because a newer one may carry tag values these lookups do not know (the vendored `PhysicalFile` does not compare it). A square of cells does not pass through `PhysicalFile`, so this is the only guard; the cutter asks the same. A region the store refuses is named in `refused` with the reason, and has no routing data on the phone.

A cell's checksum is checked once, when the cell is first taken in, before BRouter reads it: BRouter itself checks a cell only when its decoding goes wrong.

## The cut

A cell is listed when its rectangle meets the country's outline (Geofabrik's `.poly`, read as Osmosis reads it: sections of `lon lat`, each a ring; a section whose name begins with `!` is a hole; inside is inside some ring, by even-odd within it, and in no hole, so rings that overlap make one area): a segment of a ring or a hole crosses or touches the closed rectangle (Liang–Barsky, with a tolerance of 10⁻⁹ of a cell), or the cell's centre lies inside. No margin. This is the Architect's `rd5cut.py` (17 Nov 2026) made exact: his sampled four points a cell's width along a segment and could miss a cell the outline clips at a corner. An outline across 180° is refused, with a message, until a country needs it: a point past ±180° (or ±90°), or a segment whose ends lie more than 180° of longitude apart; so is a box across it (`files --bbox` with west east of east).

The cutter refuses (and writes nothing in the region's names): a source of the old 1/80° format, one whose checksums are wrong (the header's, a square's index, a kept cell's), one whose lookup version is not the vendored `lookups.dat`'s or whose minor version is newer than its, sources of differing minor versions, a file given twice. A phone could not read what it would publish. And a source whose elevation type (the trailer's last byte) is not 1: type 1 is BRouter's 1-arc-second terrain, made from Sonny's LiDAR models (CC BY 4.0); type 3 is CGIAR's SRTM, which may not be passed on without CIAT's written permission. The refusal names the file.

## The commands

The cutter runs anywhere, with no network, through a Gradle task of `:route` (not of `:packer`, which would put `:route` on the class path that `:app` and `:mapcorecheck` resolve):

```
./gradlew -q :route:routingCells --args="files --poly netherlands.poly"
./gradlew -q :route:routingCells --args="cut --region netherlands --poly netherlands.poly --out out --summary netherlands.cells.json E0_N50.rd5 E5_N50.rd5"
```

`files` prints the 5° files the cut reads (with `--poly`: those holding a cell the outline meets) or a box touches (`--bbox west,south,east,north`, its edges included), one a line, so that a workflow needs no geometry in shell. `cut` writes the two files (through `.part` files and a rename; a refusal halfway leaves neither, nor its `.part`) and a summary as JSON (best outside the folder, which holds the region's files alone): the cells listed, with data, and seen in the sources; the bytes; the largest cell; each source's name, size, creation time and versions; the files `absent`. Paths are taken from `app/android`. It exits 1 on a refusal, 64 on wrong arguments.

## In the reader

The vendored BRouter asks a `CellSource` (`btools.mapaccess.CellSource`, Atlas's file) through hooks between `ATLAS` comments in `NodesCache`, `OsmFile`, `RoutingContext` and `RoutingEngine` (`brouter/build.gradle.kts` lists them). The source comes in with the route (`RoutingContext.cellSource`, not a static: tests share a JVM, and a route reads the store it was given). `NodesCache.fileForSegment` asks it for a square only when neither segment folder has the square's 5° file. A square's cell comes back as `OsmFile.getDataInputForSubIdx` gives it: its size, the bytes in the buffer when they fit; `0` empty; `NOT_LISTED` a border (`getSegmentFor` gives null); a `CellMissingException` stops the search, and the route's `CellSession` keeps the cell, so that `BRouterEngine` knows afterwards which cells it lacked without reading BRouter's message. A cell not listed is kept by BRouter as nothing (`createMicroCache` gives null, and nothing is cached), so the search asks again each time it comes to that cell: the store answers it from the index in memory, reading no file, and a fetch of cells would fetch nothing for it (`CellHooksTest.aCellNotListedAskedAgainReadsNoFile`).

`AreaReader` opens 5° files itself, in BRouter's round-trip mode only (`RoutingEngine` lines 231 to 237 and 676: for any waypoint of type `WAYPOINT_TYPE_ROUNDTRIP`, through an engine of its own that has no cell source), which Atlas does not use: its round walks are `RoundWalks.kt`, and nothing in `:route` or `:app` sets that type. It is left as it is.

Where two regions list one cell (a border, once a second country is out), the region whose square's source is newer answers; between two equally new, the region whose id comes first.

## Measured

On the files of 17 Nov 2026 (`E0_N50.rd5`, `E5_N50.rd5`, 262.6 MB) and Geofabrik's outline of the Netherlands (`CellsRealTest`, with the data given as its comment says):

- the cut lists 8,042 cells of 41,984 in the two files; 5,688 of them hold data, 60,143,262 bytes; the index is 34,667 bytes; it takes under a second;
- it holds every cell of the Architect's cut (5,682 cells, 60,110,499 bytes), byte for byte, and 6 more (32,763 bytes): each a corner the outline clips by less than his sampling's step of a quarter cell;
- the 31 routes in `atlas-walk`, `trekking` and `car-vario` give the same track and cost from the cell store as from his cut files, in all 93; where his cut differs from the whole files (11 of the 93, the same 11 as in his own results), the store differs the same way.

The rest is in `~/atlas/home/notes/routecells/report-1.md`.
