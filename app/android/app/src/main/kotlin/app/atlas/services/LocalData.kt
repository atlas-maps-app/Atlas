package app.atlas.services

import app.atlas.geo.BBox
import app.atlas.geo.Geo
import app.atlas.geo.LatLon
import app.atlas.model.OsmId
import app.atlas.model.Place
import app.atlas.model.Route
import app.atlas.places.Brand
import app.atlas.places.Brands
import app.atlas.places.Categories
import app.atlas.places.TagFilter
import app.atlas.providers.Overpass
import app.atlas.providers.OverpassArea
import app.atlas.providers.OverpassQl
import app.atlas.render.data.ElementType
import app.atlas.render.data.OsmElement
import app.atlas.render.data.PackBoxes
import app.atlas.render.data.PackFeatures
import app.atlas.render.data.PackReader
import app.atlas.route.OsmUnits
import app.atlas.route.WayNamer
import app.atlas.search.EvalContext
import app.atlas.search.MemoryPlaces
import app.atlas.search.OfflineEvaluator
import app.atlas.search.PlaceSource
import app.atlas.search.PlaceStore
import app.atlas.search.Query
import app.atlas.search.QueryResult
import app.atlas.search.Regions
import app.atlas.search.Selection
import app.atlas.search.byFilter
import app.atlas.search.covers
import app.atlas.search.coversAll
import app.atlas.search.walk
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.async
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.emitAll
import kotlinx.coroutines.flow.flow
import kotlinx.coroutines.flow.flowOn
import kotlinx.coroutines.flow.last
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.flow.transformWhile
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.selects.select
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull
import java.io.Closeable
import java.io.File
import java.io.IOException
import java.util.Locale
import java.util.concurrent.atomic.AtomicReference
import kotlin.math.abs

/**
 * An answer of [LocalData] and where it came from: null when nothing on the phone covers the place and it is offline.
 * [error] says why the online layer failed, when it did. [partial] when it holds only part of the area asked about (a
 * pack reaching over part of it, with the phone offline or Overpass failing): online, Overpass completes it.
 */
data class LocalAnswer<T>(val value: T, val origin: PlaceOrigin?, val error: String? = null, val partial: Boolean = false)

/**
 * The first of these answers that holds any (the phone's, where it holds some), else the last: for a screen that needs
 * one place of a kind (a café to shelter in), not every one, so it waits on the network only where the phone holds none.
 */
suspend fun <T> Flow<LocalAnswer<List<T>>>.soonest(): LocalAnswer<List<T>> {
    var last: LocalAnswer<List<T>>? = null
    transformWhile<LocalAnswer<List<T>>, Unit> { last = it; it.value.isEmpty() }.collect {}
    return last ?: LocalAnswer(emptyList(), null)
}

/** The address at a point: the street and house number, the postcode, the quarter and town, where it stands, and how it was found. */
data class LocalAddress(
    val street: String?,
    val housenumber: String?,
    val postcode: String?,
    val quarter: String?,
    val town: String?,
    /** Where the addressed house (or entrance) stands; null when only the street is known. */
    val at: LatLon?,
    /** The element carrying the address. */
    val id: OsmId?,
    /** Metres from the point asked about to the addressed house: 0 inside it; null when only the street is known. */
    val distanceM: Double?,
    val origin: PlaceOrigin,
) {
    /** "Westermarkt 13", or the street alone, or null. */
    val line: String? get() = street?.let { s -> housenumber?.let { "$s $it" } ?: s }
}

/** A named street or waterway with its lines (a way's geometry, or a waterway relation's member ways). */
data class LocalStreet(val id: OsmId, val name: String?, val ref: String?, val water: Boolean, val tags: Map<String, String>, val lines: List<List<LatLon>>)

/**
 * An area's closed rings ([holes] marks the inner ones), its area less the holes', and the paths asked for with it;
 * [pathsKept] false where its source keeps none (a place store's landscape, or a store from before paths were kept).
 */
class LocalOutline(val rings: List<List<LatLon>>, val holes: List<Boolean>, val areaM2: Double, val paths: List<List<LatLon>>, val pathsKept: Boolean = true)

/**
 * A bridge over a route: where along it (metres), the point, its name, the clearance under it for boats (the seamark's,
 * else `maxheight:physical`), the `maxheight` tagged on it, its clearance width, and every OSM element mapping it (a
 * road and its pavements are one bridge).
 */
data class LocalBridge(
    val along: Double,
    val at: LatLon,
    val name: String?,
    val clearance: Double?,
    val maxheight: Double?,
    val width: Double?,
    val ids: List<OsmId>,
)

/** One chain around: the brand and its branches, nearest first. */
data class LocalBrand(val brand: Brand, val branches: List<Place>)

/**
 * What is at a point: its address, the place it is in (a building, a church, a park), and the named places around;
 * [gap] where those could not be read at all.
 */
data class LocalHere(val address: LocalAddress?, val spot: Place?, val nearby: List<Place>, val origin: PlaceOrigin?, val gap: HereGap? = null)

/** Why the places around a point could not be read: the phone holds nothing for it, and the network is off, or failed. */
enum class HereGap { OFFLINE, UNANSWERED }

/**
 * A name to set over the map: a quarter ([water] false) or a large water, with where it may stand, likeliest first.
 * [rank] orders them: a water, then a quarter, a neighbourhood, a suburb.
 */
data class MapName(val name: String, val water: Boolean, val rank: Int, val points: List<LatLon>)

/**
 * The features' data on Atlas's own sources, offline first, in layers: the downloaded regions' place stores (FTS5 and
 * R*Tree, every tag), the map's packs ([PackFeatures]: the bundled Westerkerk, the renders' packs, city and country
 * packs, packs built from Overpass; full geometry, so outlines, streets and bridges), and Overpass online where nothing
 * on the phone covers the place, or covers only part of it. Places, brands and quests ask the stores first (whole
 * regions, indexed by category, brand and text), then the packs and, where those do not hold the place, the map's
 * windows ([WindowPlaces]: the data the map keeps beside its windows, and online theirs from Atlas's packs), as "What's
 * here" does; each lookup shows what the phone holds at once, and Overpass only adds to it ([placesAsFound]); addresses, street names, streets and bridges ask the packs first
 * (they hold the lines and outlines). Online, the names along a route, near a pin and the bridges along a line come
 * from Overpass as whole elements ([OnlineElements]), read by the packs' own code, so both answer alike.
 *
 * The calls that return plain values read files and must run off the main thread; the suspend ones switch themselves.
 */
