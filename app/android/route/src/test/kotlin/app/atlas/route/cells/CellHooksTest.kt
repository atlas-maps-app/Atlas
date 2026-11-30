package app.atlas.route.cells

import app.atlas.geo.LatLon
import app.atlas.route.BRouterEngine
import app.atlas.route.EngineOutcome
import app.atlas.route.EngineWaypoint
import app.atlas.route.RouteResult
import btools.codec.MicroCache
import btools.expressions.BExpressionContextWay
import btools.expressions.BExpressionMetaData
import btools.mapaccess.CellSource
import btools.mapaccess.MatchedWaypoint
import btools.mapaccess.NodesCache
import btools.router.OsmNodeNamed
import btools.router.RoutingContext
import btools.router.RoutingEngine
import kotlinx.coroutines.runBlocking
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

/**
 * The hooks in the vendored BRouter (`ATLAS` in NodesCache, OsmFile, RoutingContext, RoutingEngine): when the cell
 * source is asked, for which cell, and what its three answers become. A lost hook fails here.
 */
class CellHooksTest {
    @get:Rule val tmp = TemporaryFolder()

    /** A source that answers [answers] by subIdx (an Int, or a Throwable to throw) for every square, and keeps what it was asked. */
    private class Fake(val answers: Map<Int, Any> = emptyMap(), val otherwise: Int = 0) : CellSource {
        val squares = ArrayList<Pair<Int, Int>>()
        val reads = ArrayList<Triple<Int, Int, Int>>()
        override fun square(lonDegree: Int, latDegree: Int): CellSource.Square {
            squares += lonDegree to latDegree
            return object : CellSource.Square {
                override fun name() = "fake $lonDegree $latDegree"
                override fun elevationType(): Byte = 1
                override fun read(subIdx: Int, buffer: ByteArray): Int {
                    reads += Triple(lonDegree, latDegree, subIdx)
                    return when (val a = answers[subIdx] ?: otherwise) {
                        is Throwable -> throw a
                        else -> a as Int
                    }
                }
            }
        }
    }

    private fun lookupsFile(): File {
        val dir = tmp.newFolder("profiles")
        File(dir, "lookups.dat").writeBytes(javaClass.getResourceAsStream("/brouter/profiles2/lookups.dat")!!.readBytes())
        File(dir, "trekking.brf").writeBytes(javaClass.getResourceAsStream("/brouter/profiles2/trekking.brf")!!.readBytes())
        return File(dir, "lookups.dat")
    }

    private fun nodesCache(segments: File, source: CellSource?): NodesCache {
        val meta = BExpressionMetaData()
        val way = BExpressionContextWay(meta)
        meta.readMetaData(lookupsFile())
        return NodesCache(segments, way, false, 64L shl 20, null, false).also { it.cellSource = source }
    }

    private fun ilon(lon: Double) = ((lon + 180.0) * 1e6 + 0.5).toInt()
    private fun ilat(lat: Double) = ((lat + 90.0) * 1e6 + 0.5).toInt()

    @Test
    fun aWholeFileAnswersFirstForEveryCellInItAndTheSourceOnlyWhereNoFileIs() {
        val segments = tmp.newFolder("segments")
        // E5_N50.rd5 on the phone: square 0 (lon 5°, lat 50°) has an index and empty cells, square 1 (lat 51°) no bytes
        TestRd5.write(segments, "E5_N50.rd5", mapOf(0 to emptyMap()))
        val fake = Fake(otherwise = CellSource.NOT_LISTED)
        val nc = nodesCache(segments, fake)
        assertNotNull("the file's empty cell", nc.getSegmentFor(ilon(5.01), ilat(50.35)))
        assertNull("the file's square without data", nc.getSegmentFor(ilon(5.01), ilat(51.35)))
        assertEquals("the source was not asked where a file is", emptyList<Pair<Int, Int>>(), fake.squares)
        // E0_N50 is not on the phone: the source answers
        nc.getSegmentFor(ilon(4.97), ilat(50.35))
        assertEquals(listOf(184 to 140), fake.squares)
    }

