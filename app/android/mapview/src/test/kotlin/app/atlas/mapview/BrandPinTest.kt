package app.atlas.mapview

import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import app.atlas.geo.LatLon
import app.atlas.places.Palette
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import kotlin.math.abs

/**
 * A brand's sign whose mark has not loaded yet ([MarkerPainter]'s BRAND, Engine's brandpin for App and Search, 7
 * December): the tile is the marker's own colour, its initial in that colour's ink ([MarkerPainter.onColour]: white on
 * a dark colour, the boards' ink on a light one), as the pin and the dot draw theirs; a closed place's lighter by day.
 * Before, the tile was white and the initial the colour. The search's sign pins (the app's SearchOverMap) are the same
 * markers, drawn by the same painter.
 */
@RunWith(RobolectricTestRunner::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34])
class BrandPinTest {
    private val density = 2f
    private val mm = MarkerMetrics(density)
    private val green = 0xFF00704A.toInt()
    private val yellow = 0xFFF2C94C.toInt()

    private fun sign(colour: Int, faded: Boolean = false) =
        Marker("brand", LatLon(52.37, 4.88), "cafe", colour.toLong() and 0xFFFFFFFFL, style = MarkerStyle.BRAND, logo = "nobrand",
            label = "Bagels & Beans", faded = faded)

    private class Drawn(val tile: Int, val initial: Int)

    /**
     * [m] drawn at the middle of a 100 px square: the tile's pixel inside its white ring at the middle of its left side
     * (clear of the initial and of the corners' rounding), and of the pixels round the middle the one farthest from it
     * (the initial's).
     */
    private fun drawn(m: Marker): Drawn {
        val b = Bitmap.createBitmap(100, 100, Bitmap.Config.ARGB_8888)
        MarkerPainter(density).draw(Canvas(b), m, 50f, 50f, 0)
        val left = (50 - mm.brandSide(false) / 2 + mm.border + 4).toInt()
        val tile = b.getPixel(left, 50)
        var initial = tile
        var far = -1
        for (y in 40..60) for (x in 40..60) {
            val p = b.getPixel(x, y)
            val d = abs(Color.red(p) - Color.red(tile)) + abs(Color.green(p) - Color.green(tile)) + abs(Color.blue(p) - Color.blue(tile))
            if (d > far) {
                far = d
                initial = p
            }
        }
        b.recycle()
        return Drawn(tile, initial)
    }

    private fun near(a: Int, b: Int, by: Int = 24) =
        abs(Color.red(a) - Color.red(b)) <= by && abs(Color.green(a) - Color.green(b)) <= by && abs(Color.blue(a) - Color.blue(b)) <= by

    @Test
    fun aSignNotLoadedYetIsItsColourWithItsInitialWhiteOnADarkOne() {
        val d = drawn(sign(green))
        assertEquals("the tile", Integer.toHexString(green), Integer.toHexString(d.tile))
        assertTrue("the initial: ${Integer.toHexString(d.initial)}", near(d.initial, Color.WHITE))
    }

    @Test
    fun onALightColourItsInitialIsTheBoardsInk() {
        val d = drawn(sign(yellow))
        assertEquals("the tile", Integer.toHexString(yellow), Integer.toHexString(d.tile))
        assertTrue("the initial: ${Integer.toHexString(d.initial)}", near(d.initial, MarkerPainter.INK))
    }

    @Test
    fun aClosedPlacesSignIsLighterByDay() {
        val d = drawn(sign(green, faded = true))
        assertEquals("the tile", Integer.toHexString(Palette.closed(green)), Integer.toHexString(d.tile))
        assertTrue("the initial: ${Integer.toHexString(d.initial)}", near(d.initial, MarkerPainter.inkOf(sign(green, faded = true), Color.WHITE, false)))
    }
}
