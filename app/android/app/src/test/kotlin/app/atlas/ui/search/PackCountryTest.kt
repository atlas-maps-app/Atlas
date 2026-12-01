package app.atlas.ui.search

import app.atlas.Dirs
import app.atlas.geo.BBox
import app.atlas.geo.Geo
import app.atlas.geo.LatLon
import app.atlas.mapview.CountryTiles
import app.atlas.mapview.MapEngine
import app.atlas.model.OsmId
import app.atlas.model.Place
import app.atlas.render.data.Countries
import app.atlas.search.MemoryPlaces
import app.atlas.search.PlaceStore
import app.atlas.services.PackCountries
import app.atlas.services.RegionLayer
import app.atlas.testing.TempFiles
import app.atlas.testing.testServices
import app.atlas.tiles.PackCatalog
import app.atlas.ui.mine.MineFixtures
import app.atlas.ui.mine.offline.LayerRecord
import app.atlas.ui.mine.offline.RegionFiles
import app.atlas.ui.mine.offline.RegionMeta
import kotlinx.coroutines.runBlocking
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import java.io.File
import java.time.LocalDate
import java.time.ZoneId
import java.util.Collections
import java.util.Locale
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicInteger
import kotlin.concurrent.thread

/**
 * Near a border the country is the pack's that holds the point, before the boxes' (the app maintainer, 18 November 2026,
 * batch 4 A5): [Countries]' smallest box puts Maastricht, Eindhoven, Venlo and Terneuzen in Belgium, so where neither a
 * place nor those around named their country they kept Belgium's holidays and no Dutch chain by name. A downloaded
 * region says its pack's country where its store holds places around the point; where none is downloaded, the
 * published country whose tiles serve the windows there. Neither does by its box alone: the Netherlands' reaches
 * Antwerp, which stays Belgian.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34])
class PackCountryTest {
    private val maastricht = LatLon(50.8514, 5.6910)
    private val eindhoven = LatLon(51.4416, 5.4697)
    private val venlo = LatLon(51.3704, 6.1724)
    private val terneuzen = LatLon(51.3353, 3.8278)
    private val towns = listOf(maastricht, eindhoven, venlo, terneuzen)
    private val antwerp = LatLon(51.2194, 4.4025)
    private val munich = LatLon(48.1374, 11.5755)
    private val arlon = LatLon(49.6833, 5.8167)
    private val amsterdam = LatLon(52.3728, 4.8936)

    /** Sluis, in Zeelandic Flanders: with it the Dutch store's box reaches Antwerp, as the real one's does, with none of its places there. */
    private val sluis = LatLon(51.3086, 3.3861)

    /** Lanaken, in Belgium, 5 km north-west of the Vrijthof: under the L12 tile over Maastricht's windows. */
    private val lanaken = LatLon(50.8931, 5.6472)

    /** Kanne, in Belgium, 4 km south of the Vrijthof, on the border: in both countries' boxes. */
    private val kanne = LatLon(50.8106, 5.6683)

    /** The Netherlands' pack as Atlas publishes it (`packs.json`), its box the extract's, which holds Antwerp too. */
    private val box = BBox(3.08, 50.75, 7.23, 53.7)
    private val published = """
        {"format": 1, "generated": "2026-11-01T00:00:00Z", "packs": [
          {"id": "netherlands", "name": "Netherlands", "country": "NL", "bbox": [3.08, 50.75, 7.23, 53.7],
           "files": [{"kind": "places", "url": "https://example.invalid/netherlands.db.zst", "bytes": 1}]}
        ]}
    """.trimIndent()

    /** The Netherlands' pack and Belgium's beside it, as Atlas would publish a second country. */
    private val belgiumBox = BBox(2.5, 49.4, 6.5, 51.6)
    private val twoPublished = """
        {"format": 1, "generated": "2026-11-01T00:00:00Z", "packs": [
          {"id": "netherlands", "name": "Netherlands", "country": "NL", "bbox": [3.08, 50.75, 7.23, 53.7],
           "files": [{"kind": "places", "url": "https://example.invalid/netherlands.db.zst", "bytes": 1}]},
          {"id": "belgium", "name": "Belgium", "country": "BE", "bbox": [2.5, 49.4, 6.5, 51.6],
           "files": [{"kind": "places", "url": "https://example.invalid/belgium.db.zst", "bytes": 1}]}
        ]}
    """.trimIndent()

    private val kept = MapEngine.countries to MapEngine.countryHolds

    /** The phone's locale as the test found it: a test that sets another has it put back. */
    private var phone: Locale = Locale.getDefault()

    @Before
    fun noTiles() {
        MapEngine.countries = emptyList()
        MapEngine.countryHolds = null
        phone = Locale.getDefault()
    }

    @After
    fun tilesAsTheyWere() {
        MapEngine.countries = kept.first
        MapEngine.countryHolds = kept.second
        Locale.setDefault(phone)
    }

    /** A phone whose language and region are [tag]'s, as its settings make it. */
    private fun onPhone(tag: String) = Locale.setDefault(Locale.forLanguageTag(tag))

    /** Runs the main thread's queue until [done], at most 20 s. */
    private fun until(done: () -> Boolean) {
        val end = System.currentTimeMillis() + 20_000
        while (!done() && System.currentTimeMillis() < end) {
            org.robolectric.Shadows.shadowOf(android.os.Looper.getMainLooper()).idleFor(java.time.Duration.ofMillis(50))
            Thread.sleep(20)
        }
    }

    private fun dutchHolidays(at: LatLon, hours: app.atlas.places.OpeningHoursContext) {
        assertEquals("$at", "NL", hours.country)
        // King's Day, not Belgium's national day
        assertEquals("$at", true, hours.publicHolidays?.isHoliday(LocalDate.of(2027, 4, 27)))
        assertEquals("$at", false, hours.publicHolidays?.isHoliday(LocalDate.of(2027, 7, 21)))
    }

    @Test
    fun theBoxesAloneSayBelgium() {
        // what the four towns read before, where nothing else said: the finding
        for (t in towns + antwerp) assertEquals("$t", "BE", Countries.of(t))
    }

    @Test
    fun theNetherlandsRegionSaysItsCountry() {
        val root = TempFiles.dir("atlas-border")
        val dirs = Dirs(root, File(root, "cache"))
        // the region's store, its places naming no country, as a Geofabrik extract's mostly don't
        val store = PlaceStore.open(File(dirs.places, "netherlands.db"))
        store.importPlaces(
            (towns + sluis).flatMapIndexed { i, at ->
                listOf(0.002, -0.002).mapIndexed { j, d ->
                    Place(OsmId.parse("n${9100 + 2 * i + j}")!!, LatLon(at.lat + d, at.lon + d), mapOf("shop" to "bakery", "name" to "Bakkerij $i$j"))
                }
            },
            regionName = "Netherlands",
        )
        assertTrue("the store's box reaches Antwerp", store.bounds?.let { antwerp in it } == true)
        RegionFiles(dirs.regions, dirs.places, dirs.segments).save(RegionMeta("netherlands", "Netherlands", box, 0L, 0L, packId = "netherlands"))
        // the published list as Mine kept it when the region was taken
        File(dirs.regions, "packs-latest.json").writeText(published)
        val s = testServices(root = root, stores = listOf(store))
        val zone = ZoneId.of("Europe/Amsterdam")
        for (t in towns) {
            assertEquals("$t", "NL", HereContext.region(s, t).country)
            dutchHolidays(t, HereContext.hours(s, t, zone))
            // and as the main thread reads it once the regions were asked
            assertEquals("$t", "NL", HereContext.regionNow(s, t).country)
        }
        // the store's box holds Antwerp, its places do not
        assertEquals("BE", HereContext.region(s, antwerp).country)
        s.close()
        store.close()
    }

    @Test
    fun theNetherlandsTilesSayItsCountryWhereNoRegionIs() {
        val root = TempFiles.dir("atlas-border")
        // the published list as the map's windows kept it
        File(root, "engine/windows/index/packs-latest.json").apply { parentFile?.mkdirs() }.writeText(published)
        val s = testServices(root = root)
        assertEquals("no region downloaded", 0, s.placeStores.size)
        MapEngine.countries = listOf(CountryTiles("netherlands", "Netherlands", box, levels = true))
        // the tiles' index in memory: the Dutch towns' windows are listed, Antwerp's are not
        s.packCountries.tiles = PackCountries.Tiles { id, lat, lon ->
            if (id == "netherlands" && towns.any { Geo.distance(it, LatLon(lat, lon)) < 5_000.0 }) 14 else 0
        }
        val zone = ZoneId.of("Europe/Amsterdam")
        for (t in towns) {
            assertEquals("$t", "NL", HereContext.region(s, t).country)
            dutchHolidays(t, HereContext.hours(s, t, zone))
        }
        assertEquals("BE", HereContext.region(s, antwerp).country)
        // the main thread reads the same, from what is known without a store or a file
        for (t in towns) assertEquals("$t", "NL", HereContext.regionNow(s, t).country)
        assertEquals("BE", HereContext.regionNow(s, antwerp).country)
        // a country whose tiles' index is not in memory yet says nothing by its box
        s.packCountries.tiles = PackCountries.Tiles { _, _, _ -> null }
        assertFalse("by the box alone", HereContext.region(s, maastricht).country == "NL")
        s.close()
    }

    /**
     * The country question reads the tiles' indexes in memory and never has one read or fetched (the app maintainer, 18
     * November 2026, batch 5 A3): asked where a published country's index is not in memory, it asks the map's own hook
     * nothing (MapData's, which has the index downloaded, 1.5 MB for the Netherlands, where only the camera asked
     * before), and the boxes say.
     */
    @Test
    fun aCountryWhoseTilesIndexIsNotInMemoryIsAskedForNothingAndTheBoxesSay() {
        val root = TempFiles.dir("atlas-border")
        File(root, "engine/windows/index/packs-latest.json").apply { parentFile?.mkdirs() }.writeText(published)
        // a region whose one place names no country, of no pack: the regions say none, so their state's reading asks too
        val around = MemoryPlaces(listOf(Place(OsmId.parse("n9301")!!, LatLon(venlo.lat + 0.001, venlo.lon), mapOf("shop" to "bakery"))), country = null)
        val s = testServices(root = root, stores = listOf(around))
        MapEngine.countries = listOf(CountryTiles("netherlands", "Netherlands", box, levels = true))
        // the map's own hook as MapData answers it before the index is in memory: null, having started its download
        val asked = Collections.synchronizedList(ArrayList<String>())
        MapEngine.countryHolds = MapEngine.CountryHolds { c, _, _ -> asked += c.id; null }
        val zone = ZoneId.of("Europe/Amsterdam")
        for (t in towns + antwerp) {
            assertEquals("$t", Countries.of(t), HereContext.region(s, t).country)
            assertEquals("$t", Countries.of(t), HereContext.regionNow(s, t).country)
            assertEquals("$t", Countries.of(t), HereContext.hours(s, t, zone).country)
            HereContext.localeAt(s, t, maastricht, zone)
        }
        assertEquals("the country question asked for a tiles' index", emptyList<String>(), asked)
        s.close()
    }

    /**
     * The country question as MapData wires it (the app maintainer, 19 November 2026, batch 6 B9: no test ran its
     * wiring, so the question's hook wired back to the camera's, which has a tiles' index read or downloaded, passed
     * every test): with a core of its own and no index in memory, the question has none read, by the hook or through
     * [HereContext], at the towns or Antwerp; the camera's hook, wired beside it, has the Netherlands' read once.
     */
    @Test
    fun theCountryQuestionAsMapDataWiresItHasNoIndexRead() {
        val root = TempFiles.dir("atlas-border")
        File(root, "engine/windows/index/packs-latest.json").apply { parentFile?.mkdirs() }.writeText(published)
        val s = testServices(root = root)
        val read = Collections.synchronizedList(ArrayList<String>())
        s.mapData.coreVersion = { "core-test" }
        s.mapData.readIndex = { id, _ -> read += id }
        s.mapData.wireCountries()
        MapEngine.countries = listOf(CountryTiles("netherlands", "Netherlands", box, levels = true))
        val tiles = s.packCountries.tiles!!
        for (t in towns + antwerp) assertNull("$t", tiles.level("netherlands", t.lat, t.lon))
        for (t in towns + antwerp) {
            HereContext.region(s, t)
            HereContext.regionNow(s, t)
        }
        assertEquals("the country question had a tiles' index read", emptyList<String>(), read)
        // the camera's hook has it read, once a minute at most
        for (t in towns) assertNull("$t", MapEngine.countryHolds!!.at(MapEngine.countries.first(), t.lat, t.lon))
        assertEquals(listOf("netherlands"), read)
        s.close()
    }

    /**
     * How finely two countries' tiles' indexes list a point by these towns: the Netherlands' window at Maastricht and its
     * L12 tile over Lanaken and Kanne, Belgium's window at Lanaken and its L12 tile over Maastricht and Kanne; nothing
     * elsewhere; null for a country in [unread], whose index is not in memory.
     */
    private fun level(id: String, lat: Double, lon: Double, unread: Set<String>): Int? {
        if (id in unread) return null
        val p = LatLon(lat, lon)
        return when {
            Geo.distance(maastricht, p) < 1_000.0 -> if (id == "netherlands") 14 else 12
            Geo.distance(lanaken, p) < 1_000.0 -> if (id == "belgium") 14 else 12
            Geo.distance(kanne, p) < 1_000.0 -> 12
            else -> 0
        }
    }

    /**
     * Where two countries' tiles hold a point, the finer tile says whose it is, then the boxes (the app maintainer, 18
     * November 2026, batch 5 A3): a level-12 tile spans a border, Maastricht's holds Lanaken, so the first country in the
     * list whose tiles hold the point is no answer. Where a country whose box holds the point has no index in memory, a
     * level tile of the other's says nothing; its window still does.
     */
    @Test
    fun whereTwoCountriesTilesHoldAPointTheFinerTileSaysThenTheBoxes() {
        val root = TempFiles.dir("atlas-border")
        File(root, "engine/windows/index/packs-latest.json").apply { parentFile?.mkdirs() }.writeText(twoPublished)
        val s = testServices(root = root)
        assertEquals("BE", Countries.of(lanaken))
        var unread = emptySet<String>()
        s.packCountries.tiles = PackCountries.Tiles { id, lat, lon -> level(id, lat, lon, unread) }
        // the map's own hook has an index fetched where it is not in memory: the country question never asks it
        MapEngine.countryHolds = MapEngine.CountryHolds { _, _, _ -> error("the country question asked the camera's hook") }
        val nl = CountryTiles("netherlands", "Netherlands", box, levels = true)
        val be = CountryTiles("belgium", "Belgium", belgiumBox, levels = true)
        for (order in listOf(listOf(nl, be), listOf(be, nl))) {
            MapEngine.countries = order
            val ids = order.map { it.id }
            unread = emptySet()
            // each town its own country's window's, not the other's level tile across the border
            assertEquals("$ids", "NL", HereContext.region(s, maastricht).country)
            assertEquals("$ids", "BE", HereContext.region(s, lanaken).country)
            assertEquals("$ids", "BE", HereContext.regionNow(s, lanaken).country)
            // two level tiles alike: the boxes say
            assertEquals("$ids", Countries.of(kanne), HereContext.region(s, kanne).country)
            // Belgium's index not in memory: the Netherlands' window still says Maastricht; its level tile over Lanaken,
            // which Belgium's windows may hold, says nothing
            unread = setOf("belgium")
            assertEquals("$ids", "NL", HereContext.region(s, maastricht).country)
            assertEquals("$ids", "BE", HereContext.region(s, lanaken).country)
        }
        s.close()
    }

    /**
     * A region whose pack is named at the end of its download says its pack's country from the next ask, in the same
     * run (the app maintainer, 19 November 2026, batch 6 A1): its file named no pack while its places were attached
     * and asked, as its routing and voices still came, and what was kept for its store then (no pack) and for the
     * kilometres asked meanwhile (no country) was kept for the run: a typed search's hits asked each cell again, and
     * Maastricht read the box's Belgium till the app was killed. ff1d7649 read the file at each ask. Both are let go
     * once the file is written again, by its time and length.
     */
    @Test
    fun aRegionWhosePackIsNamedAtTheEndOfItsDownloadSaysItsCountryInTheSameRun() {
        // a phone whose country's box holds none of these towns, so that the phone's country says nothing here
        Locale.setDefault(Locale.US)
        val root = TempFiles.dir("atlas-written")
        val dirs = Dirs(root, File(root, "cache"))
        // seven places naming no country: no other store by these towns holds seven, and what the regions said is kept
        // for the whole JVM by their count
        val store = PlaceStore.open(File(dirs.places.apply { mkdirs() }, "netherlands.db"))
        val near = listOf(maastricht, maastricht, maastricht, venlo, venlo, eindhoven, eindhoven)
        store.importPlaces(
            near.mapIndexed { i, at ->
                Place(OsmId.parse("n${9_700 + i}")!!, LatLon(at.lat + 0.001 * (i % 3), at.lon - 0.001 * (i % 2)), mapOf("shop" to "bakery", "name" to "Bakker $i"))
            },
            regionName = "Netherlands",
        )
        File(dirs.regions.apply { mkdirs() }, "packs-latest.json").writeText(published)
        val s = testServices(root = root, stores = listOf(store))
        s.mine.useDeps(MineFixtures.packDeps(s, s.clock.instant()))
        // begun as a download begins it, in the box of the Netherlands' pack: its file names no pack yet
        s.mine.engine.begin("netherlands", "Netherlands", BBox(3.3, 50.75, 7.2, 53.5), setOf(RegionLayer.PLACES))
        // its places in, recorded as their install records them: the store is attached, and asked, from here on
        s.mine.files.edit("netherlands") { it.copy(layers = it.layers + (RegionLayer.PLACES to LayerRecord("pack", 1L, 0L, "p"))) }
        assertNull(s.packCountries.ofStore(store))
        assertEquals("the box's, no pack named yet", "BE", HereContext.region(s, maastricht).country)
        // the rest come: its pack written as resume writes it at its end, every layer it wants being in
        runBlocking { s.mine.engine.resume("netherlands") }
        assertEquals("netherlands", s.mine.files.get("netherlands")?.packId)
        // the next asks, in the same run: the kilometre asked before first, with no other ask between, so that its
        // region's file is read again by the regions' own ask (the app maintainer, 23 November 2026, batch 7 point 7:
        // asked after the store and the hit, which read it, the regions' recheck taken out passed)
        assertEquals("the kilometre asked before", "NL", HereContext.region(s, maastricht).country)
        assertEquals("NL", HereContext.regionNow(s, maastricht).country)
        assertEquals("NL", s.packCountries.ofStore(store))
        val hit = store.inBox(BBox.around(maastricht, 500.0), 5).first()
        assertEquals("a typed search's hit", "NL", HereContext.regionOf(s, hit))
        dutchHolidays(maastricht, HereContext.hours(s, maastricht, ZoneId.of("Europe/Amsterdam")))
        assertEquals("a kilometre asked for the first time", "NL", HereContext.region(s, venlo).country)
        s.close()
        store.close()
    }

    /**
     * Its neighbour, as before (batch 5 A6): a region of no pack whose file is not written again is read once. Its time
     * and length say it is the same file, so one changed under them, as no writer of a region's file changes it, is not
     * read again.
     */
    @Test
    fun aRegionOfNoPackWhoseFileIsNotWrittenAgainIsReadOnce() {
        val root = TempFiles.dir("atlas-once")
        val dirs = Dirs(root, File(root, "cache"))
        val store = PlaceStore.open(File(dirs.places.apply { mkdirs() }, "custom.db"))
        store.importPlaces(listOf(Place(OsmId.parse("n9721")!!, maastricht, mapOf("shop" to "bakery"))), regionName = "Custom")
        val files = RegionFiles(dirs.regions, dirs.places, dirs.segments)
        // a region of no pack, its file's time a whole second
        val first = RegionMeta("custom", "Custom" + "x".repeat(21), box, 0L, 0L)
        files.save(first)
        val copy = File(dirs.regions, "packs-latest.json").apply { writeText(published) }
        val countries = PackCountries(files, listOf(copy))
        val at = 1_700_000_000_000L
        assertTrue(files.meta("custom").setLastModified(at))
        assertNull(countries.ofStore(store))
        // the same time and length, the file naming a pack (its name 21 characters shorter)
        val named = RegionMeta("custom", "Custom", box, 0L, 0L, packId = "netherlands")
        assertEquals(first.toJson().length, named.toJson().length)
        files.meta("custom").apply {
            writeText(named.toJson())
            assertTrue(setLastModified(at))
        }
        assertNull("its file was read again", countries.ofStore(store))
        store.close()
    }

    /**
     * A region's file that does not read as its store is asked keeps what was kept for it (the app maintainer,
     * 23 November 2026, batch 7 point 4): the pack kept was let go before the read and not put back, so
     * [PackCountries.recheck] passed the store by, and the read once the file came back had nothing to compare with:
     * no generation, and a kilometre asked without the pack kept the box's country for the run. The file is away for a
     * moment where [RegionFiles.save]'s rename does not replace it and it deletes the old first, and cut short where a
     * disk fails.
     */
    @Test
    fun aRegionsFileThatDoesNotReadKeepsWhatWasKept() {
        // a phone whose country's box holds none of these towns, so that the phone's country says nothing here
        Locale.setDefault(Locale.US)
        val root = TempFiles.dir("atlas-away")
        val dirs = Dirs(root, File(root, "cache"))
        // eight places naming no country (seven in A1's test, ten in the region's): what the regions said is kept for
        // the whole JVM by their count
        val store = PlaceStore.open(File(dirs.places.apply { mkdirs() }, "netherlands.db"))
        val near = listOf(maastricht, maastricht, maastricht, venlo, venlo, venlo, eindhoven, eindhoven)
        store.importPlaces(
            near.mapIndexed { i, at ->
                Place(OsmId.parse("n${9_750 + i}")!!, LatLon(at.lat + 0.001 * (i % 3), at.lon - 0.001 * (i % 2)), mapOf("shop" to "bakery", "name" to "Bakker $i"))
            },
            regionName = "Netherlands",
        )
        File(dirs.regions.apply { mkdirs() }, "packs-latest.json").writeText(published)
        val s = testServices(root = root, stores = listOf(store))
        val files = RegionFiles(dirs.regions, dirs.places, dirs.segments)
        val file = files.meta("netherlands")
        // a region of no pack, its file's time long ago, so that each write after it reads as one
        files.save(RegionMeta("netherlands", "Netherlands", box, 0L, 0L))
        assertTrue(file.setLastModified(1_700_000_000_000L))
        assertNull(s.packCountries.ofStore(store))
        assertEquals("the box's, no pack named", "BE", HereContext.region(s, maastricht).country)
        val before = s.packCountries.generation
        // away for a moment, and asked
        val away = File(file.path + ".away")
        assertTrue(file.renameTo(away))
        assertNull(s.packCountries.ofStore(store))
        assertEquals("nothing counted while away", before, s.packCountries.generation)
        // back, naming its pack
        files.save(RegionMeta("netherlands", "Netherlands", box, 0L, 0L, packId = "netherlands"))
        assertTrue(away.delete())
        assertEquals("NL", s.packCountries.ofStore(store))
        assertEquals("counted once", before + 1, s.packCountries.generation)
        assertEquals("the kilometre asked before", "NL", HereContext.region(s, maastricht).country)
        assertEquals("NL", HereContext.regionNow(s, maastricht).country)
        // cut short: what was kept says, nothing counted, for a kilometre asked the first time too
        val whole = file.readText()
        file.writeText(whole.take(whole.length / 2))
        assertNull(files.get("netherlands"))
        assertEquals("what was kept", "NL", s.packCountries.ofStore(store))
        assertEquals("a kilometre asked for the first time", "NL", HereContext.region(s, venlo).country)
        assertEquals("nothing counted", before + 1, s.packCountries.generation)
        // whole again, the same pack: nothing counted
        file.writeText(whole)
        assertEquals("NL", s.packCountries.ofStore(store))
        assertEquals("NL", HereContext.region(s, eindhoven).country)
        assertEquals(before + 1, s.packCountries.generation)
        s.close()
        store.close()
    }

    /**
     * A downloaded Dutch region whose [places] places name no country, around Maastricht, Venlo and Eindhoven (each
     * test its own count: what the regions said is kept for the whole JVM by it), on a phone whose country's box holds
     * none of them; its file names no pack, its time long ago, so that each write after it reads as one.
     */
    private inner class Region(name: String, first: Int, places: Int) {
        val root: File = TempFiles.dir(name)
        val dirs = Dirs(root, File(root, "cache"))
        val store: PlaceStore = PlaceStore.open(File(dirs.places.apply { mkdirs() }, "netherlands.db")).apply {
            val near = listOf(maastricht, venlo, eindhoven)
            importPlaces(
                (0 until places).map { i ->
                    val at = near[i % 3]
                    Place(OsmId.parse("n${first + i}")!!, LatLon(at.lat + 0.001 * (i % 4), at.lon - 0.001 * (i % 2)), mapOf("shop" to "bakery", "name" to "Bakker $i"))
                },
                regionName = "Netherlands",
            )
        }
        val s = run {
            File(dirs.regions.apply { mkdirs() }, "packs-latest.json").writeText(published)
            testServices(root = root, stores = listOf(store))
        }
        val files = RegionFiles(dirs.regions, dirs.places, dirs.segments)
        val file: File = files.meta("netherlands")
        val countries: PackCountries get() = s.packCountries

        init {
            Locale.setDefault(Locale.US)
            save(null)
            assertTrue(file.setLastModified(1_700_000_000_000L))
        }

        /** Writes the region's file, naming [pack]. */
        fun save(pack: String?) = files.save(RegionMeta("netherlands", "Netherlands", box, 0L, 0L, packId = pack))

        fun close() {
            s.close()
            store.close()
        }
    }

    /**
     * Two asks of [r]'s pack at once, each on a thread of its own, its file written since naming the Netherlands' pack:
     * the first's read fails where [firstFails] (the file away for a moment) and reads the file where not; the second's
     * reads the file. Where [secondHeld], the second's read is held till the first ask is done; else the first's read
     * is held till the second ask is done.
     */
    private fun twoAsks(r: Region, firstFails: Boolean, secondHeld: Boolean) {
        val countries = r.countries
        val real = countries.read
        val firstReads = CountDownLatch(1)
        val secondReads = CountDownLatch(1)
        val firstDone = CountDownLatch(1)
        val secondDone = CountDownLatch(1)
        val calls = AtomicInteger()
        countries.read = { id ->
            when (calls.incrementAndGet()) {
                1 -> {
                    firstReads.countDown()
                    (if (secondHeld) secondReads else secondDone).await(10, TimeUnit.SECONDS)
                    if (firstFails) null else real(id)
                }
                2 -> {
                    secondReads.countDown()
                    if (secondHeld) firstDone.await(10, TimeUnit.SECONDS)
                    real(id)
                }
                else -> real(id)
            }
        }
        try {
            val first = thread {
                try {
                    countries.ofStore(r.store)
                } finally {
                    firstDone.countDown()
                }
            }
            assertTrue("the first ask reads", firstReads.await(10, TimeUnit.SECONDS))
            val second = thread {
                try {
                    countries.ofStore(r.store)
                } finally {
                    secondDone.countDown()
                }
            }
            first.join(20_000)
            second.join(20_000)
            assertEquals("the second ask read", 0L, secondReads.count)
        } finally {
            countries.read = real
        }
    }

    /**
     * A region's pack named since it was kept is counted once, though another ask's read failed meanwhile and that ask
     * was done first (the app maintainer, 30 November 2026, batch 8 point 3, reader R1's 1a): the first ask took the
     * kept pack out for its read and put it back on the failure, so the second, finding nothing kept, had nothing to
     * compare what it read with, and counted nothing; every kilometre asked before kept the box's country for the run.
     * The second's read is held till the first ask is done.
     */
    @Test
    fun aPackReadAfterAFailedReadPutBackWhatWasKeptIsCounted() {
        val r = Region("atlas-asks-after", 9_800, 11)
        assertNull(r.countries.ofStore(r.store))
        assertEquals("the box's, no pack named", "BE", HereContext.region(r.s, maastricht).country)
        val before = r.countries.generation
        r.save("netherlands")
        twoAsks(r, firstFails = true, secondHeld = true)
        assertEquals("counted once", before + 1, r.countries.generation)
        assertEquals("NL", r.countries.ofStore(r.store))
        assertEquals("the kilometre asked before", "NL", HereContext.region(r.s, maastricht).country)
        r.close()
    }

    /**
     * The other order: the pack named since is kept while another ask's read fails, before that ask is done, and is
     * counted once (batch 7 point 4's own concurrent case; reader R1's WV4a, the failing ask not counting what it found
     * kept, passed every test).
     */
    @Test
    fun aPackReadBeforeAFailedReadIsDoneIsCounted() {
        val r = Region("atlas-asks-before", 9_820, 12)
        assertNull(r.countries.ofStore(r.store))
        assertEquals("the box's, no pack named", "BE", HereContext.region(r.s, maastricht).country)
        val before = r.countries.generation
        r.save("netherlands")
        twoAsks(r, firstFails = true, secondHeld = false)
        assertEquals("counted once", before + 1, r.countries.generation)
        assertEquals("NL", r.countries.ofStore(r.store))
        assertEquals("the kilometre asked before", "NL", HereContext.region(r.s, maastricht).country)
        r.close()
    }

    /** Two asks that both read the pack named since count it once: the second compares with what the first kept. */
    @Test
    fun aPackTwoAsksReadIsCountedOnce() {
        val r = Region("atlas-asks-both", 9_840, 13)
        assertNull(r.countries.ofStore(r.store))
        val before = r.countries.generation
        r.save("netherlands")
        twoAsks(r, firstFails = false, secondHeld = false)
        assertEquals("counted once", before + 1, r.countries.generation)
        assertEquals("NL", r.countries.ofStore(r.store))
        r.close()
    }

    /**
     * A kilometre asked for the first time while another ask's read of the region's file fails keeps the region's pack
     * (the app maintainer, 30 November 2026, batch 8 point 3, reader R1's 1b): the other ask had taken the kept pack
     * out for its read, so the kilometre found none kept, read the file cut short too, and kept the box's country for
     * the run, the file whole again naming the same pack counting nothing. One ask is held in its read of the file cut
     * short; the store's pack and Venlo are asked meanwhile, and Venlo once the file is whole again.
     */
    @Test
    fun aKilometreAskedWhileAnotherAsksReadFailsKeepsThePack() {
        val r = Region("atlas-held-read", 9_860, 14)
        r.save("netherlands")
        assertEquals("NL", r.countries.ofStore(r.store))
        val whole = r.file.readText()
        r.file.writeText(whole.take(whole.length / 2))
        assertNull(r.files.get("netherlands"))
        val countries = r.countries
        val real = countries.read
        val reading = CountDownLatch(1)
        val letGo = CountDownLatch(1)
        val held = Thread { countries.ofStore(r.store) }
        countries.read = { id ->
            if (Thread.currentThread() === held && reading.count > 0L) {
                reading.countDown()
                letGo.await(10, TimeUnit.SECONDS)
            }
            real(id)
        }
        held.start()
        val meanwhile = try {
            assertTrue("an ask reads the file", reading.await(10, TimeUnit.SECONDS))
            listOf(countries.ofStore(r.store), HereContext.region(r.s, venlo).country)
        } finally {
            letGo.countDown()
            held.join(10_000)
        }
        // whole again, naming the same pack
        r.file.writeText(whole)
        val after = HereContext.region(r.s, venlo).country
        countries.read = real
        assertEquals("the store's pack and Venlo, asked while the read was held, and Venlo once the file was whole", listOf("NL", "NL", "NL"), meanwhile + after)
        r.close()
    }

    /**
     * A read of a region's file that failed is tried again at the next ask, though the file was not written after (the
     * app maintainer, 30 November 2026, batch 8 point 3, reader R1's WV4b): a failure that kept the file's new stamp
     * kept the old pack for the run, as after an I/O error on a whole file. The first read after the pack was named
     * fails.
     */
    @Test
    fun aReadThatFailedIsTriedAgainThoughTheFileIsNotWrittenAfter() {
        val r = Region("atlas-read-again", 9_880, 15)
        assertNull(r.countries.ofStore(r.store))
        assertEquals("the box's, no pack named", "BE", HereContext.region(r.s, maastricht).country)
        val before = r.countries.generation
        r.save("netherlands")
        val countries = r.countries
        val real = countries.read
        val reads = AtomicInteger()
        countries.read = { id -> if (reads.incrementAndGet() == 1) null else real(id) }
        try {
            assertNull("the read failed: what was kept says", countries.ofStore(r.store))
            assertEquals("read again", "NL", countries.ofStore(r.store))
            assertEquals(2, reads.get())
        } finally {
            countries.read = real
        }
        assertEquals("counted", before + 1, countries.generation)
        assertEquals("the kilometre asked before", "NL", HereContext.region(r.s, maastricht).country)
        r.close()
    }

    /**
     * Where neither a region nor an index in memory says, the phone's country says where its box holds the point,
     * before the smallest box (the app maintainer, 19 November 2026, batch 6 A2): the smallest box put Maastricht,
     * Eindhoven and Terneuzen in Belgium on a Dutch phone at each cold start, till the camera had read the Netherlands'
     * index, and for good where it had not been over them that run; 38ddafa1 read the phone's country. So too with the
     * Netherlands published and its index not read yet.
     */
    @Test
    fun aDutchPhoneReadsTheDutchTownsInBelgiumsBoxDutch() {
        onPhone("nl-NL")
        val root = TempFiles.dir("atlas-phone")
        File(root, "engine/windows/index/packs-latest.json").apply { parentFile?.mkdirs() }.writeText(published)
        val s = testServices(root = root)
        val dutch = listOf(maastricht, eindhoven, terneuzen)
        for (t in dutch) {
            assertEquals("$t", "BE", Countries.of(t))
            assertEquals("$t", "NL", HereContext.region(s, t).country)
            assertEquals("$t", "NL", HereContext.regionNow(s, t).country)
            dutchHolidays(t, HereContext.hours(s, t, ZoneId.of("Europe/Amsterdam")))
        }
        // the Netherlands published, its index not in memory: nothing says the towns are not the phone's country's
        s.packCountries.learn(PackCatalog.parse(published).packs)
        MapEngine.countries = listOf(CountryTiles("netherlands", "Netherlands", box, levels = true))
        s.packCountries.tiles = PackCountries.Tiles { _, _, _ -> null }
        for (t in dutch) {
            assertEquals("$t", "NL", HereContext.region(s, t).country)
            assertEquals("$t", "NL", HereContext.regionNow(s, t).country)
        }
        s.close()
    }

    /** The same on a German phone in Munich, which the smallest box put in Austria (no calendar there). */
    @Test
    fun aGermanPhoneReadsMunichGerman() {
        onPhone("de-DE")
        val s = testServices()
        assertEquals("AT", Countries.of(munich))
        assertEquals("DE", HereContext.region(s, munich).country)
        assertEquals("DE", HereContext.regionNow(s, munich).country)
        val hours = HereContext.hours(s, munich, ZoneId.of("Europe/Berlin"))
        assertEquals("DE", hours.country)
        assertEquals("German Unity Day", true, hours.publicHolidays?.isHoliday(LocalDate.of(2027, 10, 3)))
        s.close()
    }

    /**
     * The same on a Belgian phone in Arlon, which the smallest box put in Luxembourg: its address number first, as
     * Luxembourg writes them, where 38ddafa1 wrote it street first, and no calendar.
     */
    @Test
    fun aBelgianPhoneReadsArlonBelgianItsAddressStreetFirst() {
        onPhone("nl-BE")
        val s = testServices()
        assertEquals("LU", Countries.of(arlon))
        val bakery = Place(
            OsmId.parse("n9731")!!, arlon,
            mapOf("shop" to "bakery", "name" to "Boulangerie", "addr:street" to "Grand-Rue", "addr:housenumber" to "12", "addr:postcode" to "6700", "addr:city" to "Arlon"),
        )
        val local = HereContext.localeOf(s, bakery, arlon, ZoneId.of("Europe/Brussels"))
        assertEquals("BE", local.country)
        assertEquals("as the rows write it", "Grand-Rue 12, 6700 Arlon", addressOf(bakery, local.country))
        assertEquals("Belgium's National Day", true, local.hours(arlon).publicHolidays?.isHoliday(LocalDate.of(2027, 7, 21)))
        s.close()
    }

    /**
     * The places around read in the phone's country too, where the regions name none: Munich's, which name their state
     * and not their country, Bavaria's, and its Epiphany (the smallest box read them in Austria, and no state).
     */
    @Test
    fun aGermanPhoneReadsThePlacesAroundMunichInBavaria() {
        onPhone("de-DE")
        // three places of no pack naming their state alone: no other store by Munich holds three
        val around = MemoryPlaces(
            (1..3).map { i -> Place(OsmId.parse("n${9_740 + i}")!!, LatLon(munich.lat + 0.001 * i, munich.lon), mapOf("shop" to "bakery", "addr:state" to "Bayern")) },
            country = null,
        )
        val s = testServices(stores = listOf(around))
        assertEquals(HereRegion("DE", "DE-BY"), HereContext.region(s, munich))
        assertEquals("Epiphany", true, HereContext.hours(s, munich, ZoneId.of("Europe/Berlin")).publicHolidays?.isHoliday(LocalDate.of(2027, 1, 6)))
        s.close()
    }

    /**
     * Its neighbours, as before: the phone's country is not taken where its index in memory lists nothing (Antwerp on a
     * Dutch phone), the tiles say first (Maastricht on a Belgian phone), nor where its box does not hold the point
     * (Amsterdam on a French phone), and a phone that names no country reads the boxes.
     */
    @Test
    fun thePhonesCountryGivesWayToItsIndexAndToItsBox() {
        val root = TempFiles.dir("atlas-phone")
        File(root, "engine/windows/index/packs-latest.json").apply { parentFile?.mkdirs() }.writeText(published)
        val s = testServices(root = root)
        s.packCountries.learn(PackCatalog.parse(published).packs)
        MapEngine.countries = listOf(CountryTiles("netherlands", "Netherlands", box, levels = true))
        // the Netherlands' index in memory: the Dutch towns' windows are listed, Antwerp's are not
        s.packCountries.tiles = PackCountries.Tiles { id, lat, lon ->
            if (id == "netherlands" && towns.any { Geo.distance(it, LatLon(lat, lon)) < 5_000.0 }) 14 else 0
        }
        onPhone("nl-NL")
        assertEquals("BE", HereContext.region(s, antwerp).country)
        assertEquals("BE", HereContext.regionNow(s, antwerp).country)
        onPhone("nl-BE")
        assertEquals("NL", HereContext.region(s, maastricht).country)
        assertEquals("NL", HereContext.regionNow(s, maastricht).country)
        s.close()
        val bare = testServices()
        onPhone("fr-FR")
        assertEquals("NL", HereContext.region(bare, amsterdam).country)
        assertEquals("NL", HereContext.regionNow(bare, amsterdam).country)
        for (tag in listOf("nl", "und")) {
            onPhone(tag)
            for (t in towns + antwerp) {
                assertEquals("$tag $t", Countries.of(t), HereContext.region(bare, t).country)
                assertEquals("$tag $t", Countries.of(t), HereContext.regionNow(bare, t).country)
                assertEquals("$tag $t", Countries.of(t), HereContext.hours(bare, t, ZoneId.of("Europe/Amsterdam")).country)
            }
        }
        bare.close()
    }

    /**
     * The phone's country gives way where its own index in memory lists nothing, the map listing other countries too,
     * as the app's always does ([app.atlas.services.MapData]: each published country with tiles): Antwerp on a Dutch
     * phone, the Netherlands' index read, Belgium's not yet, reads Belgium (the app maintainer, 30 November 2026, batch
     * 8 point 4: every test that came to the question listed one country, where "an index of the phone's country lists
     * nothing" and "every country's index does" agree, so reader R2's W7a, `all` for `any`, passed them all).
     */
    @Test
    fun thePhonesCountryGivesWayToItsIndexWhereTheMapListsTwoCountries() {
        val root = TempFiles.dir("atlas-phone-two")
        File(root, "engine/windows/index/packs-latest.json").apply { parentFile?.mkdirs() }.writeText(twoPublished)
        val s = testServices(root = root)
        s.packCountries.learn(PackCatalog.parse(twoPublished).packs)
        MapEngine.countries = listOf(
            CountryTiles("netherlands", "Netherlands", box, levels = true),
            CountryTiles("belgium", "Belgium", belgiumBox, levels = true),
        )
        // the Netherlands' index in memory, Antwerp's windows not listed; Belgium's not read yet
        s.packCountries.tiles = PackCountries.Tiles { id, lat, lon ->
            if (id != "netherlands") null else if (towns.any { Geo.distance(it, LatLon(lat, lon)) < 5_000.0 }) 14 else 0
        }
        onPhone("nl-NL")
        assertTrue("the Netherlands' box holds Antwerp", Countries.holds("NL", antwerp))
        assertEquals("BE", HereContext.region(s, antwerp).country)
        assertEquals("BE", HereContext.regionNow(s, antwerp).country)
        // and the towns its index lists stay the phone's country's
        assertEquals("NL", HereContext.region(s, maastricht).country)
        s.close()
    }

    /**
     * Another country's index in memory says nothing of the phone's (the app maintainer, 23 November 2026, batch 7
     * point 7: the phone's country given way wherever any index listed nothing passed every test, none having another
     * country's index in memory where the phone's should stand): a German phone at Munich, the Netherlands' index read
     * and listing nothing there, reads Germany, not the smallest box's Austria.
     */
    @Test
    fun anotherCountrysIndexSaysNothingOfThePhones() {
        val root = TempFiles.dir("atlas-phone-other")
        File(root, "engine/windows/index/packs-latest.json").apply { parentFile?.mkdirs() }.writeText(published)
        val s = testServices(root = root)
        s.packCountries.learn(PackCatalog.parse(published).packs)
        MapEngine.countries = listOf(CountryTiles("netherlands", "Netherlands", box, levels = true))
        // the Netherlands' index in memory, nothing of it at Munich
        s.packCountries.tiles = PackCountries.Tiles { id, _, _ -> if (id == "netherlands") 0 else null }
        onPhone("de-DE")
        assertEquals("the smallest box's", "AT", Countries.of(munich))
        assertEquals("DE", HereContext.region(s, munich).country)
        assertEquals("DE", HereContext.regionNow(s, munich).country)
        s.close()
    }

    /**
     * The sheet reads the country again once a published country's tiles' index came into memory (the app maintainer,
     * 19 November 2026, batch 6 B15, the rest of A2): at Antwerp on a Dutch phone, the Netherlands published and its
     * index not read yet, the moment reads the phone's country, as nothing says Antwerp is not its; once the camera or
     * a window has read the index, which lists nothing there, Belgium, where it kept the Netherlands till it moved. And
     * again at each index (23 November 2026, batch 7 point 7: the count kept at one passed with one index read): a
     * newer index of the pack, its extract reaching Antwerp, lists its window, and the moment reads the Netherlands.
     */
    @Test
    fun theSheetReadsTheCountryAgainOnceAnIndexCame() {
        onPhone("nl-NL")
        val root = TempFiles.dir("atlas-index")
        File(root, "engine/windows/index/packs-latest.json").apply { parentFile?.mkdirs() }.writeText(published)
        val s = testServices(root = root)
        s.packCountries.learn(PackCatalog.parse(published).packs)
        MapEngine.countries = listOf(CountryTiles("netherlands", "Netherlands", box, levels = true))
        val read = java.util.concurrent.atomic.AtomicInteger(0)
        val done = java.util.concurrent.CountDownLatch(1)
        // the index not in memory, then in memory and listing nothing at Antwerp, then a newer one listing its window;
        // once one is, the sheet's own ask of the regions off the main thread waits till the test is done, so only the
        // indexes' coming changes the moment
        s.packCountries.tiles = PackCountries.Tiles { _, _, _ ->
            val n = read.get()
            if (n == 0) null
            else {
                if (android.os.Looper.myLooper() != android.os.Looper.getMainLooper()) done.await(20, java.util.concurrent.TimeUnit.SECONDS)
                if (n == 1) 0 else app.atlas.tiles.WindowTiles.LEVEL
            }
        }
        try {
            runBlocking { s.settings.edit { it[app.atlas.services.SettingsKeys.SEARCH_MODE] = app.atlas.search.TravelMode.BIKE.name } }
            val m = SearchSheetModel(s, antwerp, "en")
            // the settings read: the moment made again with them, before the index comes
            until { m.state.value.prefs.mode == app.atlas.search.TravelMode.BIKE }
            assertEquals("NL", m.state.value.moment.hours.country)
            read.set(1)
            s.packCountries.indexRead()
            until { m.state.value.moment.hours.country == "BE" }
            assertEquals("BE", m.state.value.moment.hours.country)
            read.set(2)
            s.packCountries.indexRead()
            until { m.state.value.moment.hours.country == "NL" }
            assertEquals("read again at the second index", "NL", m.state.value.moment.hours.country)
        } finally {
            done.countDown()
        }
        s.close()
    }

    /**
     * B15's hook as MapData wires it (the app maintainer, 23 November 2026, batch 7 point 7: no test ran the wiring, so
     * the hook taken out passed every test): the map's first camera over the Netherlands has its tiles' index read from
     * the windows' folder, the country question counts it ([PackCountries.indexesRead]), and the sheet at Antwerp on a
     * Dutch phone reads Belgium, where it read the phone's country while no index was in memory. Atlas's packs are
     * switched off, so nothing is fetched: the list is the folder's copy, and so is the index.
     */
    @Test
    fun anIndexTheMapReadsHasTheSheetReadTheCountryAgain() {
        onPhone("nl-NL")
        val root = TempFiles.dir("atlas-wired")
        val dir = File(root, "engine/windows/index").apply { mkdirs() }
        // the Netherlands' tiles' index for a core of the test's own: the towns' windows, each with nothing to draw, so
        // that no tile is read; nothing at Antwerp
        val windows = towns.map { app.atlas.geo.Mercator.tileAt(it, app.atlas.tiles.WindowTiles.LEVEL) }.distinct()
            .map { t -> app.atlas.tiles.TilesIndex.Entry(t.x, t.y, 0L, 0, ByteArray(32)) }
        val index = java.io.ByteArrayOutputStream().also { out ->
            app.atlas.tiles.TilesIndex.of(app.atlas.tiles.WindowTiles.LEVEL, java.time.Instant.parse("2026-11-01T00:00:00Z"), 1_000L, "core-test", ByteArray(0), windows)
                .write(out)
        }.toByteArray()
        // its SHA-256 in hex, as PackReads (internal to tiles) checks it
        val sha = java.security.MessageDigest.getInstance("SHA-256").digest(index).joinToString("") { "%02x".format(it) }
        File(dir, "netherlands-${sha.take(16)}.tiles.idx").writeBytes(index)
        File(dir, "packs-latest.json").writeText(withTiles(sha, index.size))
        val s = testServices(root = root)
        runBlocking {
            s.settings.edit {
                it[app.atlas.services.SettingsKeys.PROVIDERS_OFF] = setOf("atlas-packs")
                it[app.atlas.services.SettingsKeys.SEARCH_MODE] = app.atlas.search.TravelMode.BIKE.name
            }
        }
        assertEquals("nothing is fetched", "atlas-packs", app.atlas.ui.mine.SourcesModel.blockedBy("github.com", s.sourcesOff()))
        s.packCountries.learn(PackCatalog.parse(withTiles(sha, index.size)).packs)
        MapEngine.countries = listOf(CountryTiles("netherlands", "Netherlands", box, levels = true))
        s.mapData.coreVersion = { "core-test" }
        s.mapData.wireCountries()
        val m = SearchSheetModel(s, antwerp, "en")
        // the settings read and the sheet's readings done: only the index's coming changes the moment
        until { m.state.value.prefs.mode == app.atlas.search.TravelMode.BIKE && m.busy.isEmpty() }
        assertEquals("NL", m.state.value.moment.hours.country)
        val before = s.packCountries.indexesRead.value
        val country = MapEngine.countries.first()
        assertNull("not in memory yet", MapEngine.countryHolds!!.at(country, maastricht.lat, maastricht.lon))
        until { s.packCountries.indexesRead.value > before }
        assertTrue("the index read and counted", s.packCountries.indexesRead.value > before)
        assertEquals(true, MapEngine.countryHolds!!.at(country, maastricht.lat, maastricht.lon))
        until { m.state.value.moment.hours.country == "BE" }
        assertEquals("BE", m.state.value.moment.hours.country)
        s.close()
    }

    /**
     * [published] with the Netherlands' tiles for the core "core-test" beside its places, their index the one of
     * SHA-256 [sha] and [bytes] long; none of them at a real address.
     */
    private fun withTiles(sha: String, bytes: Int) = published.replace(
        """"files": [""",
        """"files": [
           {"kind": "tiles", "url": "https://example.invalid/netherlands.tiles", "bytes": 1000, "sha256": "${"0".repeat(64)}", "core_version": "core-test"},
           {"kind": "tiles-index", "url": "https://example.invalid/netherlands.tiles.idx", "bytes": $bytes, "sha256": "$sha", "core_version": "core-test"},""",
    )
}