    @Test
    fun theSourceIsAskedForTheCellOfThePointInItsOwnSquare() {
        // lon 4.97: lonDegree 184, 0.97 of a degree is cell 31; lat 50.35: latDegree 140, 0.35 is row 11
        // lon 5.001: lonDegree 185, cell 0; lat 50.999: row 31
        val fake = Fake()
        val nc = nodesCache(tmp.newFolder("segments"), fake)
        nc.getSegmentFor(ilon(4.97), ilat(50.35))
        nc.getSegmentFor(ilon(5.001), ilat(50.999))
        nc.getSegmentFor(ilon(4.97), ilat(50.35)) // kept: not asked again
        assertEquals(listOf(184 to 140, 185 to 140), fake.squares)
        assertEquals(listOf(Triple(184, 140, 11 * 32 + 31), Triple(185, 140, 31 * 32 + 0)), fake.reads)
    }

    @Test
    fun aCellNotListedIsABorderAndAListedEmptyCellIsEmptyLand() {
        val notListed = 11 * 32 + 31
        val empty = 11 * 32 + 30
        val nc = nodesCache(tmp.newFolder("segments"), Fake(mapOf(notListed to CellSource.NOT_LISTED, empty to 0)))
        assertNull("not listed: a border, as a missing file", nc.getSegmentFor(ilon(4.97), ilat(50.35)))
        val mc: MicroCache? = nc.getSegmentFor(ilon(4.94), ilat(50.35))
        assertNotNull("listed and empty: an answer", mc)
        assertEquals(0, mc!!.size)
    }

    @Test
    fun aListedCellThatCannotBeHadStopsTheSearch() {
        val nc = nodesCache(tmp.newFolder("segments"), Fake(otherwise = 0, answers = mapOf(11 * 32 + 31 to CellSource.CellMissingException("routing cell x is not on the phone"))))
        try {
            nc.getSegmentFor(ilon(4.97), ilat(50.35))
            fail("a missing cell was read")
        } catch (e: RuntimeException) {
            assertEquals("routing cell x is not on the phone", e.message)
        }
    }

    @Test
    fun aCellSourcesSquareGivesItsElevationTypeToTheRoute() {
        // BRouter's ascent filter asks NodesCache for the type; without the hook's word it would be 3 (the reader's fault 7)
        val fake = object : CellSource {
            override fun square(lonDegree: Int, latDegree: Int): CellSource.Square = object : CellSource.Square {
                override fun name() = "fake"
                override fun elevationType(): Byte = 1
                override fun read(subIdx: Int, buffer: ByteArray): Int = 0
            }
        }
        val nc = nodesCache(tmp.newFolder("segments"), fake)
        nc.getSegmentFor(ilon(4.97), ilat(50.35))
        assertEquals(1, nc.getElevationType(ilon(4.97), ilat(50.35)))
    }

    @Test
    fun theSourceComesInWithTheRoute() {
        val profile = File(lookupsFile().parentFile, "trekking.brf")
        fun run(source: CellSource?): RoutingEngine {
            val rc = RoutingContext().apply {
                localFunction = profile.absolutePath
                cellSource = source
            }
            val wps = listOf(4.97 to 50.35, 4.99 to 50.36).mapIndexed { i, (lon, lat) ->
                OsmNodeNamed().apply {
                    name = if (i == 0) "from" else "to"
                    ilon = ilon(lon); ilat = ilat(lat)
                    wpttype = MatchedWaypoint.WAYPOINT_TYPE_SHAPING
                }
            }
            return RoutingEngine(null, null, tmp.newFolder(), ArrayList(wps), rc).apply { quite = true; doRun(0) }
        }
        val without = run(null)
        assertTrue(without.errorMessage, without.errorMessage.contains("datafile E0_N50.rd5 not found"))
        val fake = Fake()
        val with = run(fake)
        assertTrue("the route asked its source", fake.squares.isNotEmpty())
        assertNotNull(with.errorMessage)
        // the cells answered, all empty: no file is missing, there is only no way to start on
        assertFalse(with.errorMessage, with.errorMessage.contains("not found"))
        assertTrue(with.errorMessage, with.errorMessage.contains("not mapped"))
    }

