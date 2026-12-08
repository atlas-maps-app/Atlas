package app.atlas.mapview

import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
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
 */
@RunWith(RobolectricTestRunner::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34])
class PuckLookTest {
    @Test
    fun anOldPositionIsGreyWhereALiveOneIsBlue() {
        val d = 2f
        val g = GroundView(CameraOps.camera(CameraPosition(Fixtures.westermarkt, 17.0), Viewport(400, 400, d)))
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
        for ((look, colour) in listOf(UserLocation.Look.LIVE to 0xFF2E5BFF.toInt(), UserLocation.Look.OLD to 0xFF6C717B.toInt())) {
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

    private fun hex(c: Int) = "#%08X".format(c)

    /** Whether [c]'s red, green and blue (unpremultiplied, as a bitmap's pixel reads) are within [levels] of [want]'s. */
    private fun near(c: Int, want: Int, levels: Int) =
        abs(Color.red(c) - Color.red(want)) <= levels && abs(Color.green(c) - Color.green(want)) <= levels &&
            abs(Color.blue(c) - Color.blue(want)) <= levels
}
