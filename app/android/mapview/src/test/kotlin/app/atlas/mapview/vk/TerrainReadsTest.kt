package app.atlas.mapview.vk

import app.atlas.mapcore.MapCore
import app.atlas.tiles.TerrainFetch
import app.atlas.tiles.TerrainList
import app.atlas.tiles.WorldIndex
import org.junit.Assert.assertEquals
import org.junit.Test
import java.io.File
import java.io.IOException

/**
 * The terrain's ranges as TerrainReads asks for them (ENGINE.md part 6, step 2): the core's wants of a pack its region's
 * index holds at their block and identity, merged as the world's are (WorldReadsTest), each range with its pack, so a
 * block two regions hold has each region's ranges from its own index; another release's wants, those of a region whose
 * index has not come, and refused tiles left out. A step's packs wait by their id and release, across steps, a range
 * that failed asked for after its pack's others once the wait is over, and the indexes' requests count against the
 * step's (TerrainReads.kt's own call of WorldReads.chunks).
 */
class TerrainReadsTest {
    private val nl = ByteArray(32) { 1 }
    private val de = ByteArray(32) { 2 }
    private val block = MapCore.Window(9, 262, 168)

    private fun region(id: String) = TerrainList.Region(id, 50.0, 3.0, 54.0, 8.0, TerrainList.Index("$id-terrain.idx", 100, "00".repeat(32)))

    private val packs = listOf(
        TerrainFetch.Pack(region("netherlands"), WorldIndex.Entry(9, 262, 168, 12, 14, 0, 0, 1_000_000, 21, IntArray(4), nl)),
        TerrainFetch.Pack(region("germany"), WorldIndex.Entry(9, 262, 168, 12, 14, 0, 0, 1_000_000, 21, IntArray(4), de)),
    )

    private fun want(identity: ByteArray, x: Int, offset: Long, length: Long, at: MapCore.Window = block) =
        MapCore.WorldWant(at, identity, MapCore.Window(14, x, 0), offset, length)

    /** Each range as its pack's id, its bytes, its tiles and its rank. */
    private fun runs(wants: List<MapCore.WorldWant>, refused: Set<String> = emptySet()) =
        TerrainReads.runsOf(wants, packs, refused).map { (r, p) -> "${p.id} ${r.start}-${r.end} ${r.tiles} ${r.rank}" }

    @Test
    fun eachWantGoesToThePackOfItsBlockAndIdentity() {
        assertEquals(
            listOf("terrain/netherlands-terrain/9/262/168 1000-3000 2 0", "terrain/germany-terrain/9/262/168 1000-2000 1 1"),
            runs(listOf(want(nl, 1, 2000, 1000), want(de, 2, 1000, 1000), want(nl, 3, 1000, 1000))),
        )
    }

    @Test
    fun anotherReleasesAnUnheldRegionsAndRefusedWantsAreLeftOut() {
        val refused = setOf(WorldReads.refusedKey(nl, MapCore.Window(14, 2, 0)))
        assertEquals(
            listOf("terrain/netherlands-terrain/9/262/168 0-100 1 0"),
            runs(
                listOf(
                    want(nl, 1, 0, 100),
                    want(ByteArray(32) { 9 }, 5, 200, 100), // another release's pack
                    want(nl, 2, 300, 100), // its bytes refused before
                    want(nl, 3, 0, 100, at = MapCore.Window(9, 300, 168)), // a block no index on the phone has
                    want(nl, 4, 0, 100, at = MapCore.Window(6, 262, 168)), // not a terrain block
                ),
                refused,
            ),
        )
    }

    /** The terrain of [packs] on release [tag], whose ranges in [down] (by their region and start) fail. */
    private inner class Source(var tag: String) : TerrainReads.Source {
        val down = HashSet<Pair<String, Long>>()
        val asked = ArrayList<String>()
        var indexes = 0
        override val release: String? get() = tag
        override fun take(blocks: List<Pair<Int, Int>>, said: (String) -> Unit) = List(indexes) { "index $it" }.also { asked += it }
        override fun packsAt(blocks: List<Pair<Int, Int>>) = packs
        override fun head(p: TerrainFetch.Pack): List<Pair<Long, ByteArray>> = error("every head is held here")
        override fun range(p: TerrainFetch.Pack, offset: Long, length: Int): ByteArray {
            asked += "${p.region.id} $offset"
            if (p.region.id to offset in down) throw IOException("HTTP 503")
            return ByteArray(length)
        }
        override fun creditsOf(sourceIds: List<String>) = emptyList<String>()
    }

    /** A core whose drawn tiles reach [block] and want [wants]; it keeps what comes. */
    private inner class Core(val wants: List<MapCore.WorldWant>) : TerrainReads.Core {
        override fun worldCache(dir: String, budget: Long) = ""
        override fun terrainBlocks() = listOf(block)
        override fun terrainWants() = wants
        override fun terrainKeep(identity: ByteArray, offset: Long, bytes: ByteArray) = MapCore.WorldKept(1, emptyList())
        override fun terrainSources() = emptyList<String>()
        override fun worldHead(dir: String, budget: Long, length: Long, identity: ByteArray, ranges: List<Pair<Long, ByteArray>>) = ""
    }

    @Test
    fun aStepsPacksWaitByTheirIdAndReleaseAcrossStepsAndItsIndexesRequestsCount() {
        var t = 0L
        val source = Source("terrain-1")
        // the Netherlands' two ranges (apart), then Germany's; the Netherlands' nearest fails
        val core = Core(listOf(want(nl, 1, 0, 100), want(nl, 2, 500_000, 100), want(de, 3, 0, 100)))
        source.down += "netherlands" to 0L
        val reads = TerrainReads(source, File("world-cache"), { 1L shl 30 }, clock = { t }, held = { ids -> BooleanArray(ids.size) { true } })
        val owner = Any()
        reads.step(owner, core)
        assertEquals(listOf("netherlands 0", "germany 0"), source.asked)
        source.asked.clear()
        t = 500
        reads.step(owner, core)
        assertEquals(listOf("germany 0"), source.asked)
        source.asked.clear()
        t = 2_000
        reads.step(owner, core)
        assertEquals(listOf("netherlands 500000", "netherlands 0", "germany 0"), source.asked)
        // a new release: its pack of the same id waits for nothing
        source.asked.clear()
        source.tag = "terrain-2"
        t = 2_500
        reads.step(owner, core)
        assertEquals(listOf("netherlands 0", "germany 0"), source.asked)
        // eight regions' indexes taken: the step's requests made, no range is asked for
        source.asked.clear()
        source.indexes = WorldReads.REQUESTS_PER_STEP
        t = 10_000
        reads.step(owner, core)
        assertEquals((0 until WorldReads.REQUESTS_PER_STEP).map { "index $it" }, source.asked)
    }
}
