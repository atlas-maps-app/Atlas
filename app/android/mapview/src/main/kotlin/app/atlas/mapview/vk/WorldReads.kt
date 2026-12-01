package app.atlas.mapview.vk

import app.atlas.mapcore.MapCore
import app.atlas.tiles.WorldFetch
import app.atlas.tiles.WorldIndex
import java.io.File
import java.util.concurrent.atomic.AtomicBoolean

/**
 * The world's packs by ranges as a map's views want them (ENGINE.md step 6, "Fetch and keep"), into the core's world
 * cache in [cache] (the world's own LRU, [budget] bytes). Each [step] (the map asks twice a second, as for its windows)
 * takes, nearest first, the head of each block the view reaches without an open pack where the index has one
 * ([MapCore.worldBlocks]: open sea and the world beyond its blocks have none), then the chunks of the tiles the view
 * wants that the cache lacks ([MapCore.worldWants]), neighbours in a pack's order (its levels, each in Hilbert order)
 * merged into one range: [REQUESTS_PER_STEP] requests a step at most and none begun after [STEP_MS], as the levels'
 * reads are. A pack whose range failed is not asked for again until its wait is over ([chunks]). A head kept makes the
 * maps take their packs again (PackList lists a world pack once its head is in the
 * cache, so a place seen once opens offline); a chunk kept makes the core build its tile with its next frame. [said]
 * gets the `vk world` lines (CI's world phase reads them). Blocking: call it off the main thread; a step asked for while
 * one runs does nothing.
 */
