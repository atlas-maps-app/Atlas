package app.atlas.ui.kit

import androidx.compose.material3.Text
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshots.Snapshot
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.test.SemanticsMatcher
import androidx.compose.ui.test.assertHeightIsAtLeast
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assertWidthIsAtLeast
import androidx.compose.ui.test.getBoundsInRoot
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.unit.Density
import androidx.compose.ui.unit.dp
import app.atlas.testing.settle
import app.atlas.testing.waiting
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import org.robolectric.shadows.ShadowLog
import java.net.UnknownHostException

/** K1: a wait's timing, its words with the time gone by and a stall, its line on screen, and its mark for `settle()`. */
@RunWith(RobolectricTestRunner::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34])
class WaitsTest {
    @get:Rule
    val compose = createComposeRule()

    private val nb = " "

    @Test
    fun nothingUnderTheDelayButAStateThatNeedsThePerson() {
        assertFalse(Waits.at(0, 399).shown)
        assertTrue(Waits.at(0, 400).shown)
        assertTrue("waiting for Wi-Fi shows at once", Waits.at(0, 0, needsPerson = true).shown)
        // the map's chip: one second
        assertFalse(Waits.at(0, 999, delayMs = 1_000).shown)
        assertTrue(Waits.at(0, 1_000, delayMs = 1_000).shown)
    }

    @Test
    fun aStallIsTenSecondsWithNothingMoved() {
        assertFalse(Waits.at(0, 9_999).stalled)
        assertTrue(Waits.at(0, 10_000).stalled)
        assertFalse("it moved at 8 s", Waits.at(0, 15_000, movedAtMs = 8_000).stalled)
        assertTrue(Waits.at(0, 18_000, movedAtMs = 8_000).stalled)
        assertFalse("a state that needs the person is not a stall", Waits.at(0, 60_000, needsPerson = true).stalled)
    }

    @Test
    fun aWaitSleepsUntilWhatItShowsChanges() {
        assertEquals(400L, Waits.nextChange(0, 0))
        assertEquals(5_000L, Waits.nextChange(0, 400))
        assertEquals(6_000L, Waits.nextChange(0, 5_000))
        assertEquals(10_000L, Waits.nextChange(0, 9_500))
        assertEquals(120_000L, Waits.nextChange(0, 65_000))
        assertEquals("without the time gone by, only the stall", 10_000L, Waits.nextChange(0, 400, counts = false))
        assertNull("waiting for Wi-Fi, uncounted: nothing changes by itself", Waits.nextChange(0, 0, needsPerson = true, counts = false))
    }

    @Test
    fun theTimeGoneByIsCoarse() {
        val en = KitWords.res("en")
        assertNull(Waits.elapsed(en, 4_999))
        assertEquals("12${nb}s", Waits.elapsed(en, 12_400))
        assertEquals("2${nb}min", Waits.elapsed(en, 125_000))
        assertEquals("3${nb}h 5${nb}min", Waits.elapsed(en, (3 * 3_600 + 5 * 60 + 9) * 1_000L))
        assertEquals("2${nb}Min.", Waits.elapsed(KitWords.res("de"), 125_000))
    }

    @Test
    fun theLineAndWhatTalkBackHears() {
        val en = KitWords.res("en")
        val slow = Waits.at(0, 12_000)
        assertEquals("Looking… · slow right now · 12${nb}s", Waits.line(en, "Looking…", slow))
        assertEquals("Looking… · OpenStreetMap is slow · 12${nb}s", Waits.line(en, "Looking…", slow, stalledWords = "OpenStreetMap is slow"))
        assertEquals("never the seconds", "Looking… · slow right now", Waits.spoken(en, "Looking…", slow))
        assertEquals("Looking…", Waits.line(en, "Looking…", Waits.at(0, 3_000)))
        assertEquals("Wachten op wifi", Waits.line(KitWords.res("nl"), "Wachten op wifi", Waits.at(0, 60_000, needsPerson = true), counts = false))
        assertEquals("Suche… · gerade langsam · 12${nb}s", Waits.line(KitWords.res("de"), "Suche…", slow))
        KitWords.assertInFourLanguages("strings_kit_wait.xml")
    }

    /** The test's clock: the one `delay` runs on in a Compose test. */
    private fun clocked(content: @androidx.compose.runtime.Composable () -> Unit) {
        compose.mainClock.autoAdvance = false
        compose.setContent { CompositionLocalProvider(LocalWaitClock provides { compose.mainClock.currentTime }) { AtlasTheme { content() } } }
    }

    private val marked = SemanticsMatcher.keyIsDefined(WaitMark)

