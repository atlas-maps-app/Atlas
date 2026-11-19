package app.atlas.services

import androidx.sqlite.driver.bundled.BundledSQLiteDriver
import app.atlas.geo.LatLon
import app.atlas.model.OsmId
import app.atlas.model.OsmType
import app.atlas.model.Place
import app.atlas.search.NationalParks
import app.atlas.search.PlaceStore
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineExceptionHandler
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.asCoroutineDispatcher
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File
import java.io.IOException
import java.nio.file.Files
import java.util.Collections
import java.util.concurrent.CountDownLatch
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicInteger

/**
 * A region's store looked after through itself alone (the app maintainer, 19 November, B1 and B2): filed anew where
 * due, then its country's parks once online, then the regions' version bumped; a job that ends with its store, and
 * nothing of it that reaches the scope's handler. Under Robolectric as the app's other store tests are: SQLite's native
 * library is loaded once a JVM, in the sandbox's class loader.
 */
@org.junit.runner.RunWith(org.robolectric.RobolectricTestRunner::class)
class StoreCareTest {
    /** The meta key a store's filing rules are kept under (search's StoreRefile.FILED, internal to search). */
    private val FILED = "filed"
    private val dir: File = Files.createTempDirectory("atlas-care").toFile()
    private val reached: MutableList<Throwable> = Collections.synchronizedList(ArrayList())
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO + CoroutineExceptionHandler { _, e -> reached += e })
    private val changed = AtomicInteger()
    private val keeps = AtomicInteger()

    @After
    fun tearDown() {
        scope.cancel()
        dir.deleteRecursively()
    }

    private fun store(name: String, meta: Map<String, String> = emptyMap()): PlaceStore {
        val f = File(dir, "$name.db")
        PlaceStore.open(f).use { s ->
            s.importPlaces((1L..3L).map { i -> Place(OsmId(OsmType.NODE, i), LatLon(52.37 + i * 1e-4, 4.88), mapOf("amenity" to "cafe", "name" to "C$i")) }, regionName = name)
        }
        if (meta.isNotEmpty()) {
            val c = BundledSQLiteDriver().open(f.absolutePath)
            try {
                for ((k, v) in meta) c.prepare("INSERT OR REPLACE INTO meta(key, value) VALUES ('$k', '$v')").use { it.step() }
            } finally {
                c.close()
            }
        }
        return PlaceStore.open(f, refile = false)
    }

    private fun care(online: MutableStateFlow<Boolean> = MutableStateFlow(true), keep: (suspend (LatLon, PlaceStore) -> Int)?, io: kotlinx.coroutines.CoroutineDispatcher = Dispatchers.IO) =
        StoreCare(scope, online, keep, { changed.incrementAndGet() }, io)

    private fun waitFor(what: String, check: () -> Boolean) = runBlocking {
        withTimeout(5_000) { while (!check()) delay(10) }
        assertTrue(what, check())
    }

    /** Until [s]'s job has ended (it removes itself when it completes): what it did is then all it does. */
    private fun ended(c: StoreCare, s: PlaceStore) = waitFor("the job ended") { !c.has(s) }

    /** An Error of the test's own, as a keep may throw one (a linkage error, an assertion of a library). */
    private class TestsOwnError : Error("the test's own")

    @Test
    fun aStoreWithoutParksAsksOnceThroughTheStoreGivenAndTheVersionFollows() {
        val s = store("a")
        var given: PlaceStore? = null
        val c = care(keep = { _, st -> given = st; keeps.incrementAndGet(); 1 })
        c.start(s)
        ended(c, s)
        assertEquals(1, changed.get())
        assertEquals(1, keeps.get())
        assertTrue(given === s)
        assertTrue(reached.isEmpty())
        s.close()
    }

    @Test
    fun aFailedKeepLeavesTheStoreAnsweringBumpsNothingAndIsNotTriedAgain() {
        val s = store("b")
        val c = care(keep = { _, _ -> keeps.incrementAndGet(); throw IOException("Overpass down") })
        c.start(s)
        ended(c, s)
        assertEquals(1, keeps.get())
        assertEquals(0, changed.get())
        assertEquals(3, s.size)
        assertTrue(reached.isEmpty())
        s.close()
    }

    @Test
    fun aStoreWithItsMarkAsksNothing() {
        val s = store("c", mapOf(NationalParks.KEPT to "2026-01-01T00:00:00Z"))
        val c = care(keep = { _, _ -> keeps.incrementAndGet() })
        c.start(s)
        // no job at all, not a slow one
        assertFalse(c.has(s))
        assertEquals(0, keeps.get())
        assertEquals(0, changed.get())
        s.close()
    }

    @Test
    fun aStoreClosedWhileItsJobWaitsToBeOnlineEndsIt() {
        val s = store("d")
        val online = MutableStateFlow(false)
        val c = care(online, keep = { _, _ -> keeps.incrementAndGet() })
        // its bounds read, so a job left running would reach the keep with them
        assertTrue(s.bounds != null)
        c.start(s)
        assertTrue(c.has(s))
        c.stop(s)
        s.close()
        online.value = true
        ended(c, s)
        assertEquals(0, keeps.get())
        assertEquals(0, changed.get())
        assertTrue(reached.toString(), reached.isEmpty())
    }

    @Test
    fun aStoreClosedWhileItsParksAreAskedForWritesNothing() {
        val s = store("e")
        val entered = CompletableDeferred<Unit>()
        val release = CompletableDeferred<Unit>()
        var wrote = false
        val c = care(keep = { _, _ -> entered.complete(Unit); release.await(); wrote = true; 1 })
        c.start(s)
        runBlocking { withTimeout(5_000) { entered.await() } }
        c.stop(s)
        s.close()
        release.complete(Unit)
        ended(c, s)
        assertFalse(wrote)
        assertEquals(0, changed.get())
        assertTrue(reached.toString(), reached.isEmpty())
    }

    @Test
    fun aStoreClosedBeforeItsFilingAnewRunsIsNeitherFiledNorAsked() {
        val s = store("f", mapOf(FILED to "other rules"))
        assertTrue(s.needsRefile)
        // the job's one thread held, so the store is closed before its job begins
        val pool = Executors.newSingleThreadExecutor()
        val held = CountDownLatch(1)
        pool.execute { held.await() }
        val c = care(keep = { _, _ -> keeps.incrementAndGet() }, io = pool.asCoroutineDispatcher())
        c.start(s)
        c.stop(s)
        s.close()
        held.countDown()
        ended(c, s)
        pool.shutdown()
        assertTrue(pool.awaitTermination(5, java.util.concurrent.TimeUnit.SECONDS))
        assertEquals(0, keeps.get())
        assertEquals(0, changed.get())
        assertTrue(reached.toString(), reached.isEmpty())
        PlaceStore.open(s.file!!, refile = false).use { assertTrue("not filed anew", it.needsRefile) }
    }

    @Test
    fun theFilingAnewComesBeforeTheParksAndNeverBesideThem() {
        val s = store("g", mapOf(FILED to "other rules"))
        val seen = ArrayList<String>()
        care(keep = { _, st -> seen += "parks after ${changed.get()} bump(s), refile due ${st.needsRefile}"; 1 }).start(s)
        waitFor("both done") { changed.get() == 2 }
        assertEquals(listOf("parks after 1 bump(s), refile due false"), seen)
        assertFalse(s.needsRefile)
        s.close()
    }

    /** S5: [StoreCare.stop] alone, the store left open, ends the job: no parks asked, nothing filed anew. */
    @Test
    fun aStoppedJobDoesNothingThoughItsStoreIsOpen() {
        val s = store("h", mapOf(FILED to "other rules"))
        assertTrue(s.bounds != null)
        val pool = Executors.newSingleThreadExecutor()
        val held = CountDownLatch(1)
        pool.execute { held.await() }
        val c = care(keep = { _, _ -> keeps.incrementAndGet() }, io = pool.asCoroutineDispatcher())
        c.start(s)
        c.stop(s)
        held.countDown()
        ended(c, s)
        pool.shutdown()
        assertTrue(pool.awaitTermination(5, java.util.concurrent.TimeUnit.SECONDS))
        assertEquals(0, keeps.get())
        assertEquals(0, changed.get())
        assertTrue("not filed anew", s.needsRefile)
        s.close()
    }

    /** S5: a store due its filing anew and its parks, the phone offline: filed anew now, the parks wait. */
    @Test
    fun theFilingAnewDoesNotWaitForTheNetwork() {
        val s = store("i", mapOf(FILED to "other rules"))
        val online = MutableStateFlow(false)
        val c = care(online, keep = { _, _ -> keeps.incrementAndGet() })
        c.start(s)
        waitFor("filed anew offline") { changed.get() == 1 }
        assertFalse(s.needsRefile)
        assertEquals(0, keeps.get())
        assertTrue(c.has(s))
        online.value = true
        ended(c, s)
        assertEquals(1, keeps.get())
        s.close()
    }

    /** S3: a keep that throws an Error ends the job quietly: nothing reaches the scope's handler, nothing is bumped. */
    @Test
    fun aKeepsErrorReachesNoHandler() {
        val s = store("j")
        val c = care(keep = { _, _ -> keeps.incrementAndGet(); throw TestsOwnError() })
        c.start(s)
        ended(c, s)
        assertEquals(1, keeps.get())
        assertEquals(0, changed.get())
        assertTrue(reached.toString(), reached.isEmpty())
        assertEquals(3, s.size)
        s.close()
    }

    /** S6: the parks bump the version only where one was written: none found, nothing to build again. */
    @Test
    fun noParkWrittenBumpsNothing() {
        val s = store("k")
        val c = care(keep = { _, _ -> keeps.incrementAndGet(); 0 })
        c.start(s)
        ended(c, s)
        assertEquals(1, keeps.get())
        assertEquals(0, changed.get())
        s.close()
    }
}
