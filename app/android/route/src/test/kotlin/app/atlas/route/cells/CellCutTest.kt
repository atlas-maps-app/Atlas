package app.atlas.route.cells

import btools.mapaccess.CellSource
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.File
import java.io.IOException

/** The cutter and the index, on 5° files written by hand (TestRd5): the cut read back cell by cell. */
class CellCutTest {
    @get:Rule val tmp = TemporaryFolder()

    companion object {
        /** BRouter's degrees of the two squares the outline below crosses: lon 4 to 5 and 5 to 6, lat 50 to 51. */
        const val WEST = 184
        const val EAST = 185
        const val LAT = 140

        /** In E0_N50 square 20 (lon 4°), in E5_N50 square 0 (lon 5°). */
        const val SQ_WEST = 20
        const val SQ_EAST = 0

        fun sub(i: Int, j: Int) = (j % 32) * 32 + i % 32

        /** The outline: lon 4.95 to 5.05, lat 50.30 to 50.40, i.e. cells 5918 to 5921 by 4489 to 4492. */
        val OUTLINE: Outline = Outline.parsePoly(
            """
            test
            1
               4.95 50.30
               5.05 50.30
               5.05 50.40
               4.95 50.40
               4.95 50.30
            END
            END
            """.trimIndent()
        )

        /** The cells inside, by square: west 30 and 31 of rows 9 to 12, east 0 and 1. */
        val INSIDE_WEST = (9..12).flatMap { r -> listOf(r * 32 + 30, r * 32 + 31) }.toSet()
        val INSIDE_EAST = (9..12).flatMap { r -> listOf(r * 32 + 0, r * 32 + 1) }.toSet()

        /** Sizes: inside some full, some empty; outside full ones too, which the cut must not take. */
        val WEST_CELLS = mapOf(SQ_WEST to (INSIDE_WEST.filter { it % 2 == 0 }.associateWith { 40 + it % 97 } +
            mapOf(9 * 32 + 29 to 64, 8 * 32 + 30 to 80, 0 to 100, 1023 to 120)))
        val EAST_CELLS = mapOf(SQ_EAST to (INSIDE_EAST.filter { it != 10 * 32 + 1 }.associateWith { 200 + it } +
            mapOf(9 * 32 + 2 to 64, 13 * 32 + 0 to 72)))

        /** The hand-written pair of 5° files in [dir]. */
        fun sources(dir: File, lookup: Int = 11, minor: Int = 2): List<File> = listOf(
            TestRd5.write(dir, "E0_N50.rd5", WEST_CELLS, lookup = lookup, minor = minor),
            TestRd5.write(dir, "E5_N50.rd5", EAST_CELLS, lookup = lookup, minor = minor),
        )

        /** Cuts the pair into [out]: the region "testland". */
        fun cutPair(src: File, out: File): CellCutter.Summary = CellCutter.cut(sources(src), OUTLINE, "testland", out)
    }

    @Test
    fun theVendoredLookupVersionIsReadFromLookupsDat() {
        val text = javaClass.getResourceAsStream("/brouter/profiles2/lookups.dat")!!.readBytes().toString(Charsets.UTF_8)
        assertEquals(LookupVersion.parse(text), LookupVersion.vendored)
        assertEquals(11, LookupVersion.vendored.version)
        assertEquals(2, LookupVersion.vendored.minor)
    }