    @Test
    fun theLineShowsAfterItsDelayAndGoesInTheFrameTheWorkEnds() {
        var done by mutableStateOf(false)
        clocked { if (done) Text("Café Papeneiland") else WaitLine("Looking…") }
        compose.mainClock.advanceTimeBy(300)
        compose.onNodeWithText("Looking…").assertDoesNotExist()
        compose.onNode(marked, useUnmergedTree = true).assertExists("marked before it shows")
        compose.mainClock.advanceTimeBy(150)
        compose.onNodeWithText("Looking…").assertIsDisplayed()
        // the work ends: the next frame draws the answer, and no shortest time on screen holds the line
        done = true
        Snapshot.sendApplyNotifications()
        compose.mainClock.advanceTimeByFrame()
        compose.onNodeWithText("Looking…").assertDoesNotExist()
        compose.onNodeWithText("Café Papeneiland").assertIsDisplayed()
        assertFalse(compose.waiting())
    }

    @Test
    fun aStateThatNeedsThePersonShowsAtOnce() {
        clocked { WaitLine("Waiting for Wi-Fi", needsPerson = true, counts = false) }
        compose.mainClock.advanceTimeByFrame()
        compose.onNodeWithText("Waiting for Wi-Fi").assertIsDisplayed()
    }

    @Test
    fun talkBackHearsTheStallButNotTheSeconds() {
        clocked { WaitLine("Looking…") }
        compose.mainClock.advanceTimeBy(6_000)
        val node = compose.onNodeWithText("Looking…").fetchSemanticsNode()
        assertEquals(LiveRegionMode.Polite, node.config[SemanticsProperties.LiveRegion])
        assertEquals("Looking…", node.config[SemanticsProperties.Text].joinToString { it.text })
        compose.mainClock.advanceTimeBy(6_000)
        compose.onNodeWithText("Looking… · slow right now").assertIsDisplayed()
    }

    @Test
    fun aFailureSaysWhatWentWrongAndWhatNext() {
        var tries = 0
        clocked { WaitLine("Looking…", failure = Failure(UnknownHostException("overpass-api.de")), onRetry = { tries++ }) }
        compose.mainClock.advanceTimeByFrame()
        val line = compose.onNodeWithText("No connection · Try again once you are online").assertIsDisplayed().fetchSemanticsNode()
        assertTrue("error semantics", SemanticsProperties.Error in line.config)
        assertEquals(LiveRegionMode.Polite, line.config[SemanticsProperties.LiveRegion])
        assertFalse("a failure is no wait to settle on", compose.waiting())
        compose.onNodeWithText("overpass-api.de", substring = true).assertDoesNotExist()
        compose.onNodeWithText("Try again").assertHeightIsAtLeast(44.dp).performClick()
        assertEquals(1, tries)
        compose.onNodeWithText("Details").assertHeightIsAtLeast(44.dp).performClick()
        compose.mainClock.advanceTimeByFrame()
        compose.onNodeWithText("overpass-api.de", substring = true).assertIsDisplayed()
        val logged = ShadowLog.getLogsForTag("Atlas").filter { "overpass-api.de" in it.msg }
        assertEquals("the raw text is logged once, as from the wait's words", 1, logged.size)
        assertTrue(logged.single().msg, logged.single().msg.startsWith("Looking…: OFFLINE"))
    }

    /**
     * With no way to try again, "Details" stands alone under the words: on their start edge, and 44 dp each way. At
     * Android's smallest text (0.85), where the word is narrower than 44 dp, so that the floor and the edge both show:
     * at the usual size the word alone is wider than the floor, and any alignment would pass.
     */
    @Test
    fun aLoneDetailsStandsOnTheWordsStartEdge() {
        clocked {
            CompositionLocalProvider(LocalDensity provides Density(LocalDensity.current.density, fontScale = 0.85f)) {
                WaitLine("Looking…", failure = Failure(UnknownHostException("overpass-api.de")))
            }
        }
        compose.mainClock.advanceTimeByFrame()
        compose.onNodeWithText("Try again").assertDoesNotExist()
        val words = compose.onNodeWithText("No connection · Try again once you are online").getBoundsInRoot()
        val word = compose.onNodeWithText("Details", useUnmergedTree = true).getBoundsInRoot()
        assertTrue("the word narrower than the floor, else this test proves nothing", word.right - word.left < 44.dp)
        compose.onNodeWithText("Details").assertHeightIsAtLeast(44.dp).assertWidthIsAtLeast(44.dp)
        assertEquals("the words' start edge", words.left, word.left)
    }

    /**
     * `settle()` waits for a wait still under its delay (the mark): here the answer comes after 600 ms of real time,
     * and the wait's own delay is an hour, so its line never shows. Without the mark, `settle()` would take the empty
     * screen as settled.
     */
    @Test
    fun settleWaitsForAWaitThatHasNotShownYet() {
        compose.setContent {
            AtlasTheme {
                var answer by remember { mutableStateOf<String?>(null) }
                LaunchedEffect(Unit) { answer = withContext(Dispatchers.IO) { Thread.sleep(600); "Café Papeneiland" } }
                val a = answer
                // not "Looking…", which settle() knows by its words: the mark alone must hold it
                if (a == null) WaitLine("Asking OpenStreetMap", delayMs = 3_600_000) else Text(a)
            }
        }
        compose.settle()
        compose.onNodeWithText("Café Papeneiland").assertIsDisplayed()
    }
}
