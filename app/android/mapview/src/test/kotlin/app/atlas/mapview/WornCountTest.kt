package app.atlas.mapview

import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import app.atlas.geo.LatLon
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode

/**
 * The count a pin or a brand's sign wears for the markers it hides ([MarkerLayout.worn]): where its pill stands, the
 * same whole pixels as the core's (layout_test's table, number for number); drawn in the marker's colour inside a white
 * ring, its count on it; and clear of the pin's name on either side, of its value chip and of its check badge, as the
 * home's saved places carry all three.
 */
@RunWith(RobolectricTestRunner::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34])
class WornCountTest {
    private val place = LatLon(52.37, 4.88)
    private val green = 0xFF00704A.toInt()

    private fun marker(style: MarkerStyle = MarkerStyle.PIN, selected: Boolean = false, label: String? = null, value: String? = null) =
        Marker("m", place, "cafe", green.toLong() and 0xFFFFFFFFL, style, selected = selected, label = label, value = value)

    private class Stand(val style: MarkerStyle, val selected: Boolean, val nameLeft: Boolean, val count: Int, vararg val at: Int)

    @Test
    fun theCountStandsWhereTheCoreDrawsIt() {
        val pin = MarkerStyle.PIN
        val brand = MarkerStyle.BRAND
        val want = mapOf(
            2f to listOf(
                Stand(pin, false, false, 3, -24, -18, 0), Stand(pin, false, false, 12, -27, -18, 7),
                Stand(pin, false, true, 128, -28, -38, 12), Stand(pin, true, false, 1234, -43, -94, 16),
                Stand(pin, true, true, 4, -24, -106, 0), Stand(brand, false, false, 15_400, -36, -30, 12),
                Stand(brand, true, false, 1000, -39, -36, 7),
            ),
            2.625f to listOf(
                Stand(pin, false, false, 3, -31, -24, 0), Stand(pin, false, false, 12, -36, -24, 9),
                Stand(pin, false, true, 128, -37, -50, 16), Stand(pin, true, false, 1234, -57, -124, 21),
                Stand(pin, true, true, 4, -32, -139, 0), Stand(brand, false, false, 15_400, -47, -39, 16),
                Stand(brand, true, false, 1000, -52, -47, 9),
            ),
            3.5f to listOf(
                Stand(pin, false, false, 3, -42, -32, 0), Stand(pin, false, false, 12, -48, -32, 12),
                Stand(pin, false, true, 128, -50, -67, 21), Stand(pin, true, false, 1234, -76, -165, 28),
                Stand(pin, true, true, 4, -42, -186, 0), Stand(brand, false, false, 15_400, -63, -52, 21),
                Stand(brand, true, false, 1000, -69, -63, 12),
            ),
        )
        val got = IntArray(3)
        for ((density, stands) in want) {
            for (s in stands) {
                MarkerMetrics(density).wornAt(marker(s.style, s.selected), s.count, s.nameLeft, got)
                val what = "${s.style}${if (s.selected) " chosen" else ""}${if (s.nameLeft) ", its name left" else ""} wearing ${s.count} at $density"
                assertEquals(what, s.at.toList(), got.toList())
            }
        }
    }

    /** [m] wearing [count] on a clear 400 px square at its middle, and as [draw] leaves it alone. */
    private fun drawn(density: Float, m: Marker, count: Int): Bitmap {
        val b = Bitmap.createBitmap(400, 400, Bitmap.Config.ARGB_8888)
        val painter = MarkerPainter(density)
        painter.draw(Canvas(b), m, 200f, 200f, 0)
        painter.drawWorn(Canvas(b), m, 200f, 200f, count)
        return b
    }

    @Test
    fun aPinWearsItsCountAsAPillInItsColour() {
        val b = drawn(2f, marker(), 12)
        // the pill of 12 at density 2: its centre 27 px left and 18 px up, 7 px straight either side, ends of 20 px
        val cx = 200 - 27
        val cy = 200 - 18
        assertEquals("the colour at its outer end, 3 dp in, where a disc would have its ring", green, b.getPixel(cx - 7 - 14, cy))
        assertEquals("its white ring, 1 dp in", Color.WHITE, b.getPixel(cx - 7 - 18, cy))
        var white = 0
        for (y in cy - 10..cy + 10) for (x in cx - 14..cx + 14) if (b.getPixel(x, y) == Color.WHITE) white++
        assertTrue("its count is written in white: $white pixels", white > 40)
        b.recycle()
    }

    @Test
    fun theCountIsClearOfTheNameTheValueAndTheBadge() {
        for (density in floatArrayOf(2f, 2.625f, 3.5f)) {
            val painter = MarkerPainter(density)
            val mm = painter.metrics
            for (selected in listOf(false, true)) for (left in listOf(false, true)) for (count in listOf(3, 12, 128, 1234)) {
                val m = marker(selected = selected, label = "De Belhamel", value = "12′")
                painter.viewWidth = if (left) 1010f else 4000f
                val pill = FloatArray(4)
                painter.wornBox(m, 1000f, 1000f, count, pill, 0)
                val what = "count $count${if (selected) ", chosen" else ""}${if (left) ", the name left" else ""} at $density"
                val width = pill[2] - pill[0]
                assertTrue("$what: a pill of $width px", width >= mm.badge - 1f && pill[3] - pill[1] == mm.badge)
                val name = FloatArray(4)
                painter.labelBox(m, 1000f, 1000f, name, 0)
                assertEquals(what, left, name[0] < 1000f)
                // half a pixel of rounding each way
                assertTrue("$what: the name", pill[2] <= name[0] + 1f || pill[0] >= name[2] - 1f || pill[3] <= name[1] + 1f)
                val r = mm.pinDiameter(selected) / 2
                val centre = if (selected) 1000f - mm.pinFoot(true) - mm.pinStem(true) - r else 1000f
                assertTrue("$what: the value chip", pill[3] <= (if (selected) 1000f + mm.pinFoot(true) else centre + r) + mm.valueChipGap)
                // the badge is a disc, as the pill's nearer end is
                val endX = pill[2] - mm.badge / 2 - (1000f + r * 0.8f)
                val endY = (pill[1] + pill[3]) / 2 - (centre - r * 0.6f)
                assertTrue("$what: the badge", kotlin.math.hypot(endX, endY) >= mm.badge - 1f)
            }
        }
    }
}
