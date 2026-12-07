package app.atlas.mapview.vk

import app.atlas.geo.LatLon
import app.atlas.render.live.LiveCamera
import app.atlas.render.live.RegionFrame
import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.cos
import kotlin.math.exp
import kotlin.math.ln
import kotlin.math.max
import kotlin.math.sin
import kotlin.math.sqrt

/**
 * VK bench's plan and arithmetic (plan-vector K1, A0), apart from the screen so the JVM tests hold it: the scripted
 * camera paths over the stand-in city and over the app's map at its real views (ENGINE.md step 2), the matrix of frame
 * configurations, forms, routes and hosts, the colour stage (10 bits a channel, after every 8-bit run), the statistics
 * of the frame records (percentiles, drops, the thermal slope), the report lines `smoke.sh` and the user's paste read,
 * and the report as it is recorded while the bench runs.
 */
object VkBench {
    /**
     * How long each part runs: the plan's full bench, a quick one, CI's on the emulator, and the pills alone (20 s of
     * them moving over the SurfaceView, for the phone's own screen recorder to film frame by frame).
     */
    enum class Length(
        val label: String,
        val cellSeconds: Double,
        val pathSeconds: Double,
        val pillSeconds: Double,
        val soakSeconds: Double,
    ) {
        FULL("full (about 20 minutes, the last 10 a soak)", 4.0, 30.0, 10.0, 600.0),
        QUICK("quick (about 4 minutes, a 1-minute soak)", 2.0, 6.0, 5.0, 60.0),
        CI("CI (about 1 minute, no soak)", 0.8, 1.5, 1.0, 0.0),
        PILLS("pills (20 s of the pills moving, to film with the screen recorder)", 0.0, 0.0, 20.0, 0.0),

        /**
         * The real map alone ([MapBench]): its lap over the world and the Netherlands' tiles in three setups, at rest and
         * by pass, then the table the phone sends back. CI's bench runs it too, shorter ([MapBench.timing]).
         */
        MAP("map (the real map's lap in three setups, then the table to send)", 0.0, 0.0, 0.0, 0.0),
    }

    /** The two views of A0: the Main board's (2.3 km at map pitch 46°) and the map's steepest pitch (70°). */
    enum class View(val label: String, val pitch: Double, val distance: Double, val bearing: Double) {
        BOARD("board", 46.0, 2300.0, 18.0),
        STEEP("pitch70", 70.0, 2300.0, 18.0),
    }

    /** The scripted motions (30 s each in the full bench), and a still camera for the configurations' matrix. */
    enum class Path(val label: String) { ORBIT("orbit"), PAN("pan"), PINCH("pinch"), TILT("tilt"), STILL("still") }

    /** The stand-in's origin, the Westerkerk (`CP/standin/View.hpp`). */
    const val ORIGIN_LATITUDE = 52.3746
    const val ORIGIN_LONGITUDE = 4.8840

    /** A camera of the bench, as doubles (no allocation: the render thread's upcall writes it). */
    class Camera {
        var latitude = ORIGIN_LATITUDE
        var longitude = ORIGIN_LONGITUDE
        var bearing = 0.0
        var pitch = 46.0
        var distance = 2300.0
    }

    /** The camera of [path] at [view], [t] seconds into a run of [period] seconds, written into [out]. */
    fun cameraAt(path: Path, view: View, t: Double, period: Double, out: Camera) {
        val phase = if (period > 0) t / period else 0.0
        out.latitude = ORIGIN_LATITUDE
        out.longitude = ORIGIN_LONGITUDE
        out.bearing = view.bearing
        out.pitch = view.pitch
        out.distance = view.distance
        when (path) {
            // A full turn about the target.
            Path.ORBIT -> out.bearing = view.bearing + 360.0 * phase
            // 600 m along the view and back.
            Path.PAN -> {
                val along = 600.0 * sin(2 * PI * phase)
                val b = view.bearing * PI / 180.0
                out.latitude = ORIGIN_LATITUDE - along * cos(b) / 110574.0
                out.longitude = ORIGIN_LONGITUDE + along * sin(b) / (111320.0 * cos(ORIGIN_LATITUDE * PI / 180.0))
            }
            // 600 m to 6 km and back, evenly in the logarithm (as a pinch zooms).
            Path.PINCH -> out.distance = exp(ln(600.0) + (ln(6000.0) - ln(600.0)) * (1 - cos(2 * PI * phase)) / 2)
            // 20° to 70° and back.
            Path.TILT -> out.pitch = 20.0 + 50.0 * (1 - cos(2 * PI * phase)) / 2
            Path.STILL -> out.bearing = view.bearing + 2.0 * sin(2 * PI * phase) // a slight sway, so every frame is drawn
        }
    }

    /**
     * A view of the app's map that VK bench draws (ENGINE.md step 2: VK bench runs the real paths), and the paths it
     * measures there, drawn around it: its target, bearing, map pitch (degrees from straight down) and distance; [over],
     * the phone's own pack it is drawn over where CI's canal ring is not listed ([installedViews]), null over the canal
     * ring; [compared], the path drawn on once measured, its frames with the kept walls' shape records on and off in
     * turn ([recordsOn], ENGINE.md gain 1b), at the views that keep the most walls.
     */
    class MapView(
        val label: String,
        val latitude: Double,
        val longitude: Double,
        val bearing: Double,
        val pitch: Double,
        val distance: Double,
        val paths: List<Path>,
        val over: String? = null,
        val compared: Path? = null,
    ) {
        /** How its lines name it: its label, and the pack it is drawn over where that is the phone's own. */
        val where: String get() = if (over == null) label else "$label over $over"
    }

