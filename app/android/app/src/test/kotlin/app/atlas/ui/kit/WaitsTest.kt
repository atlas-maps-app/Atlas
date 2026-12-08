package app.atlas.ui.kit

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.material3.Text
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshots.Snapshot
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.graphics.asAndroidBitmap
import androidx.compose.ui.graphics.toArgb
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.SemanticsActions
import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.test.SemanticsMatcher
import androidx.compose.ui.test.assert
import androidx.compose.ui.test.assertCountEquals
import androidx.compose.ui.test.assertHeightIsAtLeast
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assertWidthIsAtLeast
import androidx.compose.ui.test.captureToImage
import androidx.compose.ui.test.getBoundsInRoot
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performSemanticsAction
import androidx.compose.ui.unit.Density
import androidx.compose.ui.unit.dp
import app.atlas.testing.settle
import app.atlas.testing.waiting
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import org.junit.Assert.assertArrayEquals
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
        // a whole hour, in its first minute
        assertEquals("1${nb}h", Waits.elapsed(en, 3_600_000))
        assertEquals("1${nb}h", Waits.elapsed(en, 3_659_000))
        assertEquals("1${nb}h 1${nb}min", Waits.elapsed(en, 3_660_000))
        assertEquals("2${nb}Std.", Waits.elapsed(KitWords.res("de"), 7_230_000))
        assertEquals("1${nb}u", Waits.elapsed(KitWords.res("nl"), 3_600_000))
        assertEquals("2${nb}Min.", Waits.elapsed(KitWords.res("de"), 125_000))
    }

    @Test
    fun theLineAndWhatTalkBackHears() {
        val en = KitWords.res("en")
        val slow = Waits.at(0, 12_000)
        assertEquals("Looking… · slow right now · 12${nb}s", Waits.line(en, "Looking…", slow))
        assertEquals("Looking… · OpenStreetMap is slow · 12${nb}s", Waits.line(en, "Looking…", slow, stalledWords = "OpenStreetMap is slow"))
        assertEquals("never the seconds, and a comma, never the dot", "Looking…, slow right now", Waits.spoken(en, "Looking…", slow))
        assertEquals("Looking…", Waits.spoken(en, "Looking…", Waits.at(0, 3_000)))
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

    /** The pixels of the node tagged [tag], as drawn. */
    private fun drawn(tag: String): IntArray {
        val image = compose.onNodeWithTag(tag).captureToImage().asAndroidBitmap()
        return IntArray(image.width * image.height).also { image.getPixels(it, 0, image.width, 0, 0, image.width, image.height) }
    }

    /**
     * Under its delay the line is not drawn: its box is the paper alone, though its node is there; the semantics alone
     * would not tell, as they hold no words until it shows. Then its words are drawn.
     */
    @Test
    fun underItsDelayTheLineIsNotDrawn() {
        var paper = 0
        clocked {
            paper = Atlas.colors.paper.toArgb()
            Box(Modifier.fillMaxWidth().background(Atlas.colors.paper).testTag("slot")) { WaitLine("Looking…") }
        }
        compose.mainClock.advanceTimeBy(300)
        assertTrue("the paper alone at 300 ms", drawn("slot").all { it == paper })
        compose.mainClock.advanceTimeBy(150)
        assertTrue("the words at 450 ms", drawn("slot").any { it != paper })
    }

    /**
     * What is drawn holds the time gone by from 5 s, and the stall when there is one: the line is drawn as a plain text
     * of those words is. TalkBack's words leave the seconds out, so only the pixels tell.
     */
    @Test
    fun theDrawnLineHoldsTheTimeAndTheStall() {
        var words by mutableStateOf("")
        clocked {
            Column {
                Box(Modifier.fillMaxWidth().background(Atlas.colors.paper).testTag("line")) { WaitLine("Looking…") }
                Box(Modifier.fillMaxWidth().background(Atlas.colors.paper).testTag("words")) {
                    Text(words, Modifier.fillMaxWidth().alpha(1f), style = Atlas.type.caption, color = Atlas.colors.inkSoft)
                }
            }
        }
        compose.mainClock.advanceTimeBy(7_500)
        words = "Looking… · 7${nb}s"
        Snapshot.sendApplyNotifications()
        compose.mainClock.advanceTimeByFrame()
        assertArrayEquals("drawn at 7.5 s: $words", drawn("words"), drawn("line"))
        compose.mainClock.advanceTimeBy(5_000)
        words = "Looking… · slow right now · 12${nb}s"
        Snapshot.sendApplyNotifications()
        compose.mainClock.advanceTimeByFrame()
        assertArrayEquals("drawn at 12.5 s: $words", drawn("words"), drawn("line"))
    }

    /** A wait bears its mark while its line shows, not only under its delay: `settle()` waits for it as long. */
    @Test
    fun aShownWaitStillBearsItsMark() {
        clocked { WaitLine("Asking OpenStreetMap") }
        compose.mainClock.advanceTimeBy(450)
        compose.onNodeWithText("Asking OpenStreetMap").assertIsDisplayed()
        compose.onNode(marked, useUnmergedTree = true).assertExists("marked while it shows")
        assertTrue(compose.waiting())
        compose.mainClock.advanceTimeBy(6_000)
        compose.onNode(marked, useUnmergedTree = true).assertExists("marked while it counts")
    }

    /** Long work with no stall to say (a map built on the phone: `stallMs = null`) never says "slow", however long. */
    @Test
    fun longWorkWithNoStallNeverSaysSlow() {
        val hour = Waits.at(0, 3_600_000, stallMs = null)
        assertFalse("an hour with nothing moved", hour.stalled)
        assertEquals("Building on this phone · 1${nb}h", Waits.line(KitWords.res("en"), "Building on this phone", hour))
        clocked { WaitLine("Building on this phone", stallMs = null) }
        compose.mainClock.advanceTimeBy(30_000)
        compose.onNodeWithText("Building on this phone").assertIsDisplayed()
    }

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

    /**
     * The mark is for a wait that ends by itself: one that needs the person bears none, as the screen is at rest until
     * they act, and `settle()` goes at once.
     */
    @Test
    fun aWaitThatNeedsThePersonBearsNoMark() {
        clocked { WaitLine("Waiting for Wi-Fi", needsPerson = true, counts = false) }
        compose.mainClock.advanceTimeByFrame()
        compose.onNodeWithText("Waiting for Wi-Fi").assertIsDisplayed()
        compose.onAllNodes(marked, useUnmergedTree = true).assertCountEquals(0)
        assertFalse(compose.waiting())
    }

    @Test
    fun talkBackHearsTheStallButNotTheSeconds() {
        clocked { WaitLine("Looking…") }
        compose.mainClock.advanceTimeBy(6_000)
        val node = compose.onNodeWithText("Looking…").fetchSemanticsNode()
        assertEquals(LiveRegionMode.Polite, node.config[SemanticsProperties.LiveRegion])
        assertEquals("Looking…", node.config[SemanticsProperties.Text].joinToString { it.text })
        compose.mainClock.advanceTimeBy(6_000)
        compose.onNodeWithText("Looking…, slow right now").assertIsDisplayed()
    }

    @Test
    fun aFailureSaysWhatWentWrongAndWhatNext() {
        var tries = 0
        clocked { WaitLine("Looking…", failure = Failure(UnknownHostException("overpass-api.de")), onRetry = { tries++ }) }
        compose.mainClock.advanceTimeByFrame()
        val line = compose.onNodeWithText("No connection, Try again once you are online").assertIsDisplayed().fetchSemanticsNode()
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
     * "Details" says whether it is open (it can expand, then collapse: TalkBack's own words), and what opens is the
     * change of a polite live region kept, empty, while it is closed, so that TalkBack says it.
     */
    @Test
    fun detailsSayWhetherTheyAreOpenAndWhatOpensIsHeard() {
        clocked { WaitLine("Looking…", failure = Failure(UnknownHostException("overpass-api.de")), onRetry = {}) }
        compose.mainClock.advanceTimeByFrame()
        val polite = SemanticsMatcher.expectValue(SemanticsProperties.LiveRegion, LiveRegionMode.Polite)
        val details = compose.onNodeWithText("Details")
        details.assert(SemanticsMatcher.keyIsDefined(SemanticsActions.Expand)).assert(SemanticsMatcher.keyNotDefined(SemanticsActions.Collapse))
        // the line and the details' place, empty
        compose.onAllNodes(polite).assertCountEquals(2)
        compose.onNode(polite and hasText("overpass-api.de", substring = true)).assertDoesNotExist()
        details.performSemanticsAction(SemanticsActions.Expand)
        // an action moves no clock, as a click's gesture does: its write is applied here, before the frame that shows it
        Snapshot.sendApplyNotifications()
        compose.mainClock.advanceTimeByFrame()
        compose.onNode(polite and hasText("overpass-api.de", substring = true)).assertIsDisplayed()
        details.assert(SemanticsMatcher.keyIsDefined(SemanticsActions.Collapse)).assert(SemanticsMatcher.keyNotDefined(SemanticsActions.Expand))
        details.performClick()
        compose.mainClock.advanceTimeByFrame()
        compose.onNodeWithText("overpass-api.de", substring = true).assertDoesNotExist()
        details.assert(SemanticsMatcher.keyIsDefined(SemanticsActions.Expand))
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
        val words = compose.onNodeWithText("No connection, Try again once you are online").getBoundsInRoot()
        val word = compose.onNodeWithText("Details", useUnmergedTree = true).getBoundsInRoot()
        assertTrue("the word narrower than the floor, else this test proves nothing", word.right - word.left < 44.dp)
        compose.onNodeWithText("Details").assertHeightIsAtLeast(44.dp).assertWidthIsAtLeast(44.dp)
        assertEquals("the words' start edge", words.left, word.left)
    }

    /**
     * Work that moves many times a second (bytes every 100 ms, from the start): the line shows at 400 ms all the same,
     * and its time gone by goes on to the seconds and to a minute. The clock is read at each change, never kept.
     */
    @Test
    fun workThatMovesOftenShowsAfterItsDelayAndItsTimeGoesOn() {
        val t0 = compose.mainClock.currentTime
        var moved by mutableLongStateOf(t0)
        var line: String? = null
        clocked {
            val w = rememberWait(movedAt = moved)
            line = if (w.shown) Waits.line(LocalContext.current.resources, "Asking OpenStreetMap", w) else null
            WaitLine("Asking OpenStreetMap", movedAt = moved)
        }
        fun moveUntil(ms: Long) {
            while (compose.mainClock.currentTime - t0 < ms) {
                compose.mainClock.advanceTimeBy(100)
                moved = compose.mainClock.currentTime
                Snapshot.sendApplyNotifications()
            }
        }
        moveUntil(300)
        assertNull("under its delay", line)
        compose.onNodeWithText("Asking OpenStreetMap").assertDoesNotExist()
        moveUntil(400)
        assertEquals("Asking OpenStreetMap", line)
        compose.onNodeWithText("Asking OpenStreetMap").assertIsDisplayed()
        moveUntil(7_050)
        assertEquals("Asking OpenStreetMap · 7${nb}s", line)
        moveUntil(61_000)
        assertEquals("Asking OpenStreetMap · 1${nb}min", line)
    }

    /** A failure read for a minute, then "Try again" with the retry's start: the line shows 400 ms after the retry. */
    @Test
    fun aRetryAfterAFailureReadForAMinuteShowsAfterItsDelay() {
        var failure by mutableStateOf<Failure?>(Failure(UnknownHostException("overpass-api.de")))
        var since by mutableLongStateOf(compose.mainClock.currentTime)
        clocked { WaitLine("Looking…", since = since, failure = failure, onRetry = {}) }
        compose.mainClock.advanceTimeBy(60_000)
        // Try again: the screen's model stamps the retry's start
        failure = null
        since = compose.mainClock.currentTime
        Snapshot.sendApplyNotifications()
        compose.mainClock.advanceTimeBy(300)
        compose.onNodeWithText("Looking…").assertDoesNotExist()
        compose.mainClock.advanceTimeBy(150)
        compose.onNodeWithText("Looking…").assertIsDisplayed()
    }

    /** A new step of the work with a later start (the map chip's): the line stays, and its count starts at the step. */
    @Test
    fun aNewStepKeepsTheLineAndCountsFromItsStart() {
        var step by mutableStateOf("Fetching the map")
        var since by mutableLongStateOf(compose.mainClock.currentTime)
        var w: WaitNow? = null
        clocked {
            WaitLine(step, since = since)
            w = rememberWait(since = since)
        }
        compose.mainClock.advanceTimeBy(30_000)
        compose.onNodeWithText("Fetching the map", substring = true).assertIsDisplayed()
        step = "Building the map"
        since = compose.mainClock.currentTime
        Snapshot.sendApplyNotifications()
        compose.mainClock.advanceTimeByFrame()
        compose.onNodeWithText("Building the map", substring = true).assertIsDisplayed()
        compose.mainClock.advanceTimeBy(6_000)
        assertEquals("counted from the step", 6L, w!!.elapsedMs / 1_000)
        compose.onNodeWithText("Building the map", substring = true).assertIsDisplayed()
    }

    /**
     * Without a start from a model, a retry is a new wait: once a failure is taken away, the delay, the count and the
     * stall start again from that frame, not from the first try.
     */
    @Test
    fun withoutAStartARetryIsANewWait() {
        var failure by mutableStateOf<Failure?>(null)
        clocked { WaitLine("Looking…", failure = failure, onRetry = {}) }
        compose.mainClock.advanceTimeBy(3_000)
        failure = Failure(UnknownHostException("overpass-api.de"))
        Snapshot.sendApplyNotifications()
        compose.mainClock.advanceTimeBy(60_000)
        // Try again
        failure = null
        Snapshot.sendApplyNotifications()
        compose.mainClock.advanceTimeBy(300)
        compose.onNodeWithText("Looking…", substring = true).assertDoesNotExist()
        compose.mainClock.advanceTimeBy(150)
        compose.onNodeWithText("Looking…").assertIsDisplayed()
        compose.mainClock.advanceTimeBy(9_000)
        compose.onNodeWithText("Looking…").assertIsDisplayed()
        compose.mainClock.advanceTimeBy(1_000)
        compose.onNodeWithText("slow right now", substring = true).assertIsDisplayed()
    }

    /**
     * A start from the screen's model goes on: a line scrolled away and back shows at once, its count where the work is,
     * not started again.
     */
    @Test
    fun aStartFromTheModelGoesOnWhenTheLineComesBack() {
        val started = compose.mainClock.currentTime
        var there by mutableStateOf(true)
        var line: String? = null
        clocked {
            if (there) {
                WaitLine("Looking…", since = started, stallMs = null)
                val w = rememberWait(since = started, stallMs = null)
                line = if (w.shown) Waits.line(LocalContext.current.resources, "Looking…", w) else null
            }
        }
        compose.mainClock.advanceTimeBy(12_500)
        assertEquals("Looking… · 12${nb}s", line)
        there = false
        Snapshot.sendApplyNotifications()
        compose.mainClock.advanceTimeBy(8_000)
        there = true
        Snapshot.sendApplyNotifications()
        compose.mainClock.advanceTimeByFrame()
        compose.onNodeWithText("Looking…").assertIsDisplayed()
        assertEquals("Looking… · 20${nb}s", line)
    }

    /**
     * A person's wait that ends ("waiting for Wi-Fi", then Wi-Fi) goes on as the work's wait without blinking out: after
     * half a minute, and also when it ended before the delay would have shown the line.
     */
    @Test
    fun aPersonsWaitThatEndsDoesNotBlinkOut() {
        var long by mutableStateOf(true)
        var brief by mutableStateOf(true)
        clocked {
            WaitLine(if (long) "Waiting for Wi-Fi" else "Downloading Utrecht", needsPerson = long, counts = false)
            WaitLine(if (brief) "Waiting for a connection" else "Downloading Delft", needsPerson = brief, counts = false)
        }
        compose.mainClock.advanceTimeBy(100)
        brief = false
        Snapshot.sendApplyNotifications()
        compose.mainClock.advanceTimeByFrame()
        compose.onNodeWithText("Downloading Delft", substring = true).assertIsDisplayed()
        compose.mainClock.advanceTimeBy(30_000)
        compose.onNodeWithText("Waiting for Wi-Fi").assertIsDisplayed()
        long = false
        Snapshot.sendApplyNotifications()
        compose.mainClock.advanceTimeByFrame()
        compose.onNodeWithText("Downloading Utrecht", substring = true).assertIsDisplayed()
        compose.onNodeWithText("Downloading Delft", substring = true).assertIsDisplayed()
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

    /**
     * A picture of a wait that stands for as long as its test runs (a map built on the phone) names it by its words, and
     * `settle()` goes once every other wait has ended: here it waits for "Asking OpenStreetMap", not for the building.
     */
    @Test
    fun settleWaitsForEveryWaitButTheOneThePictureNames() {
        compose.setContent {
            AtlasTheme {
                var answer by remember { mutableStateOf<String?>(null) }
                LaunchedEffect(Unit) { answer = withContext(Dispatchers.IO) { Thread.sleep(600); "Café Papeneiland" } }
                Column {
                    WaitLine("Building on this phone", stallMs = null)
                    val a = answer
                    if (a == null) WaitLine("Asking OpenStreetMap", delayMs = 3_600_000) else Text(a)
                }
            }
        }
        val began = System.currentTimeMillis()
        compose.settle(staying = setOf("Building on this phone"))
        val took = System.currentTimeMillis() - began
        compose.onNodeWithText("Café Papeneiland").assertIsDisplayed()
        assertTrue("settled when the answer came, not at the bound: $took ms", took < 5_000)
        assertTrue("the building still stands", compose.waiting())
        assertFalse(compose.waiting(staying = setOf("Building on this phone")))
    }
}
