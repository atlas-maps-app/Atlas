package app.atlas.route.cells

import java.io.IOException
import java.util.BitSet
import java.util.TreeMap
import kotlin.math.abs
import kotlin.math.ceil
import kotlin.math.floor
import kotlin.math.max
import kotlin.math.min

/**
 * A country's outline (Osmosis' `.poly`, as Geofabrik publishes it), read as Osmosis reads it: [rings] of longitude and
 * latitude, and [holes] (a section whose name begins with `!`). Inside is inside some ring (each by even-odd) and in no
 * hole, so rings that overlap make one area. An outline across 180° is refused ([IOException]) until a country needs it:
 * a point past ±180° or ±90°, or a segment whose ends lie more than 180° of longitude apart.
 */
class Outline(val rings: List<DoubleArray>, val holes: List<DoubleArray> = emptyList()) {

    init {
        for (r in rings + holes) {
            val n = r.size / 2
            for (k in 0 until n) {
                val lon = r[2 * k]
                val lat = r[2 * k + 1]
                if (!(lon >= -180.0 && lon <= 180.0 && lat >= -90.0 && lat <= 90.0)) throw IOException(
                    "the outline's point $lon $lat is off the globe (past ±180° or ±90°): an outline across 180° is not read until a country needs it"
                )
                val next = r[2 * ((k + 1) % n)]
                if (abs(next - lon) > 180.0) throw IOException(
                    "the outline crosses 180° between $lon $lat and $next ${r[2 * ((k + 1) % n) + 1]}: not read until a country needs it"
                )
            }
        }
    }

    /**
     * The 1/32° cells the outline meets, by square: a cell is kept when a segment of a ring crosses or touches its
     * rectangle, or its centre lies inside. No margin. The key is [squareKey] of BRouter's degrees; the bits are `subIdx`.
     */
    fun cells(): Map<Int, BitSet> {
        val out = TreeMap<Int, BitSet>()
        fun keep(i: Int, j: Int) {
            if (i < 0 || j < 0 || i >= 360 * DIV || j >= 180 * DIV) return
            out.getOrPut(squareKey(i / DIV, j / DIV)) { BitSet(DIV * DIV) }.set((j % DIV) * DIV + i % DIV)
        }
        // in cell units: u = (lon + 180) * 32, v = (lat + 90) * 32; cell (i, j) is [i, i + 1] by [j, j + 1]
        var vMin = Double.MAX_VALUE
        var vMax = -Double.MAX_VALUE
        for (r in rings + holes) {
            val n = r.size / 2
            for (k in 0 until n) {
                val u1 = u(r[2 * k]); val v1 = v(r[2 * k + 1])
                val u2 = u(r[2 * ((k + 1) % n)]); val v2 = v(r[2 * ((k + 1) % n) + 1])
                vMin = min(vMin, v1); vMax = max(vMax, v1)
                for (i in lo(min(u1, u2))..hi(max(u1, u2)))
                    for (j in lo(min(v1, v2))..hi(max(v1, v2)))
                        if (meets(u1, v1, u2, v2, i.toDouble(), j.toDouble())) keep(i, j)
            }
        }
        if (vMin > vMax) return out
        // the centres inside: in a row, the centres inside some ring, less those inside some hole
        val inside = BitSet(360 * DIV)
        val holed = BitSet(360 * DIV)
        val xs = ArrayList<Double>()
        fun centresInside(r: DoubleArray, y: Double, into: BitSet) {
            // the ring's crossings of the row, sorted, pair up into the stretches inside it
            xs.clear()
            val n = r.size / 2
            for (k in 0 until n) {
                val u1 = u(r[2 * k]); val v1 = v(r[2 * k + 1])
                val u2 = u(r[2 * ((k + 1) % n)]); val v2 = v(r[2 * ((k + 1) % n) + 1])
                if ((v1 > y) != (v2 > y)) xs += u1 + (y - v1) * (u2 - u1) / (v2 - v1)
            }
            xs.sort()
            var k = 0
            while (k + 1 < xs.size) {
                // centres i + 0.5 with xs[k] <= i + 0.5 < xs[k + 1]
                val from = max(0, ceil(xs[k] - 0.5).toInt())
                val to = min(360 * DIV, ceil(xs[k + 1] - 0.5).toInt())
                if (from < to) into.set(from, to)
                k += 2
            }
        }
        for (j in floor(vMin).toInt()..floor(vMax).toInt()) {
            val y = j + 0.5
            inside.clear()
            holed.clear()
            for (r in rings) centresInside(r, y, inside)
            for (h in holes) centresInside(h, y, holed)
            inside.andNot(holed)
            var i = inside.nextSetBit(0)
            while (i >= 0) {
                keep(i, j)
                i = inside.nextSetBit(i + 1)
            }
        }
        return out
    }

