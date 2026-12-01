package app.atlas.ui.search

import android.os.Looper
import androidx.activity.ComponentActivity
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.v2.createAndroidComposeRule
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.ViewModel
import androidx.lifecycle.ViewModelProvider
import androidx.lifecycle.ViewModelStore
import androidx.lifecycle.viewmodel.compose.viewModel
import app.atlas.Services
import app.atlas.nav.BackStackNavigator
import app.atlas.nav.Dest
import app.atlas.nav.ProvideServices
import app.atlas.search.PlaceSource
import app.atlas.testing.Fixtures
import app.atlas.testing.testServices
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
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
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean

/**
 * Ask watches the regions on the phone (the app maintainer, 30 November 2026, batch 8 point 1b): told they changed, it
 * plans again where they hold another count than the plan shown was made with, at the front or behind another screen.
 * Batch 7 point 6 counted again only as Ask came back to the front, and the picker Ask's chip opens goes back to Ask as
 * its download begins: the download ended with Ask at the front, and "No region on this phone yet" stayed. Each change
 * here is told as a download's end tells it ([Services.reloadRegions]; the test's stores are given, so it is told at
 * once), and nothing but the change can plan again: the activity's state is the test's alone.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34])
class AskWatchesTheRegionsTest {
    @get:Rule
    val compose = createAndroidComposeRule<ComponentActivity>()

    private val sentence = "a pub with a terrace, then dinner"

    /** Ask's view model, the screen's own, by its key. */
    private lateinit var model: AskViewModel

    private fun waitFor(text: String) =
        compose.waitUntil(20_000) { compose.onAllNodes(hasText(text, substring = true, ignoreCase = true)).fetchSemanticsNodes().isNotEmpty() }

    /** Runs the main thread's queue until [done], at most 20 s: a count's answer and a plan's come back through it. */
    private fun until(what: String, done: () -> Boolean) {
        val end = System.currentTimeMillis() + 20_000
        while (!done() && System.currentTimeMillis() < end) {
            shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(50))
            Thread.sleep(20)
        }
        assertTrue("timed out: $what", done())
    }

    /** A plan shown, and none under way. */
    private fun AskState.atRest() = !running && plan != null

    /**
     * A region's store whose size, once [armed], is held when Ask counts the regions (a read from `AskScreen.kt`) till
     * [letGo], and which says when that count has begun and when it has answered.
     */
    private class Held(private val inner: PlaceSource) : PlaceSource by inner {
        val armed = AtomicBoolean(false)
        val counting = CountDownLatch(1)
        val letGo = CountDownLatch(1)
        val counted = CountDownLatch(1)

        override val size: Int
            get() {
                if (Throwable().stackTrace.none { it.fileName == "AskScreen.kt" } || !armed.compareAndSet(true, false)) return inner.size
                counting.countDown()
                letGo.await(20, TimeUnit.SECONDS)
                return inner.size.also { counted.countDown() }
            }
    }

    /** Ask on the screen over [s], its first plan shown. */
    private fun open(s: Services): AskState {
        compose.setContent {
            ProvideServices(s) {
                AskScreen(Dest.Ask(sentence), BackStackNavigator(listOf(Dest.Home())))
                model = viewModel<AskViewModel>(key = "ask") { error("Ask's screen makes it") }
            }
        }
        until("the first plan") { ::model.isInitialized && model.state.value.atRest() }
        return model.state.value
    }

    @Test
    fun aRegionDownloadedWithAskAtTheFrontIsPlannedWith() {
        val s = testServices()
        val first = open(s)
        assertTrue("no region at first", first.noRegion)
        waitFor("No region on this phone yet")
        // the download Ask's chip leads to ends with Ask at the front: RESUMED throughout
        val store = StoreOffTheMainThreadTest.Watched(Fixtures.amsStore)
        val held = Held(store)
        s.placeStores.attach(held)
        s.reloadRegions()
        until("planned with the region") { !model.state.value.noRegion && model.state.value.atRest() }
        assertEquals(Lifecycle.State.RESUMED, compose.activityRule.scenario.state)
        val again = model.state.value
        assertNotSame("the plan made anew", first.plan, again.plan)
        waitFor("Your plan")
        // told again with nothing changed: Ask counts, held till the test has seen its count begin, and plans nothing
        held.armed.set(true)
        s.reloadRegions()
        until("Ask counts the change told") { held.counting.count == 0L }
        held.letGo.countDown()
        until("its count answered") { held.counted.count == 0L }
        // the count's answer comes back through the main thread's queue, where Ask plans or not
        repeat(5) {
            shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(50))
            Thread.sleep(20)
        }
        assertSame("nothing planned", again.plan, model.state.value.plan)
        assertFalse(model.state.value.running)
        assertEquals("asked on the main thread: ${store.onMain.joinToString("; ")}", 0, store.onMain.size)
        s.close()
    }

    @Test
    fun aRegionDownloadedWithAskBehindIsPlannedWith() {
        val s = testServices()
        val first = open(s)
        assertTrue("no region at first", first.noRegion)
        // another screen at the front as the download ends: Ask STARTED, not RESUMED
        compose.activityRule.scenario.moveToState(Lifecycle.State.STARTED)
        val store = StoreOffTheMainThreadTest.Watched(Fixtures.amsStore)
        s.placeStores.attach(store)
        s.reloadRegions()
        until("planned with the region while behind") { !model.state.value.noRegion && model.state.value.atRest() }
        assertEquals(Lifecycle.State.STARTED, compose.activityRule.scenario.state)
        compose.activityRule.scenario.moveToState(Lifecycle.State.RESUMED)
        waitFor("Your plan")
        assertEquals("asked on the main thread: ${store.onMain.joinToString("; ")}", 0, store.onMain.size)
        s.close()
    }

    @Test
    fun aRegionDeletedIsSaid() {
        val s = testServices()
        val store = StoreOffTheMainThreadTest.Watched(Fixtures.amsStore)
        s.placeStores.attach(store)
        val first = open(s)
        assertFalse("planned with the region", first.noRegion)
        // the region deleted, Ask at the front
        s.placeStores.detach(store)
        s.reloadRegions()
        until("planned with no region") { model.state.value.noRegion && model.state.value.atRest() }
        waitFor("No region on this phone yet")
        s.close()
    }

    /**
     * A change told while the first plan is being made is not lost: that plan counted the regions before the change,
     * and is held, after it counted, where it asks where the phone is; the plan shown at rest is made with the region.
     */
    @Test
    fun aChangeToldWhileThePlanIsMadeIsPlannedWith() {
        val s = testServices()
        val asked = CountDownLatch(1)
        val letGo = CountDownLatch(1)
        val here = {
            if (asked.count > 0L) {
                asked.countDown()
                letGo.await(20, TimeUnit.SECONDS)
            }
            Services.WESTERKERK
        }
        val models = ViewModelStore()
        val m = ViewModelProvider(models, object : ViewModelProvider.Factory {
            @Suppress("UNCHECKED_CAST")
            override fun <T : ViewModel> create(modelClass: Class<T>): T = AskViewModel(s, sentence, here, "en") as T
        })[AskViewModel::class.java]
        try {
            assertTrue("the first plan under way", asked.await(20, TimeUnit.SECONDS))
            val store = StoreOffTheMainThreadTest.Watched(Fixtures.amsStore)
            s.placeStores.attach(store)
            s.reloadRegions()
            letGo.countDown()
            until("the plan at rest made with the region") { m.state.value.atRest() && !m.state.value.noRegion }
        } finally {
            letGo.countDown()
            models.clear()
            s.close()
        }
    }
}