    /**
     * How far out the map's pinch goes, metres: 8 km, within the cover's 12 km far plane (scene::WorldOptions::far) and
     * short of the world's start at 18 km (scene::world_from).
     */
    const val MAP_FAR = 8000.0

    /**
     * The triangle governor's view (ENGINE.md step 5's step 4): the Main board's target from 25 km at map pitch 72°, the
     * horizon in view, a frame cell's far level out to the cover's 30 km and the world beyond it (where the phone holds
     * them), done at p95 ≤ 20 ms with the governor's bias logged.
     */
    const val GOVERNOR_DISTANCE = 25000.0
    const val GOVERNOR_PITCH = 72.0

    /**
     * How long the map may make no progress toward a view's complete picture before VK bench's wait there gives up,
     * seconds ([PictureWait]): no frame presented while none is being drawn, or the view's frames drawn on without the
     * picture growing over that much of their own time.
     */
    const val MAP_WAIT_SECONDS = 60

    /** How long one frame of the map may run before [PictureWait] takes it for stuck, seconds. */
    const val MAP_FRAME_STUCK_SECONDS = 180

    /**
     * The frames the map may draw without its picture growing, besides their times spanning [MAP_WAIT_SECONDS], before
     * [PictureWait] gives up: CI's runners draw a few between the picture's last growth and its completion, the slow ones'
     * waiting up to 43 s each on the driver; a phone draws dozens in a second, long within [MAP_WAIT_SECONDS].
     */
    const val MAP_STALL_FRAMES = 20

    /**
     * A view's wait for its complete picture in VK bench's map stage: it goes on while the map makes progress toward the
     * picture and gives up once the map has stalled, not at a fixed time after it began, so a slow device is waited for
     * and a stuck map is not. On CI's emulator the map's first frames over its tiles wait on the driver's first compiles
     * of the map's shaders (lavapipe): 6 to 12 s for the longest on the fast runners, 16 to 43 s on the slow ones, which
     * build tiles and draw a frame at rest only about 1.5 times as slowly. So the home's first picture took 16 to 28 s on
     * the one and 43 to about 68 s on the other (26 runs, 30 October to 3 November), against the fixed 60 s it had; the
     * map phase after it draws the same home from a new process, the compiles kept, in 22 to 27 s there. The map has
     * stalled ([stall]) when
     * - no frame was presented for [MAP_WAIT_SECONDS] and none is being drawn (the frame loop stopped);
     * - a frame has run for [MAP_FRAME_STUCK_SECONDS] (the render thread or the driver stuck);
     * - of the view's frames whose records came, [MAP_STALL_FRAMES] were drawn after the one that last grew the picture
     *   (more draws or triangles than any before it in the wait: its tiles coming in), their own times spanning
     *   [MAP_WAIT_SECONDS]: the map draws on without it. The core hands a frame's record on once the frame was presented,
     *   or where the device does not say when (CI's emulator) once 8 more were drawn (`CP/standin/Session.cpp`'s
     *   push_record): there the frames that grow the picture over its tiles, the slow ones, come 8 frames late, so the
     *   rule judges only the frames it has seen, by their times, and none it has not.
     * [startNs] and the times [tick] and [stall] take are VK bench's clock, which stands still while the app is away;
     * [sinceNs] and the frames' are the core's (CLOCK_MONOTONIC), on which the app's coming back ([cameBack]) starts the
     * frames' count again. [presentedAtStart]: the frames presented before the wait (the camera source's count).
     */
    class PictureWait(startNs: Long, sinceNs: Long, private val presentedAtStart: Long) {
        /** The frames presented in the wait, and the longest any frame drawn in it ran (ms: the core's health, records). */
        var frames = 0L
            private set
        var longestMs = 0.0
            private set
        private var presented = presentedAtStart
        private var lastNs = startNs
        private var grewNs = sinceNs
        private var seenNs = sinceNs
        private var sinceGrowth = 0
        private var mostDraws = -1
        private var mostTrianglesK = -1

        /** A poll at [nowNs]: [presentedCount] frames presented by now, the frame drawn now having run [drawingMs]. */
        fun tick(nowNs: Long, presentedCount: Long, drawingMs: Long?) {
            if (presentedCount != presented) {
                presented = presentedCount
                frames = presentedCount - presentedAtStart
                lastNs = nowNs
            }
            if (drawingMs != null) longestMs = max(longestMs, drawingMs.toDouble())
        }

        /**
         * The record of a frame of the view's (begun in the wait and shown: the last view's frames set no bar for this
         * one's growth), finished at [endNs] after [ms], having drawn [draws] and [trianglesK] thousand triangles.
         */
        fun frame(endNs: Long, ms: Double, draws: Int, trianglesK: Int) {
            longestMs = max(longestMs, ms)
            if (draws > mostDraws || trianglesK > mostTrianglesK) {
                mostDraws = max(mostDraws, draws)
                mostTrianglesK = max(mostTrianglesK, trianglesK)
                if (endNs > grewNs) {
                    grewNs = endNs
                    seenNs = endNs
                    sinceGrowth = 0
                }
            } else if (endNs > grewNs) {
                seenNs = max(seenNs, endNs)
                sinceGrowth++
            }
        }

        /** The app came back at [nowNs] (the core's clock): the frames drawn before it count no time without growth. */
        fun cameBack(nowNs: Long) {
            if (nowNs <= grewNs) return
            grewNs = nowNs
            seenNs = nowNs
            sinceGrowth = 0
        }

