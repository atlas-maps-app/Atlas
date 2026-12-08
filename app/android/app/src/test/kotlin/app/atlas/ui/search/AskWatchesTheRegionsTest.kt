package app.atlas.ui.search

import android.os.Looper
import androidx.activity.ComponentActivity
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.v2.createAndroidComposeRule
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.ViewModel
import androidx.lifecycle.ViewModelProvider
import androidx.lifecycle.ViewModelStore
import androidx.lifecycle.viewmodel.compose.viewModel
import app.atlas.Services
import app.atlas.geo.BBox
import app.atlas.geo.LatLon
import app.atlas.nav.BackStackNavigator
import app.atlas.nav.Dest
import app.atlas.nav.ProvideServices
import app.atlas.search.PlaceRecord
import app.atlas.search.PlaceSource
import app.atlas.testing.Fixtures
import app.atlas.testing.testServices
import kotlinx.coroutines.CoroutineDispatcher
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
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
import java.util.Collections
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger
import kotlin.coroutines.CoroutineContext

/**
 * Ask watches the regions on the phone (the app maintainer, 30 November 2026, batch 8 point 1b; 1 December 2026, batch
 * 8 M2, Search's design): at each change told it plans again, at the front or behind another screen, and its first plan
 * is the watch's first value. Batch 7 point 6 counted again only as Ask came back to the front, and the picker Ask's
 * chip opens goes back to Ask as its download begins: the download ended with Ask at the front, and "No region on this
 * phone yet" stayed. Each change here is told as a download's end tells it ([Services.reloadRegions]; the test's stores
 * are given, so it is told at once), and nothing but the change can plan again: the activity's state is the test's
 * alone.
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
     * Ask's view model alone, kept in [models] as the screen keeps it, asking [here] where the phone is, its plans made
     * on [plansOn].
     */
    private fun alone(
        models: ViewModelStore,
        s: Services,
        here: () -> LatLon = { Services.WESTERKERK },
        plansOn: CoroutineDispatcher = Dispatchers.Default,
    ): AskViewModel =
        ViewModelProvider(models, object : ViewModelProvider.Factory {
            @Suppress("UNCHECKED_CAST")
            override fun <T : ViewModel> create(modelClass: Class<T>): T = AskViewModel(s, sentence, here, "en", plansOn) as T
        })[AskViewModel::class.java]

    /** A region's store whose searches throw while [failing], as a store closed under them does, [thrown] times. */
    private class Failing(private val inner: PlaceSource) : PlaceSource by inner {
        val failing = AtomicBoolean(true)
        val thrown = AtomicInteger()

        private fun <T> searched(answer: () -> T): T {
            if (failing.get()) {
                thrown.incrementAndGet()
                throw IllegalStateException("The store is closed")
            }
            return answer()
        }

        override fun inBox(box: BBox, limit: Int): List<PlaceRecord> = searched { inner.inBox(box, limit) }
        override fun byTag(key: String, value: String?, box: BBox?, limit: Int): List<PlaceRecord> = searched { inner.byTag(key, value, box, limit) }
        override fun byCategory(ids: Collection<String>, box: BBox?, limit: Int): List<PlaceRecord> = searched { inner.byCategory(ids, box, limit) }
        override fun byBrand(ids: Collection<String>, box: BBox?, limit: Int): List<PlaceRecord> = searched { inner.byBrand(ids, box, limit) }
        override fun text(text: String, near: LatLon?, box: BBox?, limit: Int): List<PlaceRecord> = searched { inner.text(text, near, box, limit) }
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
        s.placeStores.attach(store)
        s.reloadRegions()
        until("planned with the region") { !model.state.value.noRegion && model.state.value.atRest() }
        assertEquals(Lifecycle.State.RESUMED, compose.activityRule.scenario.state)
        val again = model.state.value
        assertNotSame("the plan made anew", first.plan, again.plan)
        waitFor("Your plan")
        // told again with nothing changed: the plan is made anew all the same, as a change may be one a count does not
        // see (an update with as many places)
        s.reloadRegions()
        until("planned anew") { model.state.value.plan !== again.plan && model.state.value.atRest() }
        assertNotSame("the plan made anew", again.plan, model.state.value.plan)
        assertFalse(model.state.value.noRegion)
        assertEquals("asked on the main thread: ${store.onMain.joinToString("; ")}", 0, store.onMain.size)
        s.close()
    }

    /**
     * A region downloaded with Ask behind another screen is planned with, behind as the app has it (the app maintainer,
     * 1 December 2026, batch 8 M2, reader P's T6): Ask out of the composition, its model kept, as Ask's model is its
     * nav entry's (`AtlasRoot.kt`), so its watch ends only as Ask is closed. The plan at rest is made with the region
     * before the screen comes back, and the screen shows it. Until M2 the test moved the activity to STARTED, which is
     * not how a screen of the app's is behind another.
     */
    @Test
    fun aRegionDownloadedWithAskBehindIsPlannedWith() {
        val s = testServices()
        var shown by mutableStateOf(true)
        compose.setContent {
            ProvideServices(s) {
                if (shown) AskScreen(Dest.Ask(sentence), BackStackNavigator(listOf(Dest.Home())))
                model = viewModel<AskViewModel>(key = "ask") { error("Ask's screen makes it") }
            }
        }
        until("the first plan") { ::model.isInitialized && model.state.value.atRest() }
        assertTrue("no region at first", model.state.value.noRegion)
        waitFor("No region on this phone yet")
        // another screen at the front as the download ends: Ask out of the composition, its model kept
        shown = false
        compose.waitForIdle()
        assertTrue("Ask is behind", compose.onAllNodes(hasText("No region on this phone yet", substring = true, ignoreCase = true)).fetchSemanticsNodes().isEmpty())
        val store = StoreOffTheMainThreadTest.Watched(Fixtures.amsStore)
        s.placeStores.attach(store)
        s.reloadRegions()
        until("planned with the region while behind") { !model.state.value.noRegion && model.state.value.atRest() }
        shown = true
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
     * One plan as Ask opens (the app maintainer, 1 December 2026, batch 8 M2, Search's word): the watch's first value
     * is the first plan, and the model makes none of its own. The model alone, as the screen keeps it; each plan asks
     * once where the phone is. A plan of the model's own that the watch's first value cancels before its block runs
     * asks nowhere, so this cannot see it: [onePlanBegunAsAskOpens] does (7 December 2026, batch 8c, reader A's 2).
     */
    @Test
    fun onePlanAsAskOpens() {
        val s = testServices()
        val asked = AtomicInteger()
        val models = ViewModelStore()
        val m = alone(models, s, here = { asked.incrementAndGet(); Services.WESTERKERK })
        try {
            until("the first plan") { m.state.value.atRest() }
            val first = m.state.value
            shadowOf(Looper.getMainLooper()).idle()
            assertSame("no other plan", first, m.state.value)
            assertEquals("one plan asked where the phone is", 1, asked.get())
        } finally {
            models.clear()
            s.close()
        }
    }

    /**
     * One plan begun as Ask opens (the app maintainer, 7 December 2026, batch 8c, reader A's 2): the watch's first
     * value begins the first plan, and the model begins none of its own. Each plan's block is handed to the dispatcher
     * the model plans on as `run` launches it, before anything can cancel it, so the jobs handed over count every plan
     * begun: one the model began of its own, cancelled by the watch's first value before its block ran, as well.
     */
    @Test
    fun onePlanBegunAsAskOpens() {
        val s = testServices()
        val begun = Collections.synchronizedSet(HashSet<Job>())
        val plansOn = object : CoroutineDispatcher() {
            override fun dispatch(context: CoroutineContext, block: Runnable) {
                context[Job]?.let { begun += it }
                Dispatchers.Default.dispatch(context, block)
            }
        }
        val models = ViewModelStore()
        val m = alone(models, s, plansOn = plansOn)
        try {
            until("the first plan") { m.state.value.atRest() }
            shadowOf(Looper.getMainLooper()).idle()
            assertEquals("one plan begun as Ask opens", 1, begun.size)
        } finally {
            models.clear()
            s.close()
        }
    }

    /**
     * The watch ends with the model (the app maintainer, 7 December 2026, batch 8c, reader A's 3): a watch kept in the
     * app's scope outlives it, and plans on the cleared model at every later change. Here the model is alone and
     * cleared after its first plan: a change told then changes nothing. No wait on time: the change is told at once
     * (the stores are given), and the main thread's queue is run out after it.
     */
    @Test
    fun theWatchEndsWithTheModel() {
        val s = testServices()
        val models = ViewModelStore()
        val m = alone(models, s)
        try {
            until("the first plan") { m.state.value.atRest() }
            val planned = m.state.value
            models.clear()
            val told = s.regionsChanged.value
            s.reloadRegions()
            assertEquals("the change told", told + 1, s.regionsChanged.value)
            shadowOf(Looper.getMainLooper()).idle()
            assertSame("nothing planned on the cleared model", planned, m.state.value)
        } finally {
            models.clear()
            s.close()
        }
    }

    /**
     * A first plan that failed is made again at a change told (the app maintainer, 1 December 2026, batch 8 M2, reader
     * P's C2): with no plan made the watch counted nothing to compare, so the error stayed till the sentence changed.
     * The region's store throws as it is searched till the test lets it be (thrown once, the throw would be the
     * region's read of the places around, which takes it, and the plan would not fail).
     */
    @Test
    fun aFirstPlanThatFailedIsMadeAgainAtAChangeTold() {
        val s = testServices()
        val store = Failing(Fixtures.amsStore)
        s.placeStores.attach(store)
        val models = ViewModelStore()
        val m = alone(models, s)
        try {
            until("the first plan failed") { m.state.value.error != null && !m.state.value.running }
            assertTrue("the store threw", store.thrown.get() > 0)
            store.failing.set(false)
            // told with nothing changed
            s.reloadRegions()
            until("planned at the change told") { m.state.value.atRest() && m.state.value.error == null }
            assertFalse(m.state.value.noRegion)
        } finally {
            models.clear()
            s.close()
        }
    }

    /**
     * A change told while the first plan is being made plans again (the app maintainer, 30 November 2026, batch 8 point
     * 1b; 1 December 2026, M2): the plan in flight, which counted the regions before the change, is cancelled, and the
     * plan at rest is made with the region while the first is still held, where it asks where the phone is, after it
     * counted; let go, the first changes nothing. No wait on time.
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
        val m = alone(models, s, here)
        try {
            assertTrue("the first plan under way", asked.await(20, TimeUnit.SECONDS))
            // the plan in flight
            val first = AskViewModel::class.java.getDeclaredField("job").apply { isAccessible = true }.get(m) as Job
            val store = StoreOffTheMainThreadTest.Watched(Fixtures.amsStore)
            s.placeStores.attach(store)
            s.reloadRegions()
            until("the plan at rest made with the region, the first still held") { m.state.value.atRest() && !m.state.value.noRegion }
            assertTrue("the plan in flight cancelled", first.isCancelled)
            val planned = m.state.value
            letGo.countDown()
            until("the first plan's end") { first.isCompleted }
            assertSame("the plan shown is the one made with the region", planned, m.state.value)
        } finally {
            letGo.countDown()
            models.clear()
            s.close()
        }
    }
}
