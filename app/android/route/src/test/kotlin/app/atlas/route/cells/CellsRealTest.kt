package app.atlas.route.cells

import btools.mapaccess.CellSource
import btools.mapaccess.MatchedWaypoint
import btools.router.OsmNodeNamed
import btools.router.OsmTrack
import btools.router.RoutingContext
import btools.router.RoutingEngine
import org.junit.AfterClass
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.BeforeClass
import org.junit.Test
import java.io.File
import java.nio.file.Files
import java.util.Locale

/**
 * The Netherlands' cut on the real files, against the Architect's (17 Nov 2026): his cut's cells, and the 31 routes in
 * three profiles on the whole files, on his cut files and from the cell store. Skipped without the data:
 *   -Datlas.cells.rd5=<folder with E0_N50.rd5, E5_N50.rd5 and his *.cut0.rd5>
 *   -Datlas.cells.poly=<netherlands.poly>  -Datlas.cells.pairs=<pairs.txt: lon1,lat1,lon2,lat2,name>
 * Nothing of it goes into git; the cuts are written to a temporary folder and deleted.
 */
class CellsRealTest {

    companion object {
        private val rd5 = System.getProperty("atlas.cells.rd5")?.let(::File)
        private val poly = System.getProperty("atlas.cells.poly")?.let(::File)
        private val pairs = System.getProperty("atlas.cells.pairs")?.let(::File)
        private val NAMES = listOf("E0_N50", "E5_N50")
        private const val PROFILES = "atlas-walk trekking car-vario"

        private lateinit var work: File
        private lateinit var mine: CellCutter.Summary
        private lateinit var ofHisCut: CellCutter.Summary

        @BeforeClass
        @JvmStatic
        fun data() {
            assumeTrue("no -Datlas.cells.rd5", rd5 != null && NAMES.all { File(rd5, "$it.rd5").isFile && File(rd5, "$it.cut0.rd5").isFile })
            assumeTrue("no -Datlas.cells.poly", poly?.isFile == true)
            work = Files.createTempDirectory("atlas-cells").toFile()
            val outline = Outline.parsePoly(poly!!.readText())
            val t0 = System.nanoTime()
            mine = CellCutter.cut(NAMES.map { File(rd5, "$it.rd5") }, outline, "netherlands", File(work, "mine"))
            println("CUT the whole files: ${(System.nanoTime() - t0) / 1_000_000} ms")
            println("CUT " + mine.json())
            // his cut files, named as BRouter names them, cut again: the same cells' bytes, his dropped ones listed empty
            val his = File(work, "his").apply { mkdirs() }
            for (n in NAMES) Files.createSymbolicLink(File(his, "$n.rd5").toPath(), File(rd5, "$n.cut0.rd5").absoluteFile.toPath())
            ofHisCut = CellCutter.cut(NAMES.map { File(his, "$it.rd5") }, outline, "netherlands", File(work, "ofhis"))
            println("CUT of his cut " + ofHisCut.json())
        }

        @AfterClass
        @JvmStatic
        fun clean() {
            if (::work.isInitialized) work.deleteRecursively()
        }
    }

    @Test
    fun theCutHoldsEveryCellOfTheArchitectsAndSaysBothCounts() {
        val idx = CellIndex.read(File(work, "mine/netherlands.routing.idx").readBytes())
        val squares = idx.squares.associateBy { it.lonDegree * 180 + it.latDegree }
        val routing = File(work, "mine/netherlands.routing")
        var his = 0
        var hisBytes = 0L
        var extra = 0
        var extraBytes = 0L
        java.io.RandomAccessFile(routing, "r").use { mineRa ->
            for (n in NAMES) Rd5File(File(work, "his/$n.rd5")).use { f -> // his cut, under BRouter's name
                Rd5File(File(rd5, "$n.rd5")).use { whole ->
                    for (t in 0 until 25) {
                        val lonDeg = f.lonDegree0 + t / 5
                        val latDeg = f.latDegree0 + t % 5
                        val sq = f.square(t)
                        val my = squares[lonDeg * 180 + latDeg]
                        val w = whole.square(t)
                        for (s in 0 until 1024) {
                            val size = sq?.size(s) ?: 0
                            if (size > 0) {
                                his++
                                hisBytes += size
                                assertTrue("his cell $lonDeg/$latDeg/$s is listed in mine", my != null && my.listed(s))
                                assertEquals("its size", size, my!!.size(s))
                                val a = sq!!.bytes.copyOfRange(sq.start(s), sq.start(s) + size)
                                val b = ByteArray(size).also { mineRa.seek(my.offset + my.start(s)); mineRa.readFully(it) }
                                assertTrue("its bytes, $lonDeg/$latDeg/$s", a.contentEquals(b))
                            } else if (my != null && my.listed(s) && my.size(s) > 0) {
                                extra++
                                extraBytes += my.size(s)
                                val lon = lonDeg - 180 + (s % 32) / 32.0
                                val lat = latDeg - 90 + (s / 32) / 32.0
                                println("EXTRA cell %.5f,%.5f (south-west corner) %d bytes, %s in the whole file".format(Locale.ROOT, lon, lat, my.size(s), w?.size(s)))
                            }
                        }
                    }
                }
            }
        }
        println("COUNTS his cut: $his cells with data, $hisBytes bytes; mine: ${mine.cellsListedWithData} with data of ${mine.cellsListed} listed, " +
            "${mine.routingBytes} bytes of cells, an index of ${mine.indexBytes} bytes; $extra cells more than his, $extraBytes bytes")
        assertEquals(mine.cellsListedWithData, his + extra)
        assertTrue("the index under 200 KB", mine.indexBytes < 200_000)
        // his cut again lists what mine does, with his dropped cells empty
        assertEquals(mine.cellsListed, ofHisCut.cellsListed)
        assertEquals(his, ofHisCut.cellsListedWithData)
    }

