package app.atlas.mapcore.state

import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * What the app has chosen for the core to show by its own shape instead of a pin (`CP/frame/Chosen.hpp`;
 * `MapCore.chosen`): buildings by their OpenStreetMap ids, each in a colour, chosen or listed; and shapes on the ground,
 * a polygon with holes or a line. Written one after another into a direct buffer as the core reads it
 * (`read_chosen_block`), little-endian: the magic and the counts of buildings and of shapes (u32 each); each building
 * its key (u32), relation and listed flags (u8 each), two zero bytes, its id (i64) and its colour (u32, 0xRRGGBB); each
 * shape its key (u32), a line flag (u8), three zero bytes, its fill and stroke (u32, 0xAARRGGBB), its width (f32, dp)
 * and its count of rings (u32), each ring its count of points (u32) and its points' latitudes and longitudes (f64
 * each). A shape's key is [key] of its id, by which a marker names it too ([MarkerBlock.Marker.shape]). Plain Kotlin
 * on `java.nio`, so the JVM tests compile it too.
 */
object ChosenBlock {
    /** The block's first word: 'CHS1' little-endian (`chosen_block_magic`). */
    const val MAGIC = 0x31534843

    /** A building by its OpenStreetMap [id] (a way's, or a [relation]'s), in [rgb] (0xRRGGBB); [listed]: lighter. */
    class Building(val key: Int, val id: Long, val relation: Boolean, val rgb: Int, val listed: Boolean)

    /**
     * A shape on the ground: a polygon (its first ring the outer, the others its holes) or a [line] (each ring a run),
     * each ring's points as latitude and longitude one after another, its [fill] and [stroke] (0xAARRGGBB) and its
     * stroke's width [widthDp].
     */
    class Shape(val key: Int, val line: Boolean, val fill: Int, val stroke: Int, val widthDp: Float, val rings: List<DoubleArray>) {
        init {
            require(rings.all { it.size % 2 == 0 }) { "a ring's points are latitude and longitude" }
        }
    }

    /**
     * The key a shape with the app's [id] goes by in the core and in the markers that name it: FNV-1a of its UTF-8
     * bytes, never 0 (a marker's 0 names none). Two ids of one key are told apart by nothing: a pin may then give way
     * to the other's shape, a chance of one in four billion a pair.
     */
    fun key(id: String): Int {
        var h = 0x811C9DC5.toInt()
        for (b in id.toByteArray(Charsets.UTF_8)) {
            h = h xor (b.toInt() and 0xFF)
            h *= 0x01000193
        }
        return if (h == 0) 1 else h
    }

    /** The bytes of a block. */
    fun size(buildings: List<Building>, shapes: List<Shape>): Int =
        12 + 20 * buildings.size + shapes.sumOf { s -> 24 + s.rings.sumOf { 4 + 8 * it.size } }

    /** [buildings] and [shapes] as a block in a new direct buffer (none of either: nothing chosen). */
    fun write(buildings: List<Building>, shapes: List<Shape>): ByteBuffer {
        val b = ByteBuffer.allocateDirect(size(buildings, shapes)).order(ByteOrder.LITTLE_ENDIAN)
        b.putInt(MAGIC).putInt(buildings.size).putInt(shapes.size)
        for (g in buildings) {
            b.putInt(g.key).put(if (g.relation) 1 else 0).put(if (g.listed) 1 else 0).putShort(0)
            b.putLong(g.id).putInt(g.rgb and 0xFFFFFF)
        }
        for (s in shapes) {
            b.putInt(s.key).put(if (s.line) 1 else 0).put(0).putShort(0)
            b.putInt(s.fill).putInt(s.stroke).putFloat(s.widthDp).putInt(s.rings.size)
            for (r in s.rings) {
                b.putInt(r.size / 2)
                for (v in r) b.putDouble(v)
            }
        }
        b.flip()
        return b
    }
}