        /**
         * Why the map has stalled by [nowNs], the frame it draws now having run [drawingMs] (null: none is being drawn),
         * or null while it makes progress.
         */
        fun stall(nowNs: Long, drawingMs: Long?): String? = when {
            drawingMs != null && drawingMs >= MAP_FRAME_STUCK_SECONDS * 1000L -> "a frame has run for ${drawingMs / 1000} s"
            drawingMs == null && nowNs - lastNs >= MAP_WAIT_SECONDS * NS -> "no frame for $MAP_WAIT_SECONDS s, and none being drawn"
            sinceGrowth >= MAP_STALL_FRAMES && seenNs - grewNs >= MAP_WAIT_SECONDS * NS ->
                "$sinceGrowth frames in ${(seenNs - grewNs) / NS} s without the picture growing"
            else -> null
        }

        /** The wait's frames for its line: how many, and the longest. */
        fun said(): String = "$frames frames, the longest ${ms(longestMs)} ms"

        private companion object {
            const val NS = 1_000_000_000L
        }
    }

    /**
     * How long the core's frame drawn now has run, ms, from its health line ([MapCore.health]: `vk drawing N ms …`), or
     * null when none is being drawn ("vk drawing no") or there is no core.
     */
    fun drawingMs(health: String): Long? = Regex("""^vk drawing (\d+) ms""").find(health)?.groupValues?.get(1)?.toLongOrNull()

    /** The frames the core keeps in flight (`CP/gpu/Frames.hpp`'s in_flight): drawn, not yet presented. */
    const val IN_FLIGHT = 2

    /** The map's pack of the Main board, and its view (`grachten_home`). */
    const val BOARD_PACK = "grachten"
    const val BOARD_VIEW = "home"

    /**
     * The Main board's view as the canal ring's manifest gives it (`config.views.home`, in its region's frame about
     * [BOARD_ORIGIN]): where the map stage stands its board views over a phone's own packs, the canal ring not listed
     * ([installedViews]).
     */
    val BOARD_ORIGIN = LatLon(52.372, 4.891)
    val BOARD_CAMERA = PackList.ViewCamera(-177.0, -521.0, 52.0, 44.0, 2300.0, 440.0)

    /**
     * The app's map's views over the canal ring CI puts on the device, in the order measured: the Westerkerk home in the
     * living map's frame [living] (the engine's references' home: 10 m west and 30 m north of the Westerkerk, bearing 52°,
     * map pitch 52°, 430 m), still, turning, panning and pinched out to [MAP_FAR] and back; then the Main board, the canal
     * ring's [board] view in its region's frame [region] (2.3 km at map pitch 46°), turning, its target at map pitch
     * 70°, turning, and the governor's view of it ([GOVERNOR_DISTANCE] at [GOVERNOR_PITCH]), turning. A pack missing
     * leaves its views out.
     */
    fun mapViews(living: RegionFrame?, region: RegionFrame?, board: PackList.ViewCamera?): List<MapView> =
        views(living?.let { homeOf(it) }, if (region != null && board != null) LatLon(region.lat(board.x, board.z), region.lon(board.x, board.z)) else null, board)

    /** The home's target in the living map's frame [living]: 10 m west and 30 m north of the Westerkerk. */
    private fun homeOf(living: RegionFrame) = LatLon(living.lat(-10.0, -30.0), living.lon(-10.0, -30.0))

    /**
     * [mapViews]' views: the home's about [home], and the board's three about [board] by [camera]'s yaw, pitch and
     * distance. The records are compared ([MapView.compared]) on the home's pinch, out to [MAP_FAR], and on pitch70's
     * turn, the horizon in view: the paths that keep the most walls (the governor's 12.1 M triangles planned at 4.4 km
     * of the pinch and at 70° turning, scene/Governor.hpp); on CI's bench at the home's pinch alone ([recordsCompared]).
     */
    private fun views(home: LatLon?, board: LatLon?, camera: PackList.ViewCamera?): List<MapView> = buildList {
        if (home != null) {
            add(MapView("home", home.lat, home.lon, 52.0, 52.0, 430.0, listOf(Path.STILL, Path.ORBIT, Path.PAN, Path.PINCH), compared = Path.PINCH))
        }
        if (board != null && camera != null) {
            val bearing = LiveCamera.bearing(camera.yaw)
            add(MapView("board", board.lat, board.lon, bearing, 90.0 - camera.pitch, camera.distance, listOf(Path.ORBIT)))
            add(MapView("pitch70", board.lat, board.lon, bearing, 70.0, camera.distance, listOf(Path.ORBIT), compared = Path.ORBIT))
            add(MapView("world72", board.lat, board.lon, bearing, GOVERNOR_PITCH, GOVERNOR_DISTANCE, listOf(Path.ORBIT)))
        }
    }

    /**
     * The map's views over a phone's own packs [packs], where CI's canal ring is not listed (an alpha's phone has nothing
     * in /data/local/tmp/atlas; the engine agent's word of 3 November, so that a phone measures the governor's bias and
     * world72's p95 over its own tiles): [mapViews]' views and paths at the same targets, the Westerkerk home and the Main
     * board ([BOARD_CAMERA]), where a pack of the phone's holds the home's target; else all about the middle of the place
     * window with the most place windows within a tile of it (the first listed on a tie), or of the first pack listed
     * where none is a place's. Each is drawn over the pack the app names at its target ([MapView.over]: PackList.named),
     * in that pack's frame. None where the phone lists no pack.
     */
    fun installedViews(packs: PackList): List<MapView> {
        val list = packs.packs
        if (list.isEmpty()) return emptyList()
        val home = homeOf(RegionFrame.living())
        val views = if (packs.choose(home.lat, home.lon) != null) {
            val region = RegionFrame.region(BOARD_ORIGIN)
            views(home, LatLon(region.lat(BOARD_CAMERA.x, BOARD_CAMERA.z), region.lon(BOARD_CAMERA.x, BOARD_CAMERA.z)), BOARD_CAMERA)
        } else {
            val places = list.filter { it.level == Windows.WINDOW_LEVEL }
            val place = (places.maxByOrNull { p -> places.count { q -> neighbours(p.id, q.id) } } ?: list.first()).box.center
            views(place, place, BOARD_CAMERA)
        }
        return views.map { v ->
            MapView(v.label, v.latitude, v.longitude, v.bearing, v.pitch, v.distance, v.paths, packs.named(v.latitude, v.longitude)?.id, v.compared)
        }
    }

