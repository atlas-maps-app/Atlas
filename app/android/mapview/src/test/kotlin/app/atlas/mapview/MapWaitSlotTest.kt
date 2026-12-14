package app.atlas.mapview

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.size
import androidx.compose.runtime.Composer
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.CompositionTracer
import androidx.compose.runtime.InternalComposeTracingApi
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshots.Snapshot
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.asAndroidBitmap
import androidx.compose.ui.graphics.toArgb
import androidx.compose.ui.test.captureToImage
import androidx.compose.ui.test.click
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.compose.ui.test.onRoot
import androidx.compose.ui.test.performTouchInput
import androidx.compose.ui.test.swipe
import androidx.compose.ui.unit.dp
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode

/**
 * The map's wait slot ([LocalMapWait], App's chip): the map box's outermost layer, over the canvas's line, the location
 * and the markers, since the chip is words a marker must never cover; its content alone takes touches (a touch on it
 * reaches it and not the map, a touch anywhere else reaches the map's gestures as before); and a wait that changes
 * recomposes the slot alone, not the map's box (App's read of `MapWait`, 7 December 2026).
 */
@RunWith(RobolectricTestRunner::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], qualifiers = "w412dp-h915dp-xhdpi")
class MapWaitSlotTest {
    @get:Rule
    val compose = createComposeRule()

    // The composables run this frame, by the source info the compiler gives each one.
    private val runs = ArrayList<String>()

    @OptIn(InternalComposeTracingApi::class)
    private val tracer = object : CompositionTracer {
        override fun isTraceInProgress() = true
        override fun traceEventStart(key: Int, dirty1: Int, dirty2: Int, info: String) {
            runs += info
        }
        override fun traceEventEnd() {}
    }

    @OptIn(InternalComposeTracingApi::class)
    @After
    fun noTracer() {
        Composer.setTracer(null)
        MapEngine.coreStateForTests(CoreState.None)
    }

    /** The map's middle, where its camera looks (no padding): the marker's anchor and the puck. */
    private val at = Fixtures.westermarkt
    private val state = MapState(CameraPosition(at, 16.0, 0.0, 0.0)).apply { time = Fixtures.afternoon }
    private val overlays = MapOverlays(markers = listOf(Marker("m", at, "cafe")), location = UserLocation(at, 10.0))

    /** The slot's content in the tests: a square of one colour over the map's middle, 96 dp a side. */
    private val slotColour = Color(0xFFFF00FF)
    private val side = 96.dp

    /** The map's middle in px (824 × 1830 at xhdpi). */
    private val middle = Offset(412f, 915f)

    /** The colours drawn within the slot's square, 4 px in from its edges. */
    private fun square(): List<Int> {
        val b = compose.onRoot().captureToImage().asAndroidBitmap()
        val half = 96 - 4
        val out = ArrayList<Int>()
        for (y in (915 - half) until (915 + half) step 2) for (x in (412 - half) until (412 + half) step 2) out += b.getPixel(x, y)
        return out
    }

    @Test
    fun theSlotsContentIsDrawnOverTheMarkerAndThePuckThatStandInItsPlace() {
        var shown by mutableStateOf(false)
        compose.setContent {
            CompositionLocalProvider(
                LocalMapWait provides { _, _ -> if (shown) Box(Modifier.align(Alignment.Center).size(side).background(slotColour)) },
            ) {
                AtlasMap(state, Modifier.fillMaxSize(), MapStyle(theme = Theme.DAY), overlays)
            }
        }
        compose.waitForIdle()
        // the premise: the marker and the puck draw in the slot's place, over the paper
        val paper = MapController.DAY_EARTH.toInt()
        val under = square()
        assertTrue("the marker and the puck draw where the slot will: ${under.distinct().take(8)}", under.count { it != paper } > 100)
        shown = true
        compose.waitForIdle()
        val over = square().count { it != slotColour.toArgb() }
        assertEquals("the slot's square's pixels the canvas drew over (its marker, its puck)", 0, over)
    }