    // ---- through Atlas's engine, with a store of a hand-written cut

    private fun profileFile(): File = File(lookupsFile().parentFile, "trekking.brf")

    private fun storeOf(cells: Map<Int, Map<Int, Int>>): Pair<File, CellStore> {
        val src = tmp.newFolder()
        val out = tmp.newFolder()
        CellCutter.cut(listOf(TestRd5.write(src, "E0_N50.rd5", cells)), CellCutTest.OUTLINE, "testland", out)
        return out to CellStore.open(out)
    }

    private val from = EngineWaypoint(LatLon(50.33, 4.985))
    private val to = EngineWaypoint(LatLon(50.36, 4.985))

    @Test
    fun aWaypointInAListedCellNeedsNoFile() = runBlocking {
        val (_, store) = storeOf(mapOf(CellCutTest.SQ_WEST to emptyMap()))
        store.use {
            val profile = profileFile()
            val withoutCells = BRouterEngine(tmp.newFolder()).run(profile, emptyMap(), listOf(from, to))
            assertEquals(RouteResult.NoData(listOf("E0_N50.rd5")), (withoutCells as EngineOutcome.Failed).failure)
            val withCells = BRouterEngine(tmp.newFolder(), cells = store).run(profile, emptyMap(), listOf(from, to))
            // every cell is empty land: no way to route on, and no file to offer
            val failure = (withCells as EngineOutcome.Failed).failure
            assertTrue("$failure", failure is RouteResult.NoRoute)
            // a waypoint outside the listed cells still needs its file
            val outside = BRouterEngine(tmp.newFolder(), cells = store).run(profile, emptyMap(), listOf(from, EngineWaypoint(LatLon(50.36, 5.2))))
            assertEquals(RouteResult.NoData(listOf("E5_N50.rd5")), (outside as EngineOutcome.Failed).failure)
        }
    }

    /** A region's bytes that count the reads asked of them. */
    private class CountingBytes(val inner: CellBytes) : CellBytes {
        var reads = 0
        override fun read(offset: Long, buffer: ByteArray, size: Int): Boolean { reads++; return inner.read(offset, buffer, size) }
        override fun close() = inner.close()
    }

    @Test
    fun aCellNotListedAskedAgainReadsNoFile() {
        // the west square is listed; lon 4.90, lat 50.35 (cell 28 of row 11) is outside the cut, so not listed
        val notListed = 11 * 32 + 28
        val full = 10 * 32 + 31
        val (dir, cut) = storeOf(mapOf(CellCutTest.SQ_WEST to mapOf(full to 64)))
        cut.close()
        val bytes = CountingBytes(FileCellBytes(File(dir, "testland.routing")))
        val region = CellRegion("testland", CellIndex.read(File(dir, "testland.routing.idx").readBytes()), bytes)
        CellStore(listOf(region)).use { store ->
            val session = store.session()
            val asked = ArrayList<Int>()
            val source = object : CellSource {
                override fun square(lonDegree: Int, latDegree: Int): CellSource.Square? = session.square(lonDegree, latDegree)?.let { sq ->
                    object : CellSource.Square by sq {
                        override fun read(subIdx: Int, buffer: ByteArray): Int { asked += subIdx; return sq.read(subIdx, buffer) }
                    }
                }
            }
            val nc = nodesCache(tmp.newFolder("segments"), source)
            repeat(3) { assertNull("a border each time", nc.getSegmentFor(ilon(4.90), ilat(50.35))) }
            // BRouter keeps nothing for a border, so it asks again each time it comes to the cell ...
            assertEquals(List(3) { notListed }, asked)
            // ... and the store answers from the index in memory: no byte of a file is read, none is to be fetched
            assertEquals(0, bytes.reads)
            assertTrue(session.missing.isEmpty())
            // a listed cell with bytes is read from the file: the count counts
            assertEquals(64, session.square(CellCutTest.WEST, CellCutTest.LAT)!!.read(full, ByteArray(256)))
            assertEquals(1, bytes.reads)
        }
    }