    @Test
    fun aCutReadsBackCellByCellWithNotListedAndEmptyToldApart() {
        val out = tmp.newFolder("out")
        val s = cutPair(tmp.newFolder("src"), out)
        assertEquals(16, s.cellsListed)
        assertEquals(4 + 7, s.cellsListedWithData)
        assertEquals(2, s.squares)
        assertEquals(emptyList<String>(), s.absent)
        assertEquals(listOf("E0_N50.rd5", "E5_N50.rd5"), s.sources.map { it.name })
        assertEquals(s.routingBytes, File(out, "testland.routing").length())
        assertEquals(s.indexBytes, File(out, "testland.routing.idx").length())

        val idx = CellIndex.read(File(out, "testland.routing.idx").readBytes())
        assertEquals("testland", idx.region)
        assertEquals(11, idx.lookupVersion)
        assertEquals(2, idx.minorVersion)
        assertEquals(listOf(TestRd5.CREATED, TestRd5.CREATED), idx.sources.map { it.creationTime })
        assertEquals(listOf(1.toByte(), 1.toByte()), idx.sources.map { it.elevationType })
        // the .routing's order: latitude, then longitude, so the west square first
        assertEquals(listOf(WEST to LAT, EAST to LAT), idx.squares.map { it.lonDegree to it.latDegree })
        assertEquals(listOf(0, 1), idx.squares.map { it.source })

        val routing = File(out, "testland.routing").readBytes()
        for ((sq, inside, cells, name) in listOf(
            Quad(idx.squares[0], INSIDE_WEST, WEST_CELLS.getValue(SQ_WEST), SQ_WEST to "E0_N50.rd5"),
            Quad(idx.squares[1], INSIDE_EAST, EAST_CELLS.getValue(SQ_EAST), SQ_EAST to "E5_N50.rd5"),
        )) {
            for (subIdx in 0 until 1024) {
                assertEquals("listed $subIdx", subIdx in inside, sq.listed(subIdx))
                if (subIdx !in inside) {
                    assertEquals(0, sq.size(subIdx))
                    continue
                }
                val size = cells[subIdx] ?: 0
                assertEquals("size of $subIdx", size, sq.size(subIdx))
                val got = routing.copyOfRange((sq.offset + sq.start(subIdx)).toInt(), (sq.offset + sq.start(subIdx) + size).toInt())
                assertArrayEquals("bytes of $subIdx", TestRd5.cell(TestRd5.tagOf(name.second, name.first), subIdx, size), got)
            }
        }

        // the same through the store, as BRouter asks it
        CellStore.open(out).use { store ->
            assertEquals(emptyMap<String, String>(), store.refused)
            val session = store.session()
            val buf = ByteArray(4096)
            val west = session.square(WEST, LAT)!!
            val east = session.square(EAST, LAT)!!
            assertNull(session.square(WEST, LAT + 1))
            assertNull(session.square(EAST + 1, LAT))
            val full = INSIDE_WEST.first { it % 2 == 0 }
            val empty = INSIDE_WEST.first { it % 2 == 1 }
            assertEquals(40 + full % 97, west.read(full, buf))
            assertArrayEquals(TestRd5.cell(TestRd5.tagOf("E0_N50.rd5", SQ_WEST), full, 40 + full % 97), buf.copyOf(40 + full % 97))
            assertEquals("listed and empty", 0, west.read(empty, buf))
            assertEquals("full in the source, not listed", CellSource.NOT_LISTED, west.read(9 * 32 + 29, buf))
            assertEquals("not listed", CellSource.NOT_LISTED, west.read(0, buf))
            assertEquals(0, east.read(10 * 32 + 1, buf))
            assertEquals(200 + 9 * 32, east.read(9 * 32, buf))
            assertEquals(CellSource.NOT_LISTED, east.read(13 * 32, buf))
            assertEquals(1.toByte(), east.elevationType())
            assertTrue(session.missing.isEmpty())
        }
    }

    private data class Quad(val sq: CellSquare, val inside: Set<Int>, val cells: Map<Int, Int>, val name: Pair<Int, String>)

    @Test
    fun aSquareInNoGivenFileIsNotListedAndNamed() {
        val src = tmp.newFolder("src")
        val out = tmp.newFolder("out")
        val s = CellCutter.cut(listOf(TestRd5.write(src, "E0_N50.rd5", WEST_CELLS)), OUTLINE, "testland", out)
        assertEquals(listOf("E5_N50.rd5"), s.absent)
        assertEquals(8, s.cellsListed)
        CellStore.open(out).use { assertNull(it.session().square(EAST, LAT)) }
    }

