package app.atlas.route.cells

import app.atlas.geo.LatLon
import btools.mapaccess.CellSource
import java.io.Closeable
import java.io.File
import java.io.IOException
import java.nio.ByteBuffer
import java.nio.channels.FileChannel
import java.nio.file.StandardOpenOption
import java.util.BitSet
import java.util.concurrent.ConcurrentHashMap

/** Where a region's cells' bytes are: [read] fills [buffer] with the [size] bytes at [offset] of its `.routing`, or says they are not here. */
interface CellBytes : Closeable {
    /** False when these bytes are not on the phone. */
    fun read(offset: Long, buffer: ByteArray, size: Int): Boolean
}

/**
 * A whole `.routing` file in a folder: every cell is here, as far as the file reaches. Closed by [close], it stays closed:
 * a later read fails and opens nothing. Closed under a read by that thread's interrupt, it is opened again for the next.
 */
class FileCellBytes(val file: File) : CellBytes {
    @Volatile private var channel: FileChannel? = null
    @Volatile private var closed = false

    private fun channel(): FileChannel? {
        channel?.let { if (it.isOpen) return it }
        synchronized(this) {
            if (closed) throw IOException("$file: the cell store is closed")
            channel?.let { if (it.isOpen) return it }
            if (!file.isFile) return null
            return FileChannel.open(file.toPath(), StandardOpenOption.READ).also { channel = it }
        }
    }

    override fun read(offset: Long, buffer: ByteArray, size: Int): Boolean {
        val ch = channel() ?: return false
        if (offset + size > ch.size()) return false
        val b = ByteBuffer.wrap(buffer, 0, size)
        var at = offset
        while (b.hasRemaining()) {
            val n = ch.read(b, at)
            if (n < 0) return false
            at += n
        }
        return true
    }

    override fun close() {
        synchronized(this) {
            closed = true
            channel?.close()
            channel = null
        }
    }
}

/** One region's cells: its index, and where their bytes are. */
class CellRegion(val id: String, val index: CellIndex, val bytes: CellBytes) {
    private val verified = HashMap<Int, BitSet>()

    /** Whether a cell's checksum was checked already ([mark] it once it was). */
    internal fun checked(square: Int, subIdx: Int): Boolean = synchronized(verified) { verified[square]?.get(subIdx) == true }
    internal fun mark(square: Int, subIdx: Int) = synchronized(verified) { verified.getOrPut(square) { BitSet(CellSquare.CELLS) }.set(subIdx) }
}

/** A cell of a region, for the route's words: where it is and whose it is. */
data class CellKey(val region: String, val lonDegree: Int, val latDegree: Int, val subIdx: Int) {
    val lon: Double get() = lonDegree - 180 + (subIdx % 32) / 32.0
    val lat: Double get() = latDegree - 90 + (subIdx / 32) / 32.0
    override fun toString() = "%s cell %.5f,%.5f".format(java.util.Locale.ROOT, region, lon, lat)
}

/**
 * The phone's routing cells: the regions' indexes and their cells' bytes, answering BRouter's [CellSource] for the squares
 * no 5° file holds. A route takes a [session] of its own, which knows the cells it could not have.
 */
class CellStore(regions: List<CellRegion>, val refused: Map<String, String> = emptyMap()) : Closeable {

    val regions: List<CellRegion> = regions.toList()

    /** Each square's regions, the one with the newer source first: where two regions list one cell, the newer answers. */
    private val squares: Map<Int, List<Pair<CellRegion, CellSquare>>> = run {
        val m = HashMap<Int, ArrayList<Pair<CellRegion, CellSquare>>>()
        for (r in this.regions) for (q in r.index.squares) m.getOrPut(Outline.squareKey(q.lonDegree, q.latDegree)) { ArrayList() } += r to q
        m.mapValues { (_, list) ->
            list.sortedWith(compareByDescending<Pair<CellRegion, CellSquare>> { (r, q) -> r.index.sources[q.source].creationTime }.thenBy { it.first.id })
        }
    }

    /** Whether some region lists the cell of [p]. */
    fun lists(p: LatLon): Boolean {
        val ilon = ((p.lon + 180.0) * 1e6 + 0.5).toInt()
        val ilat = ((p.lat + 90.0) * 1e6 + 0.5).toInt()
        val list = squares[Outline.squareKey(ilon / 1_000_000, ilat / 1_000_000)] ?: return false
        val sub = ((ilat % 1_000_000) / CELL) * 32 + (ilon % 1_000_000) / CELL
        return list.any { it.second.listed(sub) }
    }

