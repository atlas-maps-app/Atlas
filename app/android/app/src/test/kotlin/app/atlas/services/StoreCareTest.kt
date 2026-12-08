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

    /** Until a job [StoreCare.stop] cancelled has ended: it is out of the map at once, so it is waited for itself (round 1d, 4). */
    private fun ended(job: kotlinx.coroutines.Job?) {
        assertTrue("a job was stopped", job != null)
        runBlocking { withTimeout(5_000) { job!!.join() } }
        assertTrue(job!!.isCompleted)
    }

    /** The warnings StoreCare wrote to the log. */
    private fun warnings() = org.robolectric.shadows.ShadowLog.getLogsForTag("StoreCare").filter { it.type == android.util.Log.WARN }.map { it.msg }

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
        val job = c.stop(s)
        s.close()
        online.value = true
        ended(job)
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
        val job = c.stop(s)
        s.close()
        release.complete(Unit)
        ended(job)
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
        val job = c.stop(s)
        s.close()
        held.countDown()
        ended(job)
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
        val job = c.stop(s)
        held.countDown()
        ended(job)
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
    /**
     * A refile that throws leaves the parks their turn, and both failures are logged with the store's file (the app
     * maintainer, 23 November, round 1d's point 2: one catch round both skipped the parks, and said so nowhere).
     */
    @Test
    fun aRefileThatThrowsLeavesTheParksTheirTurnAndEachFailureIsLogged() {
        val s = store("m", mapOf(FILED to "other rules"))
        s.close()
        // the dictionary loses the key "name", which every place's tags hold: the refile cannot read them
        val c0 = BundledSQLiteDriver().open(s.file!!.absolutePath)
        try { c0.prepare("DELETE FROM tagkey WHERE k = 'name'").use { it.step() } } finally { c0.close() }
        val broken = PlaceStore.open(s.file!!, refile = false)
        assertTrue(broken.needsRefile)
        var given: PlaceStore? = null
        val c = care(keep = { _, st -> given = st; keeps.incrementAndGet(); throw IOException("Overpass down") })
        c.start(broken)
        ended(c, broken)
        assertEquals("the parks were asked", 1, keeps.get())
        assertTrue(given === broken)
        assertTrue(reached.toString(), reached.isEmpty())
        val logged = warnings()
        assertEquals(logged.toString(), 2, logged.size)
        assertTrue(logged[0], logged[0].startsWith("filing anew of ${broken.file}: java.lang.IllegalStateException: tag key "))
        assertTrue(logged[0], logged[0].endsWith(" is not in the dictionary"))
        assertEquals("national parks of ${broken.file}: java.io.IOException: Overpass down", logged[1])
        broken.close()
    }

    /**
     * A refile that throws leaves the parks their turn, and a real keep through the store given writes the parks and
     * the store's mark (round 1e's point 6: round 1d's test above kept with a fake that threw, so no mark could be
     * written). Overpass is a local server's.
     */
    @Test
    fun aRefileThatThrowsLeavesTheParksTheirTurnAndTheStoreGetsItsMark() {
        val s = store("p", mapOf(FILED to "other rules"))
        s.close()
        val c0 = BundledSQLiteDriver().open(s.file!!.absolutePath)
        try { c0.prepare("DELETE FROM tagkey WHERE k = 'name'").use { it.step() } } finally { c0.close() }
        val broken = PlaceStore.open(s.file!!, refile = false)
        assertTrue(broken.needsRefile)
        mockwebserver3.MockWebServer().use { server ->
            server.dispatcher = object : mockwebserver3.Dispatcher() {
                override fun dispatch(request: mockwebserver3.RecordedRequest) =
                    mockwebserver3.MockResponse.Builder().addHeader("Content-Type", "application/json").body(PARK).build()
            }
            server.start()
            val parks = NationalParks(app.atlas.providers.Overpass(app.atlas.providers.Http(), listOf(server.url("/api/interpreter").toString())))
            val c = care(keep = { at, st -> keeps.incrementAndGet(); parks.keep(at, st) })
            c.start(broken)
            ended(c, broken)
        }
        assertEquals("the parks were asked", 1, keeps.get())
        assertTrue("the store's mark", broken.meta(NationalParks.KEPT) != null)
        assertTrue("the park kept", broken.get(OsmId(OsmType.RELATION, 900)) != null)
        assertEquals("the parks' version bump", 1, changed.get())
        assertTrue(reached.toString(), reached.isEmpty())
        val logged = warnings()
        assertEquals(logged.toString(), 1, logged.size)
        assertTrue(logged[0], logged[0].startsWith("filing anew of ${broken.file}: "))
        broken.close()
    }

    /**
     * A stop while the parks wait for the network ends the job and writes nothing to the log: the cancellation is no
     * failure of a step (round 1e's point 6; the reader S1's 2a, which caught it as one, passed every test). It ends
     * within [ended]'s wait; how soon is not measured.
     */
    @Test
    fun aStopWhileTheParksWaitEndsTheJobAndSaysNothing() {
        val s = store("q")
        val online = MutableStateFlow(false)
        val c = care(online, keep = { _, _ -> keeps.incrementAndGet() })
        c.start(s)
        waitFor("the parks wait for the network") { online.subscriptionCount.value == 1 }
        ended(c.stop(s))
        assertEquals(emptyList<String>(), warnings())
        assertEquals(0, keeps.get())
        assertTrue(reached.toString(), reached.isEmpty())
        s.close()
    }

    /**
     * A stop while the store is being filed anew says nothing either (round 1e's C7): the refile cannot be cancelled,
     * runs on into the store closed after the stop, and fails there; that failure is the stop's, not the step's. The
     * refile is held at the store's own lock (reached here from outside `:search`), so the stop and the close come while
     * it is under way.
     */
    @Test
    fun aStopWhileTheStoreIsFiledAnewEndsTheJobAndSaysNothing() {
        val s = store("r", mapOf(FILED to "other rules"))
        val lock = PlaceStore::class.java.getDeclaredField("lock").apply { isAccessible = true }.get(s) as java.util.concurrent.locks.ReentrantLock
        val c = care(keep = { _, _ -> keeps.incrementAndGet() })
        lock.lock()
        val job = try {
            c.start(s)
            waitFor("the filing anew waits for the store") { lock.hasQueuedThreads() }
            c.stop(s).also { s.close() }
        } finally {
            lock.unlock()
        }
        ended(job)
        assertEquals(emptyList<String>(), warnings())
        assertEquals(0, keeps.get())
        assertEquals(0, changed.get())
        assertTrue(reached.toString(), reached.isEmpty())
        PlaceStore.open(s.file!!, refile = false).use { assertTrue("not filed anew", it.needsRefile) }
    }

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

    private companion object {
        /** Overpass's answer: one national park, a relation with its box (ServicesTest's). */
        const val PARK = """{"elements":[{"type":"relation","id":900,"bounds":{"minlat":52.36,"minlon":4.50,"maxlat":52.44,"maxlon":4.60},
            "tags":{"boundary":"national_park","name":"Zuid-Kennemerland","protect_class":"2"}}]}"""
    }
}