    @Test
    fun aListedCellOfAnEmptySquareIsListedEmpty() {
        val src = tmp.newFolder("src")
        val out = tmp.newFolder("out")
        // E5_N50 has no bytes in square 0: the sea, known to hold no way
        val files = listOf(TestRd5.write(src, "E0_N50.rd5", WEST_CELLS), TestRd5.write(src, "E5_N50.rd5", mapOf(3 to mapOf(5 to 40))))
        val s = CellCutter.cut(files, OUTLINE, "testland", out)
        assertEquals(16, s.cellsListed)
        CellStore.open(out).use { store ->
            val east = store.session().square(EAST, LAT)!!
            for (c in INSIDE_EAST) assertEquals(0, east.read(c, ByteArray(64)))
        }
    }

    @Test
    fun theCutterRefusesTheOldFormat() {
        val src = tmp.newFolder("src")
        val old = TestRd5.write(src, "E0_N50.rd5", WEST_CELLS, oldFormat = true)
        refused("old 1/80° format") { CellCutter.cut(listOf(old), OUTLINE, "testland", tmp.newFolder("out")) }
    }

    @Test
    fun theCutterRefusesAnotherLookupVersionThanTheVendoredOneAndANewerMinor() {
        fun cut(lookup: Int, minor: Int) = CellCutter.cut(sources(tmp.newFolder(), lookup, minor), OUTLINE, "testland", tmp.newFolder())
        // the vendored lookups.dat is 11, minor 2: each side of each
        refused("E0_N50.rd5: lookup version 10") { cut(10, 2) }
        refused("E0_N50.rd5: lookup version 12") { cut(12, 2) }
        refused("E0_N50.rd5: minor version 3, newer") { cut(11, 3) }
        assertEquals(1, CellIndex.read(cut(11, 1).index.readBytes()).minorVersion)
        assertEquals(2, CellIndex.read(cut(11, 2).index.readBytes()).minorVersion)
    }

    @Test
    fun theCutterRefusesATerrainOtherThanType1AndNamesTheFile() {
        val src = tmp.newFolder("src")
        val files = listOf(
            TestRd5.write(src, "E0_N50.rd5", WEST_CELLS),
            TestRd5.write(src, "E5_N50.rd5", EAST_CELLS, elevationType = 3),
        )
        val out = tmp.newFolder("out")
        refused("E5_N50.rd5: elevation type 3, not 1") { CellCutter.cut(files, OUTLINE, "testland", out) }
        refused("may not be") { CellCutter.cut(files, OUTLINE, "testland", out) }
        assertEquals("nothing written", emptyList<String>(), out.list()!!.toList())
        // and the files of today, type 1, are cut
        assertEquals(listOf(1.toByte(), 1.toByte()), cutPair(tmp.newFolder("src1"), tmp.newFolder("out1")).sources.map { it.elevationType })
    }

    @Test
    fun aSourceWithoutItsElevationByteReadsAsType3AndIsRefused() {
        // as BRouter's PhysicalFile reads such a file: type 3 (the reader's fault 10 read it as 1)
        val src = tmp.newFolder("src")
        val files = listOf(TestRd5.write(src, "E0_N50.rd5", WEST_CELLS, elevationType = null))
        refused("E0_N50.rd5: elevation type 3, not 1") { CellCutter.cut(files, OUTLINE, "testland", tmp.newFolder("out")) }
    }

    @Test
    fun theTopRowOfSquaresOfA5DegreeFileIsCutAsTheOthers() {
        // lat 54 to 55 is E5_N50's top row, square 4 (lonMod5 0, latMod5 4); the reader's fault 4 left it out
        val src = tmp.newFolder("src")
        val out = tmp.newFolder("out")
        val outline = Outline.parsePoly("top\n1\n 5.01 54.30\n 5.04 54.30\n 5.04 54.40\n 5.01 54.40\nEND\nEND\n")
        val s = CellCutter.cut(listOf(TestRd5.write(src, "E5_N50.rd5", mapOf(4 to mapOf(sub(0, 10) to 50)))), outline, "toprow", out)
        assertEquals(emptyList<String>(), s.absent)
        assertEquals(1, s.squares)
        assertEquals(8, s.cellsListed)
        assertEquals(1, s.cellsListedWithData)
        CellStore.open(out).use { store ->
            assertEquals(50, store.session().square(185, 144)!!.read(sub(0, 10), ByteArray(64)))
        }
    }

