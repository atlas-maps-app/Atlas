package app.atlas.mapview

import app.atlas.geo.LatLon
import app.atlas.mapcore.state.ChosenBlock
import app.atlas.model.OsmId
import app.atlas.model.OsmType
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.nio.ByteOrder

/**
 * The places shown by their own shapes, the app's side (MapOverlays.shapes; `CP/frame/Chosen.hpp`): the bounds hold, the
 * building not listed first, and the count left to pins is right; the shapes go to the core when they change and not
 * again (as the asked building does), and again to a new core; the block holds them as the core reads them, each by
 * its id's key; a tap on a chosen building, or inside a ground shape (not in a hole, on a line within its width and a
 * slop), reaches the marker that names it, and nothing else does.
 */
class ChosenShapesTest {
    private val home = OsmId(OsmType.WAY, 266616341)

    private fun building(i: Int, listed: Boolean = true) = BuildingShape("b$i", OsmId(OsmType.WAY, 1000L + i), listed = listed)

    private fun run(n: Int) = List(n) { LatLon(52.37 + it * 1e-5, 4.88 + (it % 2) * 1e-5) }

    private fun line(id: String, points: Int) = GroundShape(id, listOf(run(points)), line = true)

    /** A box from its north-west corner to its south-east one, closed by its first point. */
    private fun box(n: Double, w: Double, s: Double, e: Double) = listOf(LatLon(n, w), LatLon(n, e), LatLon(s, e), LatLon(s, w), LatLon(n, w))

    @Test
    fun theBoundsHoldTheChosenBuildingFirstAndTheCountLeftToPinsIsRight() {
        val shapes = (1..20).map { building(it) } + building(0, listed = false) + line("a", 3000) + line("b", 2000) + line("c", 500)
        val f = fitShapes(shapes, buildings = 16, points = 4096)
        // the building not listed first, then the listed ones in their order, sixteen in all
        val kept = f.shapes.filterIsInstance<BuildingShape>()
        assertEquals(16, kept.size)
        assertEquals("b0", kept.first().id)
        assertEquals((1..15).map { "b$it" }, kept.drop(1).map { it.id })
        // ground shapes in their order while their points fit: b's 2000 do not after a's 3000, c's 500 do
        assertEquals(listOf("a", "c"), f.shapes.filterIsInstance<GroundShape>().map { it.id })
        // left to their pins: five listed buildings and b
        assertEquals(6, f.leftToPins)
        // within the bounds, none
        assertEquals(0, fitShapes(listOf(building(1), line("x", 10)), 16, 4096).leftToPins)
        assertEquals(0, fitShapes(emptyList()).leftToPins)
        // the app's bounds lie within the core's own (frame::Chosen::max_buildings, max_points)
        assertTrue(ShapeBounds.BUILDINGS <= 64 && ShapeBounds.POINTS <= 16384)
    }

    @Test
    fun theShapesGoToTheCoreWhenTheyChangeAndNotAgain() {
        val h = ShapesHandOver(buildings = 16, points = 4096)
        // nothing chosen: nothing to hand over, the core has nothing
        assertNull(h.next(emptyList()))
        assertEquals(0L, h.revision)
        val one = listOf(building(1, listed = false), GroundShape("park", listOf(box(52.3683, 4.9077, 52.3675, 4.9089))))
        assertNotNull(h.next(one))
        assertEquals(1L, h.revision)
        // the same list again, and an equal one made anew (a recomposition): not again
        assertNull(h.next(one))
        assertNull(h.next(one.toList()))
        assertEquals(1L, h.revision)
        // changed: again
        val two = one + building(2)
        assertNotNull(h.next(two))
        assertEquals(2L, h.revision)
        assertEquals(two.toSet(), h.sent.toSet()) // the buildings first, as they go to the core
        // taken away: a block of none
        val none = h.next(emptyList())
        assertNotNull(none)
        assertEquals(12, none!!.remaining())
        // a new core: what is chosen goes to it again, though it has not changed
        assertNotNull(h.next(two))
        h.reset()
        assertNotNull(h.next(two))
        assertNull(h.next(two))
        // past the bounds: the count left to pins, and what was sent within them
        assertNotNull(h.next((1..20).map { building(it) }))
        assertEquals(4, h.leftToPins)
        assertEquals(16, h.sent.size)
    }

