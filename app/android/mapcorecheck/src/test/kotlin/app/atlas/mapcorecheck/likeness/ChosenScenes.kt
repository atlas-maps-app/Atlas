package app.atlas.mapcorecheck.likeness

import app.atlas.mapcore.state.MarkerBlock
import java.awt.BasicStroke
import java.awt.Color
import java.awt.RenderingHints
import java.awt.geom.Ellipse2D
import java.awt.geom.Path2D
import java.awt.geom.Rectangle2D
import java.awt.image.BufferedImage
import java.nio.ByteBuffer
import kotlin.math.ceil
import kotlin.math.roundToInt

/**
 * The chosen job's scenes for its stage 1 pictures (`~/atlas/home/notes/engine/plans/chosen.md`): a view's name's fourth
 * part (`<name>~<preset>~<noon|night>~<scene>`) says what the map is given before it draws, at the canal ring
 * (`canal`) or at Wertheimpark (`park`):
 *
 * - `pin`: today's pins and nothing chosen: at the canal, the chosen pin on a building on the Leliegracht's corner and
 *   a listed pin on its neighbour and on a building across the Leliegracht that another hides in part from the view;
 *   at the park, the chosen pin on the park;
 * - `rim`, `tint`, `glow`: the same buildings chosen and listed, with no pins: the rim alone; the rim and the tint; and
 *   these with a soft glow at night (frame/Chosen.hpp's chosen_look);
 * - `run` (canal): the Prinsengracht's quay in front of the buildings, from the Leliegracht's corner south, as a line
 *   on the ground, and `runpin` its pin, at the run's middle; `lelie` the Leliegracht's south run, behind the
 *   buildings that line it from the view;
 * - `area` (park): the park's outline as a polygon on the ground.
 *
 * The pins are drawn as MarkerPainter draws them, at its sizes (MarkerMetrics: a 30 dp disc of the place's colour in a
 * 2 dp white ring; the chosen one a 44 dp disc round a dark 36 dp one, on a 2 × 10 dp stem over a 10 × 4 dp shadow),
 * here with java.awt and a plain stand-in for the symbol, and handed over as a MarkerBlock as CoreMap hands them.
 */
internal object ChosenScenes {
    /** The app's colour the places are drawn in: Atlas blue. */
    const val RGB = 0x2E5BFF

    /** One pin: its place, and whether it is the chosen one. */
    class Pin(val lat: Double, val lon: Double, val chosen: Boolean)

    /** A scene: what LookHost.chosen is given ("" for nothing), the pins, and a line for the notes. */
    class Scene(val code: String, val chosen: String, val pins: List<Pin>, val said: String)

    // ---- The canal ring: three buildings by the Leliegracht's corner on the Prinsengracht (OSM ways).
    private const val CHOSEN = 266616341L // commercial, 16.1 m
    private const val BESIDE = 266616300L // commercial, 15.6 m, its neighbour
    private const val BEHIND = 266604745L // apartments, 18.6 m, across the Leliegracht: half its walls' top hidden behind 266604888 from the view
    private val canalPins = listOf(Pin(52.375647, 4.884586, true), Pin(52.375669, 4.884450, false), Pin(52.375982, 4.884943, false))

    /** The Prinsengracht's quay (way 7372636), south to the Leliegracht's corner. */
    private val quay = listOf(
        52.374182 to 4.8833605, 52.3742628 to 4.8833633, 52.3745659 to 4.8833911, 52.3746553 to 4.8834049, 52.3747173 to 4.8834404,
        52.3750066 to 4.8837106, 52.3757589 to 4.8843817, 52.3758034 to 4.8844478,
    )

    /** The Leliegracht's south run, west to east. */
    private val lelie = listOf(
        52.3758034 to 4.8844478, 52.3753844 to 4.8856358, 52.3752068 to 4.8861459, 52.3748814 to 4.8871428, 52.3747098 to 4.8875885,
    )