    /** Whether windows [a] and [b] (ids `window/<z>/<x>/<y>`) are of one level and within a tile of each other. */
    private fun neighbours(a: String, b: String): Boolean {
        val p = a.split('/').mapNotNull { it.toIntOrNull() }
        val q = b.split('/').mapNotNull { it.toIntOrNull() }
        return p.size == 3 && q.size == 3 && p[0] == q[0] && abs(p[1] - q[1]) <= 1 && abs(p[2] - q[2]) <= 1
    }

    /**
     * The map stage's line where CI's canal ring is not listed: what it draws over instead, [installedViews]' [views] over
     * the phone's own [packs], at the canal ring's targets where a pack holds the home's, else about the pack the first view
     * is drawn over.
     */
    fun installedLine(packs: PackList, views: List<MapView>): String {
        val home = homeOf(RegionFrame.living())
        val at = if (packs.choose(home.lat, home.lon) != null) "at the canal ring's targets" else "about ${views.firstOrNull()?.over ?: "no pack"}"
        return "vkbench map: no canal ring (CI puts it in /data/local/tmp/atlas), so over the phone's own ${packs.packs.size} packs, $at"
    }

    /** A path's label in the map stage: `map <view> <path>`, and the pack drawn over where it is the phone's own ([MapView.over]). */
    fun mapLabel(view: MapView, path: Path): String = "map ${view.label} ${path.label}" + (view.over?.let { " over $it" } ?: "")

    /**
     * How long a slice of a records' comparison runs, seconds ([MapView.compared]): the compared path drawn on with the
     * kept walls' and near cells' shape records on in some slices and off in others, two by two ([recordsOn]), so that
     * the phone's heat and throttling, and the path's own views, meet both alike.
     */
    const val RECORDS_SLICE_SECONDS = 0.5

    /** The slices of a records' comparison of [seconds]: an even number of about [RECORDS_SLICE_SECONDS] each, at least two. */
    fun recordsSlices(seconds: Double): Int = max(2, 2 * (seconds / (2 * RECORDS_SLICE_SECONDS)).toInt())

    /**
     * Whether slice [i] of a records' comparison of [n] slices draws from the records: counted from the last, which has
     * them on (the comparison leaves them as the map has them, with no wait for the render thread after it), on, off,
     * off, on, on, off, off, on, …; from the first alike where [n] is a multiple of four (the quick and full benches' 12
     * and 60), off then on in CI's two.
     */
    fun recordsOn(i: Int, n: Int): Boolean = (n - i) / 2 % 2 == 0

    /**
     * Whether the records are compared at [view] ([MapView.compared]) in a bench of [length] whose map stage draws
     * [views]: at each view with a compared path on the full and quick benches, and at the first alone on CI's (the
     * home's pinch over the canal ring), where each setting waits for the frame in flight, a far frame takes about 2 s
     * on the emulator, and a comparison adds 2 to 5 s.
     */
    fun recordsCompared(view: MapView, views: List<MapView>, length: Length): Boolean =
        view.compared != null && (length != Length.CI || view == views.firstOrNull { it.compared != null })

    /**
     * A slice of a records' comparison: the records [on] or off from [fromNs] (once the core had them so) until [untilNs]
     * (when the next slice's were asked for), on the frames' clock.
     */
    class RecordsSlice(val on: Boolean, val fromNs: Long) {
        var untilNs = Long.MAX_VALUE
    }

    /** The slice of [slices] a frame begun at [startNs] was drawn in; null for one begun while the records were being set. */
    fun recordsSlice(slices: List<RecordsSlice>, startNs: Long): RecordsSlice? = slices.firstOrNull { startNs > it.fromNs && startNs < it.untilNs }

    /**
     * A records' comparison's label: `map <view> <path> records on|off`, and the pack drawn over where it is the phone's
     * own ([MapView.over]).
     */
    fun recordsLabel(view: MapView, path: Path, on: Boolean): String =
        "map ${view.label} ${path.label} records ${if (on) "on" else "off"}" + (view.over?.let { " over $it" } ?: "")

    /**
     * A records' comparison side's GPU time, the medians of its frames' time [before] the main pass (its compute stages
     * and offscreen passes, where the records are decided), [main] in it (where their points are placed) and [after]
     * it: `gpu before the main pass <ms> ms, in it <ms>, after it <ms>`.
     */
    fun gpuParts(before: DoubleArray, main: DoubleArray, after: DoubleArray): String =
        "gpu before the main pass ${ms(percentile(before, before.size, 50.0))} ms, in it ${ms(percentile(main, main.size, 50.0))}, " +
            "after it ${ms(percentile(after, after.size, 50.0))}"

    /** The line where the records cannot be compared at [view]: why ([app.atlas.mapcore.MapCore.shapeRecords]' answer). */
    fun recordsSkipped(view: MapView, path: Path, why: String): String =
        "vkbench map ${view.label} ${path.label} records" + (view.over?.let { " over $it" } ?: "") + ": not compared ($why)"

    /**
     * A terrain comparison's label (ENGINE.md part 6, step 2: the compared path drawn with the relief on and off in turn
     * as the records are, [recordsOn]'s slices, by [app.atlas.mapcore.MapCore.terrain]): `map <view> <path> terrain
     * on|off`, and the pack drawn over where it is the phone's own ([MapView.over]).
     */
    fun terrainLabel(view: MapView, path: Path, on: Boolean): String =
        "map ${view.label} ${path.label} terrain ${if (on) "on" else "off"}" + (view.over?.let { " over $it" } ?: "")

