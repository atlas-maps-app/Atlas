package app.atlas.mapview

import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import app.atlas.geo.Geo
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import kotlin.math.abs
import kotlin.math.cos
import kotlin.math.sin

/**
 * The canvas's puck in its two looks, as the core draws its own (location_vk_test): one painter draws a live fix and then
 * an old one, each on a clear bitmap. The old one is grey (#6C717B) wherever the live one is blue (#2E5BFF), its ring
 * white, and its cone's colour its look's: the cone's shader, kept between frames, is made again for another colour.
 * The faint parts too, each read where it alone is drawn over a clear bitmap: the accuracy's circle (13 %, its edge 35 %),
 * the halo (16 %) and the glow under the dot (55 %, blurred, 2 dp down). A pixel's colour there is its look's, within the
 * rounding a faint pixel's unpremultiplied colour carries.
 */
@RunWith(RobolectricTestRunner::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34])
class PuckLookTest {
    @Test
    fun anOldPositionIsGreyWhereALiveOneIsBlue() {
        val painter = OverlayPainter(d)
        val pt = FloatArray(2)
        assertTrue(g.project(Fixtures.westermarkt, pt))
        val x = pt[0]
        val y = pt[1]
        // the cone, its axis east (the heading, the map north up): 30 dp from its pivot 2 dp under the dot, 25 degrees left
        // of the axis, where the board's gradient is 40 % of the colour
        val a = Math.toRadians(90.0 - 25.0)
        val coneX = (x + 30f * d * sin(a)).toInt()
        val coneY = (y + 2f * d - 30f * d * cos(a)).toInt()
        for ((look, colour) in looks) {
            val b = Bitmap.createBitmap(400, 400, Bitmap.Config.ARGB_8888)
            painter.drawLocation(Canvas(b), g, UserLocation(Fixtures.westermarkt, 5.0, heading = 90.0, look = look))
            val dot = b.getPixel(x.toInt(), y.toInt())
            val cone = b.getPixel(coneX, coneY)
            println("puck $look: the dot ${hex(dot)}, the cone's bright side ${hex(cone)}")
            assertEquals("$look: the dot", hex(colour), hex(dot))
            assertEquals("$look: the ring, 8.5 dp out", hex(Color.WHITE), hex(b.getPixel((x - 8.5f * d).toInt(), y.toInt())))
            assertTrue("$look: the cone's bright side ${hex(cone)}, not 40 % of ${hex(colour)}", near(cone, colour, 3) && Color.alpha(cone) in 90..115)
        }
    }

    private val d = 2f
    private val g = GroundView(CameraOps.camera(CameraPosition(Fixtures.westermarkt, 17.0), Viewport(400, 400, d)))
    private val looks = listOf(UserLocation.Look.LIVE to 0xFF2E5BFF.toInt(), UserLocation.Look.OLD to 0xFF6C717B.toInt())

    /** The puck at Westermarkt in [look], no heading, on a clear bitmap; the dot's centre in [at]. */
    private fun drawn(look: UserLocation.Look, accuracyM: Double, at: FloatArray): Bitmap {
        assertTrue(g.project(Fixtures.westermarkt, at))
        val b = Bitmap.createBitmap(400, 400, Bitmap.Config.ARGB_8888)
        OverlayPainter(d).drawLocation(Canvas(b), g, UserLocation(Fixtures.westermarkt, accuracyM, look = look))
        return b
    }

    @Test
    fun anOldPositionsAccuracyCircleIsGrey() {
        val accuracyM = 30.0
        val pt = FloatArray(2)
        val edge = FloatArray(2)
        for ((look, colour) in looks) {
            val b = drawn(look, accuracyM, pt)
            val x = pt[0]
            val y = pt[1].toInt()
            assertTrue(g.project(Geo.destination(Fixtures.westermarkt, 270.0, accuracyM), edge))
            val r = x - edge[0]
            assertTrue("the circle's radius $r px, past the halo's 20 dp and on the bitmap", r > 30f * d && r < x - 4f)
            // the fill, between the glow's reach (about 22 dp) and the edge
            val fill = b.getPixel((x - (24f * d + r) / 2).toInt(), y)
            // the edge, 1 dp: the most opaque pixel across it
            val ring = (-4..4).map { b.getPixel((x - r).toInt() + it, y) }.maxBy { Color.alpha(it) }
            println("puck $look: the circle ${r / d} dp, its fill ${hex(fill)}, its edge ${hex(ring)}")
            assertTrue("$look: the circle's fill ${hex(fill)}, not 13 % of ${hex(colour)}", faint(fill, colour) && Color.alpha(fill) in 28..38)
            assertTrue("$look: the circle's edge ${hex(ring)}, not 35 % of ${hex(colour)}", faint(ring, colour) && Color.alpha(ring) in 60..120)
        }
    }

    @Test
    fun anOldPositionsHaloIsGrey() {
        val pt = FloatArray(2)
        for ((look, colour) in looks) {
            // 5 m: the accuracy within the halo, so no circle
            val b = drawn(look, 5.0, pt)
            // 18 dp west of the dot: past the ring (10 dp), in the halo (20 dp), the glow there under 2 %
            val halo = b.getPixel((pt[0] - 18f * d).toInt(), pt[1].toInt())
            println("puck $look: the halo ${hex(halo)}")
            assertTrue("$look: the halo ${hex(halo)}, not 16 % of ${hex(colour)}", faint(halo, colour) && Color.alpha(halo) in 38..52)
        }
    }

    @Test
    fun anOldPositionsGlowIsGrey() {
        val pt = FloatArray(2)
        for ((look, colour) in looks) {
            val b = drawn(look, 5.0, pt)
            val x = pt[0].toInt()
            // 12 dp under the dot and over it, past the ring: the glow is 2 dp down, so it lies on the halo under the dot
            val under = b.getPixel(x, (pt[1] + 12f * d).toInt())
            val over = b.getPixel(x, (pt[1] - 12f * d).toInt())
            println("puck $look: under the dot ${hex(under)}, over it ${hex(over)}")
            assertTrue("$look: under the dot ${hex(under)}, not the glow on the halo, ${hex(colour)}", faint(under, colour))
            assertTrue("$look: over the dot ${hex(over)}, not the glow's edge on the halo, ${hex(colour)}", faint(over, colour))
            assertTrue("$look: the glow under the dot ${hex(under)} not over its edge over it ${hex(over)}", Color.alpha(under) > Color.alpha(over) + 15)
        }
    }

    private fun hex(c: Int) = "#%08X".format(c)

    /**
     * Whether faint pixel [c] is [want]'s colour: within two of its premultiplied levels, as the bitmap stores it (one
     * level at alpha 41 is six of the unpremultiplied colour's). Grey and blue lie 62 levels apart in red, 132 in blue.
     */
    private fun faint(c: Int, want: Int) = near(c, want, 2 * 255 / maxOf(Color.alpha(c), 1) + 1)

    /** Whether [c]'s red, green and blue (unpremultiplied, as a bitmap's pixel reads) are within [levels] of [want]'s. */
    private fun near(c: Int, want: Int, levels: Int) =
        abs(Color.red(c) - Color.red(want)) <= levels && abs(Color.green(c) - Color.green(want)) <= levels &&
            abs(Color.blue(c) - Color.blue(want)) <= levels
}
