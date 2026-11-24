package app.atlas.route.cells

import app.atlas.geo.LatLon
import app.atlas.route.cells.CellCutTest.Companion.EAST
import app.atlas.route.cells.CellCutTest.Companion.INSIDE_EAST
import app.atlas.route.cells.CellCutTest.Companion.INSIDE_WEST
import app.atlas.route.cells.CellCutTest.Companion.LAT
import app.atlas.route.cells.CellCutTest.Companion.OUTLINE
import app.atlas.route.cells.CellCutTest.Companion.SQ_WEST
import app.atlas.route.cells.CellCutTest.Companion.WEST
import app.atlas.route.cells.CellCutTest.Companion.WEST_CELLS
import btools.mapaccess.CellSource
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.File
import java.io.RandomAccessFile

/** The phone's cell store, reading a folder of regions' files: what it answers, and what it never answers. */
class CellStoreTest {
    @get:Rule val tmp = TemporaryFolder()

    private val full = INSIDE_WEST.first { it % 2 == 0 }
    private val fullSize = 40 + full % 97
    private val empty = INSIDE_WEST.first { it % 2 == 1 }

    private fun store(): Pair<File, CellStore> {
        val out = tmp.newFolder("cells")
        CellCutTest.cutPair(tmp.newFolder("src"), out)
        return out to CellStore.open(out)
    }

    @Test
    fun aListedCellNotOnThePhoneFailsTheRouteAndIsNeverReadAsEmpty() {
        val (dir, store) = store()
        store.close()
        // the index is here, the cells are not: a short .routing, and none at all
        val routing = File(dir, "testland.routing")
        RandomAccessFile(routing, "rw").use { it.setLength(0) }
        CellStore.open(dir).use { s ->
            val session = s.session()
            val west = session.square(WEST, LAT)!!
            assertEquals("an empty cell needs no bytes", 0, west.read(empty, ByteArray(256)))
            try {
                west.read(full, ByteArray(256))
                fail("a listed cell that is not here was read")
            } catch (e: CellSource.CellMissingException) {
                assertTrue(e.message!!, e.message!!.contains("not on the phone"))
            }
            assertEquals(setOf(CellKey("testland", WEST, LAT, full)), session.missing)
            assertTrue("another route's session knows nothing of it", s.session().missing.isEmpty())
        }
        routing.delete()
        CellStore.open(dir).use { s ->
            val session = s.session()
            try {
                session.square(WEST, LAT)!!.read(full, ByteArray(256))
                fail("a listed cell without its file was read")
            } catch (e: CellSource.CellMissingException) {
            }
            assertEquals(1, session.missing.size)
        }
    }

    @Test
    fun aCellWhoseChecksumIsWrongOnArrivalFailsTheRoute() {
        val (dir, store) = store()
        val sq = store.regions.single().index.squares.first { it.lonDegree == WEST }
        store.close()
        val routing = File(dir, "testland.routing")
        RandomAccessFile(routing, "rw").use { f ->
            val at = sq.offset + sq.start(full) + 9
            f.seek(at)
            val b = f.read()
            f.seek(at)
            f.write(b xor 0x10)
        }
        CellStore.open(dir).use { s ->
            val session = s.session()
            try {
                session.square(WEST, LAT)!!.read(full, ByteArray(256))
                fail("a damaged cell was taken in")
            } catch (e: CellSource.CellMissingException) {
                assertTrue(e.message!!, e.message!!.contains("wrong checksum"))
            }
            assertEquals(setOf(CellKey("testland", WEST, LAT, full)), session.missing)
            // the cell next to it is whole
            val other = INSIDE_WEST.filter { it % 2 == 0 }.first { it != full }
            assertEquals(40 + other % 97, session.square(WEST, LAT)!!.read(other, ByteArray(256)))
        }
    }

    @Test
    fun everyCellOfASquareIsCheckedOnArrivalNotOnlyItsFirst() {
        val (dir, store) = store()
        val sq = store.regions.single().index.squares.first { it.lonDegree == WEST }
        store.close()
        // two cells of one square: the first whole, the second damaged
        val (good, bad) = INSIDE_WEST.filter { it % 2 == 0 }.sorted().take(2)
        RandomAccessFile(File(dir, "testland.routing"), "rw").use { f ->
            val at = sq.offset + sq.start(bad) + 9
            f.seek(at)
            val b = f.read()
            f.seek(at)
            f.write(b xor 0x10)
        }
        CellStore.open(dir).use { s ->
            val session = s.session()
            val west = session.square(WEST, LAT)!!
            assertEquals(40 + good % 97, west.read(good, ByteArray(256)))
            try {
                west.read(bad, ByteArray(256))
                fail("a damaged cell was taken in after a whole one of its square")
            } catch (e: CellSource.CellMissingException) {
                assertTrue(e.message!!, e.message!!.contains("wrong checksum"))
            }
            assertEquals(setOf(CellKey("testland", WEST, LAT, bad)), session.missing)
        }
    }

