package app.atlas.ui.mine.offline

import app.atlas.geo.BBox
import app.atlas.route.SegmentProgress
import app.atlas.route.SegmentStore
import app.atlas.search.PlaceStore
import app.atlas.search.RegionImport
import app.atlas.services.RegionLayer
import app.atlas.tiles.Pack
import app.atlas.tiles.PackDownloader
import app.atlas.tiles.PackFile
import app.atlas.tiles.TileSet
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.collect
import kotlinx.coroutines.runInterruptible
import java.io.File
import java.io.IOException
import java.util.concurrent.ConcurrentHashMap
import kotlin.math.abs
import kotlin.math.ceil
import kotlin.math.cos

/** What the engine needs from the rest of the app, so a test can give it fakes and the app gives it the real ones. */
class RegionDeps(
    /** Atlas's published packs (both lists), or an empty list when none can be read. */
    val packs: suspend () -> List<Pack>,
    val packDownloader: PackDownloader,
    /** Fills the place store at the file with Overpass data for the box; reports 0..1. */
    val importPlaces: suspend (BBox, String, File, (Float) -> Unit) -> Unit,
    val segments: SegmentStore?,
    /** The remote sizes of BRouter tiles by name, for estimates (empty offline). */
    val segmentSizes: suspend () -> Map<String, Long> = { emptyMap() },
    /** Builds a region pack for an area of at most [RegionEngine.BUILD_MAX_KM2] on the phone from Overpass; null offline. */
    val mapBuilder: (suspend (id: String, name: String, bbox: BBox, target: File, report: (Float) -> Unit) -> Long)? = null,
    /** The voice languages to keep with a region. */
    val voices: () -> List<String> = { emptyList() },
    val clock: () -> Long = System::currentTimeMillis,
    /**
     * The version of the windows this phone's core builds (MapCore.Window.version), whose country's tiles a region's map
     * takes ([MapKind.TILES]); null where no core runs here, and a country's tiles are not taken.
     */
    val tilesVersion: () -> String? = { null },
    /** The world a country kept by its tiles keeps with them ([WorldKeep]); null where this phone keeps none. */
    val world: WorldKeep? = null,
    /**
     * Runs the move that puts a region's new places file at the path given, letting go of the store open on the old
     * one first ([app.atlas.Services.replacingPlaceStore]).
     */
    val replacePlaces: (File, () -> Unit) -> Unit = { _, move -> move() },
)

/**
 * The world a kept country keeps (ENGINE.md step 11): the world's tiles a view of the country draws from 18 km out to
 * the globe, as the world on the phone lists them for the country's pack (mapview's WorldKeeper), so a country taken
 * offline by its tiles draws offline from zoom 20 out to the globe. Both calls block: off the main thread.
 */
interface WorldKeep {
    /** What keeping the world of pack [packId] fetches, in bytes; null where the world on the phone lists none for it. */
    fun bytes(packId: String): Long?

    /**
     * The worlds of the packs [packIds], and of no others, are kept from now on (what another country kept goes back
     * to the world's cache); with [fetch], what the phone lacks of them is fetched, [report] saying how far (0 to 1).
     * Throws [IOException] where a fetch fails; what came stays, and the next call goes on from there.
     */
    fun keep(packIds: Set<String>, fetch: Boolean, report: (Float) -> Unit)
}

/** What a region would take: the bytes of each layer (null when unknown) and the pack behind it, if one is used. */
data class RegionEstimate(
    val bytes: Map<RegionLayer, Long?>,
    val pack: Pack?,
    val mapKind: MapKind,
    /** How much of the map's bytes is the world kept with a country's tiles (ENGINE.md step 11); 0 where none is. */
    val world: Long = 0L,
) {
    val total: Long get() = bytes.values.sumOf { it ?: 0L }
}

/** Taking a region offline could not be done as asked (no map data for the area, a failed layer). Asking again will not help. */
class RegionException(message: String, cause: Throwable? = null) : IOException(message, cause)

/** The region was deleted while it was being taken offline: the work stops without a failure to show. */
class RegionGone(id: String) : CancellationException("region $id was deleted")

