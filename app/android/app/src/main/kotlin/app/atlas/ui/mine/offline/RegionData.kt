package app.atlas.ui.mine.offline

import app.atlas.geo.BBox
import app.atlas.services.RegionLayer
import app.atlas.tiles.FileMoves
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonNull
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.buildJsonArray
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.doubleOrNull
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import kotlinx.serialization.json.longOrNull
import kotlinx.serialization.json.put
import kotlinx.serialization.json.putJsonArray
import java.io.File
import java.io.IOException

/**
 * How a region's map layer is kept: as its country's tiles of this phone's core (`.tiles` and their index, the map the
 * engine draws, ENGINE.md step 3: one pack per country), as Atlas's own region pack (`.atlas`), or not at all.
 */
enum class MapKind(val id: String) { TILES("tiles"), ATLAS("atlas"), NONE("none");

    companion object {
        fun of(id: String?): MapKind = entries.firstOrNull { it.id == id } ?: NONE
    }
}

/** One layer of a region as it is on the phone: how it got there, its size, its data's date and the pack it came from. */
data class LayerRecord(
    val kind: String,
    val bytes: Long,
    /** When it was fetched (epoch millis). */
    val at: Long,
    /** The SHA-256 of the pack file it came from, to tell when the pack has a newer one. */
    val sha: String? = null,
    /** The OpenStreetMap time of its data, when known. */
    val dataTime: String? = null,
)

/**
 * What the phone keeps about one region, in `regions/atlas/<id>.json`: its name and box, when it was made, and each layer
 * it holds (the map, the places, the routing tiles, the voices) with its size. Files are named from the [id].
 */
data class RegionMeta(
    val id: String,
    val name: String,
    val bbox: BBox,
    val createdAt: Long,
    val updatedAt: Long,
    /** The pack the region was taken from, when one exists for it. */
    val packId: String? = null,
    val layers: Map<RegionLayer, LayerRecord> = emptyMap(),
    /** BRouter tiles the region's routing needs (shared between regions). */
    val segments: List<String> = emptyList(),
    val voices: List<String> = emptyList(),
    /** The layers wanted, so an interrupted download knows what is left. */
    val wanted: Set<RegionLayer> = emptySet(),
) {
    fun toJson(): String = buildJsonObject {
        put("id", id)
        put("name", name)
        putJsonArray("bbox") { add(JsonPrimitive(bbox.west)); add(JsonPrimitive(bbox.south)); add(JsonPrimitive(bbox.east)); add(JsonPrimitive(bbox.north)) }
        put("created", createdAt)
        put("updated", updatedAt)
        packId?.let { put("pack", it) }
        put("layers", buildJsonObject {
            for ((l, r) in layers) put(l.name.lowercase(), buildJsonObject {
                put("kind", r.kind)
                put("bytes", r.bytes)
                put("at", r.at)
                r.sha?.let { put("sha", it) }
                r.dataTime?.let { put("data", it) }
            })
        })
        put("segments", buildJsonArray { segments.forEach { add(JsonPrimitive(it)) } })
        put("voices", buildJsonArray { voices.forEach { add(JsonPrimitive(it)) } })
        put("wanted", buildJsonArray { wanted.forEach { add(JsonPrimitive(it.name.lowercase())) } })
    }.toString()

    companion object {
        fun fromJson(text: String): RegionMeta? = runCatching {
            val o = Json.parseToJsonElement(text).jsonObject
            val b = o["bbox"]!!.jsonArray.map { it.jsonPrimitive.doubleOrNull!! }
            val layers = LinkedHashMap<RegionLayer, LayerRecord>()
            for ((k, v) in o["layers"]?.jsonObject.orEmpty()) {
                val layer = RegionLayer.entries.firstOrNull { it.name.equals(k, true) } ?: continue
                val r = v.jsonObject
                layers[layer] = LayerRecord(
                    r["kind"]?.jsonPrimitive?.contentOrNull ?: "", r["bytes"]?.jsonPrimitive?.longOrNull ?: 0L, r["at"]?.jsonPrimitive?.longOrNull ?: 0L,
                    r["sha"]?.jsonPrimitive?.contentOrNull, r["data"]?.jsonPrimitive?.contentOrNull,
                )
            }
            fun strings(key: String) = (o[key] as? JsonArray)?.mapNotNull { (it as? JsonPrimitive)?.contentOrNull }.orEmpty()
            RegionMeta(
                id = o["id"]!!.jsonPrimitive.content,
                name = o["name"]!!.jsonPrimitive.content,
                bbox = BBox(b[0], b[1], b[2], b[3]),
                createdAt = o["created"]?.jsonPrimitive?.longOrNull ?: 0L,
                updatedAt = o["updated"]?.jsonPrimitive?.longOrNull ?: 0L,
                packId = (o["pack"] as? JsonPrimitive)?.takeIf { it !is JsonNull }?.contentOrNull,
                layers = layers,
                segments = strings("segments"),
                voices = strings("voices"),
                wanted = strings("wanted").mapNotNull { w -> RegionLayer.entries.firstOrNull { it.name.equals(w, true) } }.toSet(),
            )
        }.getOrNull()
    }
}

/** Where a region's files are: the atlas pack and metadata under `regions/atlas`, the place store under `places`. */
class RegionFiles(val regions: File, val places: File, val segments: File) {
    val atlasDir = File(regions, "atlas")

    fun meta(id: String) = File(atlasDir, "$id.json")
    fun atlas(id: String) = File(atlasDir, "$id.atlas")
    fun places(id: String) = File(places, "$id.db")

