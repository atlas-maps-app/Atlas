package app.atlas

import androidx.sqlite.driver.bundled.BundledSQLiteDriver
import app.atlas.search.PlaceStore
import app.atlas.services.AndroidLocationSource
import app.atlas.testing.TempFiles
import app.atlas.testing.TestNetwork
import app.atlas.testing.testServices
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import mockwebserver3.Dispatcher
import mockwebserver3.MockResponse
import mockwebserver3.MockWebServer
import mockwebserver3.RecordedRequest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.annotation.Config
import java.io.File
import java.net.URLDecoder
import java.util.Collections

/**
 * Every service builds, on its own folders, and the real (non-test) set-up starts without network or permissions; its
 * place stores are attached from `places/`, and one that cannot be opened is listed instead of skipped.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34])
class ServicesTest {
    @Test
    fun everyServiceBuilds() {
        val s = testServices()
        assertNotNull(s.settings)
        assertNotNull(s.keys)
        assertFalse(s.connectivity.online.value)
        assertNotNull(s.http(app.atlas.providers.Overpass.INFO.id))
        assertNotNull(s.localData)
        assertNotNull(s.overpass)
        assertNotNull(s.weather)
        assertNotNull(s.ratings)
        assertEquals(listOf("osm-chargers", "ocm", "ndw", "bnetza"), s.chargers.map { it.id })
        assertNotNull(s.geocoder)
        assertNotNull(s.segments)
        assertNotNull(s.router)
        assertNotNull(s.search)
        assertNotNull(s.places)
        assertTrue(s.voice is app.atlas.ui.go.TtsVoice)
        assertTrue(s.location.isDemo)
        assertEquals(Services.WESTERKERK, s.location.last.value?.location)
        assertTrue(s.regions.regions.value.isEmpty())
        s.reloadRegions()
        assertEquals(1, s.regionsChanged.value)
        s.close()
    }

    @Test
    fun theRealSetUpStartsOffline() = runBlocking<Unit> {
        // Gone when the test JVM exits, as every test's folder is (it was left in the temp folder until 10 November, 6.8
        // MB a run). Not before: the real set-up wires the process's map engine to this folder's pack, and the screen
        // tests after it in this JVM draw their map with that engine (theirs, mapEngine = false, wire none).
        val root = TempFiles.dir("atlas-real")
        val s = Services(RuntimeEnvironment.getApplication(), ServicesConfig(root = root))
        try {
            assertTrue(s.location.source is AndroidLocationSource)
            assertFalse(s.location.permitted.value)
            // The map's and the features' data: the bundled Westerkerk pack, installed on first use, answers offline.
            assertEquals(app.atlas.services.PlaceOrigin.PACK, s.localData.address(Services.WESTERKERK)?.origin)
            assertTrue(root.resolve("maps/amsterdam.atlas").isFile)
            // The saved camera is read once at start; with none saved it is null.
            assertEquals(null, withTimeout(5_000) { s.startCamera.await() })
            s.useDemoLocation(Services.WESTERKERK)
            assertTrue(s.location.isDemo)
            assertEquals(Services.WESTERKERK, s.location.fixes().first().location)
        } finally {
            s.close()
        }
    }

    /** Sets a key of a store's meta table, as another version of Atlas or other category rules would have left it. */
    private fun meta(store: File, key: String, value: String) {
        val c = BundledSQLiteDriver().open(store.absolutePath)
        try { c.prepare("UPDATE meta SET value = '$value' WHERE key = '$key'").use { it.step() } } finally { c.close() }
    }

    @Test
    fun aStoreThatCannotBeOpenedIsListedNotSkipped() = runBlocking {
        val root = TempFiles.dir("atlas-stores")
        val damaged = File(root, "places/damaged.db").apply { parentFile.mkdirs(); writeText("not a database, though it is named as one") }
        val older = File(root, "places/older.db")
        PlaceStore.open(older).close()
        meta(older, "schema", "3")
        val s = Services(RuntimeEnvironment.getApplication(), ServicesConfig(root = root, offline = true, mapEngine = false))
        s.placeStores
        val refused = s.unreadableStores.value
        assertEquals(setOf(damaged, older), refused.keys)
        assertTrue(refused.getValue(older).otherVersion)
        assertFalse(refused.getValue(damaged).otherVersion)
        assertEquals(damaged.length(), refused.getValue(damaged).bytes)
        // one that is gone is no longer listed
        damaged.delete()
        s.reloadRegions()
        withTimeout(5_000) { s.unreadableStores.first { it.keys == setOf(older) } }
        s.close()
    }

    /**
     * The regions' change is told once the stores are synced (the app maintainer, 30 November 2026, batch 8 point 1a):
     * it was told as the sync began on IO, so whoever counted the regions as it was told could find the stores as they
     * were (Ask counts at it, the Map home and Eat rebuild at it). Here the real sync is held at its lock (the lock's
     * field, read by reflection, is the test's one seam) for as long as the test likes: nothing is told while it is
     * held, and the first value a collector sees finds the store the sync attached. Nothing is asked of the value till
     * the sync's thread is blocked at the lock (batch 8 M5: asked at once, before IO had begun the sync, a version that
     * told the change as the sync began passed most runs).
     */
    @Test
    fun theRegionsChangeIsToldOnceTheStoresAreSynced() = runBlocking {
        val root = TempFiles.dir("atlas-told")
        val s = Services(RuntimeEnvironment.getApplication(), ServicesConfig(root = root, offline = true, mapEngine = false))
        try {
            assertEquals("no region yet", 0, s.placeStores.size)
            val told = s.regionsChanged.value
            // the regions' size as a collector finds it at each change told after [told]
            val found = Collections.synchronizedList(ArrayList<Int>())
            val collecting = launch(Dispatchers.Default) { s.regionsChanged.collect { if (it > told) found += s.placeStores.size } }
            // a region's store, as a download leaves it
            val raw = TempFiles.file("golf", ".json").apply {
                writeText("""{"elements":[{"type":"node","id":1,"lat":52.37,"lon":4.88,"tags":{"leisure":"golf_course","name":"Spaarnwoude"}}]}""")
            }
            PlaceStore.open(File(root, "places/golf.db")).use { it.importOverpass(raw, regionName = "Golf") }
            val lock = Services::class.java.getDeclaredField("openStores").apply { isAccessible = true }.get(s)!!
            synchronized(lock) {
                s.reloadRegions()
                val end = System.currentTimeMillis() + 10_000
                while (!syncWaits() && System.currentTimeMillis() < end) Thread.sleep(5)
                assertTrue("the sync waits at its lock", syncWaits())
                assertEquals("not told while the sync waits at its lock", told, s.regionsChanged.value)
            }
            withTimeout(10_000) { s.regionsChanged.first { it > told } }
            withTimeout(10_000) { while (found.isEmpty()) delay(10) }
            assertTrue("the first value a collector sees finds the store: $found", found.first() > 0)
            assertEquals("one change told a reload", told + 1, s.regionsChanged.value)
            collecting.cancel()
        } finally {
            s.close()
        }
    }

    /** Whether a thread is blocked in the stores' sync, waiting for its lock. */
    private fun syncWaits() =
        Thread.getAllStackTraces().any { (t, stack) -> t.state == Thread.State.BLOCKED && stack.any { it.methodName == "syncPlaceStores" } }

    /**
     * The national parks a region keeps once the phone is online are told as a change of the regions (the app
     * maintainer, 1 December 2026, batch 8 M4): nothing was told, so Ask, which plans again only at a change told, went
     * on without them. Against an Overpass of the test's own: the first value a collector sees after the keep finds the
     * parks, by their kind (a store's size is its filing's count, which the keep leaves as it was).
     */
    @Test
    fun theParksKeptAreToldAsAChangeOfTheRegions() = runBlocking<Unit> {
        val root = TempFiles.dir("atlas-parks")
        // a region's store as a download from before its country's parks left it
        val raw = TempFiles.file("golf", ".json").apply {
            writeText("""{"elements":[{"type":"node","id":1,"lat":52.37,"lon":4.88,"tags":{"leisure":"golf_course","name":"Spaarnwoude"}}]}""")
        }
        PlaceStore.open(File(root, "places/golf.db")).use { it.importOverpass(raw, regionName = "Golf") }
        val parks = """{"version":0.6,"elements":[
            {"type":"relation","id":1,"bounds":{"minlat":52.04,"minlon":5.76,"maxlat":52.16,"maxlon":5.90},"tags":{"boundary":"national_park","name":"De Hoge Veluwe"}},
            {"type":"way","id":2,"bounds":{"minlat":53.45,"minlon":6.10,"maxlat":53.51,"maxlon":6.32},"tags":{"boundary":"national_park","name":"Schiermonnikoog"}}
        ]}"""
        val asked = Collections.synchronizedList(ArrayList<String>())
        MockWebServer().use { server ->
            server.dispatcher = object : Dispatcher() {
                override fun dispatch(request: RecordedRequest): MockResponse {
                    asked += URLDecoder.decode(request.body?.utf8().orEmpty(), "UTF-8")
                    return MockResponse.Builder().code(200).body(parks).build()
                }
            }
            server.start()
            val endpoint = server.url("/api/interpreter").toString()
            val s = Services(
                RuntimeEnvironment.getApplication(),
                ServicesConfig(root = root, mapEngine = false, connectivity = TestNetwork(), overpassEndpoints = listOf(endpoint)),
            )
            try {
                val told = s.regionsChanged.value
                // the parks the regions hold as a collector finds them at each change told after [told]
                val found = Collections.synchronizedList(ArrayList<Int>())
                val collecting = launch(Dispatchers.Default) {
                    s.regionsChanged.collect { if (it > told) found += s.placeStores.byTag("boundary", "national_park").size }
                }
                // the store is attached, and its country's parks asked for in the background, the phone being online
                s.placeStores
                withTimeout(10_000) { s.regionsChanged.first { it > told } }
                withTimeout(10_000) { while (found.isEmpty()) delay(10) }
                assertTrue("Overpass was asked for the parks: $asked", asked.any { "national_park" in it })
                assertEquals("the first value a collector sees finds the parks: $found", 2, found.first())
                collecting.cancel()
            } finally {
                s.close()
            }
        }
    }

    @Test
    fun aStoreFiledUnderOtherRulesAnswersAndIsFiledAnewInTheBackground() = runBlocking {
        val root = TempFiles.dir("atlas-stores")
        val store = File(root, "places/golf.db")
        val raw = TempFiles.file("golf", ".json").apply {
            writeText("""{"elements":[{"type":"node","id":1,"lat":52.37,"lon":4.88,"tags":{"leisure":"golf_course","name":"Spaarnwoude"}}]}""")
        }
        PlaceStore.open(store).use { it.importOverpass(raw, regionName = "Golf") }
        meta(store, "filed", "the rules of another day")
        val s = Services(RuntimeEnvironment.getApplication(), ServicesConfig(root = root, offline = true, mapEngine = false))
        assertEquals("Spaarnwoude", s.placeStores.text("Spaarnwoude").single().name())
        withTimeout(10_000) { s.regionsChanged.first { it > 0 } }
        assertTrue(s.unreadableStores.value.isEmpty())
        s.close()
        PlaceStore.open(store, refile = false).use { assertFalse(it.needsRefile) }
    }
}
