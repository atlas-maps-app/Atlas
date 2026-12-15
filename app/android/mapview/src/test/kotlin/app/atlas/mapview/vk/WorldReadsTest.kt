package app.atlas.mapview.vk

import app.atlas.mapcore.MapCore
import app.atlas.tiles.WorldIndex
import app.atlas.tiles.WorldFetch
import org.junit.Assert.assertEquals
import org.junit.Test
import java.io.File
import java.io.IOException
import java.time.Instant

/**
 * The world's ranges as WorldReads asks for them (ENGINE.md step 6, "Fetch and keep"): the core's wants of a pack the
 * index holds at their identity, neighbours in the pack's order merged into one range within MERGE_GAP of each other
 * up to MAX_RANGE, each range ranked by its nearest want; another version's wants, refused tiles and ranges outside a
 * pack left out. A pack whose range failed waits before its ranges are asked for again, while the other packs' come;
 * once the wait is over, that range is asked for after the pack's others. A step's packs wait by their id and release,
 * across steps, and the heads' requests count against the step's (WorldReads.kt's own call of chunks).
 */
class WorldReadsTest {
    private val a = ByteArray(32) { 1 }
    private val b = ByteArray(32) { 2 }
    private val blockA = MapCore.Window(6, 32, 21)
    private val blockB = MapCore.Window(6, 33, 21)
    private val index = WorldIndex(
        Instant.EPOCH,
        listOf(WorldIndex.Part("world-mid.000", 100_000_000)),
        listOf(
            WorldIndex.Entry(6, 32, 21, 9, 11, 0, 0, 50_000_000, 85, IntArray(4), a),
            WorldIndex.Entry(6, 33, 21, 9, 11, 0, 50_000_000, 50_000_000, 85, IntArray(4), b),
        ),
    )

    private fun want(block: MapCore.Window, identity: ByteArray, x: Int, offset: Long, length: Long) =
        MapCore.WorldWant(block, identity, MapCore.Window(11, x, 0), offset, length)

    /** Each range as its pack's block x, its bytes, its tiles and its rank. */
    private fun runs(wants: List<MapCore.WorldWant>, refused: Set<String> = emptySet()) =
        WorldReads.runsOf(wants, index, refused).map { "${it.block.x} ${it.start}-${it.end} ${it.tiles} ${it.rank}" }

    @Test
    fun neighboursInAPacksOrderAreOneRangeRankedByItsNearestWant() {
        // the core's order is nearest first, a pack's its offsets: the first and last wants are neighbours in A
        val gap = WorldReads.MERGE_GAP
        assertEquals(
            listOf("32 1000-3000 2 0", "33 5000-6000 1 1", "32 ${3001 + gap}-${4001 + gap} 1 2"),
            runs(listOf(want(blockA, a, 1, 2000, 1000), want(blockB, b, 2, 5000, 1000), want(blockA, a, 3, 3001 + gap, 1000), want(blockA, a, 4, 1000, 1000))),
        )
        // a gap of MERGE_GAP is fetched with them
        assertEquals(listOf("32 0-${2000 + gap} 2 0"), runs(listOf(want(blockA, a, 1, 0, 1000), want(blockA, a, 2, 1000 + gap, 1000))))
        // no range longer than MAX_RANGE
        val max = WorldReads.MAX_RANGE
        assertEquals(
            listOf("32 0-$max 2 0", "32 $max-${max + 1000} 1 2"),
            runs(listOf(want(blockA, a, 1, 0, max / 2), want(blockA, a, 2, max / 2, max / 2), want(blockA, a, 3, max, 1000))),
        )
    }

    @Test
    fun anotherVersionsRefusedOrOutOfPlaceWantsAreLeftOut() {
        val refused = setOf(WorldReads.refusedKey(a, MapCore.Window(11, 2, 0)))
        assertEquals(
            listOf("32 0-100 1 0"),
            runs(
                listOf(
                    want(blockA, a, 1, 0, 100),
                    want(blockA, ByteArray(32) { 9 }, 5, 200, 100), // another version's pack
                    want(blockA, a, 2, 300, 100), // its bytes refused before
                    want(blockA, a, 3, 50_000_000 - 10, 100), // past its pack
                    want(blockA, a, 4, -1, 10), // before it
                    want(blockA, a, 6, 500, 0), // empty
                    want(MapCore.Window(6, 40, 21), a, 7, 0, 100), // a block the index has not
                ),
                refused,
            ),
        )
        // the same tile of another version is not the refused one
        assertEquals(listOf("33 300-400 1 0"), runs(listOf(want(blockB, b, 2, 300, 100)), refused))
    }