    @Test
    fun theRoutingHoldsItsSquaresByLatitudeThenLongitude() {
        // four squares, two by two: lon 4.95 to 5.05, lat 50.95 to 51.05, a cell with bytes in each
        val src = tmp.newFolder("src")
        val out = tmp.newFolder("out")
        val files = listOf(
            TestRd5.write(src, "E0_N50.rd5", mapOf(20 to mapOf(sub(31, 31) to 40), 21 to mapOf(sub(31, 0) to 60))),
            TestRd5.write(src, "E5_N50.rd5", mapOf(0 to mapOf(sub(0, 31) to 50), 1 to mapOf(sub(0, 0) to 70))),
        )
        val outline = Outline.parsePoly("four\n1\n 4.95 50.95\n 5.05 50.95\n 5.05 51.05\n 4.95 51.05\nEND\nEND\n")
        CellCutter.cut(files, outline, "fourland", out)
        val idx = CellIndex.read(File(out, "fourland.routing.idx").readBytes())
        // CELLS.md: squares in order of latDegree, then lonDegree (the reader's fault 9 swapped them)
        assertEquals(listOf(WEST to LAT, EAST to LAT, WEST to LAT + 1, EAST to LAT + 1), idx.squares.map { it.lonDegree to it.latDegree })
        assertEquals(listOf(0L, 40L, 90L, 150L), idx.squares.map { it.offset })
        val routing = File(out, "fourland.routing").readBytes()
        assertEquals(220, routing.size)
        assertArrayEquals(TestRd5.cell(TestRd5.tagOf("E5_N50.rd5", 0), sub(0, 31), 50), routing.copyOfRange(40, 90))
    }

    @Test
    fun theCutterRefusesACellWithAWrongChecksum() {
        val src = tmp.newFolder("src")
        val bad = INSIDE_WEST.first { it % 2 == 0 }
        val files = listOf(
            TestRd5.write(src, "E0_N50.rd5", WEST_CELLS, damage = { t, s, b -> if (t == SQ_WEST && s == bad) b[5] = (b[5] + 1).toByte() }),
        )
        val out = tmp.newFolder("out")
        refused("wrong checksum") { CellCutter.cut(files, OUTLINE, "testland", out) }
        // refused halfway through the .routing: nothing left in the region's names, not its .part either
        assertEquals("nothing written", emptyList<String>(), out.list()!!.toList())
    }

    @Test
    fun theCutterRefusesADamagedHeaderAndTwoFilesOfOneName() {
        val src = tmp.newFolder("src")
        val f = TestRd5.write(src, "E0_N50.rd5", WEST_CELLS)
        val bytes = f.readBytes()
        bytes[3 * 8] = (bytes[3 * 8] + 1).toByte() // square 3's version: only the header's checksum tells
        val damaged = File(tmp.newFolder("d"), "E0_N50.rd5").also { it.writeBytes(bytes) }
        refused("checksum") { CellCutter.cut(listOf(damaged), OUTLINE, "testland", tmp.newFolder("out1")) }
        refused("given twice") { CellCutter.cut(listOf(f, f), OUTLINE, "testland", tmp.newFolder("out2")) }
    }

    private fun refused(why: String, block: () -> Unit) {
        try {
            block()
            fail("expected a refusal: $why")
        } catch (e: IOException) {
            assertTrue("${e.message} should say $why", e.message!!.contains(why))
        }
    }

    @Test
    fun theIndexRoundTripsAndAnotherFormatIsNoData() {
        val out = tmp.newFolder("out")
        cutPair(tmp.newFolder("src"), out)
        val bytes = File(out, "testland.routing.idx").readBytes()
        val idx = CellIndex.read(bytes)
        assertArrayEquals(bytes, idx.write())
        assertTrue("under 200 KB for a country, a few KB here", bytes.size < 2_000)

        val format2 = bytes.copyOf().also { it[7] = 2 }
        try { CellIndex.read(format2); fail() } catch (e: CellFormatException) { assertTrue(e.message!!.contains("format 2")) }
        val damaged = bytes.copyOf().also { it[30] = (it[30] + 1).toByte() }
        try { CellIndex.read(damaged); fail() } catch (e: CellFormatException) { assertTrue(e.message!!.contains("checksum")) }
        // and in a folder, the store passes over it and names it
        File(out, "testland.routing.idx").writeBytes(format2)
        CellStore.open(out).use { store ->
            assertTrue(store.regions.isEmpty())
            assertTrue(store.refused.getValue("testland").contains("format 2"))
            assertNull(store.session().square(WEST, LAT))
        }
    }

