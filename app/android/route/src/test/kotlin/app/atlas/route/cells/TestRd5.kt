package app.atlas.route.cells

import btools.util.Crc32
import java.io.ByteArrayOutputStream
import java.io.DataOutputStream
import java.io.File

/**
 * A small 5° file written by hand, laid out as BRouter's reader reads one (`PhysicalFile`, `OsmFile`): 25 longs, each
 * square's 1,024 cell ends and its cells, a trailer. The cells' bytes are not a real cell's: any bytes with a right
 * checksum at their end, telling their square and cell apart, so that a cell read from the wrong place shows.
 */
object TestRd5 {
    const val CREATED = 1_794_883_463_754L // 17 Nov 2026, as the real files

    /** A cell's bytes: [size] bytes, the last four its checksum (CRC of the rest, xor 2), the rest naming [tag], [subIdx]. */
    fun cell(tag: Int, subIdx: Int, size: Int): ByteArray {
        require(size == 0 || size >= 8)
        if (size == 0) return ByteArray(0)
        val b = ByteArray(size)
        for (i in 0 until size - 4) b[i] = ((tag * 31 + subIdx * 7 + i * 13) xor (i shr 8)).toByte()
        b[0] = (tag shr 8).toByte(); b[1] = tag.toByte(); b[2] = (subIdx shr 8).toByte(); b[3] = subIdx.toByte()
        val crc = Crc32.crc(b, 0, size - 4) xor 2
        b[size - 4] = (crc ushr 24).toByte(); b[size - 3] = (crc ushr 16).toByte(); b[size - 2] = (crc ushr 8).toByte(); b[size - 1] = crc.toByte()
        return b
    }

    /**
     * Writes `<name>` into [dir]: [cells] gives each square (0 to 24, `lonMod5 * 5 + latMod5`) its cells' sizes by subIdx
     * (absent: 0, empty); a square absent from it has no bytes. [lookup] and [minor] are the top 16 bits of the first two
     * longs; [oldFormat] writes the trailer's checksum without the xor 2 of the 1/32° format; [elevationType] null writes
     * a trailer without its last byte, as files before it had.
     */
    fun write(
        dir: File,
        name: String,
        cells: Map<Int, Map<Int, Int>>,
        lookup: Int = 11,
        minor: Int = 2,
        oldFormat: Boolean = false,
        elevationType: Int? = 1,
        created: Long = CREATED,
        tag: (square: Int, subIdx: Int) -> Int = { t, _ -> tagOf(name, t) },
        damage: ((square: Int, subIdx: Int, bytes: ByteArray) -> Unit)? = null,
    ): File {
        val squares = arrayOfNulls<ByteArray>(25)
        for ((t, sizes) in cells) {
            val body = ByteArrayOutputStream()
            val ends = IntArray(1024)
            var at = 4096
            for (s in 0 until 1024) {
                val c = cell(tag(t, s), s, sizes[s] ?: 0)
                damage?.invoke(t, s, c)
                body.write(c)
                at += c.size
                ends[s] = at
            }
            val sq = ByteArrayOutputStream()
            DataOutputStream(sq).use { o -> ends.forEach { o.writeInt(it) } }
            sq.write(body.toByteArray())
            squares[t] = sq.toByteArray()
        }
        val head = ByteArrayOutputStream()
        var end = 200L
        DataOutputStream(head).use { o ->
            for (t in 0 until 25) {
                end += squares[t]?.size ?: 0
                val version = when (t) { 0 -> lookup; 1 -> minor; else -> lookup }
                o.writeLong((version.toLong() shl 48) or end)
            }
        }
        val h = head.toByteArray()
        val out = ByteArrayOutputStream()
        out.write(h)
        squares.forEach { if (it != null) out.write(it) }
        DataOutputStream(out).use { o ->
            o.writeLong(created)
            val crc = Crc32.crc(h, 0, 200)
            o.writeInt(if (oldFormat) crc else crc xor 2)
            for (t in 0 until 25) o.writeInt(squares[t]?.let { Crc32.crc(it, 0, 4096) } ?: 0)
            if (elevationType != null) o.writeByte(elevationType)
        }
        return File(dir, name).also { it.writeBytes(out.toByteArray()) }
    }

    /** A number for a file's square, so that two squares' cells differ. */
    fun tagOf(name: String, square: Int) = (name.hashCode() and 0x3ff) * 32 + square
}
