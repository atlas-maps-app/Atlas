package app.atlas.route.cells

import java.io.ByteArrayOutputStream
import java.io.DataOutputStream
import java.io.IOException
import java.nio.ByteBuffer
import java.util.BitSet
import java.util.zip.CRC32

/** The 5° file a region's cells were cut from: its name and its trailer's creation time and elevation type. */
data class CellSourceFile(val name: String, val creationTime: Long, val elevationType: Byte)

/**
 * One 1° square of a region's cells, at BRouter's [lonDegree] (longitude + 180) and [latDegree] (latitude + 90).
 * Its listed cells lie in the `.routing` file from [offset] on, in `subIdx` order, [starts] counted from there: cell
 * `s` is `starts[s]` until `starts[s + 1]`. A cell that is not listed has no bytes there.
 */
class CellSquare(
    val lonDegree: Int,
    val latDegree: Int,
    val source: Int,
    val offset: Long,
    private val listed: BitSet,
    private val starts: IntArray,
) {
    init {
        require(starts.size == CELLS + 1) { "a square has 1,024 cells" }
    }

    fun listed(subIdx: Int): Boolean = listed[subIdx]
    fun size(subIdx: Int): Int = starts[subIdx + 1] - starts[subIdx]
    fun start(subIdx: Int): Int = starts[subIdx]
    val bytes: Int get() = starts[CELLS]
    val listedCount: Int get() = listed.cardinality()
    fun listedCells(): IntArray = listed.stream().toArray()

    companion object {
        const val CELLS = 1024

        /** A square of listed cells of the given sizes (0 for empty; the others are not listed). */
        fun of(lonDegree: Int, latDegree: Int, source: Int, offset: Long, sizes: Map<Int, Int>): CellSquare {
            val listed = BitSet(CELLS)
            val starts = IntArray(CELLS + 1)
            for (s in 0 until CELLS) {
                val size = sizes[s]
                if (size != null) {
                    require(size >= 0) { "a cell's size is not negative" }
                    listed.set(s)
                }
                starts[s + 1] = Math.addExact(starts[s], size ?: 0)
            }
            return CellSquare(lonDegree, latDegree, source, offset, listed, starts)
        }
    }
}

/** A region's `.routing.idx`: everything a phone needs to find and read a cell of its `.routing`, layout in CELLS.md. */
class CellIndex(
    val region: String,
    val lookupVersion: Int,
    val minorVersion: Int,
    val routingBytes: Long,
    val sources: List<CellSourceFile>,
    val squares: List<CellSquare>,
) {
    val format: Int get() = FORMAT

    fun write(): ByteArray {
        val buf = ByteArrayOutputStream()
        DataOutputStream(buf).use { out ->
            out.write(MAGIC)
            out.writeInt(FORMAT)
            out.writeShort(lookupVersion)
            out.writeShort(minorVersion)
            out.writeLong(routingBytes)
            out.writeUTF(region)
            out.writeShort(sources.size)
            for (s in sources) {
                out.writeUTF(s.name)
                out.writeLong(s.creationTime)
                out.writeByte(s.elevationType.toInt())
            }
            out.writeInt(squares.size)
            for (q in squares) {
                out.writeShort(q.lonDegree)
                out.writeShort(q.latDegree)
                out.writeShort(q.source)
                out.writeLong(q.offset)
                val bits = ByteArray(CellSquare.CELLS / 8)
                for (s in 0 until CellSquare.CELLS) if (q.listed(s)) bits[s shr 3] = (bits[s shr 3].toInt() or (0x80 ushr (s and 7))).toByte()
                out.write(bits)
                for (s in 0 until CellSquare.CELLS) if (q.listed(s)) out.writeInt(q.size(s))
            }
        }
        val body = buf.toByteArray()
        val crc = CRC32().apply { update(body) }.value.toInt()
        return body + ByteBuffer.allocate(4).putInt(crc).array()
    }

    companion object {
        /** "ARCI": Atlas's routing cell index. */
        val MAGIC = byteArrayOf(0x41, 0x52, 0x43, 0x49)
        const val FORMAT = 1

        /** Reads an index; anything but format 1, whole, is a [CellFormatException]: no routing data here, never an error on the screen. */
        fun read(bytes: ByteArray): CellIndex {
            if (bytes.size < 4 + 4 + 4) throw CellFormatException("too short to be an index")
            if (!bytes.copyOfRange(0, 4).contentEquals(MAGIC)) throw CellFormatException("not a routing cell index")
            val format = ByteBuffer.wrap(bytes, 4, 4).int
            if (format != FORMAT) throw CellFormatException("format $format, this reader knows $FORMAT")
            val crc = CRC32().apply { update(bytes, 0, bytes.size - 4) }.value.toInt()
            if (crc != ByteBuffer.wrap(bytes, bytes.size - 4, 4).int) throw CellFormatException("checksum error")
            try {
                val b = ByteBuffer.wrap(bytes, 8, bytes.size - 12)
                val lookup = b.short.toInt() and 0xffff
                val minor = b.short.toInt() and 0xffff
                val routingBytes = b.long
                val region = utf(b)
                val sources = List(b.short.toInt() and 0xffff) { CellSourceFile(utf(b), b.long, b.get()) }
                val n = b.int
                if (n < 0 || n > 360 * 180) throw CellFormatException("$n squares")
                var expected = 0L
                val squares = List(n) {
                    val lon = b.short.toInt() and 0xffff
                    val lat = b.short.toInt() and 0xffff
                    val source = b.short.toInt() and 0xffff
                    val offset = b.long
                    if (lon >= 360 || lat >= 180) throw CellFormatException("a square at $lon, $lat")
                    if (source >= sources.size) throw CellFormatException("a square of source $source of ${sources.size}")
                    if (offset != expected) throw CellFormatException("a square at $offset, after the previous one's end at $expected")
                    val bits = ByteArray(CellSquare.CELLS / 8).also { b.get(it) }
                    val listed = BitSet(CellSquare.CELLS)
                    val starts = IntArray(CellSquare.CELLS + 1)
                    for (s in 0 until CellSquare.CELLS) {
                        var size = 0
                        if (bits[s shr 3].toInt() and (0x80 ushr (s and 7)) != 0) {
                            listed.set(s)
                            size = b.int
                            if (size < 0) throw CellFormatException("a cell of $size bytes")
                        }
                        starts[s + 1] = Math.addExact(starts[s], size)
                    }
                    expected = offset + starts[CellSquare.CELLS]
                    CellSquare(lon, lat, source, offset, listed, starts)
                }
                if (b.hasRemaining()) throw CellFormatException("${b.remaining()} bytes after the last square")
                if (expected != routingBytes) throw CellFormatException("its cells end at $expected, the cell file at $routingBytes")
                return CellIndex(region, lookup, minor, routingBytes, sources, squares)
            } catch (e: java.nio.BufferUnderflowException) {
                throw CellFormatException("cut short")
            } catch (e: ArithmeticException) {
                throw CellFormatException("a square of more than 2 GB")
            }
        }

        private fun utf(b: ByteBuffer): String {
            val n = b.short.toInt() and 0xffff
            val a = ByteArray(n).also { b.get(it) }
            // DataOutputStream.writeUTF's modified UTF-8 is plain UTF-8 for every name without a NUL
            return a.toString(Charsets.UTF_8)
        }
    }
}

/** An index this reader cannot use: a region with no routing data on this phone, not an error to show. */
class CellFormatException(message: String) : IOException(message)