    // ---- the outline

    private fun cellOutline(vararg uv: Double): Outline {
        // from cell units (u = (lon + 180) * 32, v = (lat + 90) * 32) to degrees
        val ring = DoubleArray(uv.size) { k -> if (k % 2 == 0) uv[k] / 32.0 - 180.0 else uv[k] / 32.0 - 90.0 }
        return Outline(listOf(ring))
    }

    private fun cellsOf(o: Outline): Set<Pair<Int, Int>> = o.cells().flatMap { (key, bits) ->
        val lon = Outline.lonDegreeOf(key)
        val lat = Outline.latDegreeOf(key)
        bits.stream().toArray().map { s -> (lon * 32 + s % 32) to (lat * 32 + s / 32) }
    }.toSet()

    @Test
    fun aCellTheOutlineClipsAtACornerIsKept() {
        val i = 5920.0
        val j = 4480.0
        // a sliver of a triangle: its edge from (0.96, -0.03) to (1.04, 0.05) crosses cell (0, 0) for 0.014 of a cell,
        // between two points a sampling of four a cell's width along the segment would take
        val o = cellOutline(i + 0.96, j - 0.03, i + 1.04, j + 0.05, i + 1.04, j - 0.03)
        assertEquals(setOf(5920 to 4479, 5921 to 4479, 5921 to 4480, 5920 to 4480), cellsOf(o))
    }

    @Test
    fun cellsInsideAreKeptByTheirCentreAndNoneOutside() {
        val i = 5920.0
        val j = 4480.0
        val o = cellOutline(i + 0.2, j + 0.2, i + 9.8, j + 0.2, i + 9.8, j + 9.8, i + 0.2, j + 9.8)
        val cells = cellsOf(o)
        assertEquals(100, cells.size)
        assertTrue(5925 to 4485 in cells) // no edge near it
        assertFalse(5930 to 4485 in cells)
        assertFalse(5919 to 4485 in cells)
        // a hole: the cells whose centres lie in it and that no edge meets are not kept
        val withHole = Outline(o.rings, holes = cellOutline(i + 3.2, j + 3.2, i + 6.8, j + 3.2, i + 6.8, j + 6.8, i + 3.2, j + 6.8).rings)
        val holed = cellsOf(withHole)
        assertFalse(5925 to 4485 in holed)
        assertTrue(5923 to 4483 in holed) // the hole's edge crosses it
        assertEquals(100 - 4, holed.size) // 5924 and 5925 by 4484 and 4485
    }

    /** A `.poly` section of a box in cell units, named [name] (`!` first for a hole). */
    private fun polyBox(name: String, u1: Double, v1: Double, u2: Double, v2: Double): String {
        fun lon(u: Double) = u / 32.0 - 180.0
        fun lat(v: Double) = v / 32.0 - 90.0
        return "$name\n" + listOf(u1 to v1, u2 to v1, u2 to v2, u1 to v2, u1 to v1).joinToString("") { (u, v) -> "   ${lon(u)} ${lat(v)}\n" } + "END\n"
    }

    @Test
    fun anOutlineIsTheUnionOfItsRingsLessTheHolesMarkedWithABang() {
        val i = 5920.0
        val j = 4480.0
        // two rings that overlap (cells 5920 to 5929, and 5925 to 5934, by rows 4480 to 4489), and a hole in the first
        // (5921.2 to 5923.8 by 4482.2 to 4487.8), as Geofabrik writes one: its section's name begins with "!"
        val o = Outline.parsePoly(
            "twoland\n" + polyBox("1", i + 0.2, j + 0.2, i + 9.8, j + 9.8) + polyBox("2", i + 5.2, j + 0.2, i + 14.8, j + 9.8) +
                polyBox("!3", i + 1.2, j + 2.2, i + 3.8, j + 7.8) + "END\n"
        )
        assertEquals(2, o.rings.size)
        assertEquals(1, o.holes.size)
        val cells = cellsOf(o)
        // where the rings overlap and no edge is near: inside (even-odd over both rings would have it outside)
        assertTrue(5927 to 4485 in cells)
        // inside the hole, no edge near: outside; the hole's edge keeps the cells it crosses
        assertFalse(5922 to 4485 in cells)
        assertTrue(5921 to 4485 in cells)
        assertTrue(5923 to 4485 in cells)
        // 15 by 10, less the hole's 1 by 4 whose centres lie in it and that no edge meets
        assertEquals(150 - 4, cells.size)
    }