/** What taking several boxes would download together: routing tiles two boxes share are counted once. */
data class AreaEstimate(
    val bytes: Map<RegionLayer, Long?>,
    val packed: Boolean,
    val kind: MapKind,
    /** How much of the map's bytes is the world kept with the countries' tiles; 0 where none is. */
    val world: Long = 0L,
) {
    val total: Long get() = bytes.values.sumOf { it ?: 0L }
}

/**
 * Takes regions offline, layer by layer: the map (its country's tiles of this phone's core, the map the engine draws,
 * kept whole so it draws offline; else an Atlas region pack: a published one, or one built on the phone from Overpass),
 * the places (the pack's place store, or an Overpass import), the routing tiles, and the voice languages. Each layer is
 * recorded in the region's metadata when it is complete, so a download that stops (no signal, a full disk, the process
 * killed) picks up at the layer it was on; the pack files themselves resume by byte range. [onChanged] runs after each
 * layer so the map, search and routing pick up the new files at once.
 */
class RegionEngine(
    private val files: RegionFiles,
    private val deps: RegionDeps,
    private val onChanged: () -> Unit,
) {
    private val progress = ConcurrentHashMap<String, RegionProgress>()
    private val errors = ConcurrentHashMap<String, String>()
    private val updates = ConcurrentHashMap<String, UpdateInfo>()
    private val state = MutableStateFlow(emptyList<RegionDetail>())

    /** Every region on the phone with its progress, error and any update, by name. */
    val details: StateFlow<List<RegionDetail>> = state.asStateFlow()

    /** Re-reads the files and publishes; serialised so an older reading never overwrites a newer one. */
    fun refresh() = synchronized(state) {
        state.value = files.list().map { m ->
            val sizes = sizesOf(m)
            val complete = m.wanted.isEmpty() || m.wanted.all { it in m.layers }
            RegionDetail(m, sizes, complete && m.layers.isNotEmpty(), progress[m.id], errors[m.id], updates[m.id], worldOf(m))
        }
    }

    /**
     * Publishes a change of progress, error or update of [id] without reading the files again: a download reports many times
     * a second, and each report would otherwise parse every region's record and measure every file.
     */
    private fun republish(id: String) = synchronized(state) {
        val now = state.value
        if (now.none { it.id == id }) refresh()
        else state.value = now.map { d -> if (d.id == id) d.copy(progress = progress[id], error = errors[id], update = updates[id]) else d }
    }

    /** Marks [id] as waiting (queued for Wi-Fi or a free slot) without progress yet. */
    fun waiting(id: String) {
        progress[id] = RegionProgress(null, 0f, waiting = true)
        errors.remove(id)
        republish(id)
    }

    /** Says how far [id] has got: the layer at work and the whole's fraction. */
    fun report(id: String, layer: RegionLayer?, fraction: Float) {
        progress[id] = RegionProgress(layer, fraction.coerceIn(0f, 1f))
        republish(id)
    }

    /** Forgets progress that no download is behind any more (a cancelled job). */
    fun idle(id: String) {
        progress.remove(id)
        republish(id)
    }

    /** Remembers that a download of [id] failed, for the card. */
    fun failed(id: String, message: String) {
        errors[id] = message
        progress.remove(id)
        republish(id)
    }

    /** The region [id] to take offline as asked; the layers wanted are kept so [resume] can finish them. */
    fun begin(id: String, name: String, bbox: BBox, layers: Set<RegionLayer>): RegionMeta {
        val now = deps.clock()
        val meta = synchronized(files) {
            val old = files.get(id)
            (old ?: RegionMeta(id, name, bbox, now, now)).copy(name = name, bbox = bbox, wanted = layers, updatedAt = now).also { files.save(it) }
        }
        errors.remove(id)
        refresh()
        return meta
    }

    /** The pack to take [bbox] from: the smallest one that holds it, unless the area is a small part of that pack. */
    fun choosePack(bbox: BBox, packs: List<Pack>): Pack? {
        val box = area(bbox)
        return packs.filter { it.atlas != null || it.places != null || tilesOf(it) != null }
            .filter { contains(it.bbox, bbox) }
            .minByOrNull { area(it.bbox) }
            ?.takeIf { box >= area(it.bbox) * PACK_SHARE }
    }

    /** The published packs the engine knows (what estimates and downloads choose from); empty when none can be read. */
    suspend fun packs(): List<Pack> = deps.packs()

    /** [pack]'s tiles of this phone's core ([RegionDeps.tilesVersion]), if it publishes them: a whole country's map. */
    fun tilesOf(pack: Pack?): TileSet? = pack?.let { p -> deps.tilesVersion()?.let { p.tilesOf(it) } }

    /**
     * What a country's pack takes on the phone as the country list shows it: its map (the tiles of this phone's core, or
     * its region pack) and its places. Not the windows' data the phone builds a window from where the tiles lack it,
     * nor the tiles of another core: neither is downloaded.
     */
    fun countryBytes(pack: Pack): Long =
        (tilesOf(pack)?.let { it.tiles.bytes + it.index.bytes + worldBytes(pack) } ?: pack.atlas?.bytes ?: 0L) + (readablePlaces(pack)?.diskBytes ?: 0L)

    /**
     * [pack]'s place store where this Atlas can read it ([PlaceStore.reads]: a store of its own schema, or one the list
     * names no schema for); null where it has none, or one this Atlas cannot open, which is then never downloaded (the
     * user, 12 November: "When I download the map in the latest alpha it says places are unreadable").
     */
    fun readablePlaces(pack: Pack?): PackFile? = pack?.places?.takeIf { f -> f.schema == null || f.schemaVersion?.let(PlaceStore::reads) == true }

    /**
     * How the places of [bbox] would be taken from [pack]: its store where this Atlas reads it, else an Overpass import
     * where there is no pack's store or the phone can build the area ([BUILD_MAX_KM2], as it builds a city's map), else
     * none: a country whose published store this Atlas cannot read goes without its places until the pack is published
     * again.
     */
    private fun placesWay(bbox: BBox, pack: Pack?): PlacesWay = when {
        readablePlaces(pack) != null -> PlacesWay.PACK
        pack?.places == null || buildable(bbox) -> PlacesWay.IMPORT
        else -> PlacesWay.NONE
    }

    private enum class PlacesWay { PACK, IMPORT, NONE }

    /**
     * Whether taking the places of region [id] again would bring a store this Atlas reads: its pack's, where it reads it,
     * or an import ([placesWay]). The card of a region whose places it cannot read offers them again only then.
     */
    suspend fun placesAgainReadable(id: String): Boolean {
        val m = files.get(id) ?: return false
        val packs = runCatching { deps.packs() }.getOrDefault(emptyList())
        val pack = m.packId?.let { pid -> packs.firstOrNull { it.id == pid } } ?: choosePack(m.bbox, packs)
        return placesWay(m.bbox, pack) != PlacesWay.NONE
    }

    /** What the world kept with [pack]'s tiles takes (ENGINE.md step 11); 0 where the world on the phone lists none for it. */
    fun worldBytes(pack: Pack?): Long = pack?.let { p -> runCatching { deps.world?.bytes(p.id) }.getOrNull() } ?: 0L

    /** Whether a country is kept by its tiles: its world is kept with them, and a new version of the world waits for its own keep. */
    fun keepsWorld(): Boolean = runCatching { keptCountries().isNotEmpty() }.getOrDefault(false)

    /**
     * The world's share of the map of region [m] kept by its country's tiles: what the world on the phone lists for
     * its country, else (no list on the phone now) what its download recorded beyond its tiles and their index. 0 for
     * a region that keeps none.
     */
    private fun worldOf(m: RegionMeta): Long {
        val rec = m.layers[RegionLayer.MAP]?.takeIf { it.kind == MapKind.TILES.id } ?: return 0L
        m.packId?.let { id -> runCatching { deps.world?.bytes(id) }.getOrNull() }?.let { return it }
        val tiles = files.tiles(m.id).takeIf { it.isFile } ?: return 0L
        return (rec.bytes - tiles.length() - files.tilesIndex(m.id).length()).coerceAtLeast(0L)
    }

    /** The packs whose countries the phone keeps by their tiles: theirs are the worlds kept. */
    private fun keptCountries(): Set<String> =
        files.list().filter { it.layers[RegionLayer.MAP]?.kind == MapKind.TILES.id }.mapNotNull { it.packId }.toSet()

    /**
     * The world of the countries kept by their tiles, kept (ENGINE.md step 11): pinned in the world's cache, and with
     * [fetch] what the phone lacks of it fetched (after a new version of the world, or a download that stopped).
     * Blocking; throws [IOException] where a fetch fails.
     */
    fun keepWorld(fetch: Boolean) {
        deps.world?.keep(keptCountries(), fetch) {}
    }

    /** What taking [bbox] with [layers] would download, before it is asked for. */
    suspend fun estimate(bbox: BBox, layers: Set<RegionLayer>): RegionEstimate {
        val packs = runCatching { deps.packs() }.getOrDefault(emptyList())
        val pack = choosePack(bbox, packs)
        val out = LinkedHashMap<RegionLayer, Long?>()
        var kind = MapKind.NONE
        var world = 0L
        if (RegionLayer.MAP in layers) {
            val atlas = pack?.atlas
            val tiles = tilesOf(pack)
            when {
                tiles != null -> { kind = MapKind.TILES; world = worldBytes(pack); out[RegionLayer.MAP] = tiles.tiles.bytes + tiles.index.bytes + world }
                atlas != null -> { kind = MapKind.ATLAS; out[RegionLayer.MAP] = atlas.bytes }
                deps.mapBuilder != null && buildable(bbox) -> { kind = MapKind.ATLAS; out[RegionLayer.MAP] = estimateBuilt(bbox) }
                else -> out[RegionLayer.MAP] = null
            }
        }
        if (RegionLayer.PLACES in layers) {
            out[RegionLayer.PLACES] = when (placesWay(bbox, pack)) {
                PlacesWay.PACK -> readablePlaces(pack)?.bytes ?: 0L
                PlacesWay.IMPORT -> RegionImport.tiles(bbox).size * PLACES_PER_TILE
                PlacesWay.NONE -> 0L
            }
        }
        if (RegionLayer.ROUTING in layers) {
            val sizes = runCatching { deps.segmentSizes() }.getOrDefault(emptyMap())
            val want = SegmentStore.tilesIn(bbox)
            out[RegionLayer.ROUTING] = want.filter { deps.segments?.has(it) != true }.sumOf { sizes[it] ?: SEGMENT_GUESS }
        }
        if (RegionLayer.VOICE in layers) out[RegionLayer.VOICE] = 0L
        return RegionEstimate(out, pack, kind, world)
    }

    /**
     * What taking all of [boxes] (the parts of one corridor, say) with [layers] would download: each box's map and places,
     * and the routing tiles of all of them together, so a tile that two boxes need is counted once.
     */
    suspend fun estimateAll(boxes: List<BBox>, layers: Set<RegionLayer>): AreaEstimate {
        val sums = LinkedHashMap<RegionLayer, Long?>()
        var packed = boxes.isNotEmpty()
        var kind = MapKind.NONE
        var world = 0L
        for (b in boxes) {
            val e = estimate(b, layers - RegionLayer.ROUTING)
            if (e.pack == null) packed = false
            kind = e.mapKind
            world += e.world
            for ((l, v) in e.bytes) sums[l] = if (sums.containsKey(l) && sums[l] == null || v == null) null else (sums[l] ?: 0L) + v
        }
        if (RegionLayer.ROUTING in layers) {
            val sizes = runCatching { deps.segmentSizes() }.getOrDefault(emptyMap())
            val want = boxes.flatMap { SegmentStore.tilesIn(it) }.toSet()
            sums[RegionLayer.ROUTING] = want.filter { deps.segments?.has(it) != true }.sumOf { sizes[it] ?: SEGMENT_GUESS }
        }
        return AreaEstimate(sums, packed, kind, world)
    }

    /** Takes region [id] offline as [begin] set it up, from the layer it stopped at. Throws on failure after noting it. */
    suspend fun resume(id: String, update: Boolean = false) {
        val start = files.get(id) ?: throw RegionGone(id)
        val layers = start.wanted.ifEmpty { start.layers.keys }
        try {
            val packs = runCatching { deps.packs() }.getOrDefault(emptyList())
            val pack = start.packId?.let { pid -> packs.firstOrNull { it.id == pid } } ?: choosePack(start.bbox, packs)
            val estimate = estimate(start.bbox, layers)
            val weights = layers.associateWith { (estimate.bytes[it] ?: 1L).coerceAtLeast(1L).toDouble() }
            val total = weights.values.sum().coerceAtLeast(1.0)
            // After the process was killed nothing is known of what was stale: look again (this is cheap).
            val stale: Set<RegionLayer> = if (update) (updates[id] ?: runCatching { checkUpdates() }.getOrNull()?.get(id))?.layers.orEmpty() else emptySet()
            var done = 0.0
            progress[id] = RegionProgress(null, 0f)
            republish(id)
            for (layer in LAYER_ORDER.filter { it in layers }) {
                currentCoroutineContext().ensureActive()
                val before = weights.getValue(layer)
                val meta = files.get(id) ?: throw RegionGone(id)
                val have = meta.layers[layer]
                // An update takes the layers found stale; a layer the region lacks is always taken, so asking again after a
                // failure carries on where it stopped.
                val fresh = have != null && (!update || layer !in stale)
                if (!fresh) {
                    val report = { f: Float ->
                        progress[id] = RegionProgress(layer, ((done + before * f.coerceIn(0f, 1f)) / total).toFloat())
                        republish(id)
                    }
                    report(0f)
                    install(layer, start.copy(packId = pack?.id), pack, update, report)
                    onChanged()
                }
                done += before
            }
            files.edit(id) { it.copy(wanted = it.wanted.ifEmpty { layers.toSet() }, packId = pack?.id ?: it.packId, updatedAt = deps.clock()) } ?: throw RegionGone(id)
            updates.remove(id)
            errors.remove(id)
        } catch (e: CancellationException) {
            progress.remove(id)
            refresh()
            throw e
        } catch (e: Throwable) {
            errors[id] = e.message ?: e.toString()
            progress.remove(id)
            refresh()
            throw e
        }
        progress.remove(id)
        refresh()
    }

    private suspend fun install(layer: RegionLayer, meta: RegionMeta, pack: Pack?, update: Boolean, report: (Float) -> Unit) {
        val now = deps.clock()
        when (layer) {
            RegionLayer.MAP -> {
                val atlas = pack?.atlas
                val tiles = tilesOf(pack)
                val record = when {
                    // the country's tiles whole, their index first (small): the map then draws them offline; then the
                    // world's tiles its views draw from 18 km out to the globe (ENGINE.md step 11), kept with them
                    tiles != null -> {
                        val world = worldBytes(pack)
                        val own = tiles.tiles.bytes + tiles.index.bytes
                        val total = (own + world).coerceAtLeast(1L).toDouble()
                        deps.packDownloader.download(tiles.index, files.tilesIndex(meta.id)) { report((it.fraction * tiles.index.bytes / total).toFloat()) }
                        deps.packDownloader.download(tiles.tiles, files.tiles(meta.id)) {
                            report(((tiles.index.bytes + it.fraction * tiles.tiles.bytes) / total).toFloat())
                        }
                        val keeper = deps.world
                        val id = pack?.id
                        if (keeper != null && id != null) {
                            val kept = keptCountries() + id
                            runInterruptible(Dispatchers.IO) { keeper.keep(kept, fetch = true) { f -> report(((own + f * world) / total).toFloat()) } }
                        }
                        LayerRecord(MapKind.TILES.id, files.tiles(meta.id).length() + files.tilesIndex(meta.id).length() + world, now, tiles.tiles.sha256, pack?.osmTimestamp)
                    }
                    atlas != null -> {
                        val target = files.atlas(meta.id)
                        deps.packDownloader.download(atlas, target) { report(it.fraction.toFloat()) }
                        LayerRecord(MapKind.ATLAS.id, target.length(), now, atlas.sha256, pack.osmTimestamp)
                    }
                    deps.mapBuilder != null && buildable(meta.bbox) -> {
                        val target = files.atlas(meta.id)
                        val part = File(target.path + ".part")
                        deps.mapBuilder.invoke(meta.id, meta.name, meta.bbox, part, report)
                        moveIn(part, target)
                        LayerRecord(MapKind.ATLAS.id, target.length(), now)
                    }
                    else -> throw RegionException("There is no map pack for this area yet. Pick a country or city from the list.")
                }
                record(meta.id, layer, record)
            }
            RegionLayer.PLACES -> {
                val target = files.places(meta.id)
                val packed = readablePlaces(pack)
                val way = placesWay(meta.bbox, pack)
                val unread = pack?.places
                if (way == PlacesWay.NONE && pack != null && unread != null) {
                    // the pack's store is of a schema this Atlas cannot open: not downloaded, and the region holds what it
                    // held (a store taken before stays). Recorded with the pack's file, so the card says why and a pack
                    // published again shows as an update.
                    val had = files.get(meta.id)?.layers?.get(layer)?.takeIf { target.isFile && it.kind != PLACES_LEFT_OUT }
                    record(meta.id, layer, had?.copy(sha = unread.sha256) ?: LayerRecord(PLACES_LEFT_OUT, 0L, now, unread.sha256, pack.osmTimestamp))
                    return
                }
                val record = if (way == PlacesWay.PACK && pack != null && packed != null) {
                    deps.packDownloader.download(packed, target, { move -> deps.replacePlaces(target, move) }) { report(it.fraction.toFloat()) }
                    LayerRecord("pack", target.length(), now, packed.sha256, pack.osmTimestamp)
                } else {
                    val part = File(target.path + ".part")
                    part.delete()
                    deps.importPlaces(meta.bbox, meta.name, part, report)
                    // a move that fails leaves the old store where it was, and the update fails with its error (the
                    // reviewer, 18 November, finding 6; the app maintainer, 23 November, round 1d's point 3)
                    deps.replacePlaces(target) { moveIn(part, target) }
                    LayerRecord("overpass", target.length(), now)
                }
                // the region is whole without its country's national parks: the store attached at the hand takes them
                // through its own look-after once the phone is online (Services' StoreCare), the one connection on the
                // file; the engine opens no store at the region's path
                record(meta.id, layer, record.copy(bytes = target.length()))
            }
            RegionLayer.ROUTING -> {
                val store = deps.segments ?: throw RegionException("Routing data cannot be stored on this phone.")
                val tiles = SegmentStore.tilesIn(meta.bbox)
                var bytes = 0L
                for ((i, t) in tiles.withIndex()) {
                    val flow = if (update && store.has(t)) store.update(t) else if (store.has(t)) null else store.download(t)
                    flow?.collect { p: SegmentProgress -> report((i + p.fraction.toFloat()) / tiles.size) }
                    bytes += store.file(t).length()
                    report((i + 1f) / tiles.size)
                }
                files.edit(meta.id) { it.copy(segments = tiles) } ?: throw RegionGone(meta.id)
                record(meta.id, layer, LayerRecord("brouter", bytes, now))
            }
            RegionLayer.VOICE -> {
                files.edit(meta.id) { it.copy(voices = deps.voices()) } ?: throw RegionGone(meta.id)
                record(meta.id, layer, LayerRecord("tts", 0L, now))
            }
        }
    }

    private fun record(id: String, layer: RegionLayer, r: LayerRecord) {
        files.edit(id) { it.copy(layers = it.layers + (layer to r), updatedAt = deps.clock()) } ?: throw RegionGone(id)
        refresh()
    }

    /**
     * Which regions have something newer to take, and what that would download. From the pack list (a layer taken from a
     * pack is stale when the pack was republished: its size is known), and from age (a layer built on the phone, imported
     * from Overpass or fetched as routing tiles is stale after [STALE_DAYS]: its size is not known). Cheap; the pack list
     * is optional (without it only age counts).
     */
    suspend fun checkUpdates(): Map<String, UpdateInfo> {
        val packs = runCatching { deps.packs() }.getOrNull().orEmpty()
        val now = deps.clock()
        val found = LinkedHashMap<String, UpdateInfo>()
        for (m in files.list()) {
            var bytes: Long? = 0L
            val stale = LinkedHashSet<RegionLayer>()
            val pack = m.packId?.let { id -> packs.firstOrNull { it.id == id } }
            if (pack != null) {
                val map = m.layers[RegionLayer.MAP]
                val mapSha = map?.sha
                val atlas = pack.atlas
                val tiles = tilesOf(pack)
                if (map?.kind == MapKind.TILES.id) {
                    if (tiles != null && mapSha != null && !mapSha.equals(tiles.tiles.sha256, true)) {
                        stale += RegionLayer.MAP
                        bytes = bytes?.plus(tiles.tiles.bytes + tiles.index.bytes)
                    }
                } else if (atlas != null && mapSha != null && !mapSha.equals(atlas.sha256, true)) { stale += RegionLayer.MAP; bytes = bytes?.plus(atlas.bytes) }
                val had = m.layers[RegionLayer.PLACES]
                val placesSha = had?.sha
                val places = pack.places
                // places left out because this Atlas could not open them are offered once it reads the published file,
                // which is the same file with the same sum after an update of Atlas
                val readableNow = had?.kind == PLACES_LEFT_OUT && readablePlaces(pack) != null
                if (places != null && (readableNow || (placesSha != null && !placesSha.equals(places.sha256, true)))) { stale += RegionLayer.PLACES; bytes = bytes?.plus(places.bytes) }
            }
            for ((layer, rec) in m.layers) {
                if (layer in stale) continue
                val days = STALE_DAYS[layer] ?: continue
                if (rec.sha != null) continue // from a pack: the pack says when it is stale
                if (now - rec.at > days * DAY_MS) { stale += layer; bytes = null }
            }
            if (stale.isNotEmpty()) found[m.id] = UpdateInfo(bytes, stale)
        }
        updates.clear()
        updates.putAll(found)
        refresh()
        return found
    }

    /**
     * Forgets the places of [id] and removes their store, so that [resume] takes them anew: a store this Atlas cannot read
     * (one of another version of Atlas, or a damaged file) is of no use, and the download may need its room. A store that
     * no region holds goes the same way. Returns bytes freed.
     */
    fun dropPlaces(id: String): Long {
        val freed = files.deletePlaces(id)
        files.edit(id) { it.copy(layers = it.layers - RegionLayer.PLACES) }
        refresh()
        onChanged()
        return freed
    }

    /** Removes the region and the files only it uses; routing tiles stay when another region needs them. Returns bytes freed. */
    fun delete(id: String): Long {
        val m = files.get(id)
        var freed = files.deleteOwn(id)
        deps.segments?.let { store ->
            val others = files.list().filter { it.id != id }.flatMap { it.segments }.toSet()
            for (t in m?.segments.orEmpty()) if (t !in others) { freed += store.file(t).length(); store.delete(t) }
        }
        progress.remove(id)
        errors.remove(id)
        updates.remove(id)
        // its world is no longer kept: back to the world cache's own keeping (the other countries' stays)
        if (m?.layers?.get(RegionLayer.MAP)?.kind == MapKind.TILES.id) runCatching { keepWorld(fetch = false) }
        refresh()
        onChanged()
        return freed
    }

    private fun sizesOf(m: RegionMeta): Map<RegionLayer, Long> {
        val out = LinkedHashMap<RegionLayer, Long>()
        for ((layer, rec) in m.layers) {
            out[layer] = when (layer) {
                RegionLayer.MAP -> when (rec.kind) {
                    MapKind.ATLAS.id -> files.atlas(m.id).takeIf { it.isFile }?.length() ?: rec.bytes
                    // its tiles and their index as they are on the phone, and the world kept with them
                    MapKind.TILES.id -> files.tiles(m.id).takeIf { it.isFile }
                        ?.let { t -> t.length() + files.tilesIndex(m.id).length() + worldOf(m) } ?: rec.bytes
                    else -> rec.bytes
                }
                RegionLayer.PLACES -> files.places(m.id).takeIf { it.isFile }?.length() ?: rec.bytes
                RegionLayer.ROUTING -> deps.segments?.let { s -> m.segments.sumOf { s.file(it).length() } } ?: rec.bytes
                RegionLayer.VOICE -> rec.bytes
            }
        }
        return out
    }

    private fun estimateBuilt(bbox: BBox): Long = (area(bbox) * BUILT_BYTES_PER_KM2).toLong().coerceAtLeast(200_000L)

    /** True when the phone can build [bbox]'s map pack from Overpass in reasonable time (a city, a few towns). */
    private fun buildable(bbox: BBox): Boolean = area(bbox) <= BUILD_MAX_KM2

    companion object {
        /**
         * Moves [part] in as [target]. Where the plain move fails (a folder in its place, the part gone), the old file is
         * moved aside, the new one moved in and the old one deleted; where the move in fails then, the old one is moved
         * back and the move throws: a region's good old file is never deleted before its new one is in (the app
         * maintainer, 23 November, round 1d's point 3).
         */
        internal fun moveIn(part: File, target: File) {
            if (part.renameTo(target)) return
            val aside = File(target.path + ".old")
            if (aside.exists() && !aside.deleteRecursively()) throw IOException("${aside.name} is in the way of ${target.name}")
            val had = target.exists()
            if (had && !target.renameTo(aside)) throw IOException("The old ${target.name} could not be moved aside")
            if (!part.renameTo(target)) {
                if (had && !aside.renameTo(target)) throw IOException("${target.name} could not be moved in, nor the old one back")
                throw IOException("${part.name} could not be moved to ${target.name}")
            }
            if (had) aside.deleteRecursively()
        }

        val LAYER_ORDER = listOf(RegionLayer.MAP, RegionLayer.PLACES, RegionLayer.ROUTING, RegionLayer.VOICE)

        /** The kind of a places layer left out: its pack's store is of a schema this Atlas cannot open ([readablePlaces]). */
        const val PLACES_LEFT_OUT = "left-out"

        /** A pack is used when the area asked for is at least this share of the pack (else only the area is fetched). */
        const val PACK_SHARE = 0.15

        /** The largest area whose map pack the phone builds from Overpass (km²): a city; beyond, a published pack. */
        const val BUILD_MAX_KM2 = 1_000.0

        /** Days after which a layer not taken from a pack is offered for a refresh. */
        val STALE_DAYS = mapOf(RegionLayer.MAP to 30, RegionLayer.PLACES to 30, RegionLayer.ROUTING to 45)
        private const val DAY_MS = 24L * 3600 * 1000

        private const val PLACES_PER_TILE = 150_000L
        private const val SEGMENT_GUESS = 75_000_000L
        private const val BUILT_BYTES_PER_KM2 = 20_000.0

        /**
         * The id a region gets from its name, file-safe: lower-case ASCII letters, digits and hyphens, accents dropped
         * ("Zürich" is "zurich"). When that loses part of the name (another script, or a name cut to length), a short
         * hash of the name is added, so "東京" and "大阪" do not share one id.
         */
        fun idFor(name: String): String {
            val ascii = java.text.Normalizer.normalize(name, java.text.Normalizer.Form.NFKD).replace(MARKS, "")
            val slug = ascii.lowercase().replace(NON_ID, "-").trim('-')
            val lossy = slug.length > MAX_ID || ascii.any { it.isLetterOrDigit() && !(it in 'a'..'z' || it in 'A'..'Z' || it in '0'..'9') }
            if (!lossy && slug.isNotEmpty()) return slug
            val hash = String.format(java.util.Locale.ROOT, "%08x", name.hashCode())
            return (slug.take(MAX_ID - 9).trim('-').ifEmpty { "region" }) + "-" + hash
        }

        private const val MAX_ID = 48
        private val MARKS = Regex("\\p{M}+")
        private val NON_ID = Regex("[^a-z0-9]+")

        /** The area of [b] in square kilometres. */
        fun area(b: BBox): Double {
            val midLat = Math.toRadians((b.south + b.north) / 2)
            return abs(b.north - b.south) * 111.32 * abs(b.east - b.west) * 111.32 * cos(midLat)
        }

        fun contains(outer: BBox, inner: BBox): Boolean =
            outer.west <= inner.west + 1e-9 && outer.east >= inner.east - 1e-9 && outer.south <= inner.south + 1e-9 && outer.north >= inner.north - 1e-9

        /** Whole bytes as the screens say them: "640 MB", "1.9 GB". */
        fun size(bytes: Long): String = when {
            bytes < 1_000L -> "$bytes B"
            bytes < 1_000_000L -> "${ceil(bytes / 1_000.0).toLong()} kB"
            bytes < 1_000_000_000L -> "${Math.round(bytes / 1e6)} MB"
            else -> String.format(java.util.Locale.ROOT, "%.1f GB", bytes / 1e9)
        }
    }
}

/** The pack's Atlas region file (kind "atlas"), if it has one. */
val Pack.atlas: PackFile? get() = files.firstOrNull { it.kind == PackFile.ATLAS }