    /** One route's result: its points and cost, or BRouter's words. */
    private data class Result(val km: Double, val cost: Int, val nodes: Int, val points: List<Long>, val error: String?) {
        override fun toString() = if (points.isEmpty()) "none (${error})" else "%.1f km cost %d nodes %d".format(Locale.ROOT, km, cost, nodes)
    }

    private fun route(segments: File, profile: File, from: Pair<Double, Double>, to: Pair<Double, Double>, source: CellSource?): Result {
        val rc = RoutingContext().apply {
            localFunction = profile.absolutePath
            memoryclass = 256
            turnInstructionMode = 9
            cellSource = source
        }
        val wps = listOf(from, to).mapIndexed { i, (lon, lat) ->
            OsmNodeNamed().apply {
                name = if (i == 0) "from" else "to"
                ilon = Math.round((lon + 180) * 1e6).toInt()
                ilat = Math.round((lat + 90) * 1e6).toInt()
                wpttype = MatchedWaypoint.WAYPOINT_TYPE_SHAPING
            }
        }
        val e = RoutingEngine(null, null, segments, ArrayList(wps), rc)
        e.quite = true
        e.doRun(0)
        val t: OsmTrack? = e.foundTrack
        if (t == null || t.nodes.isEmpty()) return Result(0.0, 0, 0, emptyList(), e.errorMessage)
        val pts = t.nodes.map { (it.getILon().toLong() shl 32) or (it.getILat().toLong() and 0xffffffffL) }
        return Result(t.distance / 1000.0, t.cost, t.nodes.size, pts, e.errorMessage)
    }

    @Test
    fun the31RoutesGiveTheSameTrackAndCostFromTheStoreAsFromTheArchitectsCut() {
        assumeTrue("no -Datlas.cells.pairs", pairs?.isFile == true)
        val routes = pairs!!.readLines().filter { it.isNotBlank() }.map { l ->
            val p = l.split(',')
            Triple(p[0].toDouble() to p[1].toDouble(), p[2].toDouble() to p[3].toDouble(), p[4])
        }
        assertEquals(31, routes.size)
        val profiles = File(work, "profiles").apply { mkdirs() }
        File(profiles, "lookups.dat").writeBytes(javaClass.getResourceAsStream("/brouter/profiles2/lookups.dat")!!.readBytes())
        fun folder(name: String, suffix: String) = File(work, name).apply {
            mkdirs()
            for (n in NAMES) Files.createSymbolicLink(File(this, "$n.rd5").toPath(), File(rd5, "$n$suffix.rd5").absoluteFile.toPath())
        }
        val whole = folder("segfull", "")
        val cut = folder("segcut0", ".cut0")
        val none = File(work, "nosegments").apply { mkdirs() }
        CellStore.open(File(work, "mine")).use { storeMine ->
            CellStore.open(File(work, "ofhis")).use { storeOfHis ->
                var differFromWhole = 0
                var sameAsCut = 0
                var mineDiffers = 0
                for (prof in PROFILES.split(' ')) {
                    val profile = File(profiles, "$prof.brf").also { it.writeBytes(javaClass.getResourceAsStream("/brouter/profiles2/$prof.brf")!!.readBytes()) }
                    println("== $prof")
                    for ((from, to, name) in routes) {
                        val w = route(whole, profile, from, to, null)
                        val c = route(cut, profile, from, to, null)
                        val sh = storeOfHis.session()
                        val h = route(none, profile, from, to, sh)
                        val sm = storeMine.session()
                        val m = route(none, profile, from, to, sm)
                        assertTrue(sh.missing.isEmpty() && sm.missing.isEmpty())
                        // the hooks change no route: his cells through the store are his cut files
                        assertEquals("$prof $name: store of his cut vs his cut", c.points, h.points)
                        assertEquals("$prof $name: cost", c.cost, h.cost)
                        if (c.points == h.points) sameAsCut++
                        val mineSame = m.points == c.points && m.cost == c.cost
                        if (!mineSame) mineDiffers++
                        val wholeSame = w.points == c.points && w.cost == c.cost
                        if (!wholeSame) differFromWhole++
                        println(
                            "%-26s whole %-34s cut %-34s store %s%s".format(
                                Locale.ROOT, name, w, c, if (mineSame) "= cut" else "$m (DIFFERS from his cut)",
                                if (wholeSame) "" else "   <- differs from the whole files",
                            )
                        )
                    }
                }
                println("ROUTES ${routes.size * 3}: store of his cut = his cut in $sameAsCut; my store differs from his cut in $mineDiffers; his cut differs from the whole files in $differFromWhole")
                assertEquals("my cut's extra cells changed no route", 0, mineDiffers)
            }
        }
    }
}
