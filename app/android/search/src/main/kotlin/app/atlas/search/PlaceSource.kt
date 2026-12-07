package app.atlas.search

import app.atlas.geo.BBox
import app.atlas.geo.Geo
import app.atlas.geo.LatLon
import app.atlas.model.OsmId
import app.atlas.places.OpeningHoursContext
import app.atlas.places.TagFilter
import java.util.concurrent.CopyOnWriteArrayList

/**
 * Where places are looked up: one region's [PlaceStore], all attached regions ([Regions]), or places held in memory
 * ([MemoryPlaces], for online results). Every lookup can be limited to a box; results are unordered unless stated.
 */
interface PlaceSource {
    /** How many places it holds. */
    val size: Int

    /** The box around all its places, or null when empty. */
    val bounds: BBox?

    fun get(id: OsmId): PlaceRecord?

    /** Places whose point or outline box meets [box]. */
    fun inBox(box: BBox, limit: Int = UNLIMITED): List<PlaceRecord>

    /** Places with tag [key] (any value when [value] is null; a `;` list matches by its parts). */
    fun byTag(key: String, value: String?, box: BBox? = null, limit: Int = UNLIMITED): List<PlaceRecord>

    /** Places in any of the category leaves [ids]. */
    fun byCategory(ids: Collection<String>, box: BBox? = null, limit: Int = UNLIMITED): List<PlaceRecord>

    /** Branches of any of the brands [ids] (name-suggestion-index ids). */
    fun byBrand(ids: Collection<String>, box: BBox? = null, limit: Int = UNLIMITED): List<PlaceRecord>

    /**
     * Places whose names, kinds or addresses contain the words of [text] (the last one may be unfinished), typos
     * forgiven when exact words find little. Those near [near] are always considered, so a common name still finds
     * the branch round the corner. Unranked: score them with [NameMatch].
     */
    fun text(text: String, near: LatLon? = null, box: BBox? = null, limit: Int = 200): List<PlaceRecord>

    /** About how many places carry [key] (with [value] when given). */
    fun estimate(key: String, value: String?): Int

    /** About how many places lie in [box]. */
    fun estimate(box: BBox): Int

    /** The outline it keeps of the area [id] (a park, a reserve, a national park), or null: a region's store keeps them ([Outlines]). */
    fun outline(id: OsmId): PlaceOutline? = null

    companion object {
        const val UNLIMITED = Int.MAX_VALUE
    }
}

/**
 * Places whose tags pass [filter], inside [box] (anywhere when null): looked up through the narrowest index, then checked.
 * Tags alone: no hours are read.
 */
fun PlaceSource.byFilter(filter: TagFilter, box: BBox? = null): List<PlaceRecord> =
    OfflineEvaluator(this).matches(Query.Tags(filter), EvalContext(hours = OpeningHoursContext.Default), box ?: bounds)

/**
 * Whether the source holds the place [p]: its box holds it, and a place of its own lies within [COVER_REACH_M] of it (the
 * user, 30 October: "What exactly is happening across the app when youre online vs offline?"). A region's box is not
 * what it covers: the Netherlands' store's reaches Antwerp and Aachen, where it holds nothing, so until then the answers
 * there were empty offline and the online sources were not asked. A place of its own is one by its own point, with no
 * outline or a small one: the outline of a country or a province that crosses the extract's border reaches far past
 * it. Anywhere on the land of a downloaded country a place, an address or a named path lies that near.
 */
fun PlaceSource.covers(p: LatLon): Boolean {
    // a closed store holds nothing (the app maintainer, 19 November, S2): an update closes the region's old store
    if (this is PlaceStore && closed) return false
    return try {
        if (size == 0 || bounds?.let { p in it } != true) return false
        inBox(BBox.around(p, COVER_REACH_M), COVER_PROBE).any { r ->
            val b = r.place.bbox
            (b == null || b.width <= COVER_SMALL_DEG && b.height <= COVER_SMALL_DEG) && Geo.distance(p, r.location) <= COVER_REACH_M
        }
    } catch (_: StoreClosedException) {
        false
    }
}

/**
 * Whether the source holds the whole of [box] ([covers]): its middle, its corners and the middles of its sides. A box
 * across a border, or out to sea, is held only in part: online, the network completes it.
 */
fun PlaceSource.coversAll(box: BBox): Boolean {
    val lats = doubleArrayOf(box.south, (box.south + box.north) / 2, box.north)
    val lons = doubleArrayOf(box.west, (box.west + box.east) / 2, box.east)
    return lats.all { lat -> lons.all { lon -> covers(LatLon(lat, lon)) } }
}

/** How near a place of a source's own must lie for it to hold a point ([covers]): 2 km. */
const val COVER_REACH_M = 2_000.0

/** The places [covers] looks at around a point, at most: one small one is enough. */
private const val COVER_PROBE = 64

/** The largest outline (degrees across) that still counts as a place by its own point ([covers]). */
private const val COVER_SMALL_DEG = 0.01