    @Test
    fun aRegionIsReadOnlyOfTheVendoredLookupVersionAndAMinorNoNewer() {
        // regions cut as another BRouter would have cut them: each side of each of the two checks
        fun region(id: String, lookup: Int, minor: Int): File {
            val out = tmp.newFolder()
            CellCutter.cut(CellCutTest.sources(tmp.newFolder(), lookup, minor), OUTLINE, id, out, LookupVersion(lookup, minor))
            return out
        }
        for ((dir, why) in listOf(
            region("oldland", 10, 2) to "lookup version 10",
            region("newland", 12, 2) to "lookup version 12",
            region("minorland", 11, 3) to "minor version 3, newer",
        )) {
            CellStore.open(dir).use { s ->
                assertTrue(s.regions.isEmpty())
                val id = s.refused.keys.single()
                assertTrue(s.refused.getValue(id), s.refused.getValue(id).contains(why))
                assertNull(s.session().square(WEST, LAT))
                assertFalse(s.lists(LatLon(50.35, 4.97)))
            }
        }
        for ((dir, minor) in listOf(region("olderminor", 11, 1) to 1, region("sameland", 11, 2) to 2)) {
            CellStore.open(dir).use { s ->
                assertEquals(emptyMap<String, String>(), s.refused)
                assertEquals(minor, s.regions.single().index.minorVersion)
                assertTrue(s.lists(LatLon(50.35, 4.97)))
            }
        }
    }

    @Test
    fun aClosedStoreStaysClosedAndAnInterruptedReadDoesNotBreakTheRegion() {
        val (_, store) = store()
        assertEquals(fullSize, store.session().square(WEST, LAT)!!.read(full, ByteArray(256)))
        // an interrupt closes the channel under a read: that read fails for its cell, the next opens the file again
        val interrupted = store.session()
        Thread.currentThread().interrupt()
        try {
            interrupted.square(WEST, LAT)!!.read(full, ByteArray(256))
            fail("an interrupted read gave bytes")
        } catch (e: CellSource.CellMissingException) {
            assertTrue(e.message!!, e.message!!.contains("could not be read"))
        } finally {
            Thread.interrupted()
        }
        assertEquals(setOf(CellKey("testland", WEST, LAT, full)), interrupted.missing)
        assertEquals(fullSize, store.session().square(WEST, LAT)!!.read(full, ByteArray(256)))
        // closed: a read after it fails for its cell, and does not open the file again
        store.close()
        val after = store.session()
        try {
            after.square(WEST, LAT)!!.read(full, ByteArray(256))
            fail("a closed store read a cell")
        } catch (e: CellSource.CellMissingException) {
            assertTrue(e.message!!, e.message!!.contains("the cell store is closed"))
        }
        assertEquals(setOf(CellKey("testland", WEST, LAT, full)), after.missing)
    }

    @Test
    fun aSmallBufferGetsTheSizeAndABiggerOneTheBytes() {
        val (_, store) = store()
        store.use { s ->
            val west = s.session().square(WEST, LAT)!!
            val small = ByteArray(8)
            assertEquals(fullSize, west.read(full, small))
            assertArrayEquals("untouched", ByteArray(8), small)
            val big = ByteArray(fullSize)
            assertEquals(fullSize, west.read(full, big))
            assertArrayEquals(TestRd5.cell(TestRd5.tagOf("E0_N50.rd5", SQ_WEST), full, fullSize), big)
        }
    }

    @Test
    fun theStoreListsAPointWhereSomeRegionListsItsCell() {
        val (_, store) = store()
        store.use { s ->
            assertTrue(s.lists(LatLon(50.35, 4.97)))
            assertTrue(s.lists(LatLon(50.35, 5.01)))
            assertFalse(s.lists(LatLon(50.35, 4.92)))
            assertFalse(s.lists(LatLon(50.5, 5.0)))
            assertFalse(s.lists(LatLon(52.0, 13.0)))
        }
    }

    @Test
    fun theLastCellOfTheRoutingIsRead() {
        val (dir, store) = store()
        store.use { s ->
            // the east square comes last, and its last listed cell with bytes is 12 * 32 + 1 (the reader's fault 5)
            val last = 12 * 32 + 1
            val sq = s.regions.single().index.squares.last()
            assertEquals(EAST, sq.lonDegree)
            assertEquals(File(dir, "testland.routing").length(), sq.offset + sq.start(last) + sq.size(last))
            assertEquals(200 + last, s.session().square(EAST, LAT)!!.read(last, ByteArray(1024)))
        }
    }