    // ---- Wertheimpark (way 4376560): its outline, closed.
    private val park = listOf(
        52.3683353 to 4.9088936, 52.3678392 to 4.9081850, 52.3674953 to 4.9076486, 52.3674728 to 4.9077051, 52.3674331 to 4.9077657,
        52.3673947 to 4.9077557, 52.3674104 to 4.9078803, 52.3674616 to 4.9080976, 52.3674625 to 4.9081029, 52.3674949 to 4.9082871,
        52.3675155 to 4.9084783, 52.3675166 to 4.9086621, 52.3675024 to 4.9090204, 52.3675046 to 4.9091003, 52.3675073 to 4.9091463,
        52.3675163 to 4.9091768, 52.3675242 to 4.9091990, 52.3675330 to 4.9092237, 52.3675404 to 4.9092442, 52.3675614 to 4.9092790,
        52.3675825 to 4.9092845, 52.3675813 to 4.9092903, 52.3676637 to 4.9093360, 52.3677616 to 4.9093856, 52.3677932 to 4.9094110,
        52.3678512 to 4.9094718, 52.3679332 to 4.9095950, 52.3679723 to 4.9096591, 52.3683088 to 4.9089426, 52.3683353 to 4.9088936,
    )

    private fun ring(points: List<Pair<Double, Double>>) = points.joinToString(" ") { "${it.first} ${it.second}" }
    private fun hex(rgb: Int) = "%06x".format(rgb and 0xFFFFFF)
    private val buildings = "b=$CHOSEN,w,${hex(RGB)},c;b=$BESIDE,w,${hex(RGB)},l;b=$BEHIND,w,${hex(RGB)},l"

    /** The scene [code] at the place [place] (a view's first name part), or why not. */
    fun of(code: String, place: String): Scene = when (place to code) {
        "canal" to "pin" -> Scene(code, "", canalPins, "today's pins: the chosen one and two listed")
        "canal" to "rim" -> Scene(code, "look=1;$buildings", emptyList(), "the rim alone; one chosen, two listed")
        "canal" to "tint" -> Scene(code, "look=3;$buildings", emptyList(), "the rim and the tint; one chosen, two listed")
        "canal" to "glow" -> Scene(code, "look=7;$buildings", emptyList(), "the rim, the tint and the glow at night; one chosen, two listed")
        "canal" to "run" -> Scene(code, "look=3;s=l,0,ff${hex(RGB)},4,${ring(quay)}", emptyList(), "the Prinsengracht's quay, a 4 dp line")
        "canal" to "runpin" -> Scene(code, "", listOf(Pin(52.3750066, 4.8837106, true)), "today's pin of the Prinsengracht's quay")
        "canal" to "lelie" -> Scene(code, "look=3;s=l,0,ff${hex(RGB)},4,${ring(lelie)}", emptyList(), "the Leliegracht's south run, a 4 dp line")
        "park" to "pin" -> Scene(code, "", listOf(Pin(52.36778, 4.90866, true)), "today's pin of Wertheimpark")
        "park" to "area" -> Scene(code, "look=3;s=p,33${hex(RGB)},ff${hex(RGB)},2,${ring(park)}", emptyList(), "Wertheimpark's area, 20% fill, 2 dp stroke")
        else -> error("no scene '$code' at '$place' (canal: pin, rim, tint, glow, run, runpin, lelie; park: pin, area)")
    }

    /** [pins] as a MarkerBlock's block at [density], as CoreMap hands the markers over. */
    fun block(pins: List<Pin>, density: Double): ByteBuffer {
        val looks = listOf(listedLook(density.toFloat()), chosenLook(density.toFloat()))
        val colour = RGB or (0xFF shl 24)
        val markers = pins.map { p ->
            val look = if (p.chosen) 1 else 0
            MarkerBlock.Marker(
                p.lat, p.lon, if (p.chosen) 10 else 5, MarkerBlock.PIN, p.chosen, false, 1, 0f, -1f, colour, -1, look, look,
            )
        }
        return MarkerBlock.write(density.toFloat(), looks, markers, emptyList())
    }

    /** A pin that is not chosen: its place at its disc's centre. */
    private fun listedLook(d: Float): MarkerBlock.Image {
        val r = 15f * d
        val pad = ceil(8f * d).toInt()
        val side = ceil(2 * r).toInt() + 2 * pad
        val c = side / 2f
        return image(side, side, side / 2, side / 2) { g ->
            shadow(g, c, c + 4f * d, r, 10f * d, 0.25f)
            g.color = Color.WHITE
            g.fill(Ellipse2D.Float(c - r, c - r, 2 * r, 2 * r))
            g.color = Color(RGB)
            val ri = r - 2f * d
            g.fill(Ellipse2D.Float(c - ri, c - ri, 2 * ri, 2 * ri))
            symbol(g, c, c, 14f * d, Color.WHITE)
        }
    }

