package app.atlas.mapview.vk

import app.atlas.mapcore.MapCore
import app.atlas.tiles.TerrainFetch
import app.atlas.tiles.WorldIndex
import java.io.File
import java.util.concurrent.atomic.AtomicBoolean

/**
 * The terrain's packs by ranges as a map's views want them (ENGINE.md part 6, step 2), into the world's cache in [cache]
 * (the world's own LRU, [budget] bytes), as [WorldReads] reads the world's. Each [step] (the map asks twice a second,
 * beside the world's) takes the index of each region whose box the drawn tiles' L9 blocks meet ([MapCore.terrainBlocks],
 * nearest first; TerrainFetch.take), then the head of each of those blocks' packs that the cache does not hold, then the
 * chunks of the tiles the map wants that the cache lacks ([MapCore.terrainWants]), neighbours in a pack merged into one
 * range ([WorldReads.runsOf]): [WorldReads.REQUESTS_PER_STEP] requests a step at most and none begun after
 * [WorldReads.STEP_MS], and a pack whose range failed not asked for again until its wait is over, then that range last
 * among the pack's ([WorldReads.chunks]).
 * An index or a head kept makes the maps take their packs again (PackList lists a terrain pack once
 * its head is in the cache, so a place seen once has its relief offline); a chunk kept gives the core its tile's heights
 * with its next frame. Where none have come, the ground draws flat. [said] gets the `vk terrain` lines. Blocking: call
 * it off the main thread; a step asked for while one runs does nothing.
 */