    /** A region over the west column (lon 4.95 to 4.99, lat 50.30 to 50.35), from its own E0_N50 of [created], its cells [tagged]. */
    private fun westRegion(dir: File, id: String, created: Long, tagged: Int) {
        val cells = mapOf(SQ_WEST to ((9..11).flatMap { r -> listOf(r * 32 + 30, r * 32 + 31) }.associateWith { 300 + it % 50 }))
        val file = TestRd5.write(tmp.newFolder(), "E0_N50.rd5", cells, created = created, tag = { t, s -> tagged + t * 7 + s % 3 })
        val outline = Outline.parsePoly("w\n1\n 4.95 50.30\n 4.99 50.30\n 4.99 50.35\n 4.95 50.35\nEND\nEND\n")
        CellCutter.cut(listOf(file), outline, id, dir)
    }

    @Test
    fun theNewerRegionAnswersWhateverItsNameAndEquallyNewOnesByName() {
        val both = 9 * 32 + 30
        val buf = ByteArray(1024)
        // zuiderland is newer and comes after testland in the alphabet (the reader's fault 6 let the alphabet decide)
        val dir = tmp.newFolder("cells")
        CellCutTest.cutPair(tmp.newFolder("src"), dir)
        westRegion(dir, "zuiderland", TestRd5.CREATED + 2 * 86_400_000L, 9_000)
        CellStore.open(dir).use { s ->
            assertEquals(listOf("testland", "zuiderland"), s.regions.map { it.id })
            assertEquals(300 + both % 50, s.session().square(WEST, LAT)!!.read(both, buf))
            assertArrayEquals(TestRd5.cell(9_000 + SQ_WEST * 7 + both % 3, both, 300 + both % 50), buf.copyOf(300 + both % 50))
        }
        // two equally new: the region whose id comes first
        val tie = tmp.newFolder("tie")
        westRegion(tie, "westland", TestRd5.CREATED, 7_000)
        westRegion(tie, "eastland", TestRd5.CREATED, 8_000)
        CellStore.open(tie).use { s ->
            assertEquals(300 + both % 50, s.session().square(WEST, LAT)!!.read(both, buf))
            assertArrayEquals(TestRd5.cell(8_000 + SQ_WEST * 7 + both % 3, both, 300 + both % 50), buf.copyOf(300 + both % 50))
        }
    }

    @Test
    fun whereTwoRegionsListOneCellTheNewerSourceAnswersAndANotListedCellIsNeverEmpty() {
        val dir = tmp.newFolder("cells")
        CellCutTest.cutPair(tmp.newFolder("src"), dir) // testland: created 17 Nov
        // newerland: its own 5° file, two days newer, other bytes, an outline over the west column only
        // (lon 4.95 to 4.99, lat 50.30 to 50.35: cells 30 and 31 of rows 9 to 11)
        val src = tmp.newFolder("src2")
        val newerCells = mapOf(SQ_WEST to ((9..11).flatMap { r -> listOf(r * 32 + 30, r * 32 + 31) }.associateWith { 300 + it % 50 }))
        val newer = TestRd5.write(src, "E0_N50.rd5", newerCells, created = TestRd5.CREATED + 2 * 86_400_000L, tag = { t, s -> 9_000 + t * 7 + s % 3 })
        val outline = Outline.parsePoly("n\n1\n 4.95 50.30\n 4.99 50.30\n 4.99 50.35\n 4.95 50.35\nEND\nEND\n")
        CellCutter.cut(listOf(newer), outline, "newerland", dir)

        CellStore.open(dir).use { s ->
            assertEquals(listOf("newerland", "testland"), s.regions.map { it.id })
            val west = s.session().square(WEST, LAT)!!
            val buf = ByteArray(1024)
            // both list 9 * 32 + 30: the newer's bytes
            val both = 9 * 32 + 30
            assertEquals(300 + both % 50, west.read(both, buf))
            assertArrayEquals(TestRd5.cell(9_000 + SQ_WEST * 7 + both % 3, both, 300 + both % 50), buf.copyOf(300 + both % 50))
            // both list 9 * 32 + 31, the older as empty: the newer's bytes
            assertEquals(300 + (9 * 32 + 31) % 50, west.read(9 * 32 + 31, buf))
            // only the older lists row 12: its answer, not the newer's "not listed" read as empty
            val olderOnly = 12 * 32 + 30
            assertEquals(WEST_CELLS.getValue(SQ_WEST).getValue(olderOnly), west.read(olderOnly, buf))
            assertArrayEquals(TestRd5.cell(TestRd5.tagOf("E0_N50.rd5", SQ_WEST), olderOnly, 40 + olderOnly % 97), buf.copyOf(40 + olderOnly % 97))
            assertEquals(0, west.read(12 * 32 + 31, buf))
            // the east square only the older has
            assertEquals(0, s.session().square(EAST, LAT)!!.read(10 * 32 + 1, buf))
            assertEquals(CellSource.NOT_LISTED, west.read(0, buf))
            assertTrue(INSIDE_EAST.isNotEmpty())
        }
    }
}