class LocalData(
    private val stores: () -> PlaceSource?,
    private val packs: () -> PackFeatures?,
    /** The country of the map at a point, which the brands of the places there are matched in ([app.atlas.ui.search.HereContext.country]). */
    private val countryAt: (LatLon) -> String?,
    private val overpass: () -> Overpass? = { null },
    private val isOnline: () -> Boolean = { false },
    private val onClose: () -> Unit = {},
    /**
     * The map's data around a point within a radius, where no store or pack holds it ([HereWindows]: the window's, kept
     * or from Atlas's packs); null where there is none. Throws IOException where its read failed.
     */
    private val windows: suspend (at: LatLon, radiusM: Double) -> PackFeatures? = { _, _ -> null },
    /**
     * The places in the map's windows, for every other lookup where no store or pack holds the place ([WindowPlaces]:
     * the windows' kept data, and online their data from Atlas's packs); null for none.
     */
    private val windowPlaces: WindowPlaces? = null,
    /** How long a lookup waits at most for the windows Atlas's packs send ([WindowPlaces.fetched]): [WINDOW_PACKS_MS]. */
    private val windowWaitMs: Long = WINDOW_PACKS_MS,
) : Closeable {
    /** Elements asked of Overpass where no pack reaches: street names at a route's steps and near a pin, bridges along a line. */
    private val online = OnlineElements(overpass, isOnline)

    // ---- Places ---------------------------------------------------------------------------------------------------

    /**
     * Places within [radiusM] of [centre] whose tags pass [filter], nearest first, at most [limit]: [placesAsFound]'s
     * last answer, the whole. A screen that shows them takes [placesAsFound], or [soonest] where one is enough.
     */
    suspend fun places(centre: LatLon, radiusM: Double, filter: TagFilter, limit: Int = DEFAULT_LIMIT): LocalAnswer<List<Place>> =
        placesAsFound(centre, radiusM, filter, limit).last()

    /**
     * Places within [radiusM] of [centre] whose tags pass [filter], nearest first, at most [limit], as they are found:
     * first what the phone holds (a region's store, else the packs and the map's windows), at once; where that is only
     * part of the circle, online, the windows the phone keeps no data for from Atlas's packs, then Overpass for the whole
     * circle. Each answer holds all that is known by then, so the last is the whole; Overpass only adds to what the
     * phone showed and is never waited on before it (the user, 11 November: "The long press whats nearby is the only
     * lookup that works reliably"). Where nothing on the phone covers the circle and it is offline, one answer: none,
     * with no origin.
     */
    fun placesAsFound(centre: LatLon, radiusM: Double, filter: TagFilter, limit: Int = DEFAULT_LIMIT): Flow<LocalAnswer<List<Place>>> {
        val box = BBox.around(centre, radiusM)
        val within = { p: Place -> Geo.distance(centre, p.location) <= radiusM }
        return layered(centre, box, filter, within) { nearest(it, centre, limit) }
    }

    /** Places in [box] whose tags pass [filter], nearest its middle first, at most [limit]: the whole, as [places] gives it for a circle. */
    suspend fun places(box: BBox, filter: TagFilter, limit: Int = DEFAULT_LIMIT): LocalAnswer<List<Place>> =
        layered(box.center, box, filter, { it.location in box }) { nearest(it, box.center, limit) }.last()

    /**
     * The nearest places whose tags pass [filter] however far they are, for a kind none of which is near (the owner, 4
     * November: "Default should be no maximum distance pre set if there are no results"): from the region's store
     * holding [centre], all of it, else the packs within [FARTHER_PACKS_M], else the map's windows the phone holds
     * ([WindowPlaces.held]: those nearest first); where the phone holds none, from Overpass online within each of
     * [FARTHER_ONLINE_M] in turn until some are found. Nearest first, at most [limit].
     */
    suspend fun farther(centre: LatLon, filter: TagFilter, limit: Int = DEFAULT_LIMIT): LocalAnswer<List<Place>> = withContext(Dispatchers.IO) {
        storeCovering(centre)?.let { s ->
            val found = s.byFilter(filter, s.bounds ?: BBox.around(centre, FARTHER_PACKS_M)).map { it.place }
            if (found.isNotEmpty()) return@withContext LocalAnswer(nearest(found, centre, limit), PlaceOrigin.STORE)
        }
        packsCovering(centre)?.let { f ->
            val found = packPlaces(f, BBox.around(centre, FARTHER_PACKS_M)) { filter.matches(it) }
            if (found.isNotEmpty()) return@withContext LocalAnswer(nearest(found, centre, limit), PlaceOrigin.PACK)
        }
        heldWindows(BBox.around(centre, FARTHER_PACKS_M), centre)?.let { w ->
            val found = w.places.filter { filter.matches(it.tags) }
            if (found.isNotEmpty()) return@withContext LocalAnswer(nearest(found, centre, limit), PlaceOrigin.PACK)
        }
        var last = LocalAnswer<List<Place>>(emptyList(), null)
        for (r in FARTHER_ONLINE_M) {
            val got = askOverpass(filter, BBox.around(centre, r), FARTHER_WAIT_MS)
            if (got.value.isNotEmpty()) return@withContext got.copy(value = nearest(got.value, centre, limit))
            last = got
            // offline, or a question that failed: asking wider fails too
            if (got.origin == null || got.error != null) break
        }
        last
    }

    /**
     * The nearest places of each of [kinds] (their filters, by id) however far they are, for a list of kinds none of
     * which is near (the owner, 6 November: "no way to then extend the search until results for every kind turn up"):
     * where [farther] looks, from the region's store holding [centre], else the packs within [FARTHER_PACKS_M], else the
     * map's windows the phone holds, each read once for all of them; those the phone holds none of from Overpass online
     * within each of [FARTHER_ONLINE_M] in turn, as many in one question as it can take. Each kind as it is found,
     * nearest first, at most [limit]; at the end those found nowhere, with no places and why where the network could
     * not be asked or failed.
     */
    fun nearestEach(centre: LatLon, kinds: Map<String, TagFilter>, limit: Int = 1): Flow<Pair<String, LocalAnswer<List<Place>>>> = flow {
        val left = LinkedHashMap(kinds)
        storeCovering(centre)?.let { s ->
            val box = s.bounds ?: BBox.around(centre, FARTHER_PACKS_M)
            for ((id, filter) in kinds) {
                val found = s.byFilter(filter, box).map { it.place }
                if (found.isEmpty()) continue
                left -= id
                emit(id to LocalAnswer(nearest(found, centre, limit), PlaceOrigin.STORE))
            }
        }
        if (left.isNotEmpty()) packsCovering(centre)?.let { f ->
            val filters = left.values.toList()
            val all = packPlaces(f, BBox.around(centre, FARTHER_PACKS_M)) { tags -> filters.any { it.matches(tags) } }
            for ((id, filter) in left.toList()) {
                val found = all.filter { filter.matches(it.tags) }
                if (found.isEmpty()) continue
                left -= id
                emit(id to LocalAnswer(nearest(found, centre, limit), PlaceOrigin.PACK))
            }
        }
        if (left.isNotEmpty()) heldWindows(BBox.around(centre, FARTHER_PACKS_M), centre)?.let { w ->
            for ((id, filter) in left.toList()) {
                val found = w.places.filter { filter.matches(it.tags) }
                if (found.isEmpty()) continue
                left -= id
                emit(id to LocalAnswer(nearest(found, centre, limit), PlaceOrigin.PACK))
            }
        }
        var last = LocalAnswer<List<Place>>(emptyList(), null)
        wider@ for (r in FARTHER_ONLINE_M) {
            for (ids in askable(left)) {
                val got = askOverpass(TagFilter.Or(ids.map { left.getValue(it) }), BBox.around(centre, r), FARTHER_WAIT_MS)
                last = got
                // offline, or a question that failed: the next fails too
                if (got.origin == null || got.error != null) break@wider
                for (id in ids) {
                    val filter = left.getValue(id)
                    val found = got.value.filter { filter.matches(it.tags) }
                    if (found.isEmpty()) continue
                    left -= id
                    emit(id to got.copy(value = nearest(found, centre, limit)))
                }
            }
        }
        for (id in left.keys) emit(id to last.copy(value = emptyList()))
    }.flowOn(Dispatchers.IO)

    /**
     * [kinds]' ids in groups, each as many as one Overpass question can ask together ([OverpassSelectors]), in their
     * order; a kind that cannot be asked at all is left out.
     */
    private fun askable(kinds: Map<String, TagFilter>): List<List<String>> {
        val out = ArrayList<List<String>>()
        var group = ArrayList<String>()
        for ((id, filter) in kinds) {
            if (OverpassSelectors.of(filter) == null) continue
            val with = group + id
            if (group.isNotEmpty() && OverpassSelectors.of(TagFilter.Or(with.map { kinds.getValue(it) })) == null) {
                out += group
                group = arrayListOf(id)
            } else {
                group = ArrayList(with)
            }
        }
        if (group.isNotEmpty()) out += group
        return out
    }

    private fun layered(
        at: LatLon,
        box: BBox,
        filter: TagFilter,
        keep: (Place) -> Boolean,
        order: (List<Place>) -> List<Place>,
    ): Flow<LocalAnswer<List<Place>>> =
        asFound(at, box, { s -> s.byFilter(filter, box).map { it.place } }, { filter.matches(it) }, keep, order) { askOverpass(filter, box) }

    /**
     * The places in [box] as they are found: what the phone holds ([onPhone]) at once; where that is only part of
     * the box (or nothing), online, the windows the phone keeps no data for from Atlas's packs beside [ask]'s (Overpass's)
     * answer for the whole of it ([windowsBeside]: waited for first where they can make the box whole, else asked beside
     * it, and the packs' part shown once they came where Overpass has not answered by then); [ask]'s answer kept by
     * [keep] and sorted by [order]; where it failed, what the phone holds by then (with the windows the packs sent, waited
     * for what was left of the wait) with every place shown before it, and [ask]'s error. Nothing on the phone and
     * offline: [ask]'s answer alone (none, no origin).
     */
    private fun asFound(
        at: LatLon,
        box: BBox,
        fromStore: (PlaceSource) -> List<Place>,
        accept: (Map<String, String>) -> Boolean,
        keep: (Place) -> Boolean,
        order: (List<Place>) -> List<Place>,
        ask: suspend () -> LocalAnswer<List<Place>>,
    ): Flow<LocalAnswer<List<Place>>> = flow {
        var best = onPhone(at, box, fromStore, accept, keep, order)
        best?.let { emit(it) }
        if (best?.partial == false) return@flow
        // every place shown, by key, for a failure's answer
        val shown = LinkedHashMap<String, Place>()
        best?.value?.forEach { shown[it.key] = it }
        val available = online.available()
        val asked = windowsBeside(at, box, accept, show = { (found, whole) ->
            val got = LocalAnswer(order(found.filter(keep)), PlaceOrigin.PACK, partial = !whole)
            val before = best
            if (before == null || got.partial != before.partial || got.value.map { it.key } != before.value.map { it.key }) emit(got)
            best = got
            got.value.forEach { shown[it.key] = it }
        }, failed = { it.error != null }, ask = ask.takeIf { available })
        val phone = best
        val got = when {
            asked != null -> asked
            // not asked: the packs made the box whole, or Overpass cannot be asked, where nothing on the phone says so
            phone == null -> ask()
            else -> return@flow
        }
        // where it failed, what the phone holds by now (the windows the packs were asked for that came meanwhile too),
        // with every place shown before it, each once, now's copy first (the app maintainer, 19 November 2026, batch 6
        // A3: what it held by now could be fewer than were shown, where another lookup had let the windows go
        // meanwhile; 38ddafa1 kept what it had shown); where that read fails, what was shown
        val now = when {
            got.error == null -> null
            phone?.origin == PlaceOrigin.STORE -> phone
            else -> {
                val read = orNull { onPhone(at, box, fromStore, accept, keep, order) }
                val base = read ?: phone
                if (base == null || shown.isEmpty()) base
                else base.copy(value = order((read?.value.orEmpty() + shown.values).distinctBy { it.key }.filter(keep)))
            }
        }
        emit(now?.copy(error = got.error) ?: got.copy(value = order(got.value.filter(keep))))
    }.flowOn(Dispatchers.IO)

    /**
     * The places in [box] the phone holds: a region's store covering [at] ([fromStore] reads it), when it has some or no
     * pack or window holds [at] (a region answers fully; a pack holding the place too is asked only when the store has
     * none), else the packs and the map's windows ([packsAndWindows]), their places whose tags [accept] keeps. [keep]
     * filters and [order] sorts them. Partial when what answered does not hold the whole box. Null when nothing on the
     * phone holds [at] or the box.
     */
    private fun onPhone(
        at: LatLon,
        box: BBox,
        fromStore: (PlaceSource) -> List<Place>,
        accept: (Map<String, String>) -> Boolean,
        keep: (Place) -> Boolean,
        order: (List<Place>) -> List<Place>,
    ): LocalAnswer<List<Place>>? {
        val store = storeCovering(at)
        store?.let { s ->
            val found = fromStore(s).filter(keep)
            // the packs are read only where the store has none (a region answers fully, and reading a pack is slow)
            if (found.isNotEmpty() || packsCovering(at) == null) return LocalAnswer(order(found), PlaceOrigin.STORE, partial = !s.coversAll(box))
        }
        val packed = packsAndWindows(at, box, accept, windowsToo = store == null) ?: return null
        return LocalAnswer(order(packed.first.filter(keep)), PlaceOrigin.PACK, partial = !packed.second)
    }

    /**
     * The places in [box] whose tags [accept] keeps from the packs covering [at] and, where they do not hold the whole
     * box ([windowsToo]), from the map's windows the phone holds there ([WindowPlaces.held]), with whether the two hold
     * the whole box; null where neither holds any of it.
     */
    private fun packsAndWindows(at: LatLon, box: BBox, accept: (Map<String, String>) -> Boolean, windowsToo: Boolean = true): Pair<List<Place>, Boolean>? {
        val pack = packsCovering(at)
        val windows = if (windowsToo && pack?.covers(box) != true) heldWindows(box, at) else null
        return joined(pack, windows, box, accept)
    }

    /**
     * [pack]'s places in [box] whose tags [accept] keeps and then [windows]', and whether the two hold the whole box: the
     * pack where its box holds the whole, else the windows each of the box's (the app maintainer, 18 November 2026,
     * batch 5 A2: a pack's box is no proof of what it holds, so a window past a border inside it, the pack's place for
     * none, no longer counts as held by it, as it did before batch 4 too).
     */
    private fun joined(pack: PackFeatures?, windows: WindowPlaces.Held?, box: BBox, accept: (Map<String, String>) -> Boolean): Pair<List<Place>, Boolean>? {
        if (pack == null && windows == null) return null
        val found = pack?.let { packPlaces(it, box, accept) }.orEmpty() +
            windows?.places?.filter { p -> (p.bbox?.intersects(box) ?: (p.location in box)) && accept(p.tags) }.orEmpty()
        val whole = pack?.covers(box) == true || windows?.covers(box) == true
        return found.distinctBy { it.key } to whole
    }

    /**
     * [packsAndWindows] again, online, once the windows meeting [box] that the phone keeps no data for came from Atlas's
     * packs ([WindowPlaces.fetched], waited for at most [WINDOW_PACKS_MS] where they make the box whole, or with
     * [waitForPart]; else the nearest asked for and not waited for); null offline, or where no pack and no window holds
     * any of the box.
     */
    private suspend fun fetchedWindows(
        at: LatLon,
        box: BBox,
        accept: (Map<String, String>) -> Boolean,
        waitForPart: Boolean = false,
    ): Pair<List<Place>, Boolean>? {
        val w = windowPlaces ?: return null
        if (!isOnline() || storeCovering(at) != null) return null
        val pack = packsCovering(at)
        if (pack?.covers(box) == true) return null
        val held = try {
            w.fetched(box, at, windowWaitMs, waitForPart)
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            null
        }
        return joined(pack, held, box, accept)
    }

    /**
     * [ask]'s answer (Overpass's, for the whole of [box]; null where it cannot be asked), online, with the windows meeting
     * the box that the phone keeps no data for from Atlas's packs beside it ([WindowPlaces.start]), the packs' and the
     * windows' places in the box whose tags [accept] keeps [show]n as they come, with whether they hold the box whole (the
     * app maintainer, 18 November 2026, batch 5 A1: where they could not make it whole they were not waited for, so a
     * failure at once answered before they came, and with Overpass slow they showed only once it answered). Where what
     * the packs send can make the box whole, where none is asked of them, or where there is no [ask], they are waited
     * for, at most [windowWaitMs], and shown, and [ask] is asked after them where the box is still not whole, as before.
     * Where they cannot, [ask] is asked at once beside them: they are shown once they came or the wait is over, where
     * [ask] has not answered by then; where it [failed], its answer waits for those still coming, for what is left of the
     * wait, and they are shown before it (the app maintainer, 23 November 2026, batch 7 point 3: they were not, so the
     * answer held what the phone held as the caller read it again, by when another lookup could have let them go). So
     * no answer comes later than on 38ddafa1, which waited for the windows before it asked. Null where [ask] was not
     * asked (the windows made the box whole, or there is none).
     * Offline, where a region's store covers [at], where a pack covers the whole box, or with no windows: [ask] alone.
     * The windows are let go once they came or the wait is over, not when [ask] answers (the app maintainer, 19
     * November 2026, batch 6 B15: up to 40 s a server, so the lookups meanwhile had their windows go in theirs).
     */
    private suspend fun <T> windowsBeside(
        at: LatLon,
        box: BBox,
        accept: (Map<String, String>) -> Boolean,
        show: suspend (Pair<List<Place>, Boolean>) -> Unit,
        failed: (T) -> Boolean,
        ask: (suspend () -> T)?,
    ): T? {
        val w = windowPlaces
        // the fetch made, closed where the lookup is cancelled as it starts (the app maintainer, 19 November 2026,
        // batch 6 A4: `withContext` dropped it, so its windows stayed waited for, and every other lookup's went in
        // their place)
        val made = AtomicReference<WindowPlaces.Fetch?>()
        val started = if (w == null || !isOnline()) null else try {
            withContext(Dispatchers.IO) {
                try {
                    val pack = packsCovering(at)
                    if (storeCovering(at) != null || pack?.covers(box) == true) null
                    else pack to w.start(box, at, windowWaitMs).also { made.set(it) }
                } catch (e: CancellationException) {
                    throw e
                } catch (e: Exception) {
                    made.getAndSet(null)?.close()
                    null
                }
            }
        } catch (e: CancellationException) {
            made.getAndSet(null)?.close()
            throw e
        }
        if (started == null) return ask?.invoke()
        val (pack, fetch) = started
        return fetch.use { f ->
            // what the packs and the windows hold once those asked for came, or the wait is over; null where none. A
            // pack that does not read holds nothing there, as where there is none, so Overpass is asked (the app
            // maintainer, 19 November 2026, batch 6 A5: it threw through the lookup, where 38ddafa1 asked Overpass);
            // and the windows let go then, read, cancelled or failed: Overpass may take 40 s a server, and the lookups
            // meanwhile would have their windows go in these (batch 6 B15). What they brought is shown, and a
            // failure's answer holds what was shown (batch 6 A3)
            val landed = suspend {
                try {
                    withContext(Dispatchers.IO) {
                        val held = orNull { f.landed() }
                        orNull { joined(pack, held, box, accept) } ?: joined(null, held, box, accept)
                    }
                } finally {
                    f.close()
                }
            }
            if (!f.asks || f.makesWhole || ask == null) {
                val got = landed()
                if (got != null) show(got)
                if (got?.second == true || ask == null) null else ask()
            } else coroutineScope {
                val asking = async { ask() }
                val coming = async { landed() }
                // Overpass's answer first, where both are in
                select {
                    asking.onAwait { got ->
                        if (failed(got)) coming.await()?.let { show(it) } else coming.cancel()
                        got
                    }
                    coming.onAwait { got ->
                        if (got != null) show(got)
                        asking.await()
                    }
                }
            }
        }
    }

    /** [read]'s value, or null where it failed (a window's file that did not read). */
    private suspend fun <T> orNull(read: suspend () -> T): T? = try {
        read()
    } catch (e: CancellationException) {
        throw e
    } catch (e: Exception) {
        null
    }

    /** The map's windows the phone holds meeting [box], nearest [at] first ([WindowPlaces.held]); null where none, or where they did not read. */
    private fun heldWindows(box: BBox, at: LatLon): WindowPlaces.Held? = try {
        windowPlaces?.held(box, at)
    } catch (e: Exception) {
        null
    }

    /**
     * The places the packs and the map's windows on the phone hold within [radiusM] of [centre] whose tags pass
     * [filter], nearest first, at most [limit], with every tag; [LocalAnswer.partial] when they hold only part of the
     * circle (online, [inWindowPacks] and Overpass complete it). Null when no pack covers [centre] and no window the
     * phone holds meets the circle. For the screens that ask a region's store and Overpass themselves; reads files, so
     * call it off the main thread.
     */
    fun inPacks(centre: LatLon, radiusM: Double, filter: TagFilter, limit: Int = DEFAULT_LIMIT): LocalAnswer<List<Place>>? {
        val box = BBox.around(centre, radiusM)
        val (found, whole) = packsAndWindows(centre, box, { filter.matches(it) }) ?: return null
        return LocalAnswer(nearest(found.filter { Geo.distance(centre, it.location) <= radiusM }, centre, limit), PlaceOrigin.PACK, partial = !whole)
    }

    /**
     * [inPacks] once, online, the map's windows in the circle the phone keeps no data for came from Atlas's packs (not
     * Overpass), waited for at most [WINDOW_PACKS_MS], where they make the circle's box whole ([WindowPlaces.fetched]);
     * at once where they cannot, the nearest asked for all the same. [waitForPart] for a screen that asks nothing after
     * (the search's pool): they are waited for however much of the circle they make. A screen that asks Overpass after
     * them takes [beside]. Null offline, where a region's store covers [centre], or where nothing holds any of the
     * circle.
     */
    suspend fun inWindowPacks(
        centre: LatLon,
        radiusM: Double,
        filter: TagFilter,
        limit: Int = DEFAULT_LIMIT,
        waitForPart: Boolean = false,
    ): LocalAnswer<List<Place>>? =
        withContext(Dispatchers.IO) {
            val box = BBox.around(centre, radiusM)
            val (found, whole) = fetchedWindows(centre, box, { filter.matches(it) }, waitForPart) ?: return@withContext null
            LocalAnswer(nearest(found.filter { Geo.distance(centre, it.location) <= radiusM }, centre, limit), PlaceOrigin.PACK, partial = !whole)
        }

    /**
     * [ask]'s answer (Overpass's, for the whole circle; null where it cannot be asked), online, with the map's windows in
     * the circle that the phone keeps no data for from Atlas's packs beside it, as [windowsBeside] runs them: [show] gets
     * [inPacks]' answer once they came (waited for first where they can make the circle whole, else at most until the
     * wait is over, where [ask] has not answered by then); where [ask] [failed], it waits for those still coming, for what
     * is left of the wait, and [show] gets them before it answers (the app maintainer, 23 November 2026, batch 7 point
     * 3: [inPacks] read after it held them only while no other lookup had let them go). Null where [ask] was not asked:
     * the windows made the circle whole, or there is no [ask]. For the screens that show the phone's part of a circle
     * before Overpass's whole; [show] runs in the caller's coroutine, so a flow may emit in it.
     */
    suspend fun <T> beside(
        centre: LatLon,
        radiusM: Double,
        filter: TagFilter,
        limit: Int = DEFAULT_LIMIT,
        show: suspend (LocalAnswer<List<Place>>) -> Unit = {},
        failed: (T) -> Boolean,
        ask: (suspend () -> T)?,
    ): T? = windowsBeside(centre, BBox.around(centre, radiusM), { filter.matches(it) }, { (found, whole) ->
        show(LocalAnswer(nearest(found.filter { Geo.distance(centre, it.location) <= radiusM }, centre, limit), PlaceOrigin.PACK, partial = !whole))
    }, failed, ask)

    /** The chains trading in [box] (shops, eateries, banks, fuel, hotels), most branches first, at most [limit]: [brandsAsFound]'s last answer. */
    suspend fun brands(box: BBox, limit: Int = DEFAULT_LIMIT): LocalAnswer<List<LocalBrand>> = brandsAsFound(box, limit).last()

    /** The chains trading in [box], most branches first, at most [limit], as they are found ([placesAsFound]'s answers). */
    fun brandsAsFound(box: BBox, limit: Int = DEFAULT_LIMIT): Flow<LocalAnswer<List<LocalBrand>>> {
        val centre = box.center
        val brand = TagFilter.Or(listOf(TagFilter.Has("brand"), TagFilter.Has("brand:wikidata")))
        return asFound(centre, box, { s -> s.inBox(box).filter { it.brand != null && isTrade(it.tags) }.map { it.place } }, ::isTrade, { true }, { it }) {
            askOverpass(brand, box)
        }.map { chains(it, box, limit) }
    }

    /** [answer]'s places in [box] as the chains among them, most branches first, at most [limit]. */
    private fun chains(answer: LocalAnswer<List<Place>>, box: BBox, limit: Int): LocalAnswer<List<LocalBrand>> {
        val centre = box.center
        val country = countryAt(centre)
        val byBrand = LinkedHashMap<String, MutableList<Place>>()
        val brands = HashMap<String, Brand>()
        for (p in answer.value) {
            if (!isTrade(p.tags) || p.location !in box) continue
            val b = Brands.forTags(p.tags, country) ?: continue
            brands[b.id] = b
            byBrand.getOrPut(b.id) { ArrayList() } += p
        }
        val chains = byBrand.map { (id, list) -> LocalBrand(brands.getValue(id), nearest(list, centre, Int.MAX_VALUE)) }
            .sortedWith(compareByDescending<LocalBrand> { it.branches.size }.thenBy { Geo.distance(centre, it.branches.first().location) })
        return LocalAnswer(chains.take(limit), answer.origin, answer.error, answer.partial)
    }

    /** The branches of brand [id] (a name-suggestion-index id) within [radiusM] of [centre], nearest first: [branchesAsFound]'s last answer. */
    suspend fun branches(id: String, centre: LatLon, radiusM: Double): LocalAnswer<List<Place>> = branchesAsFound(id, centre, radiusM).last()

    /**
     * The branches of brand [id] within [radiusM] of [centre], nearest first, as they are found, as [placesAsFound]
     * gives places: the phone's at once, then online what completes them. A brand Atlas does not know is not asked online.
     * The country there is asked in the flow, off the caller's thread (the app maintainer, 18 November 2026: the sheet
     * made the flow on the main thread, and the regions' places were asked there).
     */
    fun branchesAsFound(id: String, centre: LatLon, radiusM: Double): Flow<LocalAnswer<List<Place>>> = flow {
        val box = BBox.around(centre, radiusM)
        val within = { p: Place -> Geo.distance(centre, p.location) <= radiusM }
        val country = countryAt(centre)
        val ofBrand = { t: Map<String, String> -> isTrade(t) && Brands.forTags(t, country)?.id == id }
        val order = { list: List<Place> -> nearest(list, centre, Int.MAX_VALUE) }
        val brand = Brands.byId(id)
        val filter = brand?.wikidata?.let { TagFilter.Equals("brand:wikidata", it) } ?: brand?.let { TagFilter.Equals("brand", it.brand) }
        emitAll(
            asFound(centre, box, { s -> s.byBrand(listOf(id), box).map { it.place } }, ofBrand, within, order) {
                if (filter == null) LocalAnswer(emptyList(), null)
                else askOverpass(filter, box).let { got -> got.copy(value = got.value.filter { ofBrand(it.tags) }) }
            },
        )
    }.flowOn(Dispatchers.IO)

    /**
     * The places in [box] a passer-by could be asked about (named, of a category, with every tag, so only what is
     * truly unmapped is asked): from a region's store, else the packs and the map's windows, else Overpass online.
     * Never from map labels.
     */
    suspend fun quests(box: BBox): LocalAnswer<List<Place>> {
        val centre = box.center
        val askable = { p: Place -> p.id != null && p.tags["name"] != null && Categories.of(p.tags) != null && p.location in box }
        return asFound(centre, box, { s -> s.inBox(box).map { it.place } }, { "name" in it }, askable, { it }) {
            val op = overpass()?.takeIf { isOnline() } ?: return@asFound LocalAnswer(emptyList(), null)
            askOnline {
                val bbox = String.format(Locale.ROOT, "%.6f,%.6f,%.6f,%.6f", box.south, box.west, box.north, box.east)
                op.places("[out:json][timeout:25];nwr[name][~\"^(amenity|shop|tourism|leisure|craft)$\"~\".\"]($bbox);out tags center 300;").filter(askable)
            }
        }.last()
    }

    // ---- Where ----------------------------------------------------------------------------------------------------

    /**
     * The address at [at], offline: from the packs, the building whose outline holds the point (its own address, or the
     * nearest address point inside it), else the nearest address within [HOUSE_M], with the street within [STREET_M]
     * when no house is near; else a region's address table. The quarter and town come from the place areas holding
     * the point, a region's place records or the nearest place labels, the town also from the address's own city.
     * Null when nothing on the phone covers the point.
     */
    fun address(at: LatLon): LocalAddress? {
        val store = storeCovering(at)
        packsCovering(at)?.let { f -> fromPacks(f, at, store)?.let { return it } }
        return store?.let { fromStore(it, at) }
    }

    private fun fromPacks(f: PackFeatures, at: LatLon, store: PlaceSource?): LocalAddress? {
        val house = f.addressAt(at, HOUSE_M)
        val street = house?.street ?: f.streetName(at, null, STREET_M)
        val t = house?.element?.tags.orEmpty()
        val where = whereIs(f, at, store, t["addr:city"])
        if (street == null && where.first == null) return null
        return LocalAddress(
            street, house?.housenumber, t["addr:postcode"], where.first, where.second,
            house?.at, house?.let { PackFeatures.osmId(it.element) }, house?.distance, PlaceOrigin.PACK,
        )
    }

    private fun fromStore(s: PlaceSource, at: LatLon): LocalAddress? {
        // a store a region's update closed under the question answers nothing; the others stand (round 1d, point 4: this
        // reads the stores themselves, not through Regions.ask)
        val found = storesOf(s).mapNotNull { st ->
            try { st.nearestAddress(at, HOUSE_M) } catch (_: app.atlas.search.StoreClosedException) { null }
        }.minByOrNull { it.distanceTo(at) } ?: return null
        val t = found.tags
        val (quarter, town) = placeNames(s, at)
        return LocalAddress(
            t["addr:street"] ?: t["addr:place"], t["addr:housenumber"], t["addr:postcode"], quarter, town ?: t["addr:city"],
            found.location, found.id, found.distanceTo(at), PlaceOrigin.STORE,
        )
    }

    /**
     * The quarter and town of [at]: the place areas holding it (packs that carry them), else a region store's place
     * records, else the nearest place labels in the packs (looked for in growing boxes, so a dense pack is read only as
     * far as the nearest label); the town also from the address's own city.
     */
    private fun whereIs(f: PackFeatures, at: LatLon, store: PlaceSource?, city: String?): Pair<String?, String?> {
        val held = f.containing(at) { it.tag("place") != null && it.tag("name") != null }
        var quarter = held.firstOrNull { it.element.tag("place") in QUARTERS }?.element?.tag("name")
        var town = held.firstOrNull { it.element.tag("place") in TOWNS }?.element?.tag("name")
        if ((quarter == null || town == null) && store != null) {
            val (q, t) = placeNames(store, at)
            quarter = quarter ?: q
            town = town ?: t
        }
        if (quarter == null) quarter = nearestLabel(f, at, QUARTERS, QUARTER_M)
        if (town == null) town = city ?: nearestLabel(f, at, TOWNS, TOWN_LABEL_M)
        return quarter to town
    }

    private fun nearestLabel(f: PackFeatures, at: LatLon, kinds: Set<String>, withinM: Double): String? {
        var r = LABEL_FIRST_M
        while (true) {
            val reach = minOf(r, withinM)
            val found = f.elements(BBox.around(at, reach)) { it.type == ElementType.NODE && it.tag("place") in kinds && it.tag("name") != null }
                .map { it to Geo.distance(at.lat, at.lon, it.lat, it.lon) }
                .filter { it.second <= reach }
                .minByOrNull { it.second }
            // Nearer than the reach is nearest of all: anything nearer would be inside this box too.
            if (found != null) return found.first.tag("name")
            if (reach >= withinM) return null
            r *= 3
        }
    }

    private fun placeNames(s: PlaceSource, at: LatLon): Pair<String?, String?> {
        fun nearestOf(kinds: Set<String>, withinM: Double): String? = kinds.flatMap { k -> s.byTag("place", k, BBox.around(at, withinM)) }
            .filter { it.tags["name"] != null && it.distanceTo(at) <= withinM }
            .minByOrNull { it.distanceTo(at) }?.tags?.get("name")
        return nearestOf(QUARTERS, QUARTER_M) to nearestOf(TOWNS, TOWN_M)
    }

    /**
     * The name of the street (or canal, for a boat) at [at] within [withinM]: the one running along [bearing] wins, a
     * street merely crossing there only when nothing runs along; with no bearing, the nearest. From the packs; null
     * where none covers the point. In [language] when the street's name is mapped in it.
     */
    fun wayName(at: LatLon, bearing: Double?, withinM: Double = PackFeatures.NEAR_M, language: String? = null): String? =
        packsCovering(at)?.streetName(at, bearing, withinM, language)

    /**
     * [wayName] as the router's street namer (BRouter's data has no names), for the steps of a route. Online, the steps
     * no pack covers are named from one Overpass request for all of them ([OnlineElements.streetsAt]), made when the
     * route hands over its points ([WayNamer.forPoints]) and waited for at most [NAMES_WAIT_MS]; the router's thread
     * waits, as it did for the map tiles.
     */
    fun wayNamer(language: String? = null): WayNamer = object : WayNamer {
        override fun name(at: LatLon, bearing: Double): String? = wayName(at, bearing, PackFeatures.NEAR_M, language)

        override fun forPoints(points: List<LatLon>): WayNamer {
            val missing = points.filter { packsCovering(it) == null }
            if (missing.isEmpty() || !online.available()) return this
            val fetched = runBlocking { withTimeoutOrNull(NAMES_WAIT_MS) { online.streetsAt(missing, PackFeatures.NEAR_M) } } ?: return this
            return WayNamer { at, bearing ->
                if (packsCovering(at) != null) wayName(at, bearing, PackFeatures.NEAR_M, language)
                else fetched.streetName(at, bearing, PackFeatures.NEAR_M, language)
            }
        }
    }

    /**
     * The nearest named street (or canal) within [withinM] of [at], whichever way it runs ("from Prinsengracht"): from
     * the packs where they cover the point, else online from Overpass around it; null when neither can say.
     */
    suspend fun streetNear(at: LatLon, withinM: Double = NEAREST_M, language: String? = null): String? = withContext(Dispatchers.IO) {
        packsCovering(at)?.let { return@withContext it.streetName(at, null, withinM, language) }
        online.streetsAt(listOf(at), withinM)?.streetName(at, null, withinM, language)
    }

    /** The named streets and waterways meeting [box], from the packs. */
    fun streets(box: BBox): List<LocalStreet> = packsMeeting(box)?.streets(box).orEmpty().map { s ->
        LocalStreet(
            PackFeatures.osmId(s.element), s.name, s.ref, s.water, s.element.tagsOrEmpty,
            s.lines.map { g -> (0 until g.size).filter { !g.isNull(it) }.map { LatLon(g.lat[it], g.lon[it]) } },
        )
    }

    /**
     * The outline of the area [id] (a park, a reserve, a national park) as a downloaded region's element pack holds it, with
     * the ways whose `highway` is one of [paths] meeting [box] (its box): what a park's plan draws, offline. Null where no
     * pack holds the area whole (a node, a relation whose members the extract cut off, a region kept as the country's tiles).
     */
    fun outlineOf(id: OsmId, box: BBox, paths: Set<String> = emptySet()): LocalOutline? {
        val f = packsMeeting(box) ?: return null
        val type = when (id.type) {
            app.atlas.model.OsmType.NODE -> return null
            app.atlas.model.OsmType.WAY -> ElementType.WAY
            app.atlas.model.OsmType.RELATION -> ElementType.RELATION
        }
        val me = f.elements(box) { it.type == type && it.id == id.id }.firstOrNull() ?: return null
        val o = PackFeatures.outlineOf(me) ?: return null
        val rings = o.starts.indices.map { r ->
            val end = if (r + 1 < o.starts.size) o.starts[r + 1] else o.coords.size / 2
            (o.starts[r] until end).map { LatLon(o.coords[2 * it + 1], o.coords[2 * it]) }
        }
        val lines = if (paths.isEmpty()) emptyList() else f.elements(box) { it.type == ElementType.WAY && it.tag("highway") in paths }
            .flatMap(PackFeatures::linesOf)
            .map { g -> (0 until g.size).filter { !g.isNull(it) }.map { LatLon(g.lat[it], g.lon[it]) } }
            .filter { it.size >= 2 }
        return LocalOutline(rings, o.inner.toList(), o.areaM2, lines)
    }

    /**
     * The outline of the area [id] as a downloaded region's place store keeps it, simplified for a plan, with the paths in
     * it where the store keeps them (an area up to 3 km across: [app.atlas.search.Outlines]), for a park, a reserve or a
     * national park where no element pack holds it (a country kept as its tiles). Null where the store keeps none (a
     * region imported from Overpass, a national park beyond it).
     */
    fun storedOutline(id: OsmId): LocalOutline? {
        val o = stores()?.outline(id) ?: return null
        return LocalOutline(o.rings, o.inner, o.areaM2, o.paths.orEmpty(), pathsKept = o.paths != null)
    }

    /**
     * The bridges over [route], in order along it: from the packs where they hold the whole of it, else (online) from
     * the packs and Overpass along it together, one request for the line ([OnlineElements.bridgesAlong]).
     */
    suspend fun bridges(route: Route): List<LocalBridge> = withContext(Dispatchers.IO) {
        val line = route.points
        val box = BBox.of(line) ?: return@withContext emptyList()
        val packs = packsMeeting(box)
        if (line.size < 2 || packs?.covers(box) == true || !online.available()) return@withContext packs?.let { bridgesIn(it, line) }.orEmpty()
        val fetched = online.bridgesAlong(line, BRIDGE_M)
        val sources = packs?.sources.orEmpty() + fetched?.sources.orEmpty()
        if (sources.isEmpty()) emptyList() else bridgesIn(PackFeatures(sources), line)
    }

    /** The bridges [line] passes, in order along it, from the packs alone. */
    fun bridges(line: List<LatLon>): List<LocalBridge> {
        if (line.size < 2) return emptyList()
        return bridgesIn(packsMeeting(BBox.of(line) ?: return emptyList()) ?: return emptyList(), line)
    }

    /**
     * The bridges [line] passes in [f], in order along it: every bridge way crossing it and every bridge outline it
     * passes through, the ways of one bridge (a road and its pavements, within [SAME_M] along) as one.
     */
    private fun bridgesIn(f: PackFeatures, line: List<LatLon>): List<LocalBridge> {
        val crossings = f.bridges(line)
        val out = ArrayList<LocalBridge>()
        var i = 0
        while (i < crossings.size) {
            var j = i + 1
            while (j < crossings.size && crossings[j].along - crossings[i].along < SAME_M) j++
            val group = crossings.subList(i, j)
            // The outline's tags first (it is the bridge itself), then each way's.
            val tags = group.sortedBy { if (it.element.tag("man_made") == "bridge") 0 else 1 }.map { it.element.tagsOrEmpty }
            fun first(vararg keys: String): String? = keys.firstNotNullOfOrNull { k -> tags.firstNotNullOfOrNull { it[k] } }
            val mid = group[group.size / 2]
            out += LocalBridge(
                along = mid.along,
                at = mid.at,
                name = first("seamark:name", "bridge:name") ?: tags.firstNotNullOfOrNull { t -> t["name"]?.takeIf { t["man_made"] == "bridge" || "highway" !in t } }
                    ?: first("name"),
                clearance = first("seamark:bridge:clearance_height", "seamark:bridge:clearance_height_closed", "maxheight:physical")?.let(OsmUnits::metres),
                maxheight = first("maxheight")?.let(OsmUnits::metres),
                width = first("seamark:bridge:clearance_width")?.let(OsmUnits::metres),
                ids = group.map { PackFeatures.osmId(it.element) }.distinct(),
            )
            i = j
        }
        return out
    }

    /**
     * What is at [at] for "What's here": its address, the place it is in (the building [spotId] where a press on the map
     * named one; else the place whose outline holds the point, else a named place within [SPOT_POINT_M]), and the named
     * places Atlas lists within [radiusM], measured to their outlines, nearest first.
     */
    suspend fun whatsHere(at: LatLon, radiusM: Double = NEARBY_M, spotId: OsmId? = null): LocalHere = withContext(Dispatchers.IO) {
        val box = BBox.around(at, radiusM)
        val store = storeCovering(at)
        // the map's packs, else (nothing on the phone holds the point) the map's window data, kept or from Atlas's packs
        val pack = packsCovering(at) ?: if (store == null) windowAround(at, radiusM) else null
        val address = pack?.let { fromPacks(it, at, store) } ?: store?.let { fromStore(it, at) }
        val listed = { t: Map<String, String> -> t["name"] != null && Categories.of(t) != null }
        var gap: HereGap? = null
        // The places around with their distance to the point (to their outline when they have one).
        val (around, origin) = when {
            store != null -> store.inBox(box).filter { it.category != null && it.tags["name"] != null }
                .map { it.place to it.distanceTo(at) } to PlaceOrigin.STORE
            pack != null -> pack.elements(box) { e -> e.tags?.let { listed(it) && keeps(e, it) } == true }
                .mapNotNull { e -> PackFeatures.place(e)?.let { it to PackFeatures.distance(e, at) } } to PlaceOrigin.PACK
            else -> {
                // the last resort, never waited on long: Overpass's one query at a time is the map's windows' and searches' too
                val got = askOverpass(TagFilter.Has("name"), box, withinMs = HERE_ONLINE_MS)
                gap = when {
                    got.origin == null -> HereGap.OFFLINE
                    got.error != null -> HereGap.UNANSWERED
                    else -> null
                }
                got.value.filter { listed(it.tags) }.map { it to Geo.distance(at, it.location) } to got.origin
            }
        }
        val near = around.filter { it.second <= radiusM }.sortedBy { it.second }
        // the building a press on the map named (the one the map drew under the finger), by its own element near where
        // the press met it; else the place whose outline holds the point
        val named = spotId?.let { id ->
            val box = BBox.around(at, NAMED_M)
            store?.inBox(box)?.firstOrNull { it.place.id == id }?.place
                ?: pack?.elements(box) { e -> e.id == id.id && e.type.json == id.type.name.lowercase() }?.firstOrNull()?.let { PackFeatures.place(it) }
        }
        val spot = named ?: pack?.let { f ->
            f.containing(at) { e -> e.tag("name") != null || e.tag("building") != null }
                .firstOrNull { it.element.tag("place") == null && it.element.tag("boundary") == null }
                ?.let { PackFeatures.place(it.element) }
        } ?: store?.let { s ->
            s.inBox(BBox.around(at, SPOT_POINT_M))
                .filter { r -> r.place.bbox?.let { b -> b.width > 0 && b.height > 0 && at in b } == true && (r.tags["name"] != null || r.tags["building"] != null) }
                .minByOrNull { r -> r.place.bbox!!.let { it.width * it.height } }?.place
        } ?: near.firstOrNull { it.second <= SPOT_POINT_M }?.first
        val nearby = near.map { it.first }.filter { it.key != spot?.key }.distinctBy { it.key }.take(NEARBY_MAX)
        LocalHere(address, spot, nearby, origin ?: address?.origin, gap)
    }

    /**
     * The place a short tap on a building opens (ENGINE.md step 6, [app.atlas.mapview.MapHit.OnFeature]): the building
     * [id] the map drew under the finger where Atlas lists it as a place (named, of a category: a church, a museum, a
     * shop that is its building); else the listed place in it nearest to where the tap met it ([at]: the shop behind
     * the front tapped), within [FEATURE_M]; null where it holds none (a house: the tap is an empty one). From a
     * region's store or the map's packs, else from the map's window data, kept or from Atlas's packs, waited on for
     * [FEATURE_WAIT_MS] at most; Overpass is never asked for a tap.
     */
    suspend fun feature(id: OsmId, at: LatLon): Place? = withContext(Dispatchers.IO) {
        val store = storeCovering(at)
        val pack = packsCovering(at) ?: if (store == null) withTimeoutOrNull(FEATURE_WAIT_MS) { windowAround(at, NAMED_M) } else null
        val listed = { t: Map<String, String> -> t["name"] != null && Categories.of(t) != null }
        val box = BBox.around(at, NAMED_M)
        // the building's own element, as a press on the map names it (whatsHere)
        val element = pack?.elements(box) { e -> e.id == id.id && e.type.json == id.type.name.lowercase() }?.firstOrNull()
        val record = store?.get(id)
        // the building itself, where it is a place
        record?.takeIf { it.category != null && it.tags["name"] != null }?.let { return@withContext it.place }
        element?.takeIf { e -> e.tags?.let { listed(it) && keeps(e, it) } == true }?.let(PackFeatures::place)?.let { return@withContext it }
        // else the listed place standing in it nearest to where the tap met it: in its outline where the phone has one,
        // else in its box
        val outline = element?.let(PackFeatures::outlineOf)
        val bounds = record?.place?.bbox?.takeIf { it.width > 0 && it.height > 0 }
        if (outline == null && bounds == null) return@withContext null
        val inside = { p: LatLon -> outline?.contains(p) ?: (p in bounds!!) }
        val around = BBox.around(at, FEATURE_M)
        val places = when {
            store != null -> store.inBox(around).filter { it.category != null && it.tags["name"] != null && it.id != id }.map { it.place }
            pack != null -> pack.elements(around) { e -> e.tags?.let { listed(it) && keeps(e, it) } == true }
                .mapNotNull { e -> PackFeatures.place(e)?.takeIf { it.id != id } }
            else -> emptyList()
        }
        places.filter { inside(it.location) }.map { it to Geo.distance(at, it.location) }.filter { it.second <= FEATURE_M }
            .minByOrNull { it.second }?.first
    }

    /** Whether a region's store or a pack on the phone holds [at]: what is there is read without the network. */
    fun holds(at: LatLon): Boolean = storeCovering(at) != null || packsCovering(at) != null

    /**
     * The map's window data around [at] ([windows]); null where there is none, or where it did not read (the network
     * failed, or a kept copy is cut short as the map writes it): Overpass then.
     */
    private suspend fun windowAround(at: LatLon, radiusM: Double): PackFeatures? = try {
        windows(at, radiusM)
    } catch (e: CancellationException) {
        throw e
    } catch (e: Exception) {
        null
    }

    // ---- Queries --------------------------------------------------------------------------------------------------

    /**
     * Runs [query] ([app.atlas.search.QueryParser]'s) through the offline evaluator: over the regions' stores where they
     * cover the searcher, else over the packs' places around ([QUERY_M], or the query's own area). Online search is the
     * search engine's.
     */
    fun query(query: Query, ctx: EvalContext): LocalAnswer<QueryResult> {
        val area = areaOf(query) ?: ctx.viewport ?: ctx.location?.let { BBox.around(it, QUERY_M) }
        val at = ctx.location ?: area?.center ?: return LocalAnswer(QueryResult(emptyList(), 0, 0, 0), null)
        storeCovering(at)?.let { return LocalAnswer(OfflineEvaluator(it).run(query, ctx), PlaceOrigin.STORE) }
        val f = packsCovering(at) ?: return LocalAnswer(QueryResult(emptyList(), 0, 0, 0), null)
        val places = MemoryPlaces(packPlaces(f, area ?: BBox.around(at, QUERY_M)) { true }, ctx.hours.country)
        return LocalAnswer(OfflineEvaluator(places).run(query, ctx), PlaceOrigin.PACK)
    }

    private fun areaOf(q: Query): BBox? {
        var box: BBox? = null
        q.walk { part ->
            val b = when (part) {
                is Query.Within -> part.center?.let { BBox.around(it, part.radius) }
                is Query.InArea -> part.bbox
                else -> null
            }
            if (b != null) box = box?.union(b) ?: b
        }
        return box?.takeIf { abs(it.width) < MAX_QUERY_DEG && abs(it.height) < MAX_QUERY_DEG }
    }

    override fun close() = onClose()

    // ---- Layers -----------------------------------------------------------------------------------------------------

    /**
     * The regions' stores where they hold [p] by their own places, not their box ([covers]: the Netherlands' box reaches
     * Antwerp and Aachen).
     */
    private fun storeCovering(p: LatLon): PlaceSource? = stores()?.takeIf { s -> s.covers(p) }

    private fun packsCovering(p: LatLon): PackFeatures? = packs()?.takeIf { it.covers(p) }

    private fun packsMeeting(box: BBox): PackFeatures? = packs()?.takeIf { f -> f.sources.any { it.coverage.intersects(box) } }

    private fun storesOf(s: PlaceSource): List<PlaceStore> = when (s) {
        is PlaceStore -> listOf(s)
        is Regions -> s.stores.flatMap { storesOf(it) }
        else -> emptyList()
    }

    /** The places of the packs in [box] whose tags [accept] keeps: what a region's store would hold, with every tag. */
    private fun packPlaces(f: PackFeatures, box: BBox, accept: (Map<String, String>) -> Boolean): List<Place> =
        f.elements(box) { e -> e.tags?.let { keeps(e, it) && accept(it) } == true }.mapNotNull { PackFeatures.place(it) }

    /** Places in [box] passing [filter] from Overpass, when the phone is online; nothing (and no origin) when not. */
    private suspend fun askOverpass(filter: TagFilter, box: BBox, withinMs: Long? = null): LocalAnswer<List<Place>> {
        val op = overpass()?.takeIf { isOnline() } ?: return LocalAnswer(emptyList(), null)
        val selectors = OverpassSelectors.of(filter) ?: return LocalAnswer(emptyList(), null, "the filter cannot be asked of Overpass")
        return askOnline(withinMs) {
            op.places(OverpassQl.places(selectors, OverpassArea.Box(box), timeoutSeconds = 25)).filter { filter.matches(it.tags) && Categories.isPlace(it.tags) }
        }
    }

    /** [ask]'s places, or its failure to report; given up after [withinMs] where one is given. */
    private suspend fun askOnline(withinMs: Long? = null, ask: suspend () -> List<Place>): LocalAnswer<List<Place>> = try {
        val got = if (withinMs == null) ask() else withTimeoutOrNull(withinMs) { ask() }
        if (got != null) LocalAnswer(got, PlaceOrigin.ONLINE) else LocalAnswer(emptyList(), PlaceOrigin.ONLINE, "no answer within ${withinMs!! / 1000} s")
    } catch (e: CancellationException) {
        throw e
    } catch (e: IOException) {
        LocalAnswer(emptyList(), PlaceOrigin.ONLINE, e.message ?: "offline")
    } catch (e: Exception) {
        // An answer that does not parse (a captive portal's page, a broken proxy) is a failure to report too.
        LocalAnswer(emptyList(), PlaceOrigin.ONLINE, e.message ?: e.toString())
    }

    // ---- Names for the map ----------------------------------------------------------------------------------------

    /**
     * The quarters and large waters around [at] (within [radiusM]) to name over the map, from the packs, which hold the
     * outlines and lines: a quarter at its place node, else well inside its outline; a water of at least
     * [WATER_MIN_M2] at points along its named waterway lines and rivers every [WATER_STEP_M], nearest [at] first, then
     * well inside its largest outline. The canals' names are the engine's own; a canal's water polygons are too small.
     */
    fun mapNames(at: LatLon, radiusM: Double): List<MapName> {
        val box = BBox.around(at, radiusM)
        val f = packsMeeting(box) ?: return emptyList()
        val out = ArrayList<MapName>()
        val quarters = f.elements(box) { e -> e.tag("name") != null && e.tag("place") in AREA_RANK }
        val named = HashSet<String>()
        // a place node first: it is where the map's makers set the name
        for (e in quarters.sortedBy { if (it.type == ElementType.NODE) 0 else 1 }) {
            val name = e.tag("name") ?: continue
            if (name in named) continue
            val p = PackFeatures.pointOf(e) ?: continue
            named += name
            out += MapName(name, water = false, rank = AREA_RANK.getValue(e.tag("place")!!), points = listOf(p))
        }
        val waters = HashMap<String, Largest>()
        for (e in f.elements(box) { e -> e.type != ElementType.NODE && e.tag("natural") == "water" && e.tag("name") != null }) {
            val o = PackFeatures.outlineOf(e) ?: continue
            if (o.areaM2 < WATER_MIN_M2) continue
            val name = e.tag("name")!!
            val had = waters[name]
            if (had == null || had.areaM2 < o.areaM2) waters[name] = Largest(o.areaM2, o.label())
        }
        val lines = f.elements(box) { e -> e.type != ElementType.NODE && e.tag("name") != null && (e.tag("waterway") == "river" || (e.tag("waterway") in WATER_LINES && e.tag("name") in waters)) }
        val along = HashMap<String, MutableList<LatLon>>()
        for (e in lines) {
            val list = along.getOrPut(e.tag("name")!!) { ArrayList() }
            for (part in PackFeatures.linesOf(e)) sample(part, WATER_STEP_M, list)
        }
        for (name in waters.keys + along.keys) {
            if (name in named) continue
            named += name
            val points = along[name].orEmpty().filter { Geo.distance(it, at) <= radiusM }.sortedBy { Geo.distance(it, at) } + listOfNotNull(waters[name]?.label)
            if (points.isNotEmpty()) out += MapName(name, water = true, rank = WATER_RANK, points = points)
        }
        return out.sortedByDescending { it.rank }
    }

    /** A water's largest outline: its area and a point well inside it. */
    private class Largest(val areaM2: Double, val label: LatLon)

    /** Points every [step] metres along [part] (its nulls skipped) into [into]. */
    private fun sample(part: app.atlas.render.data.Points, step: Double, into: MutableList<LatLon>) {
        var carried = 0.0
        var prev: LatLon? = null
        for (i in 0 until part.size) {
            if (part.isNull(i)) { prev = null; continue }
            val p = LatLon(part.lat[i], part.lon[i])
            val q = prev
            if (q == null) {
                into += p
            } else {
                val d = Geo.distance(q, p)
                var at = step - carried
                while (at <= d) {
                    val t = at / d
                    into += LatLon(q.lat + (p.lat - q.lat) * t, q.lon + (p.lon - q.lon) * t)
                    at += step
                }
                carried = (carried + d) % step
            }
            prev = p
        }
    }

    companion object {
        const val DEFAULT_LIMIT = 200

        /** How far around the packs are read for a kind none of which is near, in metres. */
        const val FARTHER_PACKS_M = 100_000.0

        /** How far around Overpass is asked, in turn, for a kind none of which is near the phone's own places, in metres. */
        val FARTHER_ONLINE_M = doubleArrayOf(25_000.0, 100_000.0)

        /** How long one such question may take. */
        const val FARTHER_WAIT_MS = 30_000L

        /** A water this large is named over the map (m²): the IJ, a lake, a harbour; not a canal's pieces. */
        const val WATER_MIN_M2 = 200_000.0

        /** Spacing of a water's label points along its lines (metres). */
        const val WATER_STEP_M = 100.0
        private const val WATER_RANK = 10
        private val AREA_RANK = mapOf("quarter" to 3, "neighbourhood" to 2, "suburb" to 1)
        private val WATER_LINES = setOf("river", "canal", "fairway")

        /** How far a house number may be from the point asked about (metres). */
        const val HOUSE_M = 25.0

        /** How far the street may be when no house is near (metres). */
        const val STREET_M = 60.0

        /** How far from where a press met a building its element is looked for (its box meets this much around it), m. */
        const val NAMED_M = 30.0

        /** A short tap on a building: how far from where it met the building a place in it may stand, m. */
        const val FEATURE_M = 20.0

        /** A short tap on a building: the longest the map's window data is waited on where nothing else holds the place. */
        const val FEATURE_WAIT_MS = 3_000L

        /** What's here: how far the places around reach, and how near a place's point must be to be the spot. */
        const val NEARBY_M = 150.0
        const val SPOT_POINT_M = 12.0
        private const val NEARBY_MAX = 8

        /** What's here: the longest Overpass is waited on for the places around, where nothing else has them. */
        const val HERE_ONLINE_MS = 20_000L

        /**
         * A lookup's longest wait for the map's windows from Atlas's packs, where the phone keeps no data for them and
         * they make its box whole, before Overpass.
         */
        const val WINDOW_PACKS_MS = 10_000L

        /** Two bridge crossings closer than this along a route are one bridge (metres). */
        const val SAME_M = 15.0

        /** How far from a route Overpass is asked for bridges (metres): a bridge crossing it is on it. */
        const val BRIDGE_M = 30.0

        /** How far the nearest street is looked for around a pin (metres). */
        const val NEAREST_M = 120.0

        /** How long a route waits for the names of its steps from Overpass (ms). */
        const val NAMES_WAIT_MS = 25_000L

        /** The area a query over the packs looks in around the searcher (metres). */
        const val QUERY_M = 1_000.0
        private const val MAX_QUERY_DEG = 0.2

        private const val QUARTER_M = 1_500.0
        private const val TOWN_M = 15_000.0

        /** How far the packs are searched for a town's label when nothing else names the town (metres). */
        private const val TOWN_LABEL_M = 3_000.0
        private const val LABEL_FIRST_M = 150.0
        private val QUARTERS = setOf("neighbourhood", "quarter", "suburb")
        private val TOWNS = setOf("city", "town", "village", "hamlet")

        /** The kinds of amenity a chain can run, beside shops and hotels. */
        private val TRADES = setOf(
            "restaurant", "fast_food", "cafe", "bar", "pub", "ice_cream", "pharmacy", "bank", "fuel", "charging_station",
            "car_rental", "bicycle_rental", "cinema", "post_office",
        )
        private val LODGING = setOf("hotel", "hostel", "motel")

        /** True for a place a chain could run: a shop, an eatery or another trade, or a hotel. */
        fun isTrade(tags: Map<String, String>): Boolean = "shop" in tags || tags["amenity"] in TRADES || tags["tourism"] in LODGING

        /**
         * True when a region's store would keep the element as a place ([Selection]), not as a bare address: a point of
         * interest, a named feature, a stop. Bare addresses are [address]'s.
         */
        fun keeps(e: OsmElement, tags: Map<String, String>): Boolean =
            Selection.keeps(tags, isRelation = e.type == ElementType.RELATION) && !onlyAddress(tags)

        /** Tags that say no more than an address on an ordinary building (the place store's address points). */
        fun onlyAddress(tags: Map<String, String>): Boolean {
            val hn = tags["addr:housenumber"]?.trim() ?: return false
            if (hn.isEmpty() || hn.length > 24) return false
            for ((k, v) in tags) {
                when {
                    k.startsWith("addr:") || k in STRUCTURE -> {}
                    k == "building" -> if (v !in ORDINARY_BUILDINGS) return false
                    k.startsWith("building:") && k != "building:part" && k != "building:use" -> {}
                    k.startsWith("roof:") || dropped(k) -> {}
                    k == "type" && v == "multipolygon" -> {}
                    else -> return false
                }
            }
            return true
        }

        /** Bookkeeping a store drops before it decides (sources, notes, import ids, registry numbers, survey dates). */
        private fun dropped(k: String): Boolean =
            k in DROP || DROP_PREFIXES.any { k.startsWith(it) } || k.startsWith("check_date") || (k.startsWith("ref:") && k !in REF_KEEP)

        private val DROP = setOf(
            "source", "note", "fixme", "FIXME", "created_by", "comment", "history", "import_uuid", "odbl", "converted_by",
            "is_in", "attribution", "source_ref",
        )
        private val DROP_PREFIXES = listOf(
            "source:", "note:", "fixme:", "FIXME:", "is_in:", "odbl:", "tiger:", "gnis:", "NHD:", "nhd:", "osak:", "lacounty:",
            "nysgissam:", "massgis:", "geobase:", "canvec:", "KSJ2:", "yh:", "linz:", "mvdgis:", "import:", "bag:",
        )
        private val REF_KEEP = setOf("ref:IFOPT", "ref:EU:EVSE", "ref:ibnr", "ref:uic", "ref:station", "ref:mobile", "ref:vatin")

        private val STRUCTURE = setOf("building:levels", "building:flats", "height", "min_height", "start_date", "entrance", "levels", "roof:levels")

        private val ORDINARY_BUILDINGS = setOf(
            "yes", "house", "residential", "detached", "semidetached_house", "terrace", "apartments", "bungalow", "farm",
            "garage", "garages", "shed", "hut", "cabin", "static_caravan", "commercial", "retail", "industrial", "warehouse",
            "office", "barn", "farm_auxiliary", "outbuilding", "houseboat", "dormitory", "allotment_house", "construction",
            "carport", "greenhouse", "stable", "service", "semi", "semidetached", "annexe",
        )

        fun nearest(places: List<Place>, centre: LatLon, limit: Int): List<Place> =
            places.distinctBy { it.key }.sortedBy { Geo.distance(centre, it.location) }.take(limit)
    }
}

