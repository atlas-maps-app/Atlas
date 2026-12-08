package app.atlas.route.cells

import btools.util.Crc32
import java.io.Closeable
import java.io.File
import java.io.IOException
import java.io.RandomAccessFile

/**
 * One of BRouter's 5° files, read as its reader reads it (`btools.mapaccess.PhysicalFile`, `OsmFile`) and checked as it
 * checks it: 200 bytes of 25 big-endian longs (a square's version in the top 16 bits, the end of its bytes in the low 48;
 * the square of a place is `lonMod5 * 5 + latMod5`), each square's 1,024 cell ends behind it, and a trailer at the last
 * end. Only the 1/32° format is accepted: the reader of the cells knows no other.
 */
internal class Rd5File(val file: File) : Closeable {
    val name: String = file.name

    /** BRouter's degrees (longitude + 180, latitude + 90) of the file's south-west square. */
    val lonDegree0: Int
    val latDegree0: Int

    /** Each square's top 16 bits: the lookup version in the first, the minor version in the second (11 and 2 today). */
    val versions = IntArray(25)
    private val ends = LongArray(25)
    private val squareCrcs = IntArray(25)
    val creationTime: Long
    val elevationType: Byte
    val length: Long

    private val ra = RandomAccessFile(file, "r")

    init {
        try {
            val m = NAME.matchEntire(name) ?: throw IOException("$name: not a 5° file's name (E5_N50.rd5)")
            val lon = m.groupValues[2].toInt() * if (m.groupValues[1] == "W") -1 else 1
            val lat = m.groupValues[4].toInt() * if (m.groupValues[3] == "S") -1 else 1
            if (lon % 5 != 0 || lat % 5 != 0 || lon !in -180..175 || lat !in -90..85) throw IOException("$name: not on the 5° grid")
            lonDegree0 = lon + 180
            latDegree0 = lat + 90
            length = ra.length()
            if (length < 200) throw IOException("$name: $length bytes, shorter than its header")
            val head = ByteArray(200)
            ra.seek(0)
            ra.readFully(head)
            val headCrc = Crc32.crc(head, 0, 200)
            for (i in 0 until 25) {
                val v = long(head, i * 8)
                versions[i] = (v shr 48).toShort().toInt()
                ends[i] = v and 0xffffffffffffL
                if (ends[i] < (if (i == 0) 200L else ends[i - 1])) throw IOException("$name: square $i ends before it starts")
            }
            val end = ends[24]
            if (length == end) throw IOException("$name: no trailer, the old 1/80° format")
            if (length < end + 8 + 26 * 4) throw IOException("$name: $length bytes, its trailer is cut short")
            val tail = ByteArray(minOf(length - end, 8L + 26 * 4 + 1).toInt())
            ra.seek(end)
            ra.readFully(tail)
            creationTime = long(tail, 0)
            val crc = int(tail, 8)
            when {
                crc == headCrc -> throw IOException("$name: the old 1/80° format")
                crc xor 2 != headCrc -> throw IOException("$name: header checksum error")
            }
            for (i in 0 until 25) squareCrcs[i] = int(tail, 12 + i * 4)
            elevationType = if (tail.size > 112) tail[112] else 3
        } catch (e: Throwable) {
            ra.close()
            throw e
        }
    }

    val lookupVersion: Int get() = versions[0]
    val minorVersion: Int get() = versions[1]

    /** The square holding BRouter's degrees, 0 to 24, or -1 when this file does not cover them. */
    fun tileIndex(lonDegree: Int, latDegree: Int): Int {
        val dx = lonDegree - lonDegree0
        val dy = latDegree - latDegree0
        return if (dx in 0..4 && dy in 0..4) dx * 5 + dy else -1
    }

    private fun start(t: Int): Long = if (t == 0) 200L else ends[t - 1]

