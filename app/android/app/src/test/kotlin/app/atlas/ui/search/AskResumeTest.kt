package app.atlas.ui.search

import android.os.Looper
import androidx.activity.ComponentActivity
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.v2.createAndroidComposeRule
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.viewmodel.compose.viewModel
import app.atlas.nav.BackStackNavigator
import app.atlas.nav.Dest
import app.atlas.nav.ProvideServices
import app.atlas.testing.Fixtures
import app.atlas.testing.testServices
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNotSame
import org.junit.Assert.assertSame
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config
import java.time.Duration

/**
 * Ask plans again as it comes back to the front with other regions on the phone (the app maintainer, 23 November 2026,
 * batch 7 point 6): since B10 counted the regions with the plan, "No region on this phone yet" stayed after the
 * download Ask's own chip leads to, till the sentence changed; before B10 the message went at the next recomposition,
 * and the plan made over no region showed. The view model keeps the count it planned with and counts again at each
 * resume, off the main thread.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34])
class AskResumeTest {
    @get:Rule
    val compose = createAndroidComposeRule<ComponentActivity>()

    private val sentence = "a pub with a terrace, then dinner"

    /** Ask's view model, the screen's own, by its key. */
    private lateinit var model: AskViewModel

    private fun waitFor(text: String) =
        compose.waitUntil(20_000) { compose.onAllNodes(hasText(text, substring = true, ignoreCase = true)).fetchSemanticsNodes().isNotEmpty() }

    /** Runs the main thread's queue until [done], at most 20 s (a count's answer comes back through that queue). */
    private fun until(done: () -> Boolean) {
        val end = System.currentTimeMillis() + 20_000
        while (!done() && System.currentTimeMillis() < end) {
            shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(50))
            Thread.sleep(20)
        }
        assertTrue("timed out", done())
    }

    @Test
    fun backAtTheFrontWithARegionAskPlansAgain() {
        val s = testServices()
        compose.setContent {
            ProvideServices(s) {
                AskScreen(Dest.Ask(sentence), BackStackNavigator(listOf(Dest.Home())))
                model = viewModel<AskViewModel>(key = "ask") { error("Ask's screen makes it") }
            }
        }
        waitFor("No region on this phone yet")
        compose.waitForIdle()
        val first = model.state.value
        assertTrue(first.noRegion)
        assertNotNull(first.plan)
        // a region downloaded while another screen is in front, as Ask's own chip leads to, and back
        compose.activityRule.scenario.moveToState(Lifecycle.State.STARTED)
        val store = StoreOffTheMainThreadTest.Watched(Fixtures.amsStore)
        s.placeStores.attach(store)
        compose.activityRule.scenario.moveToState(Lifecycle.State.RESUMED)
        waitFor("Your plan")
        compose.waitForIdle()
        val again = model.state.value
        assertFalse(again.noRegion)
        assertNotSame("the plan made anew", first.plan, again.plan)
        // at the front again with nothing changed: counted, and nothing planned
        val counting = model.resumed()
        assertNotNull("counted", counting)
        until { counting!!.isCompleted }
        compose.waitForIdle()
        assertSame("nothing planned", again.plan, model.state.value.plan)
        assertFalse(model.state.value.running)
        assertEquals("asked on the main thread: ${store.onMain.joinToString("; ")}", 0, store.onMain.size)
        s.close()
    }
}