/**
 * The `.atlas` packs on the phone as one [PackFeatures]: each file opened once and reopened when it changes (a newer
 * download, a pack built here), newest data first so an element two packs share comes from the fresher one. Readers
 * of a replaced file are closed a while later, once nothing can still be reading them.
 */
class PackShelf(private val files: () -> List<File>, private val clock: () -> Long = System::currentTimeMillis) : () -> PackFeatures?, Closeable {
    private class Opened(val stamp: String, val reader: PackReader)

    private val opened = HashMap<String, Opened>()
    private val retired = ArrayList<Pair<Long, PackReader>>()
    private var key: String? = null
    private var current: PackFeatures? = null

    override fun invoke(): PackFeatures? = synchronized(this) {
        val list = runCatching { files() }.getOrDefault(emptyList()).filter { it.isFile }
        val stamps = list.map { it.path to "${it.length()}-${it.lastModified()}" }
        val k = stamps.joinToString("|") { "${it.first}:${it.second}" }
        if (k == key) return current
        val now = clock()
        val keep = HashMap<String, Opened>()
        for ((path, stamp) in stamps) {
            val old = opened[path]
            if (old != null && old.stamp == stamp) {
                keep[path] = old
                continue
            }
            // A file that does not open (a download still being placed) is left out until it does.
            runCatching { PackReader.open(File(path)) }.getOrNull()?.let { keep[path] = Opened(stamp, it) }
        }
        // Readers of files gone or replaced may still be mid-query on another thread: closed a while later.
        for (o in opened.values) if (keep.values.none { it === o }) retired += now to o.reader
        opened.clear()
        opened.putAll(keep)
        retired.removeAll { (at, r) -> (now - at > RETIRE_MS).also { if (it) runCatching { r.close() } } }
        val sources = opened.values.map { it.reader }
            .sortedWith(compareByDescending<PackReader> { it.manifest.dataTime ?: "" }.thenBy { it.manifest.bbox.let { b -> b.width * b.height } })
            .map { PackBoxes(it) }
        key = k
        current = if (sources.isEmpty()) null else PackFeatures(sources)
        current
    }

    override fun close() = synchronized(this) {
        opened.values.forEach { runCatching { it.reader.close() } }
        retired.forEach { runCatching { it.second.close() } }
        opened.clear()
        retired.clear()
        key = null
        current = null
    }

    private companion object {
        const val RETIRE_MS = 30_000L
    }
}