    /** The outline's box: west, south, east, north in degrees. */
    fun bbox(): DoubleArray {
        val b = doubleArrayOf(Double.MAX_VALUE, Double.MAX_VALUE, -Double.MAX_VALUE, -Double.MAX_VALUE)
        for (r in rings) for (k in 0 until r.size / 2) {
            b[0] = min(b[0], r[2 * k]); b[1] = min(b[1], r[2 * k + 1])
            b[2] = max(b[2], r[2 * k]); b[3] = max(b[3], r[2 * k + 1])
        }
        return b
    }

    companion object {
        const val DIV = 32
        private const val EPS = 1e-9 // of a cell: a segment that touches a cell's edge or corner meets it

        fun squareKey(lonDegree: Int, latDegree: Int) = lonDegree * 180 + latDegree
        fun lonDegreeOf(key: Int) = key / 180
        fun latDegreeOf(key: Int) = key % 180

        private fun u(lon: Double) = (lon + 180.0) * DIV
        private fun v(lat: Double) = (lat + 90.0) * DIV

        /** The lowest cell a coordinate's closed range reaches: an exact edge belongs to the cell below it too. */
        private fun lo(x: Double): Int = floor(x - EPS).toInt()
        private fun hi(x: Double): Int = floor(x + EPS).toInt()

        /** Whether the segment meets the closed cell [i, i + 1] by [j, j + 1] (Liang-Barsky). */
        internal fun meets(u1: Double, v1: Double, u2: Double, v2: Double, i: Double, j: Double): Boolean {
            var t0 = 0.0
            var t1 = 1.0
            val du = u2 - u1
            val dv = v2 - v1
            val p = doubleArrayOf(-du, du, -dv, dv)
            val q = doubleArrayOf(u1 - (i - EPS), (i + 1 + EPS) - u1, v1 - (j - EPS), (j + 1 + EPS) - v1)
            for (k in 0 until 4) {
                if (p[k] == 0.0) {
                    if (q[k] < 0) return false
                } else {
                    val t = q[k] / p[k]
                    if (p[k] < 0) { if (t > t1) return false; if (t > t0) t0 = t }
                    else { if (t < t0) return false; if (t < t1) t1 = t }
                }
            }
            return true
        }

        /** Reads a `.poly`: a name line, then sections of `lon lat` lines each closed by `END` (a `!` before a section's name makes a hole), then `END`. */
        fun parsePoly(text: String): Outline {
            val rings = ArrayList<DoubleArray>()
            val holes = ArrayList<DoubleArray>()
            var ring: ArrayList<Double>? = null
            var hole = false
            val lines = text.lines().map { it.trim() }.filter { it.isNotEmpty() }
            if (lines.isEmpty()) throw IOException("an empty outline")
            for (line in lines.drop(1)) {
                val t = line.split(Regex("\\s+"))
                when {
                    t.size == 1 && t[0] == "END" -> {
                        if (ring != null) {
                            if (ring.size >= 6) (if (hole) holes else rings).add(ring.toDoubleArray())
                            ring = null
                        }
                    }
                    t.size == 1 && ring == null -> {
                        ring = ArrayList()
                        hole = t[0].startsWith("!")
                    }
                    t.size == 2 && ring != null -> {
                        val lon = t[0].toDoubleOrNull() ?: throw IOException("not a point: $line")
                        val lat = t[1].toDoubleOrNull() ?: throw IOException("not a point: $line")
                        ring.add(lon); ring.add(lat)
                    }
                    else -> throw IOException("not an outline's line: $line")
                }
            }
            if (ring != null) throw IOException("a ring without its END")
            if (rings.isEmpty()) throw IOException("an outline without a ring")
            return Outline(rings, holes)
        }
    }
}
