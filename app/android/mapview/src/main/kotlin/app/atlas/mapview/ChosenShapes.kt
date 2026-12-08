package app.atlas.mapview

import app.atlas.geo.LatLon
import app.atlas.mapcore.state.ChosenBlock
import app.atlas.model.OsmId
import app.atlas.model.OsmType
import java.nio.ByteBuffer
import kotlin.math.cos
import kotlin.math.hypot

/**
 * The bounds on the places shown by their own shapes at once ([MapOverlays.shapes]): past them the rest keep their
 * pins. Measured on the canal ring's frame (`~/atlas/home/notes/chosen/report.md`); the core's own bounds, which only
 * guard it against what it cannot trust, are wider (`frame::Chosen::max_buildings`, `max_points`).
 */
object ShapeBounds {
    /** Buildings: the place open and fifteen results. */
    const val BUILDINGS = 16

    /** Points of the ground shapes, every ring's together. */
    const val POINTS = 4096

    /** How far beside a line a tap still reaches it, past its half-width (dp). */
    const val TAP_SLOP_DP = 12f
}

/** The shapes within the bounds, as they go to the core, and how many were left to their pins. */
internal class Fitted(val shapes: List<PlaceShape>, val leftToPins: Int)

/** The points a shape takes against [ShapeBounds.POINTS] (a building none). */
private val PlaceShape.points: Int get() = if (this is GroundShape) rings.sumOf { it.size } else 0

/**
 * [shapes] within [buildings] buildings and [points] points of ground shapes: the building not listed first (the place
 * open), then the listed ones in their order; then the ground shapes in their order, each while its points fit with
 * those kept before it (one that does not is left out whole, and a smaller one after it may still fit). Those left
 * out keep their pins.
 */
internal fun fitShapes(shapes: List<PlaceShape>, buildings: Int = ShapeBounds.BUILDINGS, points: Int = ShapeBounds.POINTS): Fitted {
    val all = shapes.filterIsInstance<BuildingShape>()
    val kept = ArrayList<PlaceShape>()
    kept += (all.filter { !it.listed } + all.filter { it.listed }).take(buildings.coerceAtLeast(0))
    var used = 0
    for (s in shapes) {
        if (s !is GroundShape) continue
        if (used + s.points > points) continue
        used += s.points
        kept += s
    }
    return Fitted(kept, shapes.size - kept.size)
}

/** [shapes] as the core's block ([ChosenBlock]): the buildings in their order, then the ground shapes in theirs. */
internal fun blockOf(shapes: List<PlaceShape>): ByteBuffer {
    val buildings = shapes.filterIsInstance<BuildingShape>().map {
        ChosenBlock.Building(ChosenBlock.key(it.id), it.building.id, it.building.type == OsmType.RELATION, (it.colour and 0xFFFFFF).toInt(), it.listed)
    }
    val ground = shapes.filterIsInstance<GroundShape>().map { g ->
        val rings = g.rings.map { r -> DoubleArray(2 * r.size) { i -> if (i % 2 == 0) r[i / 2].lat else r[i / 2].lon } }
        ChosenBlock.Shape(ChosenBlock.key(g.id), g.line, g.fill.toInt(), g.stroke.toInt(), g.widthDp, rings)
    }
    return ChosenBlock.write(buildings, ground)
}

/**
 * What the core is handed of the overlays' shapes: those within the bounds, as a block when they change, and not again
 * (as the asked building is). The core starts with nothing chosen, so nothing chosen is not handed over until
 * something was; a new core takes what is chosen again ([reset]).
 */
internal class ShapesHandOver(private val buildings: Int = ShapeBounds.BUILDINGS, private val points: Int = ShapeBounds.POINTS) {
    /** A count of the blocks handed over. */
    var revision = 0L
        private set

    /** How many of the last shapes were left to their pins by the bounds. */
    var leftToPins = 0
        private set

    /** The shapes the core was last handed, within the bounds (a tap on one reaches its marker). */
    var sent: List<PlaceShape> = emptyList()
        private set

    private var asked: List<PlaceShape> = emptyList()

