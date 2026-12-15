package app.atlas

import androidx.sqlite.driver.bundled.BundledSQLiteDriver
import app.atlas.geo.LatLon
import app.atlas.model.OsmId
import app.atlas.model.OsmType
import app.atlas.model.Place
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
     * A region's file of no bytes (a move cut short) is listed as unreadable, not attached as a store of no places, and
     * left as it was (the reviewer, 18 November, finding 6: it was taken as a store, and never offered again).
     */
    @Test
    fun aRegionsFileOfNoBytesIsListedUnreadable() = runBlocking {
        val root = TempFiles.dir("atlas-stores")
        val cut = File(root, "places/cut.db").apply { parentFile.mkdirs(); writeBytes(ByteArray(0)) }
        val s = Services(RuntimeEnvironment.getApplication(), ServicesConfig(root = root, offline = true, mapEngine = false))
        s.placeStores
        val refused = s.unreadableStores.value
        assertEquals(setOf(cut), refused.keys)
        assertFalse(refused.getValue(cut).otherVersion)
        assertEquals(0L, cut.length())
        s.close()
    }

    /**
     * The regions' change is told once the stores are synced (the app maintainer, 30 November 2026, batch 8 point 1a):
     * it was told as the sync began on IO, so whoever counted the regions as it was told could find the stores as they
     * were (Ask counts at it, the Map home and Eat rebuild at it). Here the real sync is held at its lock (the lock's
     * field, read by reflection, is the test's one seam) for as long as the test likes: nothing is told while it is
     * held, and the first value a collector sees finds the store the sync attached. Nothing is asked of the value till
     * the sync's thread is blocked at the lock (batch 8 M5: asked at once, before IO had begun the sync, a version that
     * told the change as the sync began passed most runs). The collector reads the regions as the change is told, in
     * the thread that tells it (Unconfined): a change told in the sync before the store is attached finds none, every
     * run (batch 8c, reader A's 6: read on Default, it found none only where the attach was slower than its waking).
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
            val collecting = launch(Dispatchers.Unconfined) { s.regionsChanged.collect { if (it > told) found += s.placeStores.size } }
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
     * parks, by their kind (a store's size is its filing's count, which the keep leaves as it was). The collector reads
     * them as the change is told, in the thread that tells it (Unconfined): a change told before the keep finds none,
     * every run (batch 8c, reader A's 7: read on Default, only the mock's round trip made it so). It does not hold that
     * a keep that kept nothing, or failed, tells nothing: no wait on the keep's end can see it (it costs a plan more).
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
                val collecting = launch(Dispatchers.Unconfined) {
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

    private fun cafe(id: Long, name: String) = Place(OsmId(OsmType.NODE, id), LatLon(52.37 + id * 1e-5, 4.88), mapOf("amenity" to "cafe", "name" to name))

    /** A region's places as a pack brings them: written elsewhere and closed as the packer closes them (no log beside). */
    private fun pack(file: File, ids: LongRange, name: String): File {
        PlaceStore.open(file).use { it.importPlaces(ids.map { i -> cafe(i, "$name $i") }, regionName = name) }
        val c = BundledSQLiteDriver().open(file.absolutePath)
        try { c.prepare("PRAGMA journal_mode=DELETE").use { it.step() } } finally { c.close() }
        return file
    }

    private fun quickCheck(file: File): String {
        val c = BundledSQLiteDriver().open(file.absolutePath)
        try { return c.prepare("PRAGMA quick_check").use { if (it.step()) it.getText(0) else "?" } } finally { c.close() }
    }

    /**
     * An update writes a region's new places over the path of the store Atlas holds open (PackDownloader.replace, and
     * RegionEngine for an import). Once the regions are looked at again, search answers from the new file, not the old
     * one it held, unlinked, until Atlas started again (the reviewer, 18 November, finding 2).
     */
    @Test
    fun aRegionsPlacesRenamedOverItsOpenStoreAreAnsweredFromTheNewFile() = runBlocking {
        val root = TempFiles.dir("atlas-stores")
        val target = pack(File(root, "places/region.db").apply { parentFile.mkdirs() }, 1L..3L, "Old")
        val s = Services(RuntimeEnvironment.getApplication(), ServicesConfig(root = root, offline = true, mapEngine = false))
        assertNotNull(s.placeStores.get(OsmId(OsmType.NODE, 1)))
        val next = pack(File(root, "region.db.part"), 101L..500L, "New")
        assertTrue(next.renameTo(target))
        s.reloadRegions()
        withTimeout(5_000) { while (s.placeStores.get(OsmId(OsmType.NODE, 101)) == null) kotlinx.coroutines.delay(20) }
        assertEquals(null, s.placeStores.get(OsmId(OsmType.NODE, 1)))
        assertEquals(400, s.placeStores.size)
        s.close()
        assertEquals("ok", quickCheck(target))
    }

    /**
     * Atlas's own update of a region's places goes through [Services.replacingPlaceStore]: the store on the path is closed
     * and its log removed before the new file takes the path, and the new file is attached at once. The old store's log
     * can then never be read into the new file, however the process ends.
     */
    @Test
    fun anUpdateClosesTheStoreAndItsLogBeforeTheNewFileTakesItsPath() = runBlocking {
        val root = TempFiles.dir("atlas-stores")
        val target = pack(File(root, "places/region.db").apply { parentFile.mkdirs() }, 1L..3L, "Old")
        val s = Services(RuntimeEnvironment.getApplication(), ServicesConfig(root = root, offline = true, mapEngine = false))
        assertNotNull(s.placeStores.get(OsmId(OsmType.NODE, 1)))
        val next = pack(File(root, "region.db.part"), 101L..500L, "New")
        var seen = ""
        s.replacingPlaceStore(target) {
            seen = "wal=${File(target.path + "-wal").exists()} shm=${File(target.path + "-shm").exists()} attached=${s.placeStores.stores.size}"
            assertTrue(next.renameTo(target))
        }
        assertEquals("wal=false shm=false attached=0", seen)
        // attached at once, with no reload asked for
        assertNotNull(s.placeStores.get(OsmId(OsmType.NODE, 101)))
        assertEquals(null, s.placeStores.get(OsmId(OsmType.NODE, 1)))
        assertEquals(400, s.placeStores.size)
        s.close()
        assertEquals("ok", quickCheck(target))
        PlaceStore.open(target, refile = false).use { assertEquals(400, it.size) }
    }

    /**
     * The log beside a file Atlas could not open as a store (a killed process's, of the file that was there before) is
     * removed before the hand's move: the new file holds its own rows alone (the app maintainer, 19 November, B5's R1).
     * Without the removal SQLite reads the old log's frames into the new file at its first open.
     */
    @Test
    fun aLogBesideAFileThatIsNoStoreIsGoneBeforeTheNewFileTakesItsPath() = runBlocking {
        val root = TempFiles.dir("atlas-stores")
        val target = File(root, "places/region.db").apply { parentFile.mkdirs() }
        // a log with frames, as a process killed while it wrote leaves it
        val old = pack(File(root, "old.db"), 1L..3L, "Old")
        val log = BundledSQLiteDriver().open(old.absolutePath).let { c ->
            try {
                for (sql in listOf("PRAGMA journal_mode=WAL", "PRAGMA wal_autocheckpoint=0", "INSERT OR REPLACE INTO meta(key, value) VALUES ('x', 'y')")) c.prepare(sql).use { it.step() }
                listOf("-wal", "-shm").associateWith { File(old.path + it).readBytes() }
            } finally {
                c.close()
            }
        }
        assertTrue(log.getValue("-wal").size > 32)
        target.writeText("what a killed process left: no store")
        for ((suffix, bytes) in log) File(target.path + suffix).writeBytes(bytes)
        val s = Services(RuntimeEnvironment.getApplication(), ServicesConfig(root = root, offline = true, mapEngine = false))
        assertEquals(0, s.placeStores.size)
        assertEquals(setOf(target), s.unreadableStores.value.keys)
        assertTrue("the log is still beside it when the hand comes", File(target.path + "-wal").length() > 32)
        val next = pack(File(root, "region.db.part"), 101L..500L, "New")
        s.replacingPlaceStore(target) { assertTrue(next.renameTo(target)) }
        assertTrue(s.unreadableStores.value.toString(), s.unreadableStores.value.isEmpty())
        assertEquals(400, s.placeStores.size)
        assertNotNull(s.placeStores.get(OsmId(OsmType.NODE, 101)))
        s.close()
        assertEquals("ok", quickCheck(target))
        PlaceStore.open(target, refile = false).use { assertEquals(400, it.size); assertEquals(null, it.meta("x")) }
    }

    /**
     * The hub's own engine hands a region's move to [Services.replacingPlaceStore] (MineHub's deps): the store on the
     * path is closed and the new file attached at the hand, with no reload asked for (B5's R2). After B1 this is all that
     * ties the region engine to the services' stores.
     */
    @Test
    fun theHubsEngineHandsTheMoveToTheServices() = runBlocking {
        val root = TempFiles.dir("atlas-stores")
        val target = pack(File(root, "places/region.db").apply { parentFile.mkdirs() }, 1L..3L, "Old")
        val s = Services(RuntimeEnvironment.getApplication(), ServicesConfig(root = root, offline = true, mapEngine = false))
        assertNotNull(s.placeStores.get(OsmId(OsmType.NODE, 1)))
        val held = s.placeStores.stores.single() as PlaceStore
        val next = pack(File(root, "region.db.part"), 101L..500L, "New")
        app.atlas.ui.mine.MineHub(s).deps().replacePlaces(target) { assertTrue(next.renameTo(target)) }
        assertTrue("the store held is detached", s.placeStores.stores.none { it === held })
        assertTrue("and closed", runCatching { held.get(OsmId(OsmType.NODE, 1)) }.exceptionOrNull() is app.atlas.search.StoreClosedException)
        assertNotNull(s.placeStores.get(OsmId(OsmType.NODE, 101)))
        assertEquals(null, s.placeStores.get(OsmId(OsmType.NODE, 1)))
        s.close()
    }

    /**
     * A region's store whose file did not change is the same store after another region's hand and after a reload: one
     * connection a file, its tag keys read once (B5).
     */
    @Test
    fun aStoreWhoseFileDidNotChangeStaysTheSameStore() = runBlocking {
        val root = TempFiles.dir("atlas-stores")
        val a = pack(File(root, "places/a.db").apply { parentFile.mkdirs() }, 1L..3L, "A")
        val b = pack(File(root, "places/b.db"), 11L..13L, "B")
        val s = Services(RuntimeEnvironment.getApplication(), ServicesConfig(root = root, offline = true, mapEngine = false))
        fun storeOf(f: File) = s.placeStores.stores.single { (it as PlaceStore).file == f }
        val first = storeOf(a)
        val next = pack(File(root, "b.db.part"), 21L..25L, "B again")
        s.replacingPlaceStore(b) { assertTrue(next.renameTo(b)) }
        assertTrue("after b's hand", storeOf(a) === first)
        assertNotNull(s.placeStores.get(OsmId(OsmType.NODE, 21)))
        // a reload, known to be done once a region added meanwhile is attached
        pack(File(root, "places/c.db"), 31L..33L, "C")
        s.reloadRegions()
        withTimeout(5_000) { while (s.placeStores.get(OsmId(OsmType.NODE, 31)) == null) kotlinx.coroutines.delay(20) }
        assertTrue("after a reload", storeOf(a) === first)
        assertNotNull(first.get(OsmId(OsmType.NODE, 1)))
        s.close()
    }

    /**
     * A region's places downloaded or updated ask Overpass for the country's national parks once, as on eface0ba, and
     * through the one connection on the file: the store [Services] attached at the hand ([app.atlas.services.StoreCare]).
     * On d08526f7 the engine kept them through a second connection while the attached store asked too: two requests
     * and two writers (the app maintainer, 19 November, B1).
     */
    @Test
    fun anUpdatedRegionAsksForItsNationalParksOnce() = runBlocking {
        val parks = java.util.concurrent.atomic.AtomicInteger()
        val server = mockwebserver3.MockWebServer()
        server.dispatcher = object : mockwebserver3.Dispatcher() {
            override fun dispatch(request: mockwebserver3.RecordedRequest): mockwebserver3.MockResponse {
                if ("national_park" in (request.body?.utf8() ?: "") + request.url) parks.incrementAndGet()
                return mockwebserver3.MockResponse.Builder().addHeader("Content-Type", "application/json").body(PARK).build()
            }
        }
        server.start()
        try {
            val root = TempFiles.dir("atlas-stores")
            // the region as it was: its parks kept long ago, so Atlas asks for none at its start
            val target = pack(File(root, "places/region.db").apply { parentFile.mkdirs() }, 1L..3L, "Old")
            keep(target, app.atlas.search.NationalParks.KEPT, "2026-01-01T00:00:00Z")
            val online = kotlinx.coroutines.flow.MutableStateFlow(false)
            val s = Services(RuntimeEnvironment.getApplication(), ServicesConfig(root = root, mapEngine = false,
                overpassEndpoints = listOf(server.url("/api/interpreter").toString()),
                connectivity = object : app.atlas.services.Connectivity {
                    override val online = online
                    override val metered = kotlinx.coroutines.flow.MutableStateFlow(false)
                }))
            assertNotNull(s.placeStores.get(OsmId(OsmType.NODE, 1)))
            assertFalse("no job for a store with its mark", s.care.has(s.placeStores.stores.single() as PlaceStore))
            assertEquals("none asked at the start", 0, parks.get())
            // the update, as RegionEngine makes it: the new file moved in through the hand; after it the engine opens
            // nothing at the path (RegionEngineTest.afterTheHandTheEngineWritesNothingToTheRegionsPlaces)
            val before = s.regionsChanged.value
            val next = pack(File(root, "region.db.part"), 101L..500L, "New")
            s.replacingPlaceStore(target) { assertTrue(next.renameTo(target)) }
            val attached = s.placeStores.stores.single() as PlaceStore
            // read through the attached store before the parks come, as a search would: its tag keys are then known to it
            assertNotNull(attached.get(OsmId(OsmType.NODE, 101)))
            online.value = true
            withTimeout(5_000) { while (s.regionsChanged.value == before || s.care.has(attached)) kotlinx.coroutines.delay(20) }
            assertEquals(1, parks.get())
            // kept through the attached store: its mark is in the file, and the park, whose tag "boundary" no café of
            // the file has, is read through it (a second connection's new key is not in the attached store's dictionary)
            assertNotNull(attached.meta(app.atlas.search.NationalParks.KEPT))
            assertEquals("Zuid-Kennemerland", s.placeStores.get(OsmId(OsmType.RELATION, 900))?.name())
            assertEquals("national_park", s.placeStores.get(OsmId(OsmType.RELATION, 900))?.tags?.get("boundary"))
            s.close()
        } finally {
            server.close()
        }
    }

    /**
     * A store's look-after ends with the store (the app maintainer, 19 November, B2): a region updated while its old
     * store waits to be online for its parks; once online, only the new store asks, and nothing of the old one's job
     * reaches a thread's end (on d08526f7 it read the closed store's bounds outside its catch, and asked through it).
     */
    @Test
    fun aReplacedStoresLookAfterEndsWithIt() = runBlocking {
        val parks = java.util.concurrent.atomic.AtomicInteger()
        val server = mockwebserver3.MockWebServer()
        server.dispatcher = object : mockwebserver3.Dispatcher() {
            override fun dispatch(request: mockwebserver3.RecordedRequest): mockwebserver3.MockResponse {
                if ("national_park" in (request.body?.utf8() ?: "") + request.url) parks.incrementAndGet()
                return mockwebserver3.MockResponse.Builder().addHeader("Content-Type", "application/json").body("""{"elements":[]}""").build()
            }
        }
        server.start()
        val ended = java.util.Collections.synchronizedList(ArrayList<Throwable>())
        val was = Thread.getDefaultUncaughtExceptionHandler()
        Thread.setDefaultUncaughtExceptionHandler { _, e -> ended += e }
        try {
            val root = TempFiles.dir("atlas-stores")
            val target = pack(File(root, "places/region.db").apply { parentFile.mkdirs() }, 1L..3L, "Old")
            val online = kotlinx.coroutines.flow.MutableStateFlow(false)
            val s = Services(RuntimeEnvironment.getApplication(), ServicesConfig(root = root, mapEngine = false,
                overpassEndpoints = listOf(server.url("/api/interpreter").toString()),
                connectivity = object : app.atlas.services.Connectivity {
                    override val online = online
                    override val metered = kotlinx.coroutines.flow.MutableStateFlow(false)
                }))
            assertNotNull(s.placeStores.get(OsmId(OsmType.NODE, 1)))
            val old = s.placeStores.stores.single() as PlaceStore
            // its bounds read, as a search reads them: a job left running would ask through it once online
            assertNotNull(old.bounds)
            assertTrue(s.care.has(old))
            val next = pack(File(root, "region.db.part"), 101L..500L, "New")
            s.replacingPlaceStore(target) { assertTrue(next.renameTo(target)) }
            val new = s.placeStores.stores.single() as PlaceStore
            online.value = true
            withTimeout(5_000) { while (s.care.has(old) || s.care.has(new)) kotlinx.coroutines.delay(20) }
            assertEquals("asked by the new store alone", 1, parks.get())
            assertTrue(ended.toString(), ended.isEmpty())
            s.close()
        } finally {
            Thread.setDefaultUncaughtExceptionHandler(was)
            server.close()
        }
    }

    /** Sets a key of a store's meta table, adding it where it is not there yet. */
    private fun keep(store: File, key: String, value: String) {
        val c = BundledSQLiteDriver().open(store.absolutePath)
        try { c.prepare("INSERT OR REPLACE INTO meta(key, value) VALUES ('$key', '$value')").use { it.step() } } finally { c.close() }
    }

    /**
     * A region's file listed, gone before its attach (deleted, or an unreadable store dropped from its card, while a sync
     * runs), is not made again (the app maintainer, 19 November, S4): no file after, no store, no card.
     */
    @Test
    fun aFileGoneBeforeItsAttachIsNotMadeAgain() = runBlocking {
        val root = TempFiles.dir("atlas-stores")
        val gone = pack(File(root, "places/gone.db").apply { parentFile.mkdirs() }, 1L..3L, "Gone")
        val s = Services(RuntimeEnvironment.getApplication(), ServicesConfig(root = root, offline = true, mapEngine = false,
            beforeAttach = { f -> if (f == gone) { f.delete(); File(f.path + "-wal").delete(); File(f.path + "-shm").delete() } }))
        assertEquals(0, s.placeStores.size)
        assertTrue(s.placeStores.stores.isEmpty())
        assertFalse("not made again", gone.exists())
        assertTrue(s.unreadableStores.value.toString(), s.unreadableStores.value.isEmpty())
        s.close()
    }

    /**
     * A count of the regions made while a store is replaced is not kept (the app maintainer, 1 December, round 1e): the
     * replace lets the old store go, which counts as a store gone ([Services.storesGone], 606422e2), so a count read
     * before it and written after it ([Services.counted], as HereContext writes one) keeps nothing, nor one written
     * during the move. A count read during the move, with the store away, is not kept either: the store's coming back
     * counts too (round 1e's C5). The frames read the regions again; a count made after the replace is kept.
     */
    @Test
    fun aCountMadeWhileAStoreIsReplacedIsNotKept() = runBlocking {
        val root = TempFiles.dir("atlas-stores")
        val target = pack(File(root, "places/region.db").apply { parentFile.mkdirs() }, 1L..3L, "Old")
        pack(File(root, "places/other.db"), 1001L..1005L, "Other")
        val s = Services(RuntimeEnvironment.getApplication(), ServicesConfig(root = root, offline = true, mapEngine = false))
        s.counted(s.placeStores.size, s.storesGone)
        assertEquals("counted", 8, s.regionsCounted)
        // a count read before the replace
        val gone = s.storesGone
        val size = s.placeStores.size
        val next = pack(File(root, "region.db.part"), 101L..500L, "New")
        var goneDuring = -1
        var sizeDuring = -1
        s.replacingPlaceStore(target) {
            s.counted(size, gone)
            assertEquals("a count written during the move", -1, s.regionsCounted)
            // a count read with the store away: the other region's alone
            goneDuring = s.storesGone
            sizeDuring = s.placeStores.size
            assertTrue(next.renameTo(target))
        }
        assertEquals("the other region's alone", 5, sizeDuring)
        s.counted(size, gone)
        assertEquals("a count read before the replace, written after it", -1, s.regionsCounted)
        s.counted(sizeDuring, goneDuring)
        assertEquals("a count read during the move, written after it", -1, s.regionsCounted)
        s.counted(s.placeStores.size, s.storesGone)
        assertEquals("a count made after it", 405, s.regionsCounted)
        s.close()
    }

    /**
     * A count waits for the stores' lock ([Services.counted]): kept while a sync is under way, it could be written over
     * the -1 of a store let go in that sync (batch 7's point 8). Held here in [ServicesConfig.beforeAttach], which runs
     * under the lock (round 1e's C6).
     */
    @Test
    fun aCountWaitsWhileTheStoresAreOpened() {
        val root = TempFiles.dir("atlas-stores")
        pack(File(root, "places/region.db").apply { parentFile.mkdirs() }, 1L..3L, "Region")
        val entered = java.util.concurrent.CountDownLatch(1)
        val release = java.util.concurrent.CountDownLatch(1)
        val held = java.util.concurrent.atomic.AtomicBoolean(false)
        val s = Services(RuntimeEnvironment.getApplication(), ServicesConfig(root = root, offline = true, mapEngine = false, beforeAttach = {
            if (held.compareAndSet(false, true)) { entered.countDown(); release.await(10, java.util.concurrent.TimeUnit.SECONDS) }
        }))
        val sync = Thread { s.placeStores.size }.apply { start() }
        assertTrue("the sync is under way", entered.await(10, java.util.concurrent.TimeUnit.SECONDS))
        val returned = java.util.concurrent.CountDownLatch(1)
        val count = Thread { s.counted(7, s.storesGone); returned.countDown() }.apply { start() }
        assertFalse("the count waits for the sync", returned.await(500, java.util.concurrent.TimeUnit.MILLISECONDS))
        release.countDown()
        assertTrue("let go, the count returns", returned.await(10, java.util.concurrent.TimeUnit.SECONDS))
        sync.join(10_000); count.join(10_000)
        s.close()
    }

    /**
     * A store moved aside and not moved in after it (a kill between a move's two steps) is found again at the sync:
     * beside none it is the good one, moved back and attached; beside its new file it goes (round 1e's point 5).
     */
    @Test
    fun aStoreMovedAsideIsFoundAgain() = runBlocking {
        val root = TempFiles.dir("atlas-stores")
        val places = File(root, "places").apply { mkdirs() }
        // beside none: the old one is the region's
        pack(File(places, "lone.db.old"), 1L..3L, "Lone")
        // beside its new file: the new one is
        pack(File(places, "both.db"), 11L..13L, "New")
        pack(File(places, "both.db.old"), 21L..23L, "Old")
        val s = Services(RuntimeEnvironment.getApplication(), ServicesConfig(root = root, offline = true, mapEngine = false))
        assertNotNull("moved back and attached", s.placeStores.get(OsmId(OsmType.NODE, 1)))
        assertTrue(File(places, "lone.db").isFile)
        assertFalse(File(places, "lone.db.old").exists())
        assertNotNull(s.placeStores.get(OsmId(OsmType.NODE, 11)))
        assertEquals("the old one of a move that went in is gone", null, s.placeStores.get(OsmId(OsmType.NODE, 21)))
        assertFalse(File(places, "both.db.old").exists())
        assertEquals(6, s.placeStores.size)
        s.close()
    }

    /**
     * A key the system cannot say at a later sync is not another file (B4, its use): the store stays the one attached,
     * where d08526f7 detached it, closed it and opened the file again.
     */
    @Test
    fun aKeyThatCannotBeReadLeavesTheStoreAttached() = runBlocking {
        val root = TempFiles.dir("atlas-stores")
        val a = pack(File(root, "places/a.db").apply { parentFile.mkdirs() }, 1L..3L, "A")
        var known = true
        val s = Services(RuntimeEnvironment.getApplication(), ServicesConfig(root = root, offline = true, mapEngine = false,
            fileKey = { f -> if (known) "the key of ${f.name}" else null }))
        val first = s.placeStores.stores.single()
        known = false
        // a reload, known to be done once a region added meanwhile is attached
        pack(File(root, "places/c.db"), 31L..33L, "C")
        s.reloadRegions()
        withTimeout(5_000) { while (s.placeStores.get(OsmId(OsmType.NODE, 31)) == null) kotlinx.coroutines.delay(20) }
        assertTrue("the same store", s.placeStores.stores.any { it === first })
        assertNotNull(first.get(OsmId(OsmType.NODE, 1)))
        s.close()
    }

    /** The regions' version, bumped from many threads at once, loses no bump (S6): what was built from it is built again. */
    @Test
    fun theVersionBumpedFromManyThreadsLosesNone() {
        val s = testServices()
        val start = s.regionsChanged.value
        val go = java.util.concurrent.CountDownLatch(1)
        val threads = (1..8).map { kotlin.concurrent.thread { go.await(); repeat(2_000) { s.reloadRegions() } } }
        go.countDown()
        threads.forEach { it.join() }
        assertEquals(start + 16_000, s.regionsChanged.value)
        s.close()
    }

    private companion object {
        /** Overpass's answer for the parks: one, whose tag "boundary" no café of the test's files has. */
        const val PARK = """{"elements":[{"type":"relation","id":900,"bounds":{"minlat":52.36,"minlon":4.50,"maxlat":52.44,"maxlon":4.60},
            "tags":{"boundary":"national_park","name":"Zuid-Kennemerland","protect_class":"2"}}]}"""
    }
}