class WorldReads(
    private val fetch: WorldFetch,
    private val cache: File,
    private val budget: () -> Long,
    private val online: () -> Boolean = { true },
    private val said: (String) -> Unit = {},
    private val clock: () -> Long = { System.nanoTime() / 1_000_000L },
) {
    private val busy = AtomicBoolean(false)

    // the core told of the cache, and the budget it was told
    private var told: MapCore? = null
    private var toldBudget = 0L

    // each head asked for, by its pack's id and release, and when: not again within HEAD_AGAIN_MS
    private val heads = HashMap<String, Long>()

    // the chunks whose bytes the core refused (not their chunk's, or not kept), by pack identity and tile: not asked for again
    private val refused = HashSet<String>()

    // the packs whose range failed, by id and release, and until when none of their ranges is asked for
    private val waits = ChunkWaits()

    /** A range of one pack to fetch: its entry, its pack's block, the bytes [start] to [end], and its first want's place in the core's order. */
    internal class Run(val entry: WorldIndex.Entry, val block: MapCore.Window, val start: Long, var end: Long, var rank: Int, var tiles: Int)

    /**
     * The packs whose range failed, by a key of each ([chunks]), and until when none of their ranges is asked for:
     * [FIRST_CHUNK_WAIT_MS] after a first failure, then twice the last wait, up to [HEAD_AGAIN_MS]. A range of the pack
     * fetched forgets its wait, and a pack the map no longer wants leaves the table, so it does not grow with the places
     * a phone has been. Not thread-safe: one step at a time uses it.
     */
    internal class ChunkWaits {
        private class Wait(val until: Long, val wait: Long)

        private val waits = HashMap<String, Wait>()

        /** The packs that wait. */
        val size: Int get() = waits.size

        /** Whether [pack]'s ranges may be asked for at [now]: it waits for nothing, or its wait is over. */
        fun ready(pack: String, now: Long): Boolean = waits[pack]?.let { now >= it.until } ?: true

        /** A range of [pack] failed at [now]: none of its ranges until its wait (the first, or twice the last) is over. */
        fun failed(pack: String, now: Long) {
            val wait = waits[pack]?.let { minOf(it.wait * 2, HEAD_AGAIN_MS) } ?: FIRST_CHUNK_WAIT_MS
            waits[pack] = Wait(now + wait, wait)
        }

        /** A range of [pack] came: its wait is forgotten. */
        fun fetched(pack: String) {
            waits.remove(pack)
        }

        /** Only the packs of [wanted] stay. */
        fun keepOnly(wanted: Set<String>) {
            waits.keys.retainAll(wanted)
        }
    }

    /** One step for [core]'s map; returns whether a head came (the maps then take their packs again). */
    fun step(core: MapCore): Boolean {
        if (!busy.compareAndSet(false, true)) return false
        try {
            return run(core)
        } finally {
            busy.set(false)
        }
    }

    private fun run(core: MapCore): Boolean {
        val world = fetch.world ?: return false
        val b = budget()
        if (told !== core || toldBudget != b) {
            val why = core.worldCache(cache.path, b)
            if (why.isNotEmpty()) {
                said("the world's cache not opened: $why")
                return false
            }
            told = core
            toldBudget = b
        }
        if (!online()) return false
        val started = clock()
        var requests = 0
        var came = 0
        for (block in core.worldBlocks()) {
            if (requests >= REQUESTS_PER_STEP || clock() - started > STEP_MS) break
            val e = world.index.find(block.z, block.x, block.y) ?: continue
            val id = WorldFetch.idOf(e)
            val key = "$id@${world.release.tag}"
            val asked = heads[key]
            if (asked != null && clock() - asked < HEAD_AGAIN_MS) continue
            heads[key] = clock()
            val ranges = runCatching { fetch.head(e) }.getOrElse {
                said("the head of $id not fetched: ${it.message}")
                return came > 0
            }
            requests += ranges.size
            val why = MapCore.worldHead(cache.path, b, MapCore.PackRef.WORLD_MID, e.length, e.sha256, ranges)
            if (why.isEmpty()) {
                came++
                said("the head of $id (${ranges.sumOf { it.second.size } / 1024} kB) on the phone")
            } else {
                said("the head of $id not kept: $why")
            }
        }
        val runs = runsOf(core.worldWants(), world.index, refused)
        var kept = 0
        var bytes = 0L
        var fetched = 0
        chunks(
            runs, { "${WorldFetch.idOf(it.entry)}@${world.release.tag}" }, waits, clock, started, requests,
            fetch = { r -> fetch.range(r.entry, r.start, (r.end - r.start).toInt()) },
            keep = { r, got ->
                fetched++
                bytes += got.size
                core.worldKeep(r.block, r.entry.sha256, r.start, got)?.let { k ->
                    kept += k.kept
                    for (t in k.refused) refused += refusedKey(r.entry.sha256, t)
                    if (k.refused.isNotEmpty()) said("${k.refused.size} chunks of ${WorldFetch.idOf(r.entry)} refused: not the ones its head names")
                }
            },
            failed = { r, e -> said("chunks of ${WorldFetch.idOf(r.entry)} not fetched: ${e.message}") },
        )
        if (fetched > 0) said("$kept chunks (${bytes / 1024} kB) in $fetched ranges on the phone")
        return came > 0
    }

    companion object {
        /** A step's requests at most, and no request begun after [STEP_MS] (Windows' LEVELS_PER_STEP and LEVELS_STEP_MS). */
        const val REQUESTS_PER_STEP = 8
        const val STEP_MS = 1_500L

        /** A head asked for is not asked for again within this (its pack is listed once the head is kept). */
        const val HEAD_AGAIN_MS = 60_000L

        /** A pack whose range failed waits this long before its ranges are asked for again, then twice as long each time, up to [HEAD_AGAIN_MS]. */
        const val FIRST_CHUNK_WAIT_MS = 2_000L

        /** Chunks closer than this in a pack are fetched in one range with what lies between (kept too), up to [MAX_RANGE] bytes. */
        const val MERGE_GAP = WorldFetch.MERGE_GAP
        const val MAX_RANGE = WorldFetch.MAX_RANGE

        internal fun refusedKey(identity: ByteArray, tile: MapCore.Window): String = "${identity.contentHashCode()}/${tile.packed}"

        /**
         * The chunks' part of a step: [runs] in their order (nearest first), each fetched ([fetch]) and given to [keep],
         * until the step has made [REQUESTS_PER_STEP] requests ([requests] were made before these) or [STEP_MS] have passed
         * since it [started]. A range that fails ([failed]) counts as a request; its pack ([pack]'s key) then waits in
         * [waits], none of its ranges asked for until the wait is over, and the step goes on with the other packs' runs. So
         * a network that is down costs a request a pack, then none until the waits end. A range fetched forgets its pack's
         * wait; a pack none of [runs] is of leaves [waits].
         */
        internal fun <R> chunks(
            runs: List<R>,
            pack: (R) -> String,
            waits: ChunkWaits,
            clock: () -> Long,
            started: Long,
            requests: Int,
            fetch: (R) -> ByteArray,
            keep: (R, ByteArray) -> Unit,
            failed: (R, Throwable) -> Unit,
        ) {
            waits.keepOnly(runs.mapTo(HashSet(), pack))
            var made = requests
            for (r in runs) {
                if (made >= REQUESTS_PER_STEP || clock() - started > STEP_MS) break
                val p = pack(r)
                if (!waits.ready(p, clock())) continue
                made++
                val got = runCatching { fetch(r) }.getOrElse {
                    waits.failed(p, clock())
                    failed(r, it)
                    continue
                }
                waits.fetched(p)
                keep(r, got)
            }
        }

        /**
         * The ranges to fetch for [wants] (the core's order, nearest first), in that order by each range's nearest want:
         * a want of a pack [index] holds at the core's identity (another version's is left: its map takes the new packs
         * soon), not [refused], merged with the wants of its pack within [MERGE_GAP] of each other up to [MAX_RANGE].
         */
        internal fun runsOf(wants: List<MapCore.WorldWant>, index: WorldIndex, refused: Set<String> = emptySet()): List<Run> =
            runsOf(wants, { w -> index.find(w.block.z, w.block.x, w.block.y) }, refused)

        /**
         * [runsOf] for wants whose packs [find] gives (a terrain want's: its block's pack of its identity, TerrainReads):
         * the same entry for each want of one pack.
         */
        internal fun runsOf(wants: List<MapCore.WorldWant>, find: (MapCore.WorldWant) -> WorldIndex.Entry?, refused: Set<String>): List<Run> {
            class Want(val w: MapCore.WorldWant, val e: WorldIndex.Entry, val rank: Int)
            val usable = ArrayList<Want>()
            for ((rank, w) in wants.withIndex()) {
                val e = find(w) ?: continue
                if (!e.sha256.contentEquals(w.identity) || refusedKey(w.identity, w.tile) in refused) continue
                if (w.length <= 0 || w.offset < 0 || w.offset + w.length > e.length) continue
                usable += Want(w, e, rank)
            }
            val runs = ArrayList<Run>()
            // a pack's wants together (its entry: one object a pack in its index)
            for ((_, group) in usable.groupBy { it.e }) {
                var run: Run? = null
                for (u in group.sortedBy { it.w.offset }) {
                    val end = u.w.offset + u.w.length
                    val r = run
                    if (r != null && u.w.offset <= r.end + MERGE_GAP && end - r.start <= MAX_RANGE) {
                        r.end = maxOf(r.end, end)
                        r.tiles++
                        r.rank = minOf(r.rank, u.rank)
                        continue
                    }
                    run = Run(u.e, u.w.block, u.w.offset, end, u.rank, 1)
                    runs += run
                }
            }
            return runs.sortedBy { it.rank }
        }
    }
}
