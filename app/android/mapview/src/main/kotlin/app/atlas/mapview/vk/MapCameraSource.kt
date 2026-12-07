package app.atlas.mapview.vk

import app.atlas.mapcore.FrameSource
import app.atlas.mapcore.state.CameraWriter
import java.nio.ByteBuffer
import kotlin.math.exp
import kotlin.math.ln

/**
 * The map's camera for the core (plan-vector T9, D4, D5.8; K11): at each paced vsync, on the core's render thread, the
 * gesture camera for that vsync written into the core's camera state, allocating nothing.
 *
 * The main thread publishes what it knows as one immutable [Samples] ([publish]): the camera at its own frame's time
 * and, while an animation runs (a fling, a fly-to, a zoom step, the follow glide), the same animation evaluated a frame
 * later. The render thread reads the newest and evaluates it at its own vsync: between the two, or up to one frame
 * beyond the second (an animation's camera is smooth over a frame), never further. So each frame shows the camera of
 * its own vsync, whichever of the two threads wakes first on the same vsync (the judder G2 measured with a camera
 * handed over a frame late, D18). A gesture publishes the camera of each event, with nothing beyond it.
 *
 * It answers false (nothing to draw, the core's frame loop rests) when nothing changed since the frame drawn last: no
 * new publication, no animation under way, nothing of the chrome's shapes to follow ([chromeMoved]). The frame after the
 * camera comes to rest carries the rest flag, so the core snaps it (D4). The chrome's keep-out shapes ([chrome], K11b's
 * ChromeShapes) are written after the frame's size, as they read its density. Where the core draws the location's puck
 * ([Samples.location]), the location goes with the camera, so the puck moves with the map in the same frame (ENGINE.md
 * step 6).
 */