    /** Square [t]'s bytes (index and cells), checked against its index checksum; null for a square with none. */
    fun square(t: Int): Square? {
        val start = start(t)
        val size = ends[t] - start
        if (size == 0L) return null
        if (size < 4096) throw IOException("$name: square $t is $size bytes, shorter than its index")
        if (size > Int.MAX_VALUE) throw IOException("$name: square $t is too large")
        val bytes = ByteArray(size.toInt())
        synchronized(ra) {
            ra.seek(start)
            ra.readFully(bytes)
        }
        if (Crc32.crc(bytes, 0, 4096) != squareCrcs[t]) throw IOException("$name: square $t's index checksum error")
        val ends = IntArray(1024) { int(bytes, it * 4) }
        var prev = 4096
        for (s in 0 until 1024) {
            if (ends[s] < prev || ends[s] > bytes.size) throw IOException("$name: square $t's cell $s lies outside the square")
            prev = ends[s]
        }
        return Square(bytes, ends)
    }

    /** A square's bytes and its cells' ends, counted from the square's start (the first cell starts at 4,096). */
    class Square(val bytes: ByteArray, private val ends: IntArray) {
        fun start(subIdx: Int): Int = if (subIdx == 0) 4096 else ends[subIdx - 1]
        fun size(subIdx: Int): Int = ends[subIdx] - start(subIdx)
    }

    override fun close() = ra.close()

    companion object {
        val NAME = Regex("""([EW])(\d+)_([NS])(\d+)\.rd5""")

        /** The 5° file's name of BRouter's degrees, as `NodesCache.fileForSegment` makes it. */
        fun nameOf(lonDegree: Int, latDegree: Int): String {
            val lon = lonDegree - 180 - Math.floorMod(lonDegree, 5)
            val lat = latDegree - 90 - Math.floorMod(latDegree, 5)
            return (if (lon < 0) "W${-lon}" else "E$lon") + "_" + (if (lat < 0) "S${-lat}" else "N$lat") + ".rd5"
        }

        fun long(b: ByteArray, at: Int): Long {
            var v = 0L
            for (i in 0 until 8) v = (v shl 8) or (b[at + i].toLong() and 0xff)
            return v
        }

        fun int(b: ByteArray, at: Int): Int =
            ((b[at].toInt() and 0xff) shl 24) or ((b[at + 1].toInt() and 0xff) shl 16) or
                ((b[at + 2].toInt() and 0xff) shl 8) or (b[at + 3].toInt() and 0xff)
    }
}

/** A cell's own checksum, as BRouter's reader checks it (`OsmFile`, `btools.util.Crc32`). */
object CellCheck {
    /** True when [size] bytes from [at] are a cell of the 1/32° format: empty, or its CRC of all but the last four, xor 2, is those four. */
    fun valid(bytes: ByteArray, at: Int, size: Int): Boolean {
        if (size == 0) return true
        if (size < 4) return false
        return Crc32.crc(bytes, at, size - 4) xor 2 == Rd5File.int(bytes, at + size - 4)
    }
}

/** The lookup version the vendored BRouter reads, from its own `lookups.dat` (`---lookupversion:11`, `---minorversion:2`). */
data class LookupVersion(val version: Int, val minor: Int) {
    /**
     * Why data of [version] and [minor] is not to be decoded with these lookups, or null when it is. The version must be
     * this one, as BRouter's `PhysicalFile` checks it for a 5° file; the minor no newer, as a newer one may carry tag
     * values these lookups do not know (the vendored `PhysicalFile` does not compare the minor). A square of cells does
     * not pass through `PhysicalFile`, so for cells this is the only guard: the cutter and the store both ask it.
     */
    fun refusal(version: Int, minor: Int): String? = when {
        version != this.version -> "lookup version $version, the vendored BRouter's lookups.dat has ${this.version}"
        minor > this.minor -> "minor version $minor, newer than the vendored BRouter's lookups.dat's ${this.minor}"
        else -> null
    }

    companion object {
        val vendored: LookupVersion by lazy {
            val text = LookupVersion::class.java.getResourceAsStream("/brouter/profiles2/lookups.dat")
                ?.use { it.readBytes().toString(Charsets.UTF_8) }
                ?: throw IllegalStateException("lookups.dat is not on the class path")
            parse(text)
        }

        fun parse(lookups: String): LookupVersion {
            fun field(key: String) = Regex("""^---$key:(\d+)""", RegexOption.MULTILINE).find(lookups)?.groupValues?.get(1)?.toInt()
            return LookupVersion(
                field("lookupversion") ?: throw IllegalArgumentException("lookups.dat names no lookup version"),
                field("minorversion") ?: 0,
            )
        }
    }
}