    /** The line where the terrain cannot be compared at [view]: why. */
    fun terrainSkipped(view: MapView, path: Path, why: String): String =
        "vkbench map ${view.label} ${path.label} terrain" + (view.over?.let { " over $it" } ?: "") + ": not compared ($why)"

    /**
     * The triangle governor's words in the core's stats ([app.atlas.mapcore.MapCore.stats]: `World::tiles_line`'s
     * `governor bias <b> most <m> triangles <t> of <budget>`, in millions) for a path's line: `bias <b> most <m>
     * triangles <t>M of <budget>M` (the bias as the path ends, the highest any frame of the map had, and what the last
     * frame planned of its budget), or "" where the stats hold none.
     */
    fun governor(stats: String): String =
        Regex("governor bias ([0-9.]+) most ([0-9.]+) triangles ([0-9.]+) of ([0-9.]+)").find(stats)?.let {
            val (bias, most, planned, budget) = it.destructured
            "bias $bias most $most triangles ${planned}M of ${budget}M"
        } ?: ""

    /**
     * The camera of [path] about the map's [view], [t] seconds into a run of [period] seconds, written into [out]: a full
     * turn, half the view's distance along it and back, out to [MAP_FAR] and back (evenly in the logarithm, as a pinch
     * zooms), 20° to 70° and back, or a slight sway.
     */
    fun mapCameraAt(path: Path, view: MapView, t: Double, period: Double, out: Camera) {
        val phase = if (period > 0) t / period else 0.0
        out.latitude = view.latitude
        out.longitude = view.longitude
        out.bearing = view.bearing
        out.pitch = view.pitch
        out.distance = view.distance
        when (path) {
            Path.ORBIT -> out.bearing = view.bearing + 360.0 * phase
            Path.PAN -> {
                val along = view.distance / 2 * sin(2 * PI * phase)
                val b = view.bearing * PI / 180.0
                out.latitude = view.latitude - along * cos(b) / 110574.0
                out.longitude = view.longitude + along * sin(b) / (111320.0 * cos(view.latitude * PI / 180.0))
            }
            Path.PINCH -> out.distance = exp(ln(view.distance) + (ln(MAP_FAR) - ln(view.distance)) * (1 - cos(2 * PI * phase)) / 2)
            Path.TILT -> out.pitch = 20.0 + 50.0 * (1 - cos(2 * PI * phase)) / 2
            Path.STILL -> out.bearing = view.bearing + 2.0 * sin(2 * PI * phase)
        }
        out.bearing = ((out.bearing % 360.0) + 360.0) % 360.0
    }

    /**
     * The map's first line: what it draws from and with ([packs], the core's line for each pack; the moment; the Look
     * settings' [haze] and [vignette]).
     */
    fun mapHead(packs: String, moment: String, haze: Boolean, vignette: Boolean): String =
        "vkbench map: the packs (${packs.ifEmpty { "none" }}), the $moment moment, haze ${if (haze) "on" else "off"}, " +
            "vignette ${if (vignette) "on" else "off"}"

    /**
     * The line of a view's complete picture: how long after the map stood at [view] its picture was complete ([seconds];
     * the first view's is the map's first picture, its tiles built after the map was turned on), or why the wait gave up
     * before it ([stalled], [seconds] in), with the wait's frames ([PictureWait.said]).
     */
    fun mapPictureLine(view: String, seconds: Double, first: Boolean, frames: String, stalled: String? = null): String {
        val what = if (first) "vkbench map first picture" else "vkbench map $view picture"
        return if (stalled != null) "$what: not complete, the map stalled after ${ms(seconds * 1000.0)} ms: $stalled (at the $view; $frames)"
        else "$what: complete after ${ms(seconds * 1000.0)} ms (at the $view; $frames)"
    }

    /** One way of drawing the frame (`CP/gpu/Facts.hpp`'s Configuration, as `Native.bench` takes it). */
    data class Config(val config: Int, val route: Int, val form: Int, val target: Int) {
        val name: String get() = "${CONFIG_NAMES[config]} ${if (route == 1) "dynamic" else "renderpass"} ${if (form == 1) "onepass" else "composite"} ${if (target == 1) "direct" else "resolve"}"
    }

    /** FrameConfig's names, by its code (A, B, C, D, 1x). */
    val CONFIG_NAMES = listOf("A", "B", "C", "D", "1x")

    /**
     * How the core refuses a cell the crash guard turned off for this driver and build (`CP/standin/Session.hpp`'s
     * bench): the driver crashed in its work, a configuration the facts would not pick, so that cell alone is off.
     */
    const val CELL_OFF = "off (the driver crashed in it: "

    /**
     * The matrix's line for [cell] when the core would not draw it ([why]): `vkbench <cell>: off (the driver crashed in
     * it: vk guard …)` for a cell the crash guard turned off (the run skips it and goes on; Vulkan, the pick and every
     * other cell stay on), else `vkbench <cell>: unavailable (…)`.
     */
    fun skippedLine(cell: String, why: String): String =
        if (why.startsWith(CELL_OFF)) "vkbench $cell: $why" else "vkbench $cell: unavailable ($why)"

    /** The matrix of configurations a device's facts allow: per configuration, both forms through each route. */
    fun matrix(available: Set<Int>, dynamic: Boolean, tiler: Boolean): List<Config> = buildList {
        for (c in listOf(0, 1, 2, 4)) {
            if (c !in available) continue
            val one = c == 4
            for (route in if (dynamic) listOf(0, 1) else listOf(0)) {
                add(Config(c, route, 1, 0))
                if (one) {
                    add(Config(c, route, 0, 1))
                } else {
                    add(Config(c, route, 0, 0))
                    // The 1x output written straight from the samples: the render pass's, and where it matters (not a tiler).
                    if (route == 0 && !tiler) add(Config(c, route, 0, 1))
                }
            }
        }
    }

