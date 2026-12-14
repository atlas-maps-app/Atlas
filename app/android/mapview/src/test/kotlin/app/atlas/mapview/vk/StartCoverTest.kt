package app.atlas.mapview.vk

import app.atlas.mapview.CoreState
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** The start's paper (ENGINE.md step 3): drawn once while it waits, then faded over [StartCover.FADE_MS] (the audit, B1). */
class StartCoverTest {
    private val step = 16L

    @Test
    fun waitingForThePictureAsksForNoFrame() {
        val cover = StartCover()
        assertFalse(cover.update(0, coreReady = false))
        assertFalse(cover.update(5_000, coreReady = false))
        assertEquals(1f, cover.canvas)
        assertFalse(cover.showing)
        assertFalse(cover.started)
    }

    @Test
    fun theFadeStartsAtThePictureAndTakesItsTime() {
        val cover = StartCover()
        assertFalse(cover.update(0, coreReady = false))
        // the first step starts the fade, however long the paper waited: the core's picture shows under it from now
        assertTrue(cover.update(4_000, coreReady = true))
        assertEquals(1f, cover.canvas)
        assertTrue(cover.showing)
        assertFalse(cover.started)
        var now = 4_000L
        var frames = 0
        while (cover.update(now + step, coreReady = true)) {
            now += step
            frames++
        }
        // and shows alone 300 ms later
        assertTrue(cover.started)
        assertTrue(cover.showing)
        assertEquals(0f, cover.canvas)
        // 300 ms of 16 ms frames
        assertEquals((StartCover.FADE_MS / step).toInt(), frames)
    }

    @Test
    fun aFadeThatWaitsForThePictureAgainGoesOnFromWhereItStopped() {
        val cover = StartCover()
        assertTrue(cover.update(0, coreReady = true))
        assertTrue(cover.update(100, coreReady = true))
        val at = cover.canvas
        assertEquals(1f - 100f / StartCover.FADE_MS, at, 1e-6f)
        // the picture incomplete: nothing is due, and the paper stays as it is
        assertFalse(cover.update(116, coreReady = false))
        assertEquals(at, cover.canvas)
        // complete again two seconds later: no jump by the wait, then the fade's steps again
        assertTrue(cover.update(2_116, coreReady = true))
        assertEquals(at, cover.canvas)
        assertTrue(cover.update(2_132, coreReady = true))
        assertEquals(at - step.toFloat() / StartCover.FADE_MS, cover.canvas, 1e-6f)
    }

    @Test
    fun thePaperIsUpUntilTheCoresPictureShowsUnderIt() {
        // no core map yet: up while the app's core starts or is ready, not where none runs in the process
        assertTrue(StartCover.up(CoreState.Starting, null))
        assertFalse(StartCover.up(CoreState.None, null))
        assertFalse(StartCover.up(CoreState.Off("no driver"), null))
        val cover = StartCover()
        cover.update(0, coreReady = false)
        assertTrue("waiting for the core's picture", StartCover.up(CoreState.None, cover))
        // the fade's first step: the picture shows under the paper, the paper no longer stands for the map
        cover.update(4_000, coreReady = true)
        assertFalse("the fade's first step", StartCover.up(CoreState.None, cover))
    }
}