    /**
     * Steps of [WorldReads.chunks] on a clock of their own: each run is its range's name, its pack's before any ':'
     * ("a:1" is pack a's range 1, "b" pack b's only), the ranges in [down] fail.
     */
    private class Steps {
        val waits = WorldReads.ChunkWaits()
        var t = 0L
        val down = HashSet<String>()
        val asked = ArrayList<Pair<String, Long>>()
        val kept = ArrayList<Pair<String, Long>>()

        fun step(vararg runs: String) = WorldReads.chunks(
            runs.toList(), { it.substringBefore(':') }, { it }, waits, { t }, t, 0,
            fetch = { r ->
                asked += r to t
                if (r in down) throw IOException("HTTP 503")
                ByteArray(1)
            },
            keep = { r, _ -> kept += r to t },
            failed = { _, _ -> },
        )

        fun askedOf(pack: String) = asked.filter { it.first == pack }.map { it.second }
        fun askedAt(at: Long) = asked.filter { it.second == at }.map { it.first }
        fun keptOf(pack: String) = kept.filter { it.first == pack }.map { it.second }
    }

    @Test
    fun aPackWhoseRangeFailedWaitsWhileTheOtherPacksRangesComeInTheSameSteps() {
        val s = Steps()
        s.down += "a"
        // a step twice a second for 10 s, a's range nearest: a is asked at 0, 2 and 6 s (its waits 2, 4, then 8 s), and
        // b's range comes in every step, those where a failed first among them
        while (s.t <= 10_000) {
            s.step("a", "b")
            s.t += 500
        }
        assertEquals(listOf(0L, 2_000L, 6_000L), s.askedOf("a"))
        assertEquals((0..20).map { it * 500L }, s.keptOf("b"))
        assertEquals(1, s.waits.size)
        // a answers once its wait is over (at 14 s), and its wait is forgotten: failing again, it waits 2 s, not 16
        while (s.t < 14_000) {
            s.step("a", "b")
            s.t += 500
        }
        s.down -= "a"
        s.step("a", "b")
        assertEquals(listOf(14_000L), s.keptOf("a"))
        assertEquals(0, s.waits.size)
        s.down += "a"
        s.t += 500
        s.step("a", "b")
        s.t += 1_500
        s.step("a", "b")
        s.t += 500
        s.step("a", "b")
        assertEquals(listOf(0L, 2_000L, 6_000L, 14_000L, 14_500L, 16_500L), s.askedOf("a"))
        // a pack the map no longer wants leaves the table
        assertEquals(1, s.waits.size)
        s.step("b")
        assertEquals(0, s.waits.size)
    }

    @Test
    fun aPacksWaitDoublesToTheHeadsAndANetworkDownCostsARequestAPack() {
        val s = Steps()
        s.down += "a"
        while (s.t <= 300_000) {
            s.step("a")
            s.t += 500
        }
        val at = s.askedOf("a")
        assertEquals(listOf(2_000L, 4_000L, 8_000L, 16_000L, 32_000L, 60_000L, 60_000L, 60_000L), at.zipWithNext { x, y -> y - x })
        // ten packs down: the step's requests at most, each pack's first; the next step the other two; then none till
        // their waits end
        val t = Steps()
        val packs = (0 until 10).map { "p$it" }
        t.down += packs
        t.step(*packs.toTypedArray())
        assertEquals(packs.take(WorldReads.REQUESTS_PER_STEP), t.asked.map { it.first })
        t.t += 500
        t.step(*packs.toTypedArray())
        assertEquals(packs, t.asked.map { it.first })
        t.t += 500
        t.step(*packs.toTypedArray())
        assertEquals(10, t.asked.size)
    }

    @Test
    fun aRangeThatFailedIsAskedLastAmongItsPacksOnceItsWaitIsOverSoTheOthersCome() {
        val s = Steps()
        s.down += "a:1"
        // a's nearest range fails: a waits, its other range with it; b's comes
        s.step("a:1", "a:2", "b")
        assertEquals(listOf("a:1", "b"), s.askedAt(0))
        // its wait over, a's other range is asked first and comes, then the one that failed, last: it fails, and a
        // waits again from there (its wait forgotten by the range that came: 2 s)
        s.t = 2_000
        s.step("a:1", "a:2", "b")
        assertEquals(listOf("a:2", "a:1", "b"), s.askedAt(2_000))
        assertEquals(listOf("a:2" to 2_000L), s.kept.filter { it.first.startsWith("a") })
        s.t = 3_000
        s.step("a:1", "a:2", "b")
        assertEquals(listOf("b"), s.askedAt(3_000))
        // the range that failed comes at last, still after the other, and loses its mark: the next step asks them in
        // their own order
        s.down -= "a:1"
        s.t = 4_000
        s.step("a:1", "a:2", "b")
        assertEquals(listOf("a:2", "a:1", "b"), s.askedAt(4_000))
        assertEquals(0, s.waits.marked)
        s.t = 4_500
        s.step("a:1", "a:2", "b")
        assertEquals(listOf("a:1", "a:2", "b"), s.askedAt(4_500))
    }