    /** The p-th percentile (0-100) of the first [n] values (nearest rank); NaN for none. */
    fun percentile(values: DoubleArray, n: Int, p: Double): Double {
        if (n <= 0) return Double.NaN
        val sorted = values.copyOf(n).also { it.sort() }
        val rank = ((p / 100.0) * n).let { kotlin.math.ceil(it).toInt() }.coerceIn(1, n)
        return sorted[rank - 1]
    }

    /** The least-squares slope of y on x; NaN with fewer than two points. */
    fun slope(xs: DoubleArray, ys: DoubleArray, n: Int): Double {
        if (n < 2) return Double.NaN
        var mx = 0.0
        var my = 0.0
        for (i in 0 until n) {
            mx += xs[i]
            my += ys[i]
        }
        mx /= n
        my /= n
        var sxy = 0.0
        var sxx = 0.0
        for (i in 0 until n) {
            sxy += (xs[i] - mx) * (ys[i] - my)
            sxx += (xs[i] - mx) * (xs[i] - mx)
        }
        return if (sxx == 0.0) Double.NaN else sxy / sxx
    }

    /** What a run of frames measured. */
    data class Summary(
        val frames: Int,
        val presentedP50: Double,
        val presentedP95: Double,
        val presentedMax: Double,
        val dropped: Int,
        val presentedSource: String,
        val gpuP50: Double,
        val gpuP95: Double,
        val cpuP50: Double,
        val cpuP95: Double,
        val recordP50: Double,
        val prepareP50: Double,
        val hwuiGpuP50: Double,
        val fse: Double,
        val draws: Int,
        val trianglesK: Int,
    )

    /**
     * Summarises frame numbers: [presented] intervals between frames on screen (the display's own times where it
     * reports them), the GPU's and the render thread's milliseconds, HWUI's GPU milliseconds of the window's frames,
     * fragments per frame as full-screen equivalents of [pixels]. A drop is an interval over 1.5 of [refreshMs]
     * times the frames it should take (two vsyncs at 120 Hz).
     */
    fun summarise(
        presented: DoubleArray, presentedCount: Int, presentedSource: String,
        gpu: DoubleArray, gpuCount: Int,
        cpu: DoubleArray, record: DoubleArray, prepare: DoubleArray, cpuCount: Int,
        hwui: DoubleArray, hwuiCount: Int,
        fragmentsK: Long, fragmentFrames: Int, pixels: Long,
        draws: Int, trianglesK: Int, targetMs: Double,
    ): Summary {
        var dropped = 0
        for (i in 0 until presentedCount) if (presented[i] > targetMs * 1.5) dropped += max(1, (presented[i] / targetMs + 0.5).toInt() - 1)
        var maxInterval = 0.0
        for (i in 0 until presentedCount) maxInterval = max(maxInterval, presented[i])
        return Summary(
            frames = cpuCount,
            presentedP50 = percentile(presented, presentedCount, 50.0),
            presentedP95 = percentile(presented, presentedCount, 95.0),
            presentedMax = if (presentedCount == 0) Double.NaN else maxInterval,
            dropped = dropped,
            presentedSource = presentedSource,
            gpuP50 = percentile(gpu, gpuCount, 50.0),
            gpuP95 = percentile(gpu, gpuCount, 95.0),
            cpuP50 = percentile(cpu, cpuCount, 50.0),
            cpuP95 = percentile(cpu, cpuCount, 95.0),
            recordP50 = percentile(record, cpuCount, 50.0),
            prepareP50 = percentile(prepare, cpuCount, 50.0),
            hwuiGpuP50 = percentile(hwui, hwuiCount, 50.0),
            fse = if (fragmentFrames == 0 || pixels == 0L) Double.NaN else fragmentsK * 1000.0 / fragmentFrames / pixels,
            draws = draws,
            trianglesK = trianglesK,
        )
    }

    /** A millisecond figure as the report prints it ("—" for unknown). */
    fun ms(v: Double): String = if (v.isNaN()) "—" else "%.2f".format(java.util.Locale.ROOT, v)

    /** Appendix C's line: `vkbench <path>: p50 … p95 … max … dropped … gpu … hwui … render … graphics … native …`. */
    fun line(path: String, s: Summary, graphicsMb: Double, nativeMb: Double, extra: String = ""): String =
        "vkbench $path: p50 ${ms(s.presentedP50)} p95 ${ms(s.presentedP95)} max ${ms(s.presentedMax)} dropped ${s.dropped} " +
            "gpu ${ms(s.gpuP50)} (p95 ${ms(s.gpuP95)}) hwui ${ms(s.hwuiGpuP50)} render ${ms(s.cpuP50)} (p95 ${ms(s.cpuP95)}, record " +
            "${ms(s.recordP50)}, prepare ${ms(s.prepareP50)}) graphics ${"%.1f".format(java.util.Locale.ROOT, graphicsMb)} native " +
            "${"%.1f".format(java.util.Locale.ROOT, nativeMb)} frames ${s.frames} draws ${s.draws} triangles ${s.trianglesK}k " +
            "fse ${if (s.fse.isNaN()) "—" else "%.2f".format(java.util.Locale.ROOT, s.fse)} presented-by ${s.presentedSource}" +
            if (extra.isEmpty()) "" else " $extra"