    @Test
    fun theBlockHoldsTheShapesAsTheCoreReadsThem() {
        val quay = listOf(LatLon(52.374182, 4.8833605), LatLon(52.3758034, 4.8844478))
        val b = blockOf(
            listOf(
                BuildingShape("home", home, colour = 0xFF2E5BFF, listed = false),
                BuildingShape("church", OsmId(OsmType.RELATION, 1234), colour = 0x80D32F2F, listed = true),
                GroundShape("quay", listOf(quay), line = true, stroke = 0xFF2E5BFF, widthDp = 4f),
            ),
        ).order(ByteOrder.LITTLE_ENDIAN)
        assertEquals(ChosenBlock.MAGIC, b.int)
        assertEquals(2, b.int)
        assertEquals(1, b.int)
        assertEquals(ChosenBlock.key("home"), b.int)
        assertEquals(0, b.get().toInt()) // a way
        assertEquals(0, b.get().toInt()) // chosen
        assertEquals(0, b.short.toInt())
        assertEquals(266616341L, b.long)
        assertEquals(0x2E5BFF, b.int)
        assertEquals(ChosenBlock.key("church"), b.int)
        assertEquals(1, b.get().toInt()) // a relation
        assertEquals(1, b.get().toInt()) // listed
        assertEquals(0, b.short.toInt())
        assertEquals(1234L, b.long)
        assertEquals(0xD32F2F, b.int) // its alpha left out
        assertEquals(ChosenBlock.key("quay"), b.int)
        assertEquals(1, b.get().toInt()) // a line
        assertEquals(0, b.get().toInt())
        assertEquals(0, b.short.toInt())
        b.int // its fill
        assertEquals(0xFF2E5BFF.toInt(), b.int)
        assertEquals(4f, b.float)
        assertEquals(1, b.int)
        assertEquals(2, b.int)
        for (p in quay) {
            assertEquals(p.lat, b.double, 0.0)
            assertEquals(p.lon, b.double, 0.0)
        }
        assertEquals(0, b.remaining())
        // a key is never 0 (a marker's 0 names none), and ids differ by theirs
        assertNotEquals(0, ChosenBlock.key(""))
        assertNotEquals(ChosenBlock.key("b1"), ChosenBlock.key("b2"))
    }

    @Test
    fun aTapOnAChosenBuildingOrInsideAGroundShapeReachesItsMarker() {
        val park = GroundShape("park", listOf(box(52.3683, 4.9077, 52.3675, 4.9089), box(52.3680, 4.9081, 52.3678, 4.9085)))
        val quay = GroundShape("quay", listOf(listOf(LatLon(52.3742, 4.8834), LatLon(52.3758, 4.8844))), line = true, widthDp = 4f)
        val shapes = listOf(BuildingShape("home", home), park, quay)
        val markers = listOf(
            Marker("plain", LatLon(52.3681, 4.9080), "cafe"),
            Marker("m-park", LatLon(52.3678, 4.9087), "park", shape = "park"),
            Marker("m-quay", LatLon(52.3750, 4.8839), "road", shape = "quay"),
            Marker("m-home", LatLon(52.375647, 4.884586), "shop", shape = "home"),
        )
        val m = 0.5 // metres a pixel under the finger
        val d = 2.625f
        // the building under the finger, and another
        assertEquals("m-home", shapeHit(shapes, markers, home, null, m, d)?.id)
        assertNull(shapeHit(shapes, markers, OsmId(OsmType.WAY, 1), null, m, d))
        // inside the park, in its pond, outside it
        assertEquals("m-park", shapeHit(shapes, markers, null, LatLon(52.3682, 4.9079), m, d)?.id)
        assertNull(shapeHit(shapes, markers, null, LatLon(52.3679, 4.9083), m, d))
        assertNull(shapeHit(shapes, markers, null, LatLon(52.3690, 4.9079), m, d))
        // on the quay's line, 5 m beside it (within its half-width and the slop), and 25 m beside it
        assertEquals("m-quay", shapeHit(shapes, markers, null, LatLon(52.3750, 4.8839), m, d)?.id)
        assertEquals("m-quay", shapeHit(shapes, markers, null, LatLon(52.3750, 4.88398), m, d)?.id)
        assertNull(shapeHit(shapes, markers, null, LatLon(52.3750, 4.8843), m, d))
        // past its ends: none
        assertNull(shapeHit(shapes, markers, null, LatLon(52.3730, 4.8826), m, d))
        // a shape no marker names: none
        assertNull(shapeHit(listOf(GroundShape("lone", park.rings)), markers, null, LatLon(52.3682, 4.9079), m, d))
        // nothing chosen: none
        assertNull(shapeHit(emptyList(), markers, home, LatLon(52.3682, 4.9079), m, d))
    }
}