    /** The block for [shapes] where they changed since the last one handed over; null where the core has them. */
    fun next(shapes: List<PlaceShape>): ByteBuffer? {
        if (shapes === asked) return null
        if (shapes == asked) {
            asked = shapes // kept, so the next frames compare them by identity
            return null
        }
        asked = shapes
        val fitted = fitShapes(shapes, buildings, points)
        sent = fitted.shapes
        leftToPins = fitted.leftToPins
        revision++
        return blockOf(fitted.shapes)
    }

    /** A new core, which has nothing chosen: the next shapes go to it whatever they are. */
    fun reset() {
        asked = emptyList()
        sent = emptyList()
        leftToPins = 0
    }
}

/**
 * The marker a tap on a shape reaches: of [markers], the one that names (its [Marker.shape]) the shape of [shapes] (those
 * the core was handed) under the finger: the building [building] the core picked there, where it is one; else the
 * ground point [ground] under the finger inside a polygon (not in one of its holes), or beside a line within its
 * half-width and [ShapeBounds.TAP_SLOP_DP], at [metresPerPx] metres a device pixel there and the screen's [density].
 * The lines first, then the polygons, the smallest first. Null where none.
 */
internal fun shapeHit(shapes: List<PlaceShape>, markers: List<Marker>, building: OsmId?, ground: LatLon?, metresPerPx: Double, density: Float): Marker? {
    if (shapes.isEmpty()) return null
    fun markerOf(s: PlaceShape) = markers.firstOrNull { it.shape == s.id }
    if (building != null) {
        shapes.firstOrNull { it is BuildingShape && it.building == building }?.let { s -> markerOf(s)?.let { return it } }
    }
    if (ground == null) return null
    val grounds = shapes.filterIsInstance<GroundShape>().filter { markerOf(it) != null }
    // the ground about the point, in metres east and north of it
    val k = cos(Math.toRadians(ground.lat))
    fun east(p: LatLon) = (p.lon - ground.lon) * k * METRES_A_DEGREE
    fun north(p: LatLon) = (p.lat - ground.lat) * METRES_A_DEGREE
    for (g in grounds.filter { it.line }) {
        val reach = (g.widthDp * density / 2 + ShapeBounds.TAP_SLOP_DP * density) * metresPerPx
        for (r in g.rings) {
            for (i in 0 until r.size - 1) {
                if (toSegment(east(r[i]), north(r[i]), east(r[i + 1]), north(r[i + 1])) <= reach) return markerOf(g)
            }
        }
    }
    val polygons = grounds.filter { !it.line && it.rings.isNotEmpty() }.sortedBy { area(it.rings.first()) }
    for (g in polygons) {
        // inside its outer ring and none of its holes
        var inside = false
        for ((i, r) in g.rings.withIndex()) {
            val within = contains(r.map { east(it) }, r.map { north(it) })
            if (i == 0 && !within) break
            if (i == 0) inside = true else if (within) inside = false
        }
        if (inside) return markerOf(g)
    }
    return null
}

private const val METRES_A_DEGREE = 111_320.0

/** How far the origin lies from the segment from (ax, ay) to (bx, by). */
private fun toSegment(ax: Double, ay: Double, bx: Double, by: Double): Double {
    val dx = bx - ax
    val dy = by - ay
    val l = dx * dx + dy * dy
    val t = if (l == 0.0) 0.0 else (-(ax * dx + ay * dy) / l).coerceIn(0.0, 1.0)
    return hypot(ax + t * dx, ay + t * dy)
}

/** Whether the origin lies inside the ring of points (xs, ys), closed or not: a ray east crosses it an odd number of times. */
private fun contains(xs: List<Double>, ys: List<Double>): Boolean {
    var inside = false
    val n = xs.size
    var j = n - 1
    for (i in 0 until n) {
        if ((ys[i] > 0.0) != (ys[j] > 0.0) && 0.0 < (xs[j] - xs[i]) * (0.0 - ys[i]) / (ys[j] - ys[i]) + xs[i]) inside = !inside
        j = i
    }
    return inside
}

/** A ring's area in square degrees (its size against another's, nothing more). */
private fun area(r: List<LatLon>): Double {
    var a = 0.0
    for (i in r.indices) {
        val p = r[i]
        val q = r[(i + 1) % r.size]
        a += p.lon * q.lat - q.lon * p.lat
    }
    return kotlin.math.abs(a) / 2
}