    /** A source for one route; its [CellSession.missing] says afterwards which listed cells it could not have. */
    fun session(): CellSession = CellSession(this)

    internal fun square(lonDegree: Int, latDegree: Int) = squares[Outline.squareKey(lonDegree, latDegree)]

    override fun close() = regions.forEach { it.bytes.close() }

    companion object {
        private const val CELL = 1_000_000 / 32

        /**
         * The regions in [dir]: each `<id>.routing.idx` with its `<id>.routing` beside it. An index this phone cannot use
         * (another format, damaged, or versions [lookups] refuse: [LookupVersion.refusal]) is no routing data for that region,
         * named in [refused].
         */
        fun open(dir: File, lookups: LookupVersion = LookupVersion.vendored): CellStore {
            val regions = ArrayList<CellRegion>()
            val refused = LinkedHashMap<String, String>()
            val files = dir.listFiles { f -> f.isFile && f.name.endsWith(INDEX) }?.sortedBy { it.name } ?: emptyList()
            for (f in files) {
                val id = f.name.removeSuffix(INDEX)
                try {
                    val index = CellIndex.read(f.readBytes())
                    lookups.refusal(index.lookupVersion, index.minorVersion)?.let { throw CellFormatException(it) }
                    regions += CellRegion(id, index, FileCellBytes(File(dir, "$id.routing")))
                } catch (e: IOException) {
                    refused[id] = e.message ?: e.toString()
                }
            }
            return CellStore(regions, refused)
        }

        const val INDEX = ".routing.idx"
    }
}

/**
 * The cell store as one route sees it. A listed cell that cannot be had (not on the phone, its bytes not to be read, or
 * its checksum wrong when it is first taken in) stops the search with a [CellSource.CellMissingException] and is kept in
 * [missing], with why in [failures]: BRouter has no word for "missing", passes on an exception's message only (none, for
 * many an [IOException]), and an empty answer would give a worse route without a word.
 */
class CellSession internal constructor(private val store: CellStore) : CellSource {
    private val failed = ConcurrentHashMap<CellKey, String>()

    /** The listed cells this route could not have. */
    val missing: Set<CellKey> get() = failed.keys.toSet()

    /** Why each of [missing] could not be had, the first time it was asked. */
    val failures: Map<CellKey, String> get() = HashMap(failed)

    override fun square(lonDegree: Int, latDegree: Int): CellSource.Square? {
        val list = store.square(lonDegree, latDegree) ?: return null
        return Square(lonDegree, latDegree, list)
    }

    private inner class Square(val lonDegree: Int, val latDegree: Int, val list: List<Pair<CellRegion, CellSquare>>) : CellSource.Square {
        private val first = list.first()
        private val name = "${first.first.id}.routing ${first.first.index.sources[first.second.source].name}"

        override fun name() = name
        override fun elevationType(): Byte = first.first.index.sources[first.second.source].elevationType

        override fun read(subIdx: Int, buffer: ByteArray): Int {
            for ((region, sq) in list) {
                if (!sq.listed(subIdx)) continue
                val size = sq.size(subIdx)
                if (size == 0 || size > buffer.size) return size
                val key = Outline.squareKey(lonDegree, latDegree)
                val ok = try {
                    region.bytes.read(sq.offset + sq.start(subIdx), buffer, size)
                } catch (e: IOException) {
                    fail(CellKey(region.id, lonDegree, latDegree, subIdx), "could not be read (${e.message ?: e.javaClass.name})")
                }
                if (!ok) fail(CellKey(region.id, lonDegree, latDegree, subIdx), "is not on the phone")
                if (!region.checked(key, subIdx)) {
                    if (!CellCheck.valid(buffer, 0, size)) fail(CellKey(region.id, lonDegree, latDegree, subIdx), "has a wrong checksum")
                    region.mark(key, subIdx)
                }
                return size
            }
            return CellSource.NOT_LISTED
        }

        private fun fail(cell: CellKey, why: String): Nothing {
            failed.putIfAbsent(cell, why)
            throw CellSource.CellMissingException("routing $cell $why")
        }
    }
}