    /** The soak's thermal and battery line: headroom's slope (per minute) over minutes 5-10 and its last value. */
    fun soakLine(minutes: DoubleArray, headroom: DoubleArray, n: Int, chargeUsedMah: Double, currentMa: Double, plugged: Boolean, p50AtEnd: Double): String {
        var from = 0
        while (from < n && minutes[from] < 5.0) from++
        val late = if (n - from >= 2) slope(minutes.copyOfRange(from, n), headroom.copyOfRange(from, n), n - from) else slope(minutes, headroom, n)
        val last = if (n > 0) headroom[n - 1] else Double.NaN
        return "vkbench soak: thermal slope ${if (late.isNaN()) "—" else "%.4f".format(java.util.Locale.ROOT, late)}/min (minutes 5-10) " +
            "headroom ${if (last.isNaN()) "—" else "%.2f".format(java.util.Locale.ROOT, last)} p50 at the end ${ms(p50AtEnd)} " +
            "charge ${if (plugged) "plugged in (not measured)" else "%.1f mAh".format(java.util.Locale.ROOT, chargeUsedMah)} " +
            "current ${if (currentMa.isNaN()) "—" else "%.0f mA".format(java.util.Locale.ROOT, currentMa)}"
    }

    /**
     * The colour line (plan-vector D5, "Colour depth"): the GPU's median and p95 for the frame of [cell] in the colour
     * stage's 10-bit colour ([deepName], rgb10a2 or bgr10a2) against the same frame at 8 bits beside it, and what the
     * 10 bits cost.
     */
    fun colourLine(cell: String, deepName: String, deep: Summary, eight: Summary): String {
        val d = deep.gpuP50 - eight.gpuP50
        val cost = if (d.isNaN()) "—" else "%+.2f ms".format(java.util.Locale.ROOT, d)
        return "vkbench colour $cell: $deepName ${ms(deep.gpuP50)} ms, rgba8 ${ms(eight.gpuP50)} ms GPU " +
            "(p95 ${ms(deep.gpuP95)} and ${ms(eight.gpuP95)}; $deepName $cost)"
    }

    /**
     * The colour stage as the facts' `colour.stage:` value gives it (`CP/gpu/Facts.hpp`'s colour_stage): the 10-bit
     * colour it draws ([format], rgb10a2 or bgr10a2), or why it does not run: [off] where the crash guard turned 10 bits
     * off for this driver and build after a crash in the stage, else none to be had; [why] in the core's words.
     */
    data class ColourStage(val format: String?, val off: Boolean, val why: String)

    /** [ColourStage] of a `colour.stage:` value ("rgb10a2 (A2B10G10R10UnormPack32 in …)", "off (…)", "none (…)"). */
    fun colourStage(fact: String): ColourStage {
        val word = fact.substringBefore(" ")
        val why = fact.substringAfter(" (", "").removeSuffix(")").ifEmpty { fact }
        return when (word) {
            "rgb10a2", "bgr10a2" -> ColourStage(word, off = false, why = why)
            "off" -> ColourStage(null, off = true, why = why)
            else -> ColourStage(null, off = false, why = why)
        }
    }

    /** The report's line where the colour stage does not run: skipped after a crash in it, or no 10 bits to be had. */
    fun colourSkipped(stage: ColourStage): String =
        if (stage.off) "vkbench colour: skipped (${stage.why})" else "vkbench colour: rgba8 only (${stage.why})"

    /**
     * The colour stage's first line: what it draws and why. Where the surface offers no 10 bits the stage still runs,
     * each configuration at 8 bits alone, saying so: its flow (the window going and coming back, the waits) is the same
     * on every phone and on CI's emulator, whatever their surfaces offer.
     */
    fun colourStageLine(stage: ColourStage): String =
        if (stage.format != null) {
            "vkbench colour stage: ${stage.format} (${stage.why}); each configuration at the board's view at 10 bits and at 8 beside it"
        } else {
            "vkbench colour stage: rgba8 only (${stage.why}): no 10 bits here, so each configuration at the board's view at 8 bits alone"
        }

    /** The colour stage's line for [cell] where there are no 10 bits: its 8-bit frame alone, and why. */
    fun colourEightLine(cell: String, eight: Summary, why: String): String =
        "vkbench colour $cell: rgba8 ${ms(eight.gpuP50)} ms GPU (p95 ${ms(eight.gpuP95)}; no 10 bits here: $why)"

    /** One measurement of the colour stage: [config] at 10 bits a channel, or at 8 beside it. */
    data class ColourStep(val config: Config, val tenBit: Boolean)

    /**
     * The colour stage's measurements, in order: each of [cells] at 10 bits and again at 8 beside it, the same warmth
     * (the stage runs after the soak), the order turning with each cell (10 then 8, 8 then 10, …), so that the depth
     * changes once a cell and each cell's pipelines are made once at each depth. Without [ten] bits, each at 8 alone.
     */
    fun colourSteps(cells: List<Config>, ten: Boolean = true): List<ColourStep> =
        if (!ten) {
            cells.map { ColourStep(it, false) }
        } else {
            cells.flatMapIndexed { i, c ->
                if (i % 2 == 0) listOf(ColourStep(c, true), ColourStep(c, false)) else listOf(ColourStep(c, false), ColourStep(c, true))
            }
        }

    /**
     * The longest VK bench waits for a window to come (a host switch) or come back (gone with an app switch or the
     * screen off, in the colour stage): the wait always ends, the step saying why where none came.
     */
    const val WINDOW_WAIT_SECONDS = 60

    /** Why a step has no window after waiting for one. */
    fun windowTimedOut(host: String, seconds: Int = WINDOW_WAIT_SECONDS): String = "no $host window came within $seconds s"