    @Test
    fun aTouchOnTheSlotsContentReachesItAndNotTheMapAndATouchElsewhereReachesTheMap() {
        var clicks = 0
        val taps = ArrayList<MapHit>()
        compose.setContent {
            CompositionLocalProvider(
                LocalMapWait provides { _, _ ->
                    Box(Modifier.align(Alignment.Center).size(side).background(slotColour).clickable { clicks++ })
                },
            ) {
                AtlasMap(state, Modifier.fillMaxSize(), MapStyle(theme = Theme.DAY), onTap = { taps += it })
            }
        }
        compose.waitForIdle()
        val before = state.camera
        // a tap on the content: the content hears it, the map does not
        compose.onRoot().performTouchInput { click(middle) }
        pass()
        assertEquals("the slot's content heard the tap", 1, clicks)
        assertEquals("the map heard no tap", emptyList<MapHit>(), taps)
        // a swipe begun on the content: the camera stays
        compose.onRoot().performTouchInput { swipe(middle, middle + Offset(0f, -400f), 100) }
        pass()
        assertEquals("a swipe begun on the slot's content moved the map", before, state.camera)
        // anywhere else the map's gestures, as before: a swipe moves the camera, a tap is the map's
        compose.onRoot().performTouchInput { swipe(Offset(412f, 1700f), Offset(412f, 1300f), 100) }
        pass()
        assertNotEquals("a swipe beside the slot's content moves the map", before, state.camera)
        compose.onRoot().performTouchInput { click(Offset(150f, 1600f)) }
        pass()
        assertEquals("a tap beside the slot's content is the map's", 1, taps.size)
        assertEquals(1, clicks)
    }

    @OptIn(InternalComposeTracingApi::class)
    @Test
    fun aWaitThatChangesRecomposesTheSlotAloneNotTheMapsBox() {
        val seen = ArrayList<MapWait?>()
        compose.setContent {
            CompositionLocalProvider(LocalMapWait provides { wait, _ -> seen += wait }) {
                AtlasMap(state, Modifier.fillMaxSize(), MapStyle(theme = Theme.DAY))
            }
        }
        compose.waitForIdle()
        Composer.setTracer(tracer)
        compose.mainClock.autoAdvance = false
        // the bytes of a window's answer grow, as at each of the windows' ticks while it comes
        val waits = (1..3).map { MapWait(MapWait.Phase.GETTING, source = WaitSource.OVERPASS, sinceMs = 1_000L, bytes = 65_536L * it) }
        var mapRuns = 0
        var slotRuns = 0
        for (w in waits) {
            compose.runOnIdle { state.wait = w; Snapshot.sendApplyNotifications() }
            runs.clear()
            compose.mainClock.advanceTimeByFrame()
            compose.waitForIdle()
            mapRuns += runs.count { "(AtlasMap.kt:" in it && !it.startsWith("app.atlas.mapview.MapWaitSlot ") }
            slotRuns += runs.count { it.startsWith("app.atlas.mapview.MapWaitSlot ") }
        }
        Composer.setTracer(null)
        compose.mainClock.autoAdvance = true
        // the control: the slot saw each wait
        assertEquals(waits, seen.takeLast(3))
        // the tracer saw the slot's own runs, one a wait at least: the map box's 0 is not a tracer's that saw nothing
        assertTrue("the slot's recompositions: $slotRuns", slotRuns >= waits.size)
        assertEquals("the map box's recompositions while only its wait changed", 0, mapRuns)
    }

    @Test
    fun theSlotComposesNothingWhileTheStartsPaperShows() {
        MapEngine.coreStateForTests(CoreState.Starting)
        val given = ArrayList<MapWait?>()
        compose.setContent {
            CompositionLocalProvider(LocalMapWait provides { wait, _ -> given += wait }) {
                AtlasMap(state, Modifier.fillMaxSize(), MapStyle(theme = Theme.DAY))
            }
        }
        pass(1_000)
        // the premise: the map waits for the core's picture, with its paper alone
        assertEquals(MapWait(MapWait.Phase.PICTURE), state.wait)
        assertEquals("the slot's content composed while the start's paper showed", emptyList<MapWait?>(), given)
        // the paper goes (here: no core in the process after all, the JVM's case; on a phone the core's picture showing
        // under it, StartCoverTest): the content composes
        MapEngine.coreStateForTests(CoreState.None)
        pass()
        assertTrue("the slot's content once the paper went", given.isNotEmpty())
    }

    /** Lets the double-tap timeout pass and any animation finish. */
    private fun pass(ms: Long = 600) {
        compose.mainClock.advanceTimeBy(ms)
        compose.waitForIdle()
    }
}
