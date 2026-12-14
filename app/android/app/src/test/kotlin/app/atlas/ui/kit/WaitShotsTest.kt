package app.atlas.ui.kit

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.compose.ui.test.onRoot
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import app.atlas.providers.HttpException
import app.atlas.providers.SwitchedOffException
import app.atlas.testing.shotsDir
import com.github.takahirom.roborazzi.captureRoboImage
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import java.io.File
import java.net.SocketTimeoutException
import java.net.UnknownHostException

/**
 * Every state of the kit's wait and error rows (the loading states, K1 to K5), and a failure that takes the screen, by
 * day and by night, for review: each with its label above it. The clock is fixed, so each wait stands where its label says.
 */
@RunWith(RobolectricTestRunner::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], qualifiers = "w412dp-h915dp-xhdpi")
class WaitShotsTest {
    @get:Rule
    val compose = createComposeRule()

    private val now = 1_000_000L

    @Composable
    private fun Page(dark: Boolean, content: @Composable () -> Unit) {
        CompositionLocalProvider(LocalWaitClock provides { now }) {
            AtlasTheme(dark = dark) {
                Box(Modifier.fillMaxSize().background(Atlas.colors.paper).padding(16.dp)) {
                    Column(verticalArrangement = Arrangement.spacedBy(10.dp)) { content() }
                }
            }
        }
    }

    @Composable
    private fun Label(text: String) = Kicker(text)

    @Composable
    private fun Waiting() {
        Label("Under 400 ms: nothing (the line keeps its place)")
        WaitLine("Looking…", since = now - 100)
        Label("Shown")
        WaitLine("Looking…", since = now - 1_000)
        Label("12 s, moving")
        WaitLine("Looking…", since = now - 12_000, movedAt = now - 1_000)
        Label("Stalled 40 s")
        WaitLine("Looking…", since = now - 40_000)
        Label("The screen's own stall words, centred")
        WaitLine("Asking OpenStreetMap", since = now - 75_000, stalledWords = "OpenStreetMap is slow right now", textAlign = TextAlign.Center)
        Label("Needs the person: at once, no count")
        WaitLine("Waiting for Wi-Fi", since = now, needsPerson = true, counts = false)
        Label("Long work with no sign of moving: no stall")
        WaitLine("Building on this phone", since = now - 190_000, stallMs = null, style = Atlas.type.body, colour = Atlas.colors.ink)
        Label("Words of K3 and K5")
        val res = LocalContext.current.resources
        Text("${SizeWords.of(res, 640_000_000)} · ${TimeLeft.words(res, 250)} · ${SizeWords.of(res, 12_400_000, guess = true)}", style = Atlas.type.caption, color = Atlas.colors.inkSoft)
    }

    @Composable
    private fun Failing() {
        Label("Offline, with Try again")
        WaitLine("Looking…", failure = Failure(UnknownHostException("overpass-api.de")), onRetry = {})
        Label("No answer")
        WaitLine("Looking…", failure = Failure(SocketTimeoutException("timeout")), onRetry = {})
        Label("Busy, centred")
        WaitLine("Looking…", failure = Failure(HttpException(504, "https://overpass-api.de/api/interpreter", "Gateway Timeout")), textAlign = TextAlign.Center, onRetry = {})
        Label("No space")
        WaitLine("Downloading", failure = Failure(NoSpaceException(2_000_000_000, 300_000_000)))
        Label("Switched off by the person")
        WaitLine("Looking…", failure = Failure(SwitchedOffException("wikipedia", "en.wikipedia.org")))
        Label("Anything else")
        WaitLine("Looking…", failure = Failure(IllegalStateException("core: shard 3 of 7 refused")), onRetry = {})
    }

    private fun gallery(name: String, dark: Boolean, content: @Composable () -> Unit) {
        compose.setContent { Page(dark) { content() } }
        compose.waitForIdle()
        val f = File(shotsDir, "$name.png")
        compose.onRoot().captureRoboImage(f.absolutePath)
        assertTrue("$f was not written", f.isFile && f.length() > 1000)
    }

    @Test fun waitsByDay() = gallery("kit_waits_day", false) { Waiting() }
    @Test fun waitsByNight() = gallery("kit_waits_night", true) { Waiting() }
    @Test fun failuresByDay() = gallery("kit_failures_day", false) { Failing() }
    @Test fun failuresByNight() = gallery("kit_failures_night", true) { Failing() }

    /** A failure's details opened: the raw text, only there. */
    private fun details(dark: Boolean) {
        compose.setContent {
            Page(dark) {
                Label("Details opened")
                WaitLine("Looking…", failure = Failure(IllegalStateException("core: shard 3 of 7 refused")), onRetry = {})
            }
        }
        compose.onNodeWithText("Details").performClick()
        compose.waitForIdle()
        val f = File(shotsDir, "kit_failure_details_${if (dark) "night" else "day"}.png")
        compose.onRoot().captureRoboImage(f.absolutePath)
        assertTrue("$f was not written", f.isFile && f.length() > 1000)
    }

    @Test fun detailsByDay() = details(false)
    @Test fun detailsByNight() = details(true)

    /** A failure that takes the screen, as eat's says it today ([StateMessage]), with the kind's words and actions. */
    @Composable
    private fun FailingScreen() {
        val res = LocalContext.current.resources
        val f = Failure(UnknownHostException("overpass-api.de"))
        Label("A failure that takes the screen")
        StateMessage(f.kind.symbol, f.kind.words(res), text = f.kind.next(res), tint = Atlas.colors.alert, action = {
            FailureActions(f, onRetry = {}, where = "shots", textAlign = TextAlign.Center)
        })
    }

    @Test fun failureScreenByDay() = gallery("kit_failure_screen_day", false) { FailingScreen() }
    @Test fun failureScreenByNight() = gallery("kit_failure_screen_night", true) { FailingScreen() }
}