    /** A country's tiles of this phone's core, kept whole ([MapKind.TILES]), and their index. */
    fun tiles(id: String) = File(atlasDir, "$id.tiles")
    fun tilesIndex(id: String) = File(atlasDir, "$id.tiles.idx")

    /**
     * The country's tiles a region keeps whole and complete ([MapKind.TILES]: its map layer is recorded once both files
     * came), by the tiles' SHA-256 as packs.json publishes it, with their index; null where none does. The map reads a
     * window there instead of by a range of GitHub's copy.
     */
    fun keptTiles(sha: String): Pair<File, File>? = list().firstOrNull { m ->
        m.layers[RegionLayer.MAP]?.let { it.kind == MapKind.TILES.id && it.sha.equals(sha, ignoreCase = true) } == true
    }?.let { m -> tiles(m.id) to tilesIndex(m.id) }?.takeIf { (t, i) -> t.isFile && i.isFile }

    /** Whether a region keeps a country's tiles whole and complete: the map then works offline where they reach. */
    fun keepsTiles(): Boolean = list().any { it.layers[RegionLayer.MAP]?.kind == MapKind.TILES.id && tiles(it.id).isFile }

    /** Every region's metadata, by name. */
    fun list(): List<RegionMeta> = atlasDir.listFiles { f -> f.name.endsWith(".json") }.orEmpty()
        .mapNotNull { f -> runCatching { RegionMeta.fromJson(f.readText()) }.getOrNull() }
        .sortedBy { it.name.lowercase() }

    fun get(id: String): RegionMeta? = meta(id).takeIf { it.isFile }?.let { runCatching { RegionMeta.fromJson(it.readText()) }.getOrNull() }

    /** Changes the record of [id] as one step (read, change, write), so two writers do not lose each other's change; null when it is gone. */
    @Synchronized
    fun edit(id: String, change: (RegionMeta) -> RegionMeta): RegionMeta? {
        val m = get(id) ?: return null
        return change(m).also { save(it) }
    }

    /** Writes [m] atomically. */
    @Synchronized
    fun save(m: RegionMeta) {
        atlasDir.mkdirs()
        val tmp = File(atlasDir, "${m.id}.json.tmp")
        tmp.writeText(m.toJson())
        if (!tmp.renameTo(meta(m.id))) {
            meta(m.id).delete()
            if (!tmp.renameTo(meta(m.id))) throw IOException("cannot write ${meta(m.id)}")
        }
    }

    /** Removes the place store of [id] with SQLite's files beside it; returns bytes freed. */
    @Synchronized
    fun deletePlaces(id: String): Long {
        var freed = 0L
        val db = places(id)
        for (f in listOf(db, File(db.path + "-wal"), File(db.path + "-shm"), File(db.path + "-journal"))) {
            if (f.isFile) { freed += f.length(); f.delete() }
        }
        return freed
    }

    /**
     * Removes the files of [id] that only it uses (the map's tiles or atlas pack, the place store), with what a download
     * or a move left beside them; returns bytes freed. Beside each of the four: a partial download and its id, a part
     * built or imported and the builder's own part of it (`PackWriter` writes `<file>.part` first, and is handed the
     * region's part), an old file moved aside, a store being unpacked. Beside the store and its part, SQLite's logs (a
     * killed import leaves its part's). Round 1e's point 5 and C4.
     *
     * What was left goes first, then the region's files, the meta last: a move landing between the deletes finds no part
     * to bring in, and a delete cut short leaves a card to delete again, never files that no card names.
     */
    @Synchronized
    fun deleteOwn(id: String): Long {
        var freed = 0L
        val own = listOf(atlas(id), places(id), tiles(id), tilesIndex(id))
        val left = own.flatMap { f ->
            listOf(".download", ".download.id", ".part", ".part.part", ".unpacking").map { File(f.path + it) } + FileMoves.aside(f)
        } + listOf("-wal", "-shm", "-journal").map { File(places(id).path + ".part" + it) }
        val logs = listOf("-wal", "-shm", "-journal").map { File(places(id).path + it) }
        for (f in left + own + logs + meta(id)) {
            if (f.isFile) { freed += f.length(); f.delete() }
        }
        return freed
    }
}

/** What a download of a region is doing now: the layer at work and how far the whole has got (0..1, by bytes expected). */
data class RegionProgress(val layer: RegionLayer?, val fraction: Float, val waiting: Boolean = false)

/** What an update would fetch: its size when known and the layers behind it. */
data class UpdateInfo(val bytes: Long?, val layers: Set<RegionLayer>)

/** What a region screen shows of one region: its record, its layers' sizes, progress, error and update. */
data class RegionDetail(
    val meta: RegionMeta,
    val sizes: Map<RegionLayer, Long>,
    val complete: Boolean,
    val progress: RegionProgress? = null,
    val error: String? = null,
    val update: UpdateInfo? = null,
    /** How much of its map's size is the world kept with its country's tiles (ENGINE.md step 11); 0 where none is. */
    val world: Long = 0L,
) {
    val id: String get() = meta.id
    val name: String get() = meta.name
    val bytes: Long get() = sizes.values.sum()
    val hasAtlas: Boolean get() = meta.layers[RegionLayer.MAP]?.kind == MapKind.ATLAS.id

    /** Whether its map is its country's tiles ([MapKind.TILES]). */
    val hasTiles: Boolean get() = meta.layers[RegionLayer.MAP]?.kind == MapKind.TILES.id

    /** Whether its places were left out: its pack's store is of a schema this Atlas cannot open ([RegionEngine.PLACES_LEFT_OUT]). */
    val placesLeftOut: Boolean get() = meta.layers[RegionLayer.PLACES]?.kind == RegionEngine.PLACES_LEFT_OUT
}
