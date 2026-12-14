package app.atlas.ui.home

import app.atlas.mapview.MapStatus
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.async
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * The CI scripts' "final" ([HomeViewModel.awaitFinal]): since loadfacts, ready is the whole picture, its tiles fading in
 * still; a script's picture is taken once the map is ready and its picture settled (MapController.settled), both within
 * the script's limit, and the limit still ends the wait.
 */
@OptIn(ExperimentalCoroutinesApi::class)
class HomeScriptFinalTest {
    @Test
    fun finalIsNotSaidWhileThePictureIsNotSettledAndIsOnceItIs() = runTest {
        var ready = false
        var settled = false
        val final = async { HomeViewModel.awaitFinal(300_000L, { ready }, { settled }) }
        advanceTimeBy(5_000L)
        runCurrent()
        assertFalse("final before the map is ready", final.isCompleted)
        // ready: the whole picture, its tiles fading in still
        ready = true
        advanceTimeBy(5_000L)
        runCurrent()
        assertFalse("final while the picture is not settled", final.isCompleted)
        // settled: the picture's tiles faded in
        settled = true
        advanceTimeBy(1_000L)
        runCurrent()
        assertTrue("final once ready and settled", final.isCompleted && final.await())
    }

    @Test
    fun aPictureSettledWhileTheMapIsNotReadyIsNotFinal() = runTest {
        var ready = false
        val final = async { HomeViewModel.awaitFinal(300_000L, { ready }, { true }) }
        advanceTimeBy(5_000L)
        runCurrent()
        assertFalse(final.isCompleted)
        ready = true
        advanceTimeBy(1_000L)
        runCurrent()
        assertTrue(final.isCompleted && final.await())
    }

    @Test
    fun theLimitStillEndsTheWait() = runTest {
        // ready, never settled: the wait ends at the script's limit, and the script goes on as it did ("not final")
        val final = async { HomeViewModel.awaitFinal(180_000L, { true }, { false }) }
        advanceTimeBy(179_000L)
        runCurrent()
        assertFalse(final.isCompleted)
        advanceTimeBy(2_000L)
        runCurrent()
        assertTrue(final.isCompleted)
        assertFalse("final past the limit", final.await())
    }

    @Test
    fun aWaitThatEndedWithTheMapReadySaysItWasNotSettled() {
        // App's word (14 Dec): "not final: Ready" said nothing of what was missing
        assertEquals("final", HomeViewModel.ending(true, MapStatus.Ready))
        assertEquals("not settled", HomeViewModel.ending(false, MapStatus.Ready))
        assertEquals("not final: ${MapStatus.Loading(null)}", HomeViewModel.ending(false, MapStatus.Loading(null)))
    }
}