    @Test
    fun rangesThatAllFailTakeTurnsOneRequestAPackAWaitAndAMarkNoRunNamesLeaves() {
        val s = Steps()
        s.down += listOf("a:1", "a:2", "a:3")
        while (s.t <= 14_000) {
            s.step("a:1", "a:2", "a:3")
            s.t += 500
        }
        // each wait one request, the ranges that never failed first, then the one that failed longest ago
        assertEquals(listOf("a:1" to 0L, "a:2" to 2_000L, "a:3" to 6_000L, "a:1" to 14_000L), s.asked)
        assertEquals(3, s.waits.marked)
        // a range no run names leaves the marks; its pack's wait stays while another of its ranges is wanted
        s.step("a:2")
        assertEquals(1, s.waits.marked)
        assertEquals(1, s.waits.size)
    }

    /** A world of [index]'s two packs on release [tag], whose ranges in [down] (by their pack's x and start) fail. */
    private inner class Source(var tag: String) : WorldReads.Source {
        val down = HashSet<Pair<Int, Long>>()
        val asked = ArrayList<String>()
        var headRanges = 0
        override val world: WorldFetch.World
            get() = WorldFetch.World(
                WorldFetch.Release(tag, "https://example.org/", WorldFetch.Release.File("i", 0, ""), WorldFetch.Release.File("g", 0, "")),
                index,
            )
        override fun head(e: WorldIndex.Entry): List<Pair<Long, ByteArray>> {
            asked += "head ${e.x}"
            return List(headRanges) { it.toLong() to ByteArray(1) }
        }
        override fun range(e: WorldIndex.Entry, offset: Long, length: Int): ByteArray {
            asked += "${e.x} $offset"
            if (e.x to offset in down) throw IOException("HTTP 503")
            return ByteArray(length)
        }
    }

    /** A core that wants [wants] in its blocks [blocks] and keeps what comes. */
    private class Core(val wants: List<MapCore.WorldWant>, val blocks: List<MapCore.Window> = emptyList()) : WorldReads.Core {
        val kept = ArrayList<String>()
        override fun worldCache(dir: String, budget: Long) = ""
        override fun worldBlocks() = blocks
        override fun worldWants() = wants
        override fun worldKeep(block: MapCore.Window, identity: ByteArray, offset: Long, bytes: ByteArray): MapCore.WorldKept {
            kept += "${block.x} $offset"
            return MapCore.WorldKept(1, emptyList())
        }
        override fun worldHead(dir: String, budget: Long, length: Long, identity: ByteArray, ranges: List<Pair<Long, ByteArray>>) = ""
    }

    @Test
    fun aStepsPacksWaitByTheirIdAndReleaseAcrossStepsAndItsHeadsRequestsCount() {
        var t = 0L
        val source = Source("world-1")
        // pack a's two ranges (apart), then b's; a's nearest fails
        val core = Core(listOf(want(blockA, a, 1, 0, 100), want(blockA, a, 2, 10_000_000, 100), want(blockB, b, 3, 0, 100)))
        source.down += 32 to 0L
        val reads = WorldReads(source, File("world-cache"), { 1L shl 30 }, clock = { t })
        val owner = Any()
        // a's range fails: a waits, its other range too (one key a pack), b's comes
        reads.step(owner, core)
        assertEquals(listOf("32 0", "33 0"), source.asked)
        // the next step within the wait: b alone (the waits go on from step to step)
        source.asked.clear()
        t = 500
        reads.step(owner, core)
        assertEquals(listOf("33 0"), source.asked)
        // the wait over: a's other range first, then the one that failed
        source.asked.clear()
        t = 2_000
        reads.step(owner, core)
        assertEquals(listOf("32 10000000", "32 0", "33 0"), source.asked)
        // a new release: its pack of the same id waits for nothing (its key is its id and release)
        source.asked.clear()
        source.tag = "world-2"
        t = 2_500
        reads.step(owner, core)
        assertEquals(listOf("32 0", "33 0"), source.asked)
        // two heads of four ranges each: the step's eight requests made, no range is asked for
        source.asked.clear()
        source.headRanges = 4
        val heads = Core(core.wants, listOf(blockA, blockB))
        t = 10_000
        reads.step(owner, heads)
        assertEquals(listOf("head 32", "head 33"), source.asked)
    }
}