    @Test
    fun aWaypointInACellNotListedOfAListedSquareStillNeedsItsFile() = runBlocking {
        // lon 4.90 is cell 28 of row 11: in the square the store lists, outside its cut (the reader's fault 3)
        val (_, store) = storeOf(mapOf(CellCutTest.SQ_WEST to emptyMap()))
        store.use {
            val outcome = BRouterEngine(tmp.newFolder(), cells = store).run(profileFile(), emptyMap(), listOf(from, EngineWaypoint(LatLon(50.35, 4.90))))
            assertEquals(RouteResult.NoData(listOf("E0_N50.rd5")), (outcome as EngineOutcome.Failed).failure)
        }
    }

    @Test
    fun aRouteThroughAListedCellNotOnThePhoneFailsForThatCellAndNeverAsNoData() = runBlocking {
        // the start's cell (col 31, row 10) holds bytes; the .routing is not on the phone
        val startCell = 10 * 32 + 31
        val (dir, store) = storeOf(mapOf(CellCutTest.SQ_WEST to mapOf(startCell to 64)))
        store.close()
        File(dir, "testland.routing").delete()
        CellStore.open(dir).use { s ->
            val outcome = BRouterEngine(tmp.newFolder(), cells = s).run(profileFile(), emptyMap(), listOf(from, to))
            val failure = (outcome as EngineOutcome.Failed).failure
            assertEquals(listOf(CellKey("testland", CellCutTest.WEST, CellCutTest.LAT, startCell)), (failure as RouteResult.CellsMissing).cells)
            assertTrue(failure.message, failure.message.contains("testland cell 4.96875,50.31250 is not on the phone"))
        }
    }

    @Test
    fun aStoreThatCannotReadACellEndsTheRouteForThatCellAndNeverAsNoRoute() = runBlocking {
        // an IOException without words, as a closed channel throws one: BRouter alone would pass on its null message
        val startCell = 10 * 32 + 31
        val (dir, cut) = storeOf(mapOf(CellCutTest.SQ_WEST to mapOf(startCell to 64)))
        cut.close()
        val broken = object : CellBytes {
            override fun read(offset: Long, buffer: ByteArray, size: Int): Boolean = throw java.io.IOException()
            override fun close() {}
        }
        val region = CellRegion("testland", CellIndex.read(File(dir, "testland.routing.idx").readBytes()), broken)
        CellStore(listOf(region)).use { s ->
            val outcome = BRouterEngine(tmp.newFolder(), cells = s).run(profileFile(), emptyMap(), listOf(from, to))
            val failure = (outcome as EngineOutcome.Failed).failure
            assertTrue("$failure", failure is RouteResult.CellsMissing)
            assertEquals(listOf(CellKey("testland", CellCutTest.WEST, CellCutTest.LAT, startCell)), (failure as RouteResult.CellsMissing).cells)
            assertTrue(failure.message, failure.message.contains("testland cell 4.96875,50.31250 could not be read (java.io.IOException)"))
        }
    }

    @Test
    fun aMissingCellEndsARouteOfThreePointsAtOnceNotLegByLeg() = runBlocking {
        // the start's cell holds bytes the phone does not have; every leg from it would need it again
        val startCell = 10 * 32 + 31
        val (dir, cut) = storeOf(mapOf(CellCutTest.SQ_WEST to mapOf(startCell to 64)))
        cut.close()
        File(dir, "testland.routing").delete()
        val bytes = CountingBytes(FileCellBytes(File(dir, "testland.routing")))
        val region = CellRegion("testland", CellIndex.read(File(dir, "testland.routing.idx").readBytes()), bytes)
        CellStore(listOf(region)).use { s ->
            val via = EngineWaypoint(LatLon(50.345, 4.985))
            val outcome = BRouterEngine(tmp.newFolder(), cells = s).run(profileFile(), emptyMap(), listOf(from, via, to))
            val failure = (outcome as EngineOutcome.Failed).failure
            assertTrue("$failure", failure is RouteResult.CellsMissing)
            // a run of the engine stops at its first ask for the cell: one ask, one run, no leg retried
            assertEquals("the engine ran once", 1, bytes.reads)
        }
    }
}