internal class MapCameraSource(
    /** Told on the render thread when a frame was presented, complete and whole or not; it must allocate nothing. */
    private val onPresented: Presented = Presented { _, _, _, _, _ -> },
    /** Told on the render thread, once, when the core turned the map off for the session, with why. */
    private val onOff: (String) -> Unit = {},
) : FrameSource {
    /**
     * A frame presented: its number, whether its picture was complete (final) and whole (every tile drawn, whatever
     * still fades), what it had at the camera's target (packed: [app.atlas.mapcore.AtTarget]), and the publication it
     * drew (no boxing).
     */
    fun interface Presented {
        fun presented(frame: Long, complete: Boolean, whole: Boolean, at: Int, revision: Long)
    }

    /**
     * Where the user is, as the core draws it: degrees, the fix's accuracy in metres, its heading (null without one), and its
     * look ([CameraWriter.LOOK_LIVE], or [CameraWriter.LOOK_OLD]: a last known position, the puck grey).
     */
    class Location(val lat: Double, val lon: Double, val accuracyM: Float, val heading: Float?, val look: Int = CameraWriter.LOOK_LIVE)

    /** One publication of the main thread, swapped whole: the camera at [t0] and, moving, at [t1] (ns, CLOCK_MONOTONIC). */
    class Samples(
        val revision: Long,
        val t0: Long,
        val lat0: Double,
        val lon0: Double,
        val distance0: Double,
        val bearing0: Double,
        val pitch0: Double,
        val principalY0: Double,
        val t1: Long,
        val lat1: Double,
        val lon1: Double,
        val distance1: Double,
        val bearing1: Double,
        val pitch1: Double,
        val principalY1: Double,
        val principalXDp: Double,
        val widthPx: Int,
        val heightPx: Int,
        /** The frame in whole dp, rounded as MapController.liveView rounds them. */
        val widthDp: Int,
        val heightDp: Int,
        val density: Double,
        /** No gesture and no animation: the frame may snap. */
        val rest: Boolean,
        val follow: Boolean,
        /** The pack drawn (PackList's number) and its profile (CameraWriter.PROFILE_*), 0 for the world's own choice. */
        val pack: Long,
        val profile: Int,
        /** Whether the core draws at all now: always, since today's map left the phone (the transitional rule hid it under that map). */
        val draw: Boolean,
        /** Where the user is, where the core draws the location's puck; null where it draws none. */
        val location: Location? = null,
        /** The parts of the picture the map leaves out (a bit `1L shl CameraWriter.PART_…` each: MapPart.bit). */
        val off: Long = 0L,
        /** Whether the camera's place has no country's levels (MapEngine.worldUnder): the world draws under the cover. */
        val worldUnder: Boolean = false,
        /** Whether the night's light on the ground comes by radiance cascades (MapParts.lightCascades of the parts left out). */
        val lightCascades: Boolean = false,
    ) {
        /** Whether it carries motion beyond [t0]. */
        val moving: Boolean get() = t1 > t0
    }

    @Volatile
    private var samples: Samples? = null

    /** K11b's shapes of the chrome over the map; null without them (CameraWriter.keepOuts(0)). */
    @Volatile
    var chrome: ChromeShapes? = null

    /**
     * Bumped when the core's picture must follow the chrome's shapes ([chromeMoved]: ChromeShapes.onChange): the next
     * vsync draws even with the camera still.
     */
    @Volatile
    private var chromeRevision = 0

    /**
     * A [redraw] asked, or the frame before carried a shape the core frosts on to its vsync (ChromeShapes.write): the
     * next vsync writes the camera though nothing changed.
     */
    @Volatile
    private var again = false

    // The render thread's.
    private var sequence = 0L
    private var drawnRevision = -1L
    private var drawnChrome = -1
    private var drawnMoving = false
    private var lastPresentedRevision = -1L

    /** Publishes the main thread's newest camera (allocated there, read here without a lock). */
    fun publish(s: Samples) {
        samples = s
    }

    /** The core's picture must follow the chrome's shapes, as they lie now: the next frame writes them. */
    fun chromeMoved() {
        chromeRevision++
    }

    override fun redraw() {
        again = true
    }

    /** The newest publication (the main thread's own view of it). */
    val published: Samples? get() = samples

    override fun camera(vsyncNanos: Long, out: ByteBuffer): Boolean {
        val s = samples ?: return false
        if (!s.draw || s.widthPx <= 0 || s.heightPx <= 0 || s.density <= 0.0) return false
        // An animation's samples carry it one frame on, and are not read further than a frame past their second sample:
        // a main thread that stopped publishing (a cancelled animation) leaves the camera where it got to.
        val span = s.t1 - s.t0
        val moving = s.moving && vsyncNanos - s.t1 <= span + STALE_SLACK_NS
        val chromeNow = chromeRevision
        if (!again && s.revision == drawnRevision && !moving && !drawnMoving && chromeNow == drawnChrome) return false
        again = false
        val u = if (s.moving) ((vsyncNanos - s.t0).toDouble() / span.toDouble()).coerceIn(0.0, 2.0) else 0.0
        val lat = s.lat0 + (s.lat1 - s.lat0) * u
        val lon = s.lon0 + (s.lon1 - s.lon0) * u
        // The distance moves evenly in its logarithm (as the zoom does), the bearing the shorter way round.
        val distance = if (s.distance0 == s.distance1 || !s.moving) s.distance0 else exp(ln(s.distance0) + (ln(s.distance1) - ln(s.distance0)) * u)
        val turn = shortestTurn(s.bearing0, s.bearing1)
        val bearing = s.bearing0 + turn * u
        val pitch = s.pitch0 + (s.pitch1 - s.pitch0) * u
        val principalY = s.principalY0 + (s.principalY1 - s.principalY0) * u
        var flags = 0
        if (s.rest && !moving) flags = flags or CameraWriter.REST
        if (s.follow) flags = flags or CameraWriter.FOLLOW
        if (s.worldUnder) flags = flags or CameraWriter.WORLD_UNDER
        if (s.lightCascades) flags = flags or CameraWriter.LIGHT_CASCADES
        val where = s.location
        if (where != null) flags = flags or CameraWriter.locationFlags(where.heading)
        CameraWriter.header(out, ++sequence, flags)
        CameraWriter.parts(out, s.off)
        CameraWriter.view(out, lat, lon, normalised(bearing), pitch, distance, s.principalXDp, principalY)
        CameraWriter.frame(out, s.widthPx, s.heightPx, s.widthDp, s.heightDp, s.density)
        CameraWriter.pack(out, s.pack, s.profile)
        val shapes = chrome
        if (shapes == null) {
            CameraWriter.keepOuts(out, 0)
        } else if (shapes.write(out, vsyncNanos)) {
            // A shape the core frosts was carried on to this vsync: one more frame, which finds it carried again or where
            // it came to rest, so the glass never rests a frame's movement past its chrome.
            again = true
        }
        if (where != null) CameraWriter.location(out, where.lat, where.lon, where.accuracyM, where.heading, where.look) else CameraWriter.noLocation(out)
        drawnRevision = s.revision
        drawnChrome = chromeNow
        drawnMoving = moving
        return true
    }

    override fun presented(frame: Long, nanos: Long, complete: Boolean, whole: Boolean, at: Int) {
        lastPresentedRevision = drawnRevision
        onPresented.presented(frame, complete, whole, at, lastPresentedRevision)
    }

    override fun off(reason: String) = onOff(reason)

    companion object {
        /** How far past an animation's second sample the camera may still be carried, beyond one frame of it. */
        const val STALE_SLACK_NS = 4_000_000L

        /** The shorter signed turn from [from] to [to] degrees, in (-180, 180]. */
        fun shortestTurn(from: Double, to: Double): Double {
            var d = (to - from) % 360.0
            if (d > 180.0) d -= 360.0
            if (d <= -180.0) d += 360.0
            return d
        }

        /** [b] in [0, 360). */
        fun normalised(b: Double): Double {
            val r = b % 360.0
            return if (r < 0.0) r + 360.0 else r
        }
    }
}
