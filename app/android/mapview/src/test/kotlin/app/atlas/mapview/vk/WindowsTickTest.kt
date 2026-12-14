package app.atlas.mapview.vk

import app.atlas.mapcore.MapCore
import app.atlas.mapview.CameraPosition
import app.atlas.mapview.Fixtures
import app.atlas.mapview.MapState
import app.atlas.mapview.MapWait
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File
import java.io.IOException
import java.nio.ByteBuffer
import java.nio.file.Files
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

/**
 * The windows' tick (loadfacts' verdict of 14 December 2026, mend 1): at rest, while a window's answer comes, the tick
 * that draws the pill again reads the windows into [MapState.wait] too, so its bytes move from one tick to the next
 * with no camera or input change. Until then the tick drew the canvas alone, and the wait moved with the next camera,
 * input or step's end. The map's own wiring needs a core (none runs on the JVM): here the tick is driven by the test's
 * clock, its note the map's rule ([MapStatusRule.windowsWait] of the place's window, as MapController.noteStatus reads
 * it).
 */
class WindowsTickTest {
    private val dir: File = Files.createTempDirectory("tick").toFile()

    @After
    fun clean() {
        dir.deleteRecursively()
    }

    /** A core that wants one window, and builds any data into a pack. */
    private class OneWindow(private val w: MapCore.Window) : Windows.Core {
        override fun wanted() = listOf(w)
        override fun inView() = emptyList<MapCore.Window>()
        override fun box(w: MapCore.Window) = doubleArrayOf(52.36, 4.87, 52.38, 4.89)
        override fun build(w: MapCore.Window, json: File, file: File): String = "".also { file.writeText("pack") }
        override fun merge(w: MapCore.Window, kept: File, diff: ByteBuffer, out: File) = false
    }

    @Test
    fun atRestTheTickThatDrawsThePillMovesTheWaitAsTheAnswerComes() {
        val state = MapState(CameraPosition(Fixtures.westermarkt, 16.0, 0.0, 0.0))
        val here = Windows.windowAt(state.camera.target)
        // the answer, held by the test: 64 KB written, then 64 KB more when the test says, then it breaks off
        val first = CountDownLatch(1)
        val more = CountDownLatch(1)
        val second = CountDownLatch(1)
        val end = CountDownLatch(1)
        val windows = Windows(
            dir,
            fetch = { _, file ->
                file.outputStream().use { o ->
                    o.write(ByteArray(65_536))
                    o.flush()
                    first.countDown()
                    more.await(20, TimeUnit.SECONDS)
                    o.write(ByteArray(65_536))
                    o.flush()
                    second.countDown()
                    end.await(20, TimeUnit.SECONDS)
                }
                throw IOException("the answer broke off")
            },
            clock = { 1_000L },
        )
        val posted = ArrayList<Pair<Runnable, Long>>()
        var draws = 0
        val tick = WindowsTick(
            post = { r, ms -> posted += r to ms },
            due = { again -> WindowsTick.delay(true, windows.status, coming = false, again) },
            note = {
                val place = { windows.statusOf(Windows.windowAt(state.camera.target)) }
                state.wait = MapStatusRule.windowsWait(true, { null }, place)
            },
            draw = { draws++ },
        )
        fun next(): Pair<Runnable, Long> = posted.single().also { posted.clear() }
        val step = Thread { windows.step(OneWindow(here)) }.apply { start() }
        try {
            assertTrue(first.await(20, TimeUnit.SECONDS))
            // the map's own look as the step began (its half second's check): a tick is asked, none other comes
            tick.ask()
            val (t1, ms1) = next()
            assertEquals(WindowsTick.WORK_MS, ms1)
            assertNull("nothing read before the tick", state.wait)
            t1.run()
            assertEquals(MapWait.Phase.GETTING, state.wait?.phase)
            assertEquals("the wait's bytes at the first tick", 65_536L, state.wait?.bytes)
            // the next second: more of the answer came, and nothing else moved
            more.countDown()
            assertTrue(second.await(20, TimeUnit.SECONDS))
            val (t2, ms2) = next()
            assertEquals(WindowsTick.WORK_MS, ms2)
            t2.run()
            assertEquals("the wait's bytes at the next tick", 131_072L, state.wait?.bytes)
            assertEquals("the pill drawn again at each tick", 2, draws)
        } finally {
            more.countDown()
            end.countDown()
            step.join(20_000)
        }
        // the answer broke off: the window waits to try again, and the tick follows it every half minute
        val (t3, ms3) = next()
        assertEquals(WindowsTick.WORK_MS, ms3)
        t3.run()
        assertEquals(MapWait.Phase.WAITING, state.wait?.phase)
        assertEquals(WindowsTick.WAIT_MS, next().second)
    }

    @Test
    fun theTicksTimeFollowsWhatTheWindowsDoAndStopsWhereTheyRest() {
        val fetching = Windows.Status.Fetching(1_000L)
        val waiting = Windows.Status.Waiting(2_000L, refused = false)
        assertEquals(WindowsTick.WORK_MS, WindowsTick.delay(true, fetching, coming = false, again = true))
        val building = Windows.Status.Building(1_000L)
        assertEquals(WindowsTick.WORK_MS, WindowsTick.delay(true, building, coming = false, again = true))
        assertEquals(WindowsTick.WAIT_MS, WindowsTick.delay(true, waiting, coming = false, again = true))
        // the place's pack coming: every second, whatever the windows do
        assertEquals(WindowsTick.WORK_MS, WindowsTick.delay(true, waiting, coming = true, again = true))
        // resting: a look of the map's own ticks once, a tick asks none
        assertEquals(WindowsTick.WORK_MS, WindowsTick.delay(true, Windows.Status.Idle, coming = false, again = false))
        assertNull(WindowsTick.delay(true, Windows.Status.Idle, coming = false, again = true))
        // no window waited for, or no windows: no tick
        assertNull(WindowsTick.delay(false, fetching, coming = true, again = false))
        assertNull(WindowsTick.delay(true, null, coming = true, again = false))
    }
}