    /**
     * The colour stage's line when the app went to the background before [cell]: the core left the stage as it went
     * (nothing of 10 bits alive, no crash-guard marker on disk), and the stage waits for the app as for a window.
     */
    fun colourAppAway(cell: String, seconds: Int = WINDOW_WAIT_SECONDS): String =
        "vkbench colour: the app went to the background before $cell; the colour stage was left, and waits for the app (at most $seconds s)"

    /** The colour stage's line when the app came back from the background. */
    fun colourAppBack(): String = "vkbench colour: the app came back"

    /** The colour stage's line when the app did not come back within the wait: the stage ends. */
    fun colourAppGone(seconds: Int = WINDOW_WAIT_SECONDS): String =
        "vkbench colour: the app did not come back within $seconds s; the colour stage ends here"

    /** The colour stage's line for a [cell] at [colour] that the app's going to the background cut short. */
    fun colourCutShort(cell: String, colour: String): String =
        "vkbench colour $cell: $colour cut short (the app went to the background); measured again"

    /**
     * The run's line when the app went to the background before [step] (outside the colour stage, whose lines are its
     * own): nothing of the run reaches the core while the app is away, and the run waits for it, however long.
     */
    fun appAway(step: String): String = "vkbench: the app went to the background before $step; the run waits for it"

    /** The run's line when the app came back (outside the colour stage). */
    fun appBack(): String = "vkbench: the app came back"

    /**
     * The line for [what] (a cell, a host's path, the pills, a soak sample, the pipelines' timing) that the app's going
     * to the background cut short: measured again once the app is back.
     */
    fun cutShort(what: String): String = "vkbench $what: cut short (the app went to the background); measured again"

    /** What the soak's line adds when the app was away [seconds] of it ("" for none): the slope takes the pause in. */
    fun soakAway(seconds: Double): String =
        if (seconds <= 0.0) "" else "; the app was away ${"%.0f".format(java.util.Locale.ROOT, seconds)} s of it (the slope takes the pause in)"

    /**
     * The A0 line for the colour depth: the colour stage's 10-bit frame in the picked configuration against the 8-bit
     * one measured beside it ([ten] and [eight], null where not measured), or why there is none.
     */
    fun a0Colour(stage: ColourStage, ten: Summary?, eight: Summary?): String =
        if (stage.format == null) {
            "a0 colour: rgba8 (${stage.why})"
        } else {
            "a0 colour: ${stage.format} ${ms(ten?.gpuP50 ?: Double.NaN)} ms against rgba8 ${ms(eight?.gpuP50 ?: Double.NaN)} ms GPU " +
                "in the picked configuration at the board's view, side by side in the colour stage"
        }

    /** The step a recorded report ends with once its run finished. */
    const val COMPLETE = "complete"

    /** The first line of a recorded report, before the step its run had reached. */
    const val REPORT_HEAD = "atlas vkbench report, recorded at: "

    /**
     * The report as VkBenchScreen records it on disk while the bench runs, the step it has reached ("the colour stage",
     * …, [COMPLETE]) first: a native crash ends the process, the screen's lines with it, and the next start finds
     * what was measured before it here ([unfinished]).
     */
    fun recorded(lines: List<String>, step: String): String = REPORT_HEAD + step + "\n" + lines.joinToString("\n")

    /** The step an unfinished recorded report's run ended in, and its lines; null for a finished one, or for none. */
    fun unfinished(text: String): Pair<String, List<String>>? {
        val head = text.substringBefore("\n")
        if (!head.startsWith(REPORT_HEAD)) return null
        val step = head.removePrefix(REPORT_HEAD)
        if (step == COMPLETE) return null
        return step to text.substringAfter("\n", "").lines().filter { it.isNotEmpty() }
    }

    /** An unfinished run's [lines], between two lines saying whose they are, as the next start's report keeps them. */
    fun keptSection(step: String, lines: List<String>): List<String> =
        listOf("vkbench kept: the last run ended in $step; the results it recorded before that follow") + lines + "vkbench kept: end"

    /** The difference of two GPU medians, as the ONEPASS decision reads it (D5.4: build ONEPASS above 1 ms). */
    fun onepassVerdict(composite: Double, onepass: Double): String {
        if (composite.isNaN() || onepass.isNaN()) return "unknown (no GPU times)"
        val d = composite - onepass
        return "composite ${ms(composite)} ms against one subpass ${ms(onepass)} ms: ${if (d > 1.0) "+%.2f ms, over 1 ms: ONEPASS is to be built".format(java.util.Locale.ROOT, d) else "%+.2f ms, within 1 ms: no ONEPASS".format(java.util.Locale.ROOT, d)}"
    }

    /** Whether two frame times differ by less than half a refresh (on time). */
    fun onTime(actualNs: Long, desiredNs: Long, refreshNs: Long): Boolean = desiredNs > 0 && abs(actualNs - desiredNs) < refreshNs / 2

    /**
     * Whether the window drew a frame for the vsync of [vsyncNs] (one of [vsyncs], within 2 ms) and it was not late
     * ([late], the same frames'): the window's half of a core frame and its pill sharing their frame.
     */
    fun drawnOnTime(vsyncs: LongArray, late: BooleanArray, vsyncNs: Long): Boolean {
        for (i in vsyncs.indices) {
            if (abs(vsyncs[i] - vsyncNs) < 2_000_000L) return !late[i]
        }
        return false
    }

    /**
     * How long the Pills run holds the pills still, frosted, then with their tint alone, then under the fade probe's
     * layer (ms each).
     */
    const val PILL_STILL_MS = 8000L

    /** The root-mean-square of the first [n] values. */
    fun rms(v: DoubleArray, n: Int): Double {
        if (n == 0) return Double.NaN
        var s = 0.0
        for (i in 0 until n) s += v[i] * v[i]
        return sqrt(s / n)
    }
}