    /** The chosen pin: its place at the foot of its stem. */
    private fun chosenLook(d: Float): MarkerBlock.Image {
        val r = 22f * d
        val pad = ceil(16f * d).toInt()
        val w = ceil(2 * r).toInt() + 2 * pad
        val foot = 2f * d
        val stem = 10f * d
        val h = ceil(2 * r + stem + foot).toInt() + 2 * pad
        val x = w / 2f
        val y = h - pad.toFloat()
        val cy = y - foot - stem - r
        return image(w, h, w / 2, (h - pad)) { g ->
            g.color = Color(0x14, 0x16, 0x1B, (0.35f * 255).roundToInt())
            g.fill(Ellipse2D.Float(x - 5f * d, y - 2f * d, 10f * d, 4f * d))
            g.color = Color(0x14161B)
            g.fill(Rectangle2D.Float(x - 1f * d, cy + r, 2f * d, stem))
            shadow(g, x, cy + 6f * d, r, 16f * d, 0.3f)
            g.color = Color(RGB)
            g.fill(Ellipse2D.Float(x - r, cy - r, 2 * r, 2 * r))
            g.color = Color(0x14161B)
            val ri = 18f * d
            g.fill(Ellipse2D.Float(x - ri, cy - ri, 2 * ri, 2 * ri))
            symbol(g, x, cy, 18f * d, Color.WHITE)
        }
    }

    /** A soft shadow under a disc of radius [r] at ([x], [y]): rings fading out over [blur], [alpha] at its heart. */
    private fun shadow(g: java.awt.Graphics2D, x: Float, y: Float, r: Float, blur: Float, alpha: Float) {
        val steps = 8
        for (i in steps downTo 1) {
            val rr = r + blur * i / steps * 0.5f
            g.color = Color(0x14, 0x16, 0x1B, (alpha * 255 / steps).roundToInt().coerceIn(1, 255))
            g.fill(Ellipse2D.Float(x - rr, y - rr, 2 * rr, 2 * rr))
        }
    }

    /** A plain stand-in for the place's symbol, [size] px: a house's outline. */
    private fun symbol(g: java.awt.Graphics2D, x: Float, y: Float, size: Float, colour: Color) {
        val s = size / 2
        val p = Path2D.Float()
        p.moveTo(x - s * 0.8f, y + s * 0.8f)
        p.lineTo(x - s * 0.8f, y - s * 0.1f)
        p.lineTo(x, y - s * 0.85f)
        p.lineTo(x + s * 0.8f, y - s * 0.1f)
        p.lineTo(x + s * 0.8f, y + s * 0.8f)
        p.closePath()
        g.color = colour
        g.stroke = BasicStroke(size * 0.13f, BasicStroke.CAP_ROUND, BasicStroke.JOIN_ROUND)
        g.draw(p)
    }

    /** A [w] × [h] image drawn by [draw], its place at ([ax], [ay]): premultiplied, R in the low byte. */
    private fun image(w: Int, h: Int, ax: Int, ay: Int, draw: (java.awt.Graphics2D) -> Unit): MarkerBlock.Image {
        val img = BufferedImage(w, h, BufferedImage.TYPE_INT_ARGB_PRE)
        val g = img.createGraphics()
        g.setRenderingHint(RenderingHints.KEY_ANTIALIASING, RenderingHints.VALUE_ANTIALIAS_ON)
        g.setRenderingHint(RenderingHints.KEY_STROKE_CONTROL, RenderingHints.VALUE_STROKE_PURE)
        draw(g)
        g.dispose()
        val argb = (img.raster.dataBuffer as java.awt.image.DataBufferInt).data
        val pixels = IntArray(w * h) { i ->
            val p = argb[i]
            (p and 0xFF00FF00.toInt()) or ((p shr 16) and 0xFF) or ((p and 0xFF) shl 16)
        }
        return MarkerBlock.Image(w, h, ax, ay, pixels)
    }
}
