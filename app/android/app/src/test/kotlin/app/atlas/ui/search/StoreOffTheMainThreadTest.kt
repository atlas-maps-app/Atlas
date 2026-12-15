package app.atlas.ui.search

import android.os.Looper
import app.atlas.Services
import app.atlas.ServicesConfig
import app.atlas.geo.BBox
import app.atlas.geo.LatLon
import app.atlas.model.OsmId
import app.atlas.model.Place
import app.atlas.search.MemoryPlaces
import app.atlas.search.PlaceOutline
import app.atlas.search.PlaceRecord
import app.atlas.search.PlaceSource
import app.atlas.search.PlaceStore
import app.atlas.search.TravelMode
import app.atlas.services.SettingsKeys
import app.atlas.testing.TempFiles
import app.atlas.testing.testServices
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config
import java.io.File
import java.time.Clock
import java.time.Duration
import java.time.Instant
import java.time.LocalDate
import java.time.ZoneId
import java.util.Collections
import java.util.concurrent.locks.ReentrantLock
import kotlin.concurrent.thread

/**
 * No region's store is asked on the main thread (the app maintainer, 18 November 2026, batch 4 A3): the search sheet's
 * moment read the regions' places 2 km around as it was made, in the home's first composition, and again at each
 * setting, move, change of sky and grid; and a brand's branches asked the country around as their flow was made, on
 * the caller's thread. The main thread reads what is known without them ([HereContext.regionNow]); they are asked off
 * it, and the moment made again where they say otherwise.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34])
class StoreOffTheMainThreadTest {
    /**
     * Two Bavarian towns, one for each test: what the regions said is kept per kilometre and count of places for the
     * whole run ([HereContext]), so a point another test asked about would be known before this one asks.
     */
    private val augsburg = LatLon(48.3705, 10.8978)
    private val regensburg = LatLon(49.0134, 12.1016)

    /** A third, for the regions' own files. */
    private val nuremberg = LatLon(49.4521, 11.0767)

    /** A fourth, for a region deleted: only Germany's box holds it, as the map reads a country no region holds. */
    private val bayreuth = LatLon(49.9456, 11.5713)

    /** Amsterdam's Westermarkt, where the Netherlands' store holds places as Bavaria's is deleted. */
    private val amsterdam = LatLon(52.3746, 4.8840)

    /** Epiphany 2026, a Tuesday, at 10:00 in Bavaria: a holiday there, not in Germany as a whole. */
    private val epiphany: Clock = Clock.fixed(Instant.parse("2026-01-06T09:00:00Z"), ZoneId.of("Europe/Berlin"))

    /** A store that notes each question it is asked on the main thread, with where it was asked from. */
    internal class Watched(private val inner: PlaceSource) : PlaceSource {
        val onMain: MutableList<String> = Collections.synchronizedList(ArrayList())

        private fun <T> asked(what: String, answer: () -> T): T {
            if (Looper.myLooper() == Looper.getMainLooper()) {
                onMain += what + " from " + Throwable().stackTrace.drop(2).take(6).joinToString(" < ") { "${it.fileName}:${it.lineNumber}" }
            }
            return answer()
        }

        override val size: Int get() = asked("size") { inner.size }
        override val bounds: BBox? get() = asked("bounds") { inner.bounds }
        override fun get(id: OsmId): PlaceRecord? = asked("get") { inner.get(id) }
        override fun inBox(box: BBox, limit: Int): List<PlaceRecord> = asked("inBox") { inner.inBox(box, limit) }
        override fun byTag(key: String, value: String?, box: BBox?, limit: Int): List<PlaceRecord> = asked("byTag") { inner.byTag(key, value, box, limit) }
        override fun byCategory(ids: Collection<String>, box: BBox?, limit: Int): List<PlaceRecord> = asked("byCategory") { inner.byCategory(ids, box, limit) }
        override fun byBrand(ids: Collection<String>, box: BBox?, limit: Int): List<PlaceRecord> = asked("byBrand") { inner.byBrand(ids, box, limit) }
        override fun text(text: String, near: LatLon?, box: BBox?, limit: Int): List<PlaceRecord> = asked("text") { inner.text(text, near, box, limit) }
        override fun estimate(key: String, value: String?): Int = asked("estimate") { inner.estimate(key, value) }
        override fun estimate(box: BBox): Int = asked("estimate") { inner.estimate(box) }
        override fun outline(id: OsmId): PlaceOutline? = asked("outline") { inner.outline(id) }
    }

    private fun place(id: Long, at: LatLon, vararg tags: Pair<String, String>) = Place(OsmId.parse("n$id")!!, at, tags.toMap())

    /** A quarter at [at] whose places name their country and Bavaria. */
    private fun quarter(at: LatLon) = listOf(
        place(71, LatLon(at.lat + 0.001, at.lon), "shop" to "bakery", "name" to "Bäckerei", "addr:country" to "DE", "addr:state" to "Bayern"),
        place(72, LatLon(at.lat + 0.001, at.lon + 0.001), "shop" to "supermarket", "name" to "Markt", "addr:country" to "DE",
            "addr:state" to "Bayern", "opening_hours" to "Mo-Sa 07:00-20:00; PH off"),
        place(73, LatLon(at.lat - 0.001, at.lon + 0.001), "amenity" to "pharmacy", "name" to "Apotheke", "addr:country" to "DE", "addr:state" to "Bayern"),
        // 900 m north, so the store holds the point the sheet moves to
        place(74, LatLon(at.lat + 0.008, at.lon), "amenity" to "cafe", "name" to "Café", "addr:country" to "DE", "addr:state" to "Bayern"),
    )

    /** Runs the main thread's queue until [done], at most 20 s. */
    private fun until(done: () -> Boolean) {
        val end = System.currentTimeMillis() + 20_000
        while (!done() && System.currentTimeMillis() < end) {
            shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(50))
            Thread.sleep(20)
        }
    }

    @Test
    fun theSheetAsksTheRegionsOffTheMainThread() {
        val store = Watched(MemoryPlaces(quarter(augsburg), country = null))
        val s = testServices(clock = epiphany, stores = listOf(store))
        // made, moved, the sky changed, the grid read, a setting changed: on the main thread, as the home does
        val m = SearchSheetModel(s, augsburg, "en")
        // 670 m north: another kilometre, which the regions are asked about again, the quarter still within 2 km
        m.moveTo(LatLon(augsburg.lat + 0.006, augsburg.lon))
        m.skyChanged()
        until { m.state.value.gridOrigin != null }
        assertTrue("the grid came", m.state.value.gridOrigin != null)
        runBlocking { s.settings.edit { it[SettingsKeys.SEARCH_MODE] = TravelMode.BIKE.name } }
        until { m.state.value.prefs.mode == TravelMode.BIKE }
        // the moment reads Bavaria's holidays all the same, once the regions have said where it is
        until { m.state.value.moment.hours.publicHolidays?.isHoliday(LocalDate.of(2026, 1, 6)) == true }
        assertEquals("DE", m.state.value.moment.hours.country)
        assertTrue("Epiphany in Bavaria", m.state.value.moment.hours.publicHolidays?.isHoliday(LocalDate.of(2026, 1, 6)) == true)
        assertEquals("asked on the main thread: ${store.onMain.joinToString("; ")}", 0, store.onMain.size)
        s.close()
    }

    /**
     * The home's first frame opens no region's store (the app maintainer, 18 November 2026, batch 5 A5): the sheet's
     * moment and the rows' clocks read [HereContext.regionNow] in the first composition, which read the stores' count,
     * and the first to read the stores opens every region's file (`Services.placeStores`), on the main thread. The app's
     * own way here, no stores by the config: a file that does not open shows when they were opened.
     */
    @Test
    fun theHomesFirstFrameOpensNoRegionsStore() {
        val root = TempFiles.dir("atlas-cold")
        val places = File(root, "places").apply { mkdirs() }
        PlaceStore.open(File(places, "bavaria.db")).apply { importPlaces(quarter(nuremberg), regionName = "Bavaria") }.close()
        val damaged = File(places, "damaged.db").apply { writeText("not a database, though named as one") }
        val s = Services(RuntimeEnvironment.getApplication(), ServicesConfig(root = root, offline = true, mapEngine = false, clock = epiphany))
        assertTrue(Looper.myLooper() == Looper.getMainLooper())
        // what the home's first frame reads: the sheet's moment, the rows' countries and clocks
        HereContext.regionNow(s, nuremberg)
        HereContext.countryNow(s, nuremberg)
        HereContext.localeNow(s, place(7101, nuremberg), nuremberg, epiphany.zone)
        assertEquals("the regions' files were opened on the main thread", emptySet<File>(), s.unreadableStores.value.keys)
        // off it they are, and say Bavaria
        val region = runBlocking(Dispatchers.IO) { HereContext.region(s, nuremberg) }
        assertEquals("DE", region.country)
        assertTrue("Epiphany in Bavaria", region.hours(nuremberg, epiphany.zone).publicHolidays?.isHoliday(LocalDate.of(2026, 1, 6)) == true)
        assertEquals(setOf(damaged), s.unreadableStores.value.keys)
        // and the main thread reads what they said
        assertEquals("DE", HereContext.regionNow(s, nuremberg).country)
        s.close()
    }

    /**
     * A frame reads nothing a deleted region said (the app maintainer, 19 November 2026, batch 6 B15): what the regions
     * said is kept by the count of places they held when last asked ([HereContext.regionNow]), which nothing forgot as
     * a region's store went, so the frames read its state and its holidays on till the regions were next asked.
     */
    @Test
    fun aFrameReadsNothingADeletedRegionSaid() {
        val root = TempFiles.dir("atlas-deleted")
        val places = File(root, "places").apply { mkdirs() }
        val bavaria = File(places, "bavaria.db")
        PlaceStore.open(bavaria).apply { importPlaces(quarter(bayreuth), regionName = "Bavaria") }.close()
        val s = Services(RuntimeEnvironment.getApplication(), ServicesConfig(root = root, offline = true, mapEngine = false, clock = epiphany))
        assertEquals("DE-BY", runBlocking(Dispatchers.IO) { HereContext.region(s, bayreuth) }.subdivision)
        assertEquals("DE-BY", HereContext.regionNow(s, bayreuth).subdivision)
        // the region deleted, as the Maps board deletes it
        assertTrue(bavaria.delete())
        s.reloadRegions()
        until { s.placeStores.stores.isEmpty() && HereContext.regionNow(s, bayreuth).subdivision == null }
        assertTrue("the store let go", s.placeStores.stores.isEmpty())
        val now = HereContext.regionNow(s, bayreuth)
        assertEquals("DE", now.country)
        assertEquals(null, now.subdivision)
        assertTrue("no Epiphany in Germany as a whole", now.hours(bayreuth, epiphany.zone).publicHolidays?.isHoliday(LocalDate.of(2026, 1, 6)) != true)
        s.close()
    }

    /**
     * Its neighbour with a region left (the app maintainer, 23 November 2026, batch 7 point 7: the count let go only
     * where no store was left passed the test above, which deletes the phone's only region): Bavaria and the
     * Netherlands on the phone, Bavaria deleted, a frame at Bayreuth reads no DE-BY.
     */
    @Test
    fun aFrameReadsNothingADeletedRegionSaidThoughAnotherIsLeft() {
        val (s, bavaria) = bavariaAndTheNetherlands("atlas-deleted-one")
        assertEquals("DE-BY", runBlocking(Dispatchers.IO) { HereContext.region(s, bayreuth) }.subdivision)
        assertEquals("DE-BY", HereContext.regionNow(s, bayreuth).subdivision)
        assertTrue(bavaria.delete())
        s.reloadRegions()
        until { s.placeStores.stores.size == 1 && HereContext.regionNow(s, bayreuth).subdivision == null }
        assertEquals("the Netherlands left", 1, s.placeStores.stores.size)
        assertEquals(null, HereContext.regionNow(s, bayreuth).subdivision)
        s.close()
    }

    /**
     * Bavaria (a [quarter] at Bayreuth) and the Netherlands (five places at [amsterdam]) downloaded, as their stores'
     * files: the services that open them, and Bavaria's file.
     */
    private fun bavariaAndTheNetherlands(name: String): Pair<Services, File> {
        val root = TempFiles.dir(name)
        val places = File(root, "places").apply { mkdirs() }
        val bavaria = File(places, "bavaria.db")
        PlaceStore.open(bavaria).apply { importPlaces(quarter(bayreuth), regionName = "Bavaria") }.close()
        val dutch = (1..5).map { i ->
            place(7_700L + i, LatLon(amsterdam.lat + 0.001 * i, amsterdam.lon), "shop" to "bakery", "name" to "Bakker $i", "addr:country" to "NL")
        }
        PlaceStore.open(File(places, "netherlands.db")).apply { importPlaces(dutch, regionName = "Netherlands") }.close()
        return Services(RuntimeEnvironment.getApplication(), ServicesConfig(root = root, offline = true, mapEngine = false, clock = epiphany)) to bavaria
    }

    /**
     * A region deleted as the regions are counted is forgotten (the app maintainer, 23 November 2026, batch 7 point 8):
     * the count was read, then written, so the -1 of the store's going was written over by the count it was in, and a
     * frame read the deleted region's state on. Here a third store's count deletes Bavaria, as the Maps board does, and
     * waits till its going is written; the count it was in is not kept. The sync ends before the count is kept, so this
     * holds the order of the two reads, how many stores went before the count (30 November 2026, batch 8 point 4: a
     * count kept outside the sync's lock passed it, reader R1's WV8a); [aCountWaitsWhileTheStoresAreSynced] holds the
     * lock.
     */
    @Test
    fun aRegionDeletedAsTheRegionsAreCountedIsForgotten() {
        val (s, bavaria) = bavariaAndTheNetherlands("atlas-deleted-counted")
        val armed = java.util.concurrent.atomic.AtomicBoolean(false)
        // its one café far from both, so that it says nothing at Bayreuth or Amsterdam
        val third = object : PlaceSource by MemoryPlaces(listOf(place(7_790, LatLon(0.0, 0.0), "amenity" to "cafe")), country = null) {
            override val size: Int
                get() {
                    if (armed.compareAndSet(true, false)) {
                        assertTrue(bavaria.delete())
                        s.reloadRegions()
                        val end = System.currentTimeMillis() + 20_000
                        while (s.regionsCounted != -1 && System.currentTimeMillis() < end) Thread.sleep(10)
                    }
                    return 1
                }
        }
        s.placeStores.attach(third)
        assertEquals("DE-BY", runBlocking(Dispatchers.IO) { HereContext.region(s, bayreuth) }.subdivision)
        assertEquals("DE-BY", HereContext.regionNow(s, bayreuth).subdivision)
        armed.set(true)
        runBlocking(Dispatchers.IO) { HereContext.region(s, amsterdam) }
        assertTrue("Bavaria deleted as the regions were counted", !armed.get())
        assertEquals("the Netherlands and the third left", 2, s.placeStores.stores.size)
        assertEquals(null, HereContext.regionNow(s, bayreuth).subdivision)
        s.close()
    }

    /**
     * A count of the regions kept while the stores are synced waits for the sync, so that a count made before a store
     * went is not kept once its going was told (the app maintainer, 30 November 2026, batch 8 point 4, reader R1's
     * finding 3): its check and its write are one step with the sync's ([Services.counted]). The sync is held inside
     * its lock as it closes Bavaria's store, gone, by that store's own lock, which its close takes; the count, made
     * before Bavaria's going was told, is kept from another thread meanwhile, and waits.
     */
    @Test
    fun aCountWaitsWhileTheStoresAreSynced() {
        val (s, bavaria) = bavariaAndTheNetherlands("atlas-count-waits")
        val store = s.placeStores.stores.filterIsInstance<PlaceStore>().single { it.file?.name == bavaria.name }
        val lock = PlaceStore::class.java.getDeclaredField("lock").apply { isAccessible = true }.get(store) as ReentrantLock
        val gone = s.storesGone
        val size = s.placeStores.size
        var counting: Thread? = null
        lock.lock()
        try {
            assertTrue(bavaria.delete())
            s.reloadRegions()
            val end = System.currentTimeMillis() + 10_000
            while (!lock.hasQueuedThreads() && System.currentTimeMillis() < end) Thread.sleep(5)
            assertTrue("the sync closes Bavaria's store", lock.hasQueuedThreads())
            val t = thread { s.counted(size, gone) }
            counting = t
            while (t.state != Thread.State.BLOCKED && t.isAlive && System.currentTimeMillis() < end) Thread.sleep(5)
            assertEquals("the count waits for the sync", Thread.State.BLOCKED, t.state)
        } finally {
            lock.unlock()
        }
        counting!!.join(10_000)
        assertEquals("Bavaria's going told", gone + 1, s.storesGone)
        assertEquals("the count made before it not kept", -1, s.regionsCounted)
        s.close()
    }

    /**
     * The season page's market reads its hours by the regions off the main thread, which the page's produceState runs
     * on (the app maintainer, 19 November 2026, batch 6 B9: read on it, it passed every test). The market is the local
     * finder's own answer, so the store is asked only for the hours.
     */
    @Test
    fun theSeasonPagesMarketAsksTheRegionsOffTheMainThread() {
        val ingolstadt = LatLon(48.7665, 11.4258)
        val market = place(7601, LatLon(ingolstadt.lat + 0.002, ingolstadt.lon), "amenity" to "marketplace", "name" to "Wochenmarkt",
            "opening_hours" to "Sa 07:00-13:00; PH off")
        val store = Watched(MemoryPlaces(quarter(ingolstadt) + market, country = null))
        val s = testServices(clock = epiphany, stores = listOf(store))
        s.local.finder.fake = { _, _, _ -> listOf(market) }
        assertTrue(Looper.myLooper() == Looper.getMainLooper())
        val line = runBlocking { app.atlas.ui.local.nearestMarket(s, ingolstadt, epiphany.instant(), epiphany.zone) }
        assertEquals("Wochenmarkt", line?.name)
        assertEquals("asked on the main thread: ${store.onMain.joinToString("; ")}", 0, store.onMain.size)
        s.close()
    }

    @Test
    fun aBrandsBranchesAskTheCountryInTheirFlow() {
        val store = Watched(MemoryPlaces(quarter(regensburg), country = null))
        val s = testServices(clock = epiphany, stores = listOf(store))
        // made on the main thread, as the sheet makes it: collected off it
        s.localData.branchesAsFound("albertheijn-0b5a2d", regensburg, 500.0)
        assertEquals("asked on the main thread: ${store.onMain.joinToString("; ")}", 0, store.onMain.size)
        s.close()
    }

    /**
     * The query builder counts the regions off the main thread too (the app maintainer, 19 November 2026, batch 6 B10):
     * where the phone finds nothing, whether it holds any region at all says if Overpass is asked, and that count was
     * made on the main thread as the answer landed, every store's places, where a store filed anew waits on its lock.
     */
    @Test
    fun theQueryBuilderCountsTheRegionsOffTheMainThread() {
        // a region that holds nothing the query finds
        val store = Watched(MemoryPlaces(listOf(place(75, nuremberg, "shop" to "bakery", "name" to "Bäckerei")), country = null))
        val s = testServices(clock = epiphany, stores = listOf(store))
        val vm = QueryViewModel(s, "cafe near bicycle rental", { nuremberg }, "en", connected = { false })
        until { vm.state.value.result != null && !vm.state.value.running }
        assertTrue("found nothing", vm.state.value.result!!.hits.isEmpty())
        assertEquals("asked on the main thread: ${store.onMain.joinToString("; ")}", 0, store.onMain.size)
        s.close()
    }
}