    @Test
    fun anOutlineAcross180IsRefusedWithAMessage() {
        fun refusedOutline(text: String) = try {
            Outline.parsePoly(text)
            fail("an outline across 180° was read")
            ""
        } catch (e: IOException) {
            e.message!!
        }
        // Fiji, as a .poly may write it: the longitude jumps from +179 to -179
        val jump = refusedOutline("fiji\n1\n 179.5 -17.0\n -179.5 -17.0\n -179.5 -16.0\n 179.5 -16.0\nEND\nEND\n")
        assertTrue(jump, jump.contains("crosses 180°"))
        // or past 180, which the grid has no cells for
        val past = refusedOutline("fiji\n1\n 179.5 -17.0\n 180.5 -17.0\n 180.5 -16.0\n 179.5 -16.0\nEND\nEND\n")
        assertTrue(past, past.contains("180.5 -17.0 is off the globe"))
        // and a box across it, in the files' command
        try {
            CellCutter.filesFor(179.0, -17.0, -179.0, -16.0)
            fail("a box across 180° was read")
        } catch (e: IllegalArgumentException) {
            assertTrue(e.message!!, e.message!!.contains("not a box"))
        }
    }

    @Test
    fun theFilesACutReadsAndTheFilesABoxTouches() {
        assertEquals(listOf("E0_N50.rd5", "E5_N50.rd5"), CellCutter.filesFor(OUTLINE))
        assertEquals(listOf("E0_N50.rd5", "E5_N50.rd5"), CellCutter.filesFor(3.3, 50.7, 7.3, 53.6))
        assertEquals(listOf("E0_N50.rd5"), CellCutter.filesFor(1.0, 51.0, 2.0, 52.0))
        assertEquals(listOf("W5_N50.rd5", "W5_N55.rd5", "E0_N50.rd5", "E0_N55.rd5").sorted(), CellCutter.filesFor(-1.0, 54.0, 1.0, 56.0))
        val lines = ArrayList<String>()
        val poly = tmp.newFile("t.poly").also { it.writeText("t\n1\n 4.95 50.3\n 5.05 50.3\n 5.05 50.4\nEND\nEND\n") }
        CellCutter.run(listOf("files", "--poly", poly.path), lines::add)
        assertEquals(listOf("E0_N50.rd5", "E5_N50.rd5"), lines)
        lines.clear()
        CellCutter.run(listOf("files", "--bbox", "1,51,2,52"), lines::add)
        assertEquals(listOf("E0_N50.rd5"), lines)
    }

    @Test
    fun theCommandCutsAndWritesItsSummary() {
        val src = tmp.newFolder("src")
        val files = sources(src)
        val poly = tmp.newFile("t.poly").also { it.writeText("t\n1\n 4.95 50.3\n 5.05 50.3\n 5.05 50.4\n 4.95 50.4\nEND\nEND\n") }
        val out = tmp.newFolder("out")
        val summary = File(out, "cells.json")
        CellCutter.run(listOf("cut", "--region", "testland", "--poly", poly.path, "--out", out.path, "--summary", summary.path) + files.map { it.path })
        val text = summary.readText()
        assertTrue(text, text.contains("\"cellsListed\": 16"))
        assertTrue(text, text.contains("\"created\": \"2026-11-17T02:44:23.754Z\""))
        assertTrue(text, text.contains("\"lookupVersion\": 11"))
        assertNotNull(CellIndex.read(File(out, "testland.routing.idx").readBytes()))
    }
}