class TerrainReads internal constructor(
    private val fetch: Source,
    private val cache: File,
    private val budget: () -> Long,
    private val online: () -> Boolean = { true },
    private val said: (String) -> Unit = {},
    private val clock: () -> Long = { System.nanoTime() / 1_000_000L },
    /** Whether the world's cache holds each pack's head, by their SHA-256s (MapCore.worldHeld). */
    private val held: (List<ByteArray>) -> BooleanArray = { ids -> MapCore.worldHeld(cache.path, budget(), ids) },
) {
    /** The reads of [fetch]'s terrain (the app's). */
    constructor(
        fetch: TerrainFetch,
        cache: File,
        budget: () -> Long,
        online: () -> Boolean = { true },
        said: (String) -> Unit = {},
        clock: () -> Long = { System.nanoTime() / 1_000_000L },
        held: (List<ByteArray>) -> BooleanArray = { ids -> MapCore.worldHeld(cache.path, budget(), ids) },
    ) : this(sourceOf(fetch), cache, budget, online, said, clock, held)

    /** The terrain's packs as a step reads them: [TerrainFetch]'s (the app's), or a test's. */
    internal interface Source {
        /** The release of the terrain on the phone, or null before it is. */
        val release: String?
        fun take(blocks: List<Pair<Int, Int>>, said: (String) -> Unit): List<String>
        fun packsAt(blocks: List<Pair<Int, Int>>): List<TerrainFetch.Pack>
        fun head(p: TerrainFetch.Pack): List<Pair<Long, ByteArray>>
        fun range(p: TerrainFetch.Pack, offset: Long, length: Int): ByteArray
        fun creditsOf(sourceIds: List<String>): List<String>
    }

    /** The core's part of a step: [MapCore]'s calls (the app's), or a test's. */
    internal interface Core {
        fun worldCache(dir: String, budget: Long): String
        fun terrainBlocks(): List<MapCore.Window>
        fun terrainWants(): List<MapCore.WorldWant>
        fun terrainKeep(identity: ByteArray, offset: Long, bytes: ByteArray): MapCore.WorldKept?
        fun terrainSources(): List<String>
        /** A head's ranges into the cache ([MapCore.worldHead], a terrain pack's). */
        fun worldHead(dir: String, budget: Long, length: Long, identity: ByteArray, ranges: List<Pair<Long, ByteArray>>): String
    }

    private val busy = AtomicBoolean(false)

    // the core told of the cache (the map's core, or a test's owner), and the budget it was told
    private var told: Any? = null
    private var toldBudget = 0L

    // each head asked for, by its pack's id and release, and when: not again within HEAD_AGAIN_MS
    private val heads = HashMap<String, Long>()

    // the chunks whose bytes the core refused, by pack identity and tile: not asked for again
    private val refused = HashSet<String>()

    // the packs whose range failed, by id and release, and until when none of their ranges is asked for; the ranges
    // that failed, asked for last among their pack's
    private val waits = WorldReads.ChunkWaits()

    /** One step for [core]'s map; returns whether an index or a head came (the maps then take their packs again). */
    fun step(core: MapCore): Boolean = step(core, coreOf(core))

    /** One step for the map of [core], which [owner] names (another owner: the core is told of the cache again). */
    internal fun step(owner: Any, core: Core): Boolean {
        if (!busy.compareAndSet(false, true)) return false
        try {
            return run(owner, core)
        } finally {
            busy.set(false)
        }
    }

    /**
     * The short names of the sources of the relief [core]'s map drew last ([MapCore.terrainSources]), as its credit line
     * names them (TerrainFetch.creditsOf: "Copernicus" first). Off the main thread.
     */
    fun credits(core: MapCore): List<String> = fetch.creditsOf(core.terrainSources())

    private fun run(owner: Any, core: Core): Boolean {
        val release = fetch.release ?: return false
        val b = budget()
        if (told !== owner || toldBudget != b) {
            val why = core.worldCache(cache.path, b)
            if (why.isNotEmpty()) {
                said("the world's cache not opened: $why")
                return false
            }
            told = owner
            toldBudget = b
        }
        if (!online()) return false
        val started = clock()
        val blocks = core.terrainBlocks().filter { it.z == TerrainFetch.BLOCK }.map { it.x to it.y }
        if (blocks.isEmpty()) return false
        // the regions' indexes the view reaches, then the heads of the blocks' packs the cache does not hold
        var requests = 0
        var came = fetch.take(blocks, said).size
        requests += came
        val packs = fetch.packsAt(blocks)
        val wanted = packs.filter { p ->
            val asked = heads["${p.id}@$release"]
            asked == null || clock() - asked >= HEAD_AGAIN_MS
        }
        val holds = if (wanted.isEmpty()) BooleanArray(0) else held(wanted.map { it.entry.sha256 })
        for ((i, p) in wanted.withIndex()) {
            if (requests >= WorldReads.REQUESTS_PER_STEP || clock() - started > WorldReads.STEP_MS) break
            if (i < holds.size && holds[i]) continue
            heads["${p.id}@$release"] = clock()
            val ranges = runCatching { fetch.head(p) }.getOrElse {
                said("the head of ${p.id} not fetched: ${it.message}")
                return came > 0
            }
            requests += ranges.size
            val why = core.worldHead(cache.path, b, p.entry.length, p.entry.sha256, ranges)
            if (why.isEmpty()) {
                came++
                said("the head of ${p.id} (${ranges.sumOf { it.second.size } / 1024} kB) on the phone")
            } else {
                said("the head of ${p.id} not kept: $why")
            }
        }
        // the chunks the map wants, by the packs of their blocks of their identity
        val wants = core.terrainWants()
        val runs = runsOf(wants, fetch.packsAt(wants.filter { it.block.z == TerrainFetch.BLOCK }.map { it.block.x to it.block.y }.distinct()), refused)
        var kept = 0
        var bytes = 0L
        var fetched = 0
        WorldReads.chunks(
            runs, { (_, p) -> packKey(p, release) }, { (r, p) -> WorldReads.rangeKey(packKey(p, release), r) }, waits, clock, started, requests,
            fetch = { (r, p) -> fetch.range(p, r.start, (r.end - r.start).toInt()) },
            keep = { (r, p), got ->
                fetched++
                bytes += got.size
                core.terrainKeep(r.entry.sha256, r.start, got)?.let { k ->
                    kept += k.kept
                    for (t in k.refused) refused += WorldReads.refusedKey(r.entry.sha256, t)
                    if (k.refused.isNotEmpty()) said("${k.refused.size} chunks of ${p.id} refused: not the ones its head names")
                }
            },
            failed = { (_, p), e -> said("chunks of ${p.id} not fetched: ${e.message}") },
        )
        if (fetched > 0) said("$kept chunks (${bytes / 1024} kB) in $fetched ranges on the phone")
        return came > 0
    }

    companion object {
        /** A head asked for is not asked for again within this (its pack is listed once the head is kept), as the world's. */
        const val HEAD_AGAIN_MS = WorldReads.HEAD_AGAIN_MS

        /** A pack's key in the waits: its id and its release (another release's pack of the same id waits apart). */
        internal fun packKey(p: TerrainFetch.Pack, release: String): String = "${p.id}@$release"

        private fun sourceOf(fetch: TerrainFetch) = object : Source {
            override val release: String? get() = fetch.terrain?.list?.release
            override fun take(blocks: List<Pair<Int, Int>>, said: (String) -> Unit) = fetch.take(blocks, said)
            override fun packsAt(blocks: List<Pair<Int, Int>>) = fetch.packsAt(blocks)
            override fun head(p: TerrainFetch.Pack) = fetch.head(p)
            override fun range(p: TerrainFetch.Pack, offset: Long, length: Int) = fetch.range(p, offset, length)
            override fun creditsOf(sourceIds: List<String>) = fetch.creditsOf(sourceIds)
        }

        private fun coreOf(core: MapCore) = object : Core {
            override fun worldCache(dir: String, budget: Long) = core.worldCache(dir, budget)
            override fun terrainBlocks() = core.terrainBlocks()
            override fun terrainWants() = core.terrainWants()
            override fun terrainKeep(identity: ByteArray, offset: Long, bytes: ByteArray) = core.terrainKeep(identity, offset, bytes)
            override fun terrainSources() = core.terrainSources()
            override fun worldHead(dir: String, budget: Long, length: Long, identity: ByteArray, ranges: List<Pair<Long, ByteArray>>) =
                MapCore.worldHead(dir, budget, MapCore.PackRef.TERRAIN_COUNTRY, length, identity, ranges)
        }

        /**
         * The ranges to fetch for [wants] (the core's order, nearest first), as [WorldReads.runsOf] merges them, each with
         * its pack: a want's pack is the one of [packs] (the indexes' packs of the wants' blocks) of its block and its
         * identity, so a block two regions hold has the ranges of each from its own index; a want of no such pack
         * (another release's, or a region whose index has not come) is left out.
         */
        internal fun runsOf(wants: List<MapCore.WorldWant>, packs: List<TerrainFetch.Pack>, refused: Set<String> = emptySet()): List<Pair<WorldReads.Run, TerrainFetch.Pack>> {
            val byEntry = HashMap<WorldIndex.Entry, TerrainFetch.Pack>()
            for (p in packs) byEntry[p.entry] = p
            val runs = WorldReads.runsOf(wants, { w ->
                packs.firstOrNull { p ->
                    val e = p.entry
                    e.z == w.block.z && e.x == w.block.x && e.y == w.block.y && e.sha256.contentEquals(w.identity)
                }?.entry
            }, refused)
            return runs.mapNotNull { r -> byEntry[r.entry]?.let { r to it } }
        }
    }
}
