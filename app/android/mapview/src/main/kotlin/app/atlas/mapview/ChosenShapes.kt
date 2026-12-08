package app.atlas.mapview

import app.atlas.geo.LatLon
import app.atlas.model.OsmId
import java.nio.ByteBuffer

/** The bounds on the places shown by their own shapes at once. */
object ShapeBounds {
    const val BUILDINGS = 16
    const val POINTS = 4096
}

/** Shapes within the bounds, and how many were left to their pins. */
internal class Fitted(val shapes: List<PlaceShape>, val leftToPins: Int)

internal fun fitShapes(shapes: List<PlaceShape>, buildings: Int = ShapeBounds.BUILDINGS, points: Int = ShapeBounds.POINTS): Fitted =
    Fitted(emptyList(), 0)

internal fun blockOf(shapes: List<PlaceShape>): ByteBuffer = ByteBuffer.allocateDirect(0)

internal class ShapesHandOver(private val buildings: Int = ShapeBounds.BUILDINGS, private val points: Int = ShapeBounds.POINTS) {
    var revision = 0L
        private set
    var leftToPins = 0
        private set
    var sent: List<PlaceShape> = emptyList()
        private set

    fun next(shapes: List<PlaceShape>): ByteBuffer? = null

    fun reset() {}
}

internal fun shapeHit(shapes: List<PlaceShape>, markers: List<Marker>, building: OsmId?, ground: LatLon?, metresPerPx: Double, density: Float): Marker? = null