/** The [k] places nearest [p] that [accept] keeps, within [maxDistance] metres, nearest first: by growing boxes. */
fun PlaceSource.nearest(p: LatLon, k: Int, maxDistance: Double = 50_000.0, accept: (PlaceRecord) -> Boolean = { true }): List<PlaceRecord> {
    if (k <= 0 || size == 0) return emptyList()
    var radius = 250.0
    while (true) {
        val r = minOf(radius, maxDistance)
        val found = inBox(BBox.around(p, r)).filter(accept)
            .map { it to it.distanceTo(p) }
            .filter { it.second <= r }
            .sortedBy { it.second }
        if (found.size >= k || r >= maxDistance) return found.take(k).map { it.first }
        radius *= 3
    }
}

/** The places within [metres] of [center] that [accept] keeps, nearest first (to their outline when they have one). */
fun PlaceSource.within(center: LatLon, metres: Double, accept: (PlaceRecord) -> Boolean = { true }): List<PlaceRecord> {
    if (metres < 0 || size == 0) return emptyList()
    return inBox(BBox.around(center, metres)).asSequence()
        .filter(accept)
        .map { it to it.distanceTo(center) }
        .filter { it.second <= metres }
        .sortedBy { it.second }
        .map { it.first }
        .toList()
}

/**
 * The regions attached at once, each its own store file: lookups span all of them, and a place that two regions
 * share (on their border) comes back once.
 */
class Regions(stores: Collection<PlaceSource> = emptyList()) : PlaceSource {
    private val list = CopyOnWriteArrayList(stores)

    val stores: List<PlaceSource> get() = list.toList()

    fun attach(store: PlaceSource) {
        if (store !in list) list.add(store)
    }

    fun detach(store: PlaceSource) {
        list.remove(store)
    }

    override val size: Int get() = list.sumOf { ask(it, 0) { s -> s.size } }

    override val bounds: BBox? get() = list.mapNotNull { ask(it, null) { s -> s.bounds } }.reduceOrNull { a, b -> a.union(b) }

    override fun get(id: OsmId): PlaceRecord? {
        for (s in list) ask(s, null) { it.get(id) }?.let { return it }
        return null
    }

    override fun inBox(box: BBox, limit: Int) = merge(limit) { s -> if (meets(s, box)) s.inBox(box, limit) else emptyList() }

    override fun byTag(key: String, value: String?, box: BBox?, limit: Int) =
        merge(limit) { s -> if (box == null || meets(s, box)) s.byTag(key, value, box, limit) else emptyList() }

    override fun byCategory(ids: Collection<String>, box: BBox?, limit: Int) =
        merge(limit) { s -> if (box == null || meets(s, box)) s.byCategory(ids, box, limit) else emptyList() }

    override fun byBrand(ids: Collection<String>, box: BBox?, limit: Int) =
        merge(limit) { s -> if (box == null || meets(s, box)) s.byBrand(ids, box, limit) else emptyList() }

    override fun text(text: String, near: LatLon?, box: BBox?, limit: Int) =
        merge(limit * list.size.coerceAtLeast(1)) { s -> if (box == null || meets(s, box)) s.text(text, near, box, limit) else emptyList() }

    override fun estimate(key: String, value: String?): Int = list.sumOf { ask(it, 0) { s -> s.estimate(key, value) } }

    override fun estimate(box: BBox): Int = list.sumOf { ask(it, 0) { s -> if (meets(s, box)) s.estimate(box) else 0 } }

    override fun outline(id: OsmId): PlaceOutline? {
        for (s in list) ask(s, null) { it.outline(id) }?.let { return it }
        return null
    }

    private fun meets(s: PlaceSource, box: BBox): Boolean = ask(s, false) { it.bounds?.intersects(box) ?: false }

    /**
     * One question to one store: a store closed under the reader (an update or a delete detaches it, then closes it,
     * and a reader may hold the list from before) is a store that is no longer there, which answers
     * [none]; the other stores' answers stand (the app maintainer, 19 November, B3).
     */
    private inline fun <T> ask(s: PlaceSource, none: T, question: (PlaceSource) -> T): T {
        if (s is PlaceStore && s.closed) return none
        return try {
            question(s)
        } catch (_: StoreClosedException) {
            none
        }
    }

    private inline fun merge(limit: Int, lookup: (PlaceSource) -> List<PlaceRecord>): List<PlaceRecord> {
        // one snapshot: a region detached meanwhile is not read half-way
        val stores = list.toTypedArray()
        if (stores.size == 1) return ask(stores[0], emptyList(), lookup)
        val seen = HashSet<String>()
        val out = ArrayList<PlaceRecord>()
        for (s in stores) {
            for (r in ask(s, emptyList(), lookup)) {
                if (seen.add(r.place.key)) out += r
                if (out.size >= limit) return out
            }
        }
        return out
    }
}
