package app.atlas.mapview.vk

import app.atlas.geo.LatLon
import app.atlas.mapcore.MapCore
import app.atlas.mapcore.UserEdit
import app.atlas.mapview.WaitCause
import app.atlas.mapview.WaitSource
import app.atlas.render.data.HostEnd
import app.atlas.render.data.OverpassEnd
import app.atlas.render.data.OverpassFailure
import app.atlas.rendertiles.model.Grid
import org.junit.After
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File
import java.io.IOException
import java.nio.ByteBuffer
import java.nio.file.Files
import java.time.Instant
import java.util.Collections
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

/**
 * The windows the phone builds and builds again (ENGINE.md step 3), with a core and servers of the test's own: a window
 * the core wants is fetched whole, built and its data kept; one in view is left alone for a week, then asked only for
 * the changes since its data's date and built from the merge; nothing changed only marks it checked; a refused merge, no
 * changes or data fetched whole a month ago fetch it whole; an answer older than the kept data is never built; a window
 * whose data does not come waits twice as long after each failure in a row, one whose data the core refuses a day; a
 * window built lately is not fetched again though the core still wants its place. The user's edits are built into
 * every window and never kept with its data; an edit builds the windows whose boxes hold its place again from their
 * kept data, before anything else. A window the phone has nothing of, where neither the tiles nor Atlas's packs give
 * it, is built from the element packs on the phone, offline too: it stays on a pack's data that holds its whole box
 * (its changes asked a week on), and is fetched whole once the network gives it where its packs hold part of it alone.
 */
class WindowsTest {
    private val dir: File = Files.createTempDirectory("windows").toFile()
    private val w = MapCore.Window(14, 8414, 5383)
    private var now = Instant.parse("2026-10-22T12:00:00Z").toEpochMilli()
    private val day = 24 * 3600 * 1000L

    @After
    fun clean() {
        dir.deleteRecursively()
    }

    private fun answer(base: String, whole: String? = null, id: Int = 1): ByteArray =
        (
            "{\n  \"version\": 0.6,\n  \"osm3s\": {\n    \"timestamp_osm_base\": \"$base\"\n  },\n" +
                (if (whole != null) "  \"atlas\": {\n    \"whole\": \"$whole\"\n  },\n" else "") +
                "  \"elements\": [\n\n{\n  \"type\": \"node\",\n  \"id\": $id,\n  \"lat\": 52.0,\n  \"lon\": 4.0\n}\n\n  ]\n}\n"
            ).toByteArray()

    /** A kept data file's JSON. */
    private fun unzipped(f: File): String {
        val plain = File(dir, "unzipped.json")
        Windows.unzip(f, plain)
        return plain.readText().also { plain.delete() }
    }

    private fun text(b: ByteBuffer): String {
        val bytes = ByteArray(b.remaining())
        b.duplicate().get(bytes)
        return String(bytes)
    }

    private inner class Core : Windows.Core {
        var wanted = listOf<MapCore.Window>()
        var inView = listOf<MapCore.Window>()
        val built = ArrayList<String>()
        val merged = ArrayList<Pair<String, String>>()
        var mergeWith: (File, ByteBuffer) -> ByteArray? = { _, _ -> null }
        var refusal = ""

        /** Whether the core refuses data (its JSON) while [refusal] is set: any. */
        var refuses: (String) -> Boolean = { true }

        var levels = listOf<MapCore.Window>()

        override fun wanted() = wanted
        override fun inView() = inView
        override fun levels() = levels
        override fun box(w: MapCore.Window) = doubleArrayOf(52.36, 4.87, 52.38, 4.89)
        override fun build(w: MapCore.Window, json: File, file: File): String {
            built += json.readText()
            if (refusal.isNotEmpty() && refuses(built.last())) return refusal
            file.writeText("pack ${built.size}")
            return ""
        }

        override fun merge(w: MapCore.Window, kept: File, diff: ByteBuffer, out: File): Boolean {
            merged += kept.readText() to text(diff)
            val bytes = mergeWith(kept, diff) ?: return false
            out.writeBytes(bytes)
            return true
        }

        /** The edits' JSON of each edit asked. */
        val edited = ArrayList<String>()

        /** The data with the edits; null where none applies. */
        var editWith: (File) -> ByteArray? = { null }
        var editRefusal: String? = null

        override fun edit(w: MapCore.Window, kept: File, edits: ByteBuffer, out: File): Boolean {
            edited += text(edits)
            editRefusal?.let { throw IllegalStateException(it) }
            val bytes = editWith(kept) ?: return false
            out.writeBytes(bytes)
            return true
        }
    }

    private val fetched = ArrayList<DoubleArray>()
    private val diffs = ArrayList<Pair<String, String>>()
    private var whole: () -> ByteArray = { answer("2026-10-22T11:59:00Z") }
    private var changes: (String, String) -> ByteArray = { _, _ -> "<osm/>".toByteArray() }
    private var drawn = listOf<UserEdit>()
    private val windows = Windows(
        dir,
        fetch = { b, file -> fetched += b; file.writeBytes(whole()) },
        fetchDiff = { _, since, notBefore -> diffs += since to notBefore; changes(since, notBefore) },
        clock = { now },
        edits = { drawn },
    )

    /** FillIn's answer for a building whose colour is a guess. */
    private val brown = UserEdit("way", 266556292L, mapOf("building:colour" to "#5c3a30"), mapOf("building:colour" to null))

    /** The window built once, whole, from data of 2026-10-22T11:59:00Z. */
    private fun built(core: Core) {
        core.wanted = listOf(w)
        assertTrue(windows.step(core))
        core.wanted = emptyList()
        core.inView = listOf(w)
    }

    @Test
    fun aWindowTheCoreWantsIsFetchedWholeBuiltAndItsDataKept() {
        val core = Core()
        built(core)
        assertEquals(1, fetched.size)
        assertEquals(listOf(String(answer("2026-10-22T11:59:00Z"))), core.built)
        assertTrue(windows.fileOf(w).exists())
        assertEquals("14-8414-5383.json.gz", windows.dataOf(w).name)
        assertEquals(String(answer("2026-10-22T11:59:00Z")), unzipped(windows.dataOf(w)))
        assertEquals(now, windows.dataOf(w).lastModified())
        val head = Windows.Head.of(answer("2026-10-22T11:59:00Z"))!!
        assertEquals(Instant.parse("2026-10-22T11:59:00Z"), head.base)
        assertEquals(head.base, head.whole)
    }

    /** Atlas's packs as a window's first source: what each asked got, and the windows and dates asked. */
    private var packed: (MapCore.Window, Instant?) -> Windows.Packed? = { _, _ -> null }
    private val packsAsked = ArrayList<Pair<MapCore.Window, Instant?>>()
    private val withPacks = Windows(
        dir,
        fetch = { b, file -> fetched += b; file.writeBytes(whole()) },
        fetchDiff = { _, since, notBefore -> diffs += since to notBefore; changes(since, notBefore) },
        clock = { now },
        packs = { w, after -> packsAsked += w to after; packed(w, after) },
    )

    private fun gzip(b: ByteArray): ByteArray =
        java.io.ByteArrayOutputStream().also { o -> java.util.zip.GZIPOutputStream(o).use { it.write(b) } }.toByteArray()

    /** The Netherlands' pack of 26 October: Overpass's answer for the window as of the extract's date. */
    private val nl = answer("2026-10-26T20:21:24Z", id = 8)

    @Test
    fun aWindowAPackHoldsIsBuiltFromThePacksDataWithNoServerAsked() {
        packed = { _, _ -> Windows.Packed(gzip(nl), Instant.parse("2026-10-26T20:21:24Z"), "netherlands") }
        val core = Core()
        core.wanted = listOf(w)
        assertTrue(withPacks.step(core))
        assertEquals(listOf(w to null), packsAsked)
        assertTrue(fetched.isEmpty())
        assertEquals(listOf(String(nl)), core.built)
        // kept as any window's data: its date is the extract's, and it counts as fetched now
        assertEquals(String(nl), unzipped(withPacks.dataOf(w)))
        assertEquals(Instant.parse("2026-10-26T20:21:24Z"), Windows.headOf(withPacks.dataOf(w))!!.base)
        assertEquals(now, withPacks.dataOf(w).lastModified())
        // a week later Overpass is asked for the changes since the extract's date, as for any window
        core.wanted = emptyList()
        core.inView = listOf(w)
        now += 8 * day
        core.mergeWith = { _, _ -> answer("2026-10-30T11:58:00Z", whole = "2026-10-26T20:21:24Z", id = 9) }
        assertTrue(withPacks.step(core))
        assertEquals(listOf("2026-10-26T19:51:24Z" to "2026-10-26T20:21:24Z"), diffs)
        assertTrue(fetched.isEmpty())
    }

    @Test
    fun aWindowNoPackHoldsOrWhosePackFailsIsFetchedFromOverpass() {
        val core = Core()
        core.wanted = listOf(w)
        // none holds it
        assertTrue(withPacks.step(core))
        assertEquals(1, fetched.size)
        assertEquals(listOf(String(answer("2026-10-22T11:59:00Z"))), core.built)
        // a pack holds it, but its bytes did not come, or do not read
        for (failing in listOf<(MapCore.Window, Instant?) -> Windows.Packed?>(
            { _, _ -> throw IOException("HTTP 503 for bytes 0 to 120 of netherlands.windows") },
            { _, _ -> Windows.Packed(nl, Instant.parse("2026-10-26T20:21:24Z"), "netherlands") },
        )) {
            packed = failing
            dir.listFiles().orEmpty().forEach { it.delete() }
            assertTrue(withPacks.step(core))
        }
        assertEquals(3, fetched.size)
        assertEquals(3, packsAsked.size)
    }

    @Test
    fun aWindowFetchedWholeAgainTakesAPacksDataOnlyWhereItIsNewerThanItsOwn() {
        packed = { _, after -> Windows.Packed(gzip(nl), Instant.parse("2026-10-26T20:21:24Z"), "netherlands").takeIf { after == null } }
        val core = Core()
        core.wanted = listOf(w)
        assertTrue(withPacks.step(core))
        core.wanted = emptyList()
        core.inView = listOf(w)
        // a week on, no server gives the changes: fetched whole, from Overpass, as the pack is no newer
        now += 8 * day
        changes = { _, _ -> throw IOException("no server answered") }
        whole = { answer("2026-11-03T12:00:00Z", id = 10) }
        assertTrue(withPacks.step(core))
        assertEquals(w to Instant.parse("2026-10-26T20:21:24Z"), packsAsked.last())
        assertEquals(1, fetched.size)
        assertEquals(String(answer("2026-11-03T12:00:00Z", id = 10)), core.built.last())
        // the month's new pack, newer than the data kept, is taken instead of Overpass
        now += 8 * day
        val next = answer("2026-11-09T20:21:00Z", id = 11)
        packed = { _, after -> Windows.Packed(gzip(next), Instant.parse("2026-11-09T20:21:00Z"), "netherlands").takeIf { after!!.isBefore(Instant.parse("2026-11-09T20:21:00Z")) } }
        assertTrue(withPacks.step(core))
        assertEquals(1, fetched.size)
        assertEquals(String(next), core.built.last())
    }

    /** The countries' tiles as a window's first source: what each asked got, and the windows asked. */
    private var tiled: (MapCore.Window) -> Windows.Tiled? = { null }
    private val tilesAsked = ArrayList<MapCore.Window>()

    /** The windows' status while the tiles were asked. */
    private val statusAsked = ArrayList<Windows.Status>()
    private lateinit var withTiles: Windows

    init {
        withTiles = Windows(
            dir,
            fetch = { b, file -> fetched += b; file.writeBytes(whole()) },
            fetchDiff = { _, since, notBefore -> diffs += since to notBefore; changes(since, notBefore) },
            clock = { now },
            edits = { drawn },
            packs = { w, after -> packsAsked += w to after; packed(w, after) },
            tiles = { w -> tilesAsked += w; statusAsked += withTiles.status; tiled(w) },
        )
    }

    /** The Netherlands' tiles of 26 October: the window's pack, as the phone's core builds it from [nl]. */
    private val nlDate = Instant.parse("2026-10-26T20:21:24Z")
    private val nlPack = "the Netherlands' pack of 14/8414/5383".toByteArray()

    /** The window taken from the Netherlands' tiles, in view. */
    private fun takenFromTheTiles(core: Core) {
        tiled = { Windows.Tiled(nlPack, nlDate, "netherlands") }
        core.wanted = listOf(w)
        assertTrue(withTiles.step(core))
        core.wanted = emptyList()
        core.inView = listOf(w)
    }

    @Test
    fun aWindowThePhoneHasNoneOfIsTakenFromItsCountrysTilesWithNoDataFetchedOrBuilt() {
        val core = Core()
        takenFromTheTiles(core)
        assertEquals(listOf(w), tilesAsked)
        // written in its place, with the date of the data it was built from beside it
        assertArrayEquals(nlPack, withTiles.fileOf(w).readBytes())
        assertEquals("2026-10-26T20:21:24Z netherlands", withTiles.tiledOf(w).readText().trim())
        assertEquals(now, withTiles.tiledOf(w).lastModified())
        assertEquals(setOf("14-8414-5383.atlas", "14-8414-5383.tiles"), dir.list()!!.toSet())
        // nothing fetched or built: it keeps no data
        assertTrue(fetched.isEmpty())
        assertTrue(packsAsked.isEmpty())
        assertTrue(core.built.isEmpty())
        // the map's status showed the range fetch as fetching from the country's tiles, and the windows rest after it
        assertTrue((statusAsked.single() as Windows.Status.Fetching).tiles)
        assertEquals(Windows.Status.Idle, withTiles.status)
        // not asked for again while the core still wants its place, nor refreshed within the week
        core.wanted = listOf(w)
        repeat(10) {
            now += 500
            assertFalse(withTiles.step(core))
        }
        now += 6 * day
        assertFalse(withTiles.step(core))
        assertEquals(1, tilesAsked.size)
        assertTrue(fetched.isEmpty())
        assertTrue(packsAsked.isEmpty())
    }

    @Test
    fun offlineAWindowComesOnlyFromTheTilesThePhoneKeepsAndTheRestWaitForTheNetwork() {
        var net = false
        val offline = Windows(
            dir,
            fetch = { b, file -> fetched += b; file.writeBytes(whole()) },
            clock = { now },
            packs = { w, after -> packsAsked += w to after; packed(w, after) },
            tiles = { w -> tilesAsked += w; tiled(w) },
            online = { net },
        )
        val core = Core()
        val other = MapCore.Window(14, 8415, 5383)
        // the kept country holds the first window: taken offline
        tiled = { x -> if (x == w) Windows.Tiled(nlPack, nlDate, "netherlands") else null }
        core.wanted = listOf(w, other)
        assertTrue(offline.step(core))
        assertArrayEquals(nlPack, offline.fileOf(w).readBytes())
        // the other it does not hold: no data fetched, no failure counted, and not asked of the tiles again while offline
        assertFalse(offline.step(core))
        assertEquals(listOf(w, other), tilesAsked)
        repeat(5) {
            now += 500
            assertFalse(offline.step(core))
        }
        assertEquals(2, tilesAsked.size)
        assertTrue(fetched.isEmpty())
        assertTrue(packsAsked.isEmpty())
        assertEquals(Windows.Status.Idle, offline.status)
        // nor is a window refreshed offline, however old
        core.wanted = emptyList()
        core.inView = listOf(w)
        now += 30 * day
        assertFalse(offline.step(core))
        assertTrue(fetched.isEmpty())
        // the network back: the other is asked again at once, and built from its data as before
        net = true
        core.wanted = listOf(other)
        assertTrue(offline.step(core))
        assertEquals(3, tilesAsked.size)
        assertEquals(1, fetched.size)
    }

    /** The element packs on the phone as a window's last source before Overpass: what each asked got, and the windows asked. */
    private var held: (MapCore.Window) -> Windows.Packed? = { null }
    private val localAsked = ArrayList<MapCore.Window>()

    /** The canal ring's element pack as PackWindows answers for a window within its box: its data of 30 September, whole as of then. */
    private val ringDate = Instant.parse("2026-09-30T08:00:00Z")
    private val ring = answer("2026-09-30T08:00:00Z", whole = "2026-09-30T08:00:00Z", id = 12)

    /** The same for a window that reaches beyond the pack's box: what the pack holds of it, never fetched whole. */
    private val ringPart = answer("2026-09-30T08:00:00Z", whole = "1970-01-01T00:00:00Z", id = 12)

    private var net = true
    private val withLocal = Windows(
        dir,
        fetch = { b, file -> fetched += b; file.writeBytes(whole()) },
        fetchDiff = { _, since, notBefore -> diffs += since to notBefore; changes(since, notBefore) },
        clock = { now },
        packs = { w, after -> packsAsked += w to after; packed(w, after) },
        tiles = { w -> tilesAsked += w; tiled(w) },
        local = { w -> localAsked += w; held(w) },
        online = { net },
    )

    @Test
    fun offlineAWindowThePhoneHasNothingOfIsBuiltFromAPackOnThePhoneThatHoldsItWholeAndStaysOnItsData() {
        net = false
        held = { Windows.Packed(gzip(ring), ringDate, "grachten") }
        val core = Core()
        core.wanted = listOf(w)
        // no country's tiles hold it, no data comes offline: built at once from the packs on the phone
        assertTrue(withLocal.step(core))
        assertEquals(listOf(w), tilesAsked)
        assertEquals(listOf(w), localAsked)
        assertTrue(packsAsked.isEmpty())
        assertTrue(fetched.isEmpty())
        assertEquals(listOf(String(ring)), core.built)
        // its data kept as checked now and whole as of the pack's date, as a window from a country's tiles is
        assertEquals(String(ring), unzipped(withLocal.dataOf(w)))
        assertEquals(now, withLocal.dataOf(w).lastModified())
        assertEquals(ringDate, Windows.headOf(withLocal.dataOf(w))!!.whole)
        // nothing more offline
        core.wanted = emptyList()
        core.inView = listOf(w)
        now += 500
        assertFalse(withLocal.step(core))
        // the network back: the window stays on its pack's data, and Overpass is asked nothing for a week
        net = true
        now += 500
        assertFalse(withLocal.step(core))
        now += 6 * day
        assertFalse(withLocal.step(core))
        assertTrue(fetched.isEmpty())
        assertTrue(diffs.isEmpty())
        // a week on its data is over four weeks old (30 September): fetched whole, as any window's then
        now += 2 * day
        assertTrue(withLocal.step(core))
        assertEquals(1, fetched.size)
        assertTrue(diffs.isEmpty())
        assertEquals(String(answer("2026-10-22T11:59:00Z")), core.built.last())
        assertEquals(listOf(w), localAsked)
        assertEquals(now, withLocal.dataOf(w).lastModified())
    }

    @Test
    fun aWindowAPackOnThePhoneHoldsWholeTakesOverpasssChangesSinceThePacksDateAWeekOn() {
        // a region's pack of two days ago
        val date = Instant.parse("2026-10-20T08:00:00Z")
        val region = answer("2026-10-20T08:00:00Z", whole = "2026-10-20T08:00:00Z", id = 12)
        held = { Windows.Packed(gzip(region), date, "noord-holland") }
        val core = Core()
        core.wanted = listOf(w)
        assertTrue(withLocal.step(core))
        assertEquals(listOf(String(region)), core.built)
        assertTrue(fetched.isEmpty())
        assertEquals(now, withLocal.dataOf(w).lastModified())
        // online all along: no whole answer on the following step, nor for a week
        core.wanted = emptyList()
        core.inView = listOf(w)
        now += 500
        assertFalse(withLocal.step(core))
        now += 6 * day
        assertFalse(withLocal.step(core))
        assertTrue(fetched.isEmpty())
        assertTrue(diffs.isEmpty())
        // then the changes since the pack's date, merged: one small query, no whole answer
        now += 2 * day
        core.mergeWith = { _, _ -> answer("2026-10-30T11:58:00Z", whole = "2026-10-20T08:00:00Z", id = 13) }
        assertTrue(withLocal.step(core))
        assertEquals(listOf("2026-10-20T07:30:00Z" to "2026-10-20T08:00:00Z"), diffs)
        assertTrue(fetched.isEmpty())
        assertEquals(date, Windows.headOf(withLocal.dataOf(w))!!.whole)
        assertEquals(listOf(w), localAsked)
    }

    @Test
    fun offlineAWindowThatReachesBeyondItsPacksIsBuiltFromWhatTheyHoldAndFetchedWholeOnceOnline() {
        net = false
        held = { Windows.Packed(gzip(ringPart), ringDate, "grachten") }
        val core = Core()
        core.wanted = listOf(w)
        assertTrue(withLocal.step(core))
        assertEquals(listOf(w), localAsked)
        assertTrue(fetched.isEmpty())
        assertEquals(listOf(String(ringPart)), core.built)
        // its data is not whole there: kept as due, as never fetched whole
        assertEquals(String(ringPart), unzipped(withLocal.dataOf(w)))
        assertEquals(now - Windows.REFRESH_MS - 1, withLocal.dataOf(w).lastModified())
        assertEquals(Instant.EPOCH, Windows.headOf(withLocal.dataOf(w))!!.whole)
        assertTrue(Windows.headOf(withLocal.dataOf(w))!!.never)
        // nothing more offline
        core.wanted = emptyList()
        core.inView = listOf(w)
        now += 500
        assertFalse(withLocal.step(core))
        assertTrue(fetched.isEmpty())
        // the network back: the window's own whole answer at once, no changes asked of data never fetched whole
        net = true
        now += 500
        assertTrue(withLocal.step(core))
        assertEquals(1, fetched.size)
        assertTrue(diffs.isEmpty())
        assertEquals(String(answer("2026-10-22T11:59:00Z")), core.built.last())
        assertEquals(listOf(w), localAsked)
        assertEquals(now, withLocal.dataOf(w).lastModified())
    }

    @Test
    fun onlineTheElementPacksOnThePhoneComeBeforeOverpassWhereNeitherTheTilesNorAtlassPacksHoldTheWindow() {
        held = { Windows.Packed(gzip(ringPart), ringDate, "grachten") }
        val core = Core()
        core.wanted = listOf(w)
        assertTrue(withLocal.step(core))
        assertEquals(listOf(w), tilesAsked)
        assertEquals(listOf(w to null), packsAsked)
        assertEquals(listOf(w), localAsked)
        assertTrue(fetched.isEmpty())
        assertEquals(listOf(String(ringPart)), core.built)
        // the pack holds part of its box alone: its whole answer next, on the following step
        core.wanted = emptyList()
        core.inView = listOf(w)
        now += 500
        assertTrue(withLocal.step(core))
        assertEquals(1, fetched.size)
        assertEquals(String(answer("2026-10-22T11:59:00Z")), core.built.last())
        // the packs on the phone are asked only of a window the phone has nothing of
        assertEquals(listOf(w), localAsked)
    }

    @Test
    fun whereThePacksOnThePhoneHoldNoneOfItOrTheCoreRefusesTheirDataTheWindowIsFetchedFromOverpassWithNoFailureCounted() {
        val core = Core()
        core.wanted = listOf(w)
        // none holds it
        assertTrue(withLocal.step(core))
        assertEquals(1, fetched.size)
        assertEquals(listOf(String(answer("2026-10-22T11:59:00Z"))), core.built)
        // they hold it, but their data does not read, the reading fails, or the core refuses it
        for (failing in listOf<(MapCore.Window) -> Windows.Packed?>(
            { Windows.Packed(ring, ringDate, "grachten") },
            { throw IOException("the pack's chunk 3 does not read") },
            { Windows.Packed(gzip(ring), ringDate, "grachten") },
        )) {
            held = failing
            core.refusal = "the window's data holds a way of one point"
            core.refuses = { it == String(ring) }
            dir.listFiles().orEmpty().forEach { it.delete() }
            assertTrue(withLocal.step(core))
        }
        assertEquals(4, fetched.size)
        assertEquals(4, localAsked.size)
        assertEquals(String(answer("2026-10-22T11:59:00Z")), core.built.last())
        assertEquals(Windows.Status.Idle, withLocal.status)
    }

    @Test
    fun offlineAWindowThePacksOnThePhoneCannotGiveWaitsForTheNetworkUnaskedAgain() {
        net = false
        val core = Core()
        core.wanted = listOf(w)
        core.refusal = "the window's data holds a way of one point"
        held = { Windows.Packed(gzip(ring), ringDate, "grachten") }
        assertFalse(withLocal.step(core))
        assertEquals(listOf(String(ring)), core.built)
        repeat(5) {
            now += 500
            assertFalse(withLocal.step(core))
        }
        assertEquals(listOf(w), localAsked)
        assertTrue(fetched.isEmpty())
        assertEquals(Windows.Status.Idle, withLocal.status)
        // the network back: no failure was counted, so the window is asked at once, and comes from Overpass where the core
        // still refuses the packs' data
        net = true
        core.refuses = { it == String(ring) }
        assertTrue(withLocal.step(core))
        assertEquals(2, localAsked.size)
        assertEquals(1, fetched.size)
        assertEquals(String(answer("2026-10-22T11:59:00Z")), core.built.last())
    }

    @Test
    fun whatTheFolderHoldsIsCountedForTheMapsBoard() {
        val core = Core()
        takenFromTheTiles(core)
        val built = MapCore.Window(14, 8415, 5383)
        tiled = { null }
        core.wanted = listOf(built)
        assertTrue(withTiles.step(core))
        val kept = Windows.kept(dir)
        assertEquals(1, kept.tiled)
        assertEquals(1, kept.built)
        assertEquals(2, kept.places)
        assertEquals(withTiles.fileOf(w).length() + withTiles.fileOf(built).length() + withTiles.dataOf(built).length(), kept.bytes)
        // within a box: the Netherlands' holds both, Paris's neither
        assertEquals(2, Windows.kept(dir, doubleArrayOf(50.7, 3.3, 53.6, 7.2)).places)
        assertEquals(Windows.Kept(0, 0, 0L), Windows.kept(dir, doubleArrayOf(48.8, 2.2, 48.9, 2.5)))
        assertEquals(Windows.Kept(0, 0, 0L), Windows.kept(null))
    }

    @Test
    fun aWindowTheTilesHoldWithNothingToDrawIsMarkedAndNotAskedForAgainUntilItIsDue() {
        tiled = { Windows.Tiled(ByteArray(0), nlDate, "netherlands") }
        packed = { _, _ -> Windows.Packed(gzip(nl), nlDate, "netherlands") }
        val core = Core()
        core.wanted = listOf(w)
        // nothing to hand the core: no pack, the mark alone (PackList lists none)
        assertFalse(withTiles.step(core))
        assertFalse(withTiles.fileOf(w).exists())
        assertEquals(setOf("14-8414-5383.tiles"), dir.list()!!.toSet())
        assertEquals(Windows.Status.Idle, withTiles.status)
        repeat(10) {
            now += 500
            assertFalse(withTiles.step(core))
        }
        now += 6 * day
        assertFalse(withTiles.step(core))
        assertEquals(1, tilesAsked.size)
        assertTrue(packsAsked.isEmpty())
        // a week on, the core still wanting its place: its release's data from the packs, built as data from now on
        now += 2 * day
        assertTrue(withTiles.step(core))
        assertEquals(1, tilesAsked.size)
        assertEquals(listOf(w to null), packsAsked)
        assertEquals(listOf(String(nl)), core.built)
        assertEquals(String(nl), unzipped(withTiles.dataOf(w)))
        assertFalse(withTiles.tiledOf(w).exists())
        assertTrue(fetched.isEmpty())
    }

    @Test
    fun aFrameCellsLevelsTilesComeFromTheTilesAloneAFewAStepBeforeAnyWindow() {
        // ENGINE.md one pack per country, step 7: the L12 tiles of a far view, in the core's order, and its window
        val levels = (0 until 10).map { MapCore.Window(12, 2100 + it, 1346) }
        val missing = levels[1]
        tiled = { t -> if (t == missing) null else Windows.Tiled("the tile ${t.id}".toByteArray(), nlDate, "netherlands") }
        packed = { _, _ -> Windows.Packed(gzip(nl), nlDate, "netherlands") }
        val core = Core()
        core.levels = levels
        core.wanted = listOf(w)
        // a step takes eight of them, the window waiting
        assertTrue(withTiles.step(core))
        assertEquals(levels.take(8), tilesAsked)
        assertArrayEquals("the tile ${levels[0].id}".toByteArray(), withTiles.fileOf(levels[0]).readBytes())
        assertEquals("2026-10-26T20:21:24Z netherlands", withTiles.tiledOf(levels[0]).readText().trim())
        // one the tiles do not give is not asked of the packs or the servers, nor built: it waits, and the map's
        // status does not say so (the windows' own status is the map's)
        assertFalse(withTiles.fileOf(missing).exists())
        assertTrue(packsAsked.isEmpty())
        assertTrue(fetched.isEmpty())
        assertTrue(core.built.isEmpty())
        assertEquals(Windows.Status.Idle, withTiles.status)
        // the next step the last two; then the window, from the tiles
        assertTrue(withTiles.step(core))
        assertEquals(levels.take(8) + levels.drop(8), tilesAsked)
        assertTrue(withTiles.step(core))
        assertEquals(w, tilesAsked.last())
        assertEquals(11, tilesAsked.size)
        // the one that did not come is asked again once its wait is over, from the tiles alone
        now += 10 * 60 * 1000L
        withTiles.step(core)
        assertEquals(missing, tilesAsked[11])
        assertTrue(packsAsked.isEmpty())
        assertTrue(fetched.isEmpty())
        // the user's edits build the window that holds them again, never a level's tile (its data is the country's)
        core.levels = emptyList()
        drawn = listOf(brown)
        core.editWith = { kept -> (kept.readText() + " edited").toByteArray() }
        withTiles.edited(52.37, 4.88)
        assertTrue(withTiles.step(core))
        assertEquals(listOf(w to null), packsAsked)
        assertEquals(listOf(String(nl) + " edited"), core.built)
        assertArrayEquals("the tile ${levels[0].id}".toByteArray(), withTiles.fileOf(levels[0]).readBytes())
        assertFalse(withTiles.dataOf(levels[0]).exists())
    }

    @Test
    fun aStepThatTakesALevelsTileWithNothingToDrawWritesNoPackButCountsItsWork() {
        // the open sea in a far view: its level's tile holds nothing to draw, so the step writes its mark alone, no pack
        // the core takes, and says false; that it worked tells the map its next step may find more (MapController asks
        // it at the half second's end, where at rest no camera would ask), and a step with nothing to do counts none
        val sea = MapCore.Window(12, 2100, 1340)
        val land = MapCore.Window(12, 2101, 1346)
        tiled = { t -> Windows.Tiled(if (t == sea) ByteArray(0) else "the tile ${t.id}".toByteArray(), nlDate, "netherlands") }
        val core = Core()
        core.levels = listOf(sea)
        val before = withTiles.worked
        assertFalse(withTiles.step(core))
        assertTrue(withTiles.tiledOf(sea).exists())
        assertFalse(withTiles.fileOf(sea).exists())
        assertEquals(before + 1, withTiles.worked)
        // the core wants it still (it holds no tile there), but it was taken lately: nothing to do, nothing counted
        assertFalse(withTiles.step(core))
        assertEquals(before + 1, withTiles.worked)
        // a tile with something to draw: its pack written, true, and counted
        core.levels = listOf(sea, land)
        assertTrue(withTiles.step(core))
        assertTrue(withTiles.fileOf(land).exists())
        assertEquals(before + 2, withTiles.worked)
    }

    @Test
    fun aWindowNoCountrysTilesHoldOrWhoseTilesFailIsBuiltFromItsDataAsBefore() {
        val core = Core()
        core.wanted = listOf(w)
        // no country holds it, or another core built its tiles: its data, as before
        assertTrue(withTiles.step(core))
        assertEquals(1, tilesAsked.size)
        assertEquals(1, fetched.size)
        assertEquals(listOf(String(answer("2026-10-22T11:59:00Z"))), core.built)
        assertFalse(withTiles.tiledOf(w).exists())
        // a country holds it, but its bytes did not come whole: why, for the Maps board, until a window comes from them
        assertNull(withTiles.tilesProblem)
        tiled = { throw IOException("window 14/8414/5383 of pack netherlands: not the tiles its index names") }
        dir.listFiles().orEmpty().forEach { it.delete() }
        assertTrue(withTiles.step(core))
        assertEquals(2, tilesAsked.size)
        assertEquals(2, fetched.size)
        assertFalse(withTiles.tiledOf(w).exists())
        assertEquals("window 14/8414/5383 of pack netherlands: not the tiles its index names", withTiles.tilesProblem)
        // a window built from data is not taken from the tiles again, though they hold it: it goes on from its data
        tiled = { Windows.Tiled(nlPack, nlDate, "netherlands") }
        core.wanted = emptyList()
        core.inView = listOf(w)
        now += 8 * day
        core.mergeWith = { _, _ -> null }
        assertFalse(withTiles.step(core))
        assertEquals(2, tilesAsked.size)
        assertEquals(1, diffs.size)
    }

    @Test
    fun aWindowWhoseTilesFailedIsAskedOfThemAgainInHalfAMinuteNotAfterItsDatasWait() {
        val core = Core()
        core.wanted = listOf(w)
        // GitHub's range failed once, and every Overpass server with it: its data waits five minutes
        tiled = { throw IOException("timeout") }
        whole = { throw IOException("every server is busy") }
        assertFalse(withTiles.step(core))
        assertEquals(1, tilesAsked.size)
        assertEquals(1, fetched.size)
        assertEquals(now + Windows.RETRY_MS, (withTiles.status as Windows.Status.Waiting).until)
        // within the tiles' half minute nothing is asked
        now += Windows.TILES_RETRY_MS - 1_000
        assertFalse(withTiles.step(core))
        assertEquals(1, tilesAsked.size)
        // after it the tiles are asked again, whatever its data's wait; missing again, they wait twice as long
        now += 2_000
        assertFalse(withTiles.step(core))
        assertEquals(2, tilesAsked.size)
        assertTrue(withTiles.status is Windows.Status.Waiting)
        now += Windows.TILES_RETRY_MS + 1_000
        assertFalse(withTiles.step(core))
        assertEquals(2, tilesAsked.size)
        // GitHub answers again: the window comes from the tiles, its data neither fetched again nor waited for
        tiled = { Windows.Tiled(nlPack, nlDate, "netherlands") }
        now += Windows.TILES_RETRY_MS
        assertTrue(withTiles.step(core))
        assertEquals(3, tilesAsked.size)
        assertArrayEquals(nlPack, withTiles.fileOf(w).readBytes())
        assertEquals(1, fetched.size)
        assertEquals(Windows.Status.Idle, withTiles.status)
        assertNull(withTiles.tilesProblem)
    }

    @Test
    fun whileAWindowsDataComesTheWindowsTheTilesHoldStillComeFromThem() {
        val started = CountDownLatch(1)
        val release = CountDownLatch(1)
        val near = MapCore.Window(14, 8415, 5383)
        val asked: MutableList<MapCore.Window> = Collections.synchronizedList(ArrayList())
        val lanes = Windows(
            dir,
            fetch = { _, file -> started.countDown(); release.await(20, TimeUnit.SECONDS); file.writeBytes(whole()) },
            clock = { now },
            tiles = { x -> asked += x; if (x == near) Windows.Tiled(nlPack, nlDate, "netherlands") else null },
        )
        val core = Core()
        // the nearest window no country's tiles hold: its data, from a server that takes its time
        core.wanted = listOf(w, near)
        var first = false
        val data = Thread { first = lanes.step(core) }.apply { start() }
        assertTrue(started.await(20, TimeUnit.SECONDS))
        assertFalse((lanes.status as Windows.Status.Fetching).tiles)
        // meanwhile the next step takes the other window from its country's tiles, at once
        assertTrue(lanes.step(core))
        assertArrayEquals(nlPack, lanes.fileOf(near).readBytes())
        assertEquals(listOf(w, near), asked.toList())
        // the window under way is the data's alone: no step takes it from the tiles, nor asks for its data again
        assertFalse(lanes.step(core))
        assertEquals(2, asked.size)
        assertFalse((lanes.status as Windows.Status.Fetching).tiles)
        release.countDown()
        data.join(20_000)
        assertTrue(first)
        assertEquals("pack 1", lanes.fileOf(w).readText())
        assertEquals(Windows.Status.Idle, lanes.status)
    }

    @Test
    fun whileAWindowsDataComesAFarViewsLevelsTilesStillComeFromTheTiles() {
        // ENGINE.md one pack per country, step 7, in the tiles' lane: a window's data from Overpass can take minutes
        val started = CountDownLatch(1)
        val release = CountDownLatch(1)
        val far = (0 until 3).map { MapCore.Window(12, 2100 + it, 1346) }
        val asked: MutableList<MapCore.Window> = Collections.synchronizedList(ArrayList())
        val lanes = Windows(
            dir,
            fetch = { _, file -> started.countDown(); release.await(20, TimeUnit.SECONDS); file.writeBytes(whole()) },
            clock = { now },
            tiles = { x -> asked += x; if (x in far) Windows.Tiled("the tile ${x.id}".toByteArray(), nlDate, "netherlands") else null },
        )
        val core = Core()
        // the window no country's tiles hold: its data, from a server that takes its time
        core.wanted = listOf(w)
        var first = false
        val data = Thread { first = lanes.step(core) }.apply { start() }
        assertTrue(started.await(20, TimeUnit.SECONDS))
        // meanwhile the view zooms out: the next step takes its levels' tiles from the country's tiles, at once
        core.levels = far
        assertTrue(lanes.step(core))
        for (t in far) assertArrayEquals("the tile ${t.id}".toByteArray(), lanes.fileOf(t).readBytes())
        assertEquals(listOf(w) + far, asked.toList())
        // the status is the data's again: the tiles' lane says nothing once its tiles came
        assertFalse((lanes.status as Windows.Status.Fetching).tiles)
        release.countDown()
        data.join(20_000)
        assertTrue(first)
        assertEquals("pack 1", lanes.fileOf(w).readText())
        assertEquals(Windows.Status.Idle, lanes.status)
    }

    @Test
    fun aWindowFromTheTilesIsDueAWeekOnAndTakesItsReleasesDataThenTheChangesSince() {
        packed = { _, _ -> Windows.Packed(gzip(nl), nlDate, "netherlands") }
        val core = Core()
        takenFromTheTiles(core)
        now += 8 * day
        val merged = answer("2026-11-03T11:58:00Z", whole = "2026-10-26T20:21:24Z", id = 9)
        core.mergeWith = { _, _ -> merged }
        assertTrue(withTiles.step(core))
        // its release's data, whatever the window held, kept without a build: its pack is that data's
        assertEquals(listOf(w to null), packsAsked)
        // then the changes since its date, merged and built
        assertEquals(listOf("2026-10-26T19:51:24Z" to "2026-10-26T20:21:24Z"), diffs)
        assertEquals(String(nl), core.merged.single().first)
        assertEquals(listOf(String(merged)), core.built)
        assertEquals(String(merged), unzipped(withTiles.dataOf(w)))
        assertEquals(now, withTiles.dataOf(w).lastModified())
        assertFalse(withTiles.tiledOf(w).exists())
        assertTrue(fetched.isEmpty())
        // from then on a window built from data: the next week, the changes since the merge's date
        now += 8 * day
        core.mergeWith = { _, _ -> null }
        assertFalse(withTiles.step(core))
        assertEquals("2026-11-03T11:28:00Z" to "2026-11-03T11:58:00Z", diffs.last())
        assertEquals(1, tilesAsked.size)
    }

    @Test
    fun aDueWindowFromTheTilesWhereNothingChangedKeepsItsPackAndItsReleasesData() {
        packed = { _, _ -> Windows.Packed(gzip(nl), nlDate, "netherlands") }
        val core = Core()
        takenFromTheTiles(core)
        now += 8 * day
        core.mergeWith = { _, _ -> null }
        assertFalse(withTiles.step(core))
        assertTrue(core.built.isEmpty())
        assertArrayEquals(nlPack, withTiles.fileOf(w).readBytes())
        assertEquals(String(nl), unzipped(withTiles.dataOf(w)))
        assertEquals(now, withTiles.dataOf(w).lastModified())
        assertEquals(setOf("14-8414-5383.atlas", "14-8414-5383.json.gz"), dir.list()!!.toSet())
        // no server gives the changes: the window stays due, and is fetched whole, never from data older than its tiles
        now += 8 * day
        changes = { _, _ -> throw IOException("no server answered") }
        whole = { answer("2026-06-01T08:52:28Z", id = 6) }
        assertFalse(withTiles.step(core))
        assertEquals(1, fetched.size)
        assertTrue(core.built.isEmpty())
    }

    @Test
    fun whereNoPackGivesItsReleasesDataADueWindowFromTheTilesIsFetchedWholeNeverFromOlderData() {
        val core = Core()
        takenFromTheTiles(core)
        now += 8 * day
        // a server months behind: never built, the window waits and keeps its pack from the tiles
        whole = { answer("2026-06-01T08:52:28Z", id = 6) }
        assertFalse(withTiles.step(core))
        assertEquals(listOf(w to null), packsAsked.toList())
        assertEquals(1, fetched.size)
        assertTrue(core.built.isEmpty())
        assertArrayEquals(nlPack, withTiles.fileOf(w).readBytes())
        assertTrue(withTiles.tiledOf(w).exists())
        // a newer answer: built from it, a window built from data from then on
        now += Windows.RETRY_MS + 1
        whole = { answer("2026-11-03T12:00:00Z", id = 10) }
        assertTrue(withTiles.step(core))
        assertEquals(2, fetched.size)
        assertEquals(listOf(String(answer("2026-11-03T12:00:00Z", id = 10))), core.built)
        assertFalse(withTiles.tiledOf(w).exists())
        assertEquals(Instant.parse("2026-11-03T12:00:00Z"), Windows.headOf(withTiles.dataOf(w))!!.base)
    }

    @Test
    fun theUsersEditsReachingAWindowFromTheTilesBuildItFromItsReleasesDataWithTheEdits() {
        packed = { _, _ -> Windows.Packed(gzip(nl), nlDate, "netherlands") }
        val core = Core()
        takenFromTheTiles(core)
        drawn = listOf(brown)
        core.editWith = { kept -> (kept.readText() + " edited").toByteArray() }
        withTiles.edited(52.37, 4.88)
        assertTrue(withTiles.step(core))
        // its release's data, kept as it came, built with the edit; no server asked
        assertEquals(listOf(w to null), packsAsked)
        assertEquals(listOf(String(nl) + " edited"), core.built)
        assertEquals(String(nl), unzipped(withTiles.dataOf(w)))
        assertEquals(setOf("14-8414-5383.atlas", "14-8414-5383.json.gz"), dir.list()!!.toSet())
        assertTrue(fetched.isEmpty())
        assertTrue(diffs.isEmpty())
        // its data counts as fetched when its pack came from the tiles: it is still due a week after that
        now += 7 * day + 1
        core.mergeWith = { _, _ -> null }
        assertFalse(withTiles.step(core))
        assertEquals(listOf("2026-10-26T19:51:24Z" to "2026-10-26T20:21:24Z"), diffs)
    }

    @Test
    fun aWindowInViewIsLeftAloneForAWeekThenAskedOnlyForTheChangesAndBuiltFromTheMerge() {
        val core = Core()
        built(core)
        now += 6 * day
        assertFalse(windows.step(core))
        assertTrue(diffs.isEmpty())
        now += 2 * day
        val merged = answer("2026-10-30T11:58:00Z", whole = "2026-10-22T11:59:00Z", id = 2)
        core.mergeWith = { _, _ -> merged }
        changes = { _, _ -> "<osm>the changes</osm>".toByteArray() }
        assertTrue(windows.step(core))
        // since the kept data's date, less half an hour; from a server not behind it
        assertEquals(listOf("2026-10-22T11:29:00Z" to "2026-10-22T11:59:00Z"), diffs)
        assertEquals(1, fetched.size)
        assertEquals(String(answer("2026-10-22T11:59:00Z")) to "<osm>the changes</osm>", core.merged.single())
        assertEquals(String(merged), core.built.last())
        assertEquals(String(merged), unzipped(windows.dataOf(w)))
        val head = Windows.Head.of(merged)!!
        assertEquals(Instant.parse("2026-10-30T11:58:00Z"), head.base)
        assertEquals(Instant.parse("2026-10-22T11:59:00Z"), head.whole)
        // and the next week asks from the merge's date
        now += 8 * day
        assertTrue(windows.step(core))
        assertEquals("2026-10-30T11:28:00Z" to "2026-10-30T11:58:00Z", diffs.last())
    }

    @Test
    fun nothingChangedOnlyMarksTheWindowChecked() {
        val core = Core()
        built(core)
        now += 8 * day
        core.mergeWith = { _, _ -> null }
        assertFalse(windows.step(core))
        assertEquals(1, core.built.size)
        assertEquals(now, windows.dataOf(w).lastModified())
        now += 6 * day
        assertFalse(windows.step(core))
        assertEquals(1, diffs.size)
    }

    @Test
    fun aRefusedMergeOrNoChangesFetchTheWindowWhole() {
        val core = Core()
        built(core)
        now += 8 * day
        core.mergeWith = { _, _ -> throw IllegalStateException("the diff is refused: unsupported") }
        whole = { answer("2026-10-30T12:00:00Z", id = 3) }
        assertTrue(windows.step(core))
        assertEquals(2, fetched.size)
        assertEquals(String(answer("2026-10-30T12:00:00Z", id = 3)), core.built.last())
        now += 8 * day
        changes = { _, _ -> throw IOException("no server answered") }
        whole = { answer("2026-11-07T12:00:00Z", id = 4) }
        assertTrue(windows.step(core))
        assertEquals(3, fetched.size)
        assertEquals(String(answer("2026-11-07T12:00:00Z", id = 4)), core.built.last())
    }

    @Test
    fun dataFetchedWholeFourWeeksAgoIsFetchedWholeAgain() {
        val core = Core()
        built(core)
        now += 8 * day
        core.mergeWith = { _, _ -> answer("2026-10-30T11:58:00Z", whole = "2026-10-22T11:59:00Z", id = 2) }
        assertTrue(windows.step(core))
        now += 21 * day // the data was fetched whole 29 days ago
        whole = { answer("2026-11-20T12:00:00Z", id = 5) }
        assertTrue(windows.step(core))
        assertEquals(1, diffs.size)
        assertEquals(2, fetched.size)
        assertEquals(Instant.parse("2026-11-20T12:00:00Z"), Windows.headOf(windows.dataOf(w))!!.whole)
    }

    @Test
    fun withNoChangesToAskForAnAgedWindowIsFetchedWholeButNeverFromOlderData() {
        val plain = Windows(dir, fetch = { b, file -> fetched += b; file.writeBytes(whole()) }, clock = { now })
        val core = Core()
        core.wanted = listOf(w)
        assertTrue(plain.step(core))
        core.wanted = emptyList()
        core.inView = listOf(w)
        now += 8 * day
        whole = { answer("2026-06-01T08:52:28Z", id = 6) }
        assertFalse(plain.step(core))
        now += Windows.RETRY_MS + 1
        whole = { answer("2026-10-30T12:00:00Z", id = 7) }
        assertTrue(plain.step(core))
        assertEquals(3, fetched.size)
        assertTrue(diffs.isEmpty())
        assertEquals(Instant.parse("2026-10-30T12:00:00Z"), Windows.headOf(plain.dataOf(w))!!.base)
    }

    @Test
    fun anAnswerOlderThanTheKeptDataIsNeverBuiltAndTheWindowWaits() {
        val core = Core()
        built(core)
        now += 8 * day
        core.mergeWith = { _, _ -> throw IllegalStateException("the merge is refused") }
        whole = { answer("2026-06-01T08:52:28Z", id = 6) } // a server months behind
        assertFalse(windows.step(core))
        assertEquals(1, core.built.size)
        assertEquals(String(answer("2026-10-22T11:59:00Z")), unzipped(windows.dataOf(w)))
        // the window waits, and says why: every answer was older than its data
        assertEquals(WaitCause.STALE, (windows.statusOf(w) as Windows.Status.Waiting).cause)
        // tried again after five minutes, not before
        now += Windows.RETRY_MS / 2
        assertFalse(windows.step(core))
        assertEquals(2, fetched.size)
        now += Windows.RETRY_MS
        whole = { answer("2026-10-30T12:00:00Z", id = 7) }
        assertTrue(windows.step(core))
        assertEquals(3, fetched.size)
    }

    @Test
    fun aWindowWhoseDataTheCoreRefusesIsAskedForAgainOnlyADayLater() {
        val core = Core()
        core.wanted = listOf(w)
        core.refusal = "the data does not read: duplicate at byte 12"
        assertFalse(windows.step(core))
        assertEquals(1, fetched.size)
        assertFalse(windows.fileOf(w).exists())
        // the same data and core refuse it again: not asked for in five minutes, nor in half a day
        now += Windows.RETRY_MS + 1
        assertFalse(windows.step(core))
        now += day / 2
        assertFalse(windows.step(core))
        assertEquals(1, fetched.size)
        // a day after
        now += day / 2
        core.refusal = ""
        assertTrue(windows.step(core))
        assertEquals(2, fetched.size)
        assertTrue(windows.fileOf(w).exists())
    }

    @Test
    fun aWindowWhoseDataDoesNotComeWaitsTwiceAsLongAfterEachFailureInARow() {
        val core = Core()
        core.wanted = listOf(w)
        whole = { throw IOException("no server answered") }
        assertFalse(windows.step(core))
        assertEquals(1, fetched.size)
        // five minutes after the first failure; then ten after the second
        now += Windows.RETRY_MS + 1
        assertFalse(windows.step(core))
        assertEquals(2, fetched.size)
        now += Windows.RETRY_MS + 1
        assertFalse(windows.step(core))
        assertEquals(2, fetched.size)
        now += Windows.RETRY_MS
        assertFalse(windows.step(core))
        assertEquals(3, fetched.size)
        // however often it fails, two hours at most
        for (times in 4..12) {
            now += Windows.RETRY_CAP_MS + 1
            assertFalse(windows.step(core))
            assertEquals(times, fetched.size)
        }
        assertEquals(Windows.RETRY_MS, Windows.waitAfter(refused = false, times = 1))
        assertEquals(2 * Windows.RETRY_MS, Windows.waitAfter(refused = false, times = 2))
        assertEquals(Windows.RETRY_CAP_MS, Windows.waitAfter(refused = false, times = 12))
        assertEquals(Windows.RETRY_CAP_MS, Windows.waitAfter(refused = false, times = 1000))
        assertEquals(Windows.REFUSED_MS, Windows.waitAfter(refused = true, times = 1))
        // once its data comes, it is built, and its failures are forgotten: once its data has aged (a window built lately
        // is not fetched again, though the core still wants it), the next failure waits five minutes again
        now += Windows.RETRY_CAP_MS + 1
        whole = { answer("2026-10-22T11:59:00Z") }
        assertTrue(windows.step(core))
        assertEquals(13, fetched.size)
        now += Windows.REFRESH_MS + 1
        whole = { throw IOException("no server answered") }
        assertFalse(windows.step(core))
        assertEquals(14, fetched.size)
        now += Windows.RETRY_MS + 1
        assertFalse(windows.step(core))
        assertEquals(15, fetched.size)
    }

    @Test
    fun aWindowBuiltLatelyIsNotFetchedAgainThoughTheCoreStillWantsItsPlace() {
        // A window that holds nothing to draw (the core holds no tile there, so it keeps wanting the place), or one built
        // while the map has not handed the core its packs again. Until 22 October it was fetched again every half second.
        val core = Core()
        core.wanted = listOf(w)
        assertTrue(windows.step(core))
        repeat(10) {
            now += 500
            assertFalse(windows.step(core))
        }
        now += 6 * day
        assertFalse(windows.step(core))
        assertEquals(1, fetched.size)
        // the next window the core wants is fetched at once
        val next = MapCore.Window(14, 8415, 5383)
        core.wanted = listOf(w, next)
        assertTrue(windows.step(core))
        assertEquals(2, fetched.size)
        assertTrue(windows.fileOf(next).exists())
        // a week on, it is fetched whole again, never built from data older than it keeps, and built from newer data
        core.wanted = listOf(w)
        now += day
        whole = { answer("2026-06-01T08:52:28Z", id = 6) } // a server months behind
        assertFalse(windows.step(core))
        assertEquals(3, fetched.size)
        assertEquals(2, core.built.size)
        now += Windows.RETRY_MS + 1
        whole = { answer("2026-10-29T12:00:00Z", id = 8) }
        assertTrue(windows.step(core))
        assertEquals(4, fetched.size)
        assertEquals(String(answer("2026-10-29T12:00:00Z", id = 8)), core.built.last())
        assertEquals(String(answer("2026-10-29T12:00:00Z", id = 8)), unzipped(windows.dataOf(w)))
    }

    @Test
    fun theUsersEditsAreBuiltIntoTheWindowAndItsDataKeptWithoutThem() {
        val core = Core()
        core.editWith = { kept -> (kept.readText() + " edited").toByteArray() }
        drawn = listOf(brown)
        built(core)
        assertEquals(listOf(String(answer("2026-10-22T11:59:00Z")) + " edited"), core.built)
        assertEquals(1, core.edited.size)
        assertEquals(
            """[{"type":"way","id":266556292,"tags":[{"key":"building:colour","value":"#5c3a30","seen":null}]}]""",
            core.edited[0],
        )
        assertEquals(String(answer("2026-10-22T11:59:00Z")), unzipped(windows.dataOf(w)))
        assertEquals(setOf("14-8414-5383.atlas", "14-8414-5383.json.gz"), dir.list()!!.toSet())
    }

    @Test
    fun whereNoEditAppliesOrTheyDoNotReadTheWindowIsBuiltFromItsData() {
        val core = Core()
        drawn = listOf(brown)
        core.editRefusal = "the edits are refused: edit 0 is of a area"
        built(core)
        assertEquals(listOf(String(answer("2026-10-22T11:59:00Z"))), core.built)
        core.editRefusal = null
        windows.edited(52.37, 4.88)
        assertTrue(windows.step(core))
        assertEquals(2, core.edited.size)
        assertEquals(String(answer("2026-10-22T11:59:00Z")), core.built.last())
    }

    @Test
    fun anEditBuildsTheWindowsHoldingItsPlaceAgainFromTheirKeptDataFirst() {
        val core = Core()
        built(core)
        assertTrue(core.edited.isEmpty()) // no edits: none asked
        drawn = listOf(brown)
        core.editWith = { kept -> (kept.readText() + " edited").toByteArray() }
        // a place beyond its box: nothing to build
        windows.edited(52.30, 4.80)
        assertFalse(windows.step(core))
        // within it: built again from its kept data with the edit, before the window the core wants, no server asked
        core.wanted = listOf(MapCore.Window(14, 8415, 5383))
        windows.edited(52.37, 4.88)
        windows.edited(52.371, 4.881) // the same window once
        val fetches = fetched.size
        assertTrue(windows.step(core))
        assertEquals(fetches, fetched.size)
        assertEquals(String(answer("2026-10-22T11:59:00Z")) + " edited", core.built.last())
        assertEquals(String(answer("2026-10-22T11:59:00Z")), unzipped(windows.dataOf(w)))
        assertEquals(setOf("14-8414-5383.atlas", "14-8414-5383.json.gz"), dir.list()!!.toSet())
        assertTrue(windows.step(core))
        assertEquals(fetches + 1, fetched.size)
    }

    @Test
    fun aWindowTheCoreRefusesToBuildAgainForAnEditKeepsItsPack() {
        val core = Core()
        built(core)
        drawn = listOf(brown)
        core.refusal = "the data does not read"
        windows.edited(52.37, 4.88)
        assertFalse(windows.step(core))
        assertTrue(windows.fileOf(w).exists())
        assertEquals("pack 1", windows.fileOf(w).readText())
    }

    @Test
    fun theStatusSaysWhatTheWindowsDoForTheMap() {
        val core = Core()
        assertEquals(Windows.Status.Idle, windows.status)
        // no server answers: the window waits, and the map can say for how long
        core.wanted = listOf(w)
        whole = { throw java.io.IOException("at capacity") }
        assertFalse(windows.step(core))
        val waiting = windows.status as Windows.Status.Waiting
        assertFalse(waiting.refused)
        // a failure no server typed (MapData's post until it throws :render's code): OTHER, never busy
        assertEquals(WaitCause.OTHER, waiting.cause)
        assertNull(waiting.host)
        assertEquals(Windows.RETRY_MS, windows.remaining(waiting))
        now += Windows.RETRY_MS / 2
        assertEquals(Windows.RETRY_MS / 2, windows.remaining(waiting))
        // the data comes on the next try: built, and the windows rest
        now += Windows.RETRY_MS
        whole = { answer("2026-10-22T11:59:00Z") }
        assertTrue(windows.step(core))
        assertEquals(Windows.Status.Idle, windows.status)
        // the core refuses another window's data: it waits a day, refused
        core.wanted = listOf(MapCore.Window(14, 8415, 5383))
        core.refusal = "not a window"
        assertFalse(windows.step(core))
        assertTrue((windows.status as Windows.Status.Waiting).refused)
        assertEquals(WaitCause.CORE_REFUSED, (windows.status as Windows.Status.Waiting).cause)
    }

    @Test
    fun theStatusSaysWhereTheDataComesFromHowFarWhyItDidNotComeAndWhenItIsTriedAgain() {
        val core = Core()
        core.wanted = listOf(w)
        val start = now
        val seen = ArrayList<Windows.Status>()
        val bytes = ArrayList<Long>()
        var fail: Exception? = null
        lateinit var ws: Windows
        ws = Windows(
            dir,
            // the answer comes in three writes of 64 KB, the status read after each; then it ends as [fail] says, or whole
            fetch = { _, file ->
                seen += ws.status
                file.outputStream().use { o ->
                    repeat(3) {
                        o.write(ByteArray(65_536))
                        o.flush()
                        bytes += (ws.status as Windows.Status.Fetching).bytes
                    }
                }
                fail?.let { throw it }
                file.writeBytes(answer("2026-10-22T11:59:00Z"))
            },
            clock = { now },
            // Atlas's packs hold nothing of it, two seconds later
            packs = { _, _ -> seen += ws.status; now += 2_000L; null },
        )
        // every server of the round failed, each its own way: the last one's end is the cause, the others' beside it
        val others = listOf(
            HostEnd("a.example", OverpassEnd.BUSY, 502, "HTTP 502"),
            HostEnd("b.example", OverpassEnd.NO_ANSWER, null, "timeout"),
        )
        val last = HostEnd("c.example", OverpassEnd.LOST, null, "unexpected end of stream")
        fail = OverpassFailure(others + last, null, "every server failed")
        assertFalse(ws.step(core))
        // Atlas's packs named while they are asked, then Overpass, the wait's start kept at the step
        assertEquals(Windows.Status.Fetching(start, source = WaitSource.PACKS, waitSince = start), seen[0])
        assertEquals(Windows.Status.Fetching(start + 2_000L, source = WaitSource.OVERPASS, waitSince = start, bytes = 0L), seen[1])
        // the bytes of the answer written so far, read as they are written
        assertEquals(listOf(65_536L, 131_072L, 196_608L), bytes)
        assertEquals(
            Windows.Status.Waiting(
                start + Windows.RETRY_MS, refused = false, cause = WaitCause.LOST, waitSince = start, failures = 1, host = "c.example",
                turn = 3, others = others,
            ),
            ws.status,
        )
        // the next try: the wait began where it did, one failure behind it; every server resting this time
        now = start + Windows.RETRY_MS + 1
        val at = now
        seen.clear()
        fail = OverpassFailure(emptyList(), 15 * 60 * 1000L, "every server failed lately: the first is asked again in 15 min")
        assertFalse(ws.step(core))
        assertEquals(Windows.Status.Fetching(at, source = WaitSource.PACKS, waitSince = start, failures = 1), seen[0])
        val resting = ws.status as Windows.Status.Waiting
        assertEquals(WaitCause.RESTING, resting.cause)
        assertEquals(2, resting.failures)
        assertNull(resting.host)
        assertEquals(0, resting.turn)
        // tried again when the first server is asked again, not at the doubled wait (10 min) that would ask none
        assertEquals(at + 15 * 60 * 1000L, resting.until)
        now = at + 2 * Windows.RETRY_MS + 1
        seen.clear()
        assertFalse(ws.step(core))
        assertTrue(seen.isEmpty())
        // the data comes: built, and the wait is over; the next window's wait begins afresh
        now = at + 15 * 60 * 1000L + 1
        fail = null
        assertTrue(ws.step(core))
        assertEquals(Windows.Status.Idle, ws.status)
        core.wanted = listOf(MapCore.Window(14, 8415, 5383))
        seen.clear()
        val next = now
        assertTrue(ws.step(core))
        assertEquals(Windows.Status.Fetching(next, source = WaitSource.PACKS, waitSince = next), seen[0])
    }

    @Test
    fun aWaitEndsWhereItsWindowIsNoLongerWantedAndOneComeBackToBeginsAfresh() {
        // loadfacts' review, point 3: a wait ended only at a build, so a wait come back to kept its first start and the
        // map held every window it ever waited for
        val core = Core()
        core.wanted = listOf(w)
        whole = { throw IOException("no server answered") }
        val start = now
        assertFalse(windows.step(core))
        assertEquals(start, (windows.statusOf(w) as Windows.Status.Waiting).waitSince)
        assertEquals(1, windows.waits)
        // the camera leaves: the window is no longer wanted, and its wait ends
        now += 60_000L
        core.wanted = emptyList()
        assertFalse(windows.step(core))
        assertEquals("the waits the map holds once no window is wanted", 0, windows.waits)
        // back within the window's wait after its failure: it waits again, from now
        now += 60_000L
        val back = now
        core.wanted = listOf(w)
        assertFalse(windows.step(core))
        assertEquals(back, (windows.statusOf(w) as Windows.Status.Waiting).waitSince)
        assertEquals(1, windows.waits)
        // left again, and back an hour later: tried again, its wait's start this try's
        core.wanted = emptyList()
        assertFalse(windows.step(core))
        assertEquals(0, windows.waits)
        now += 3_600_000L
        val again = now
        core.wanted = listOf(w)
        assertFalse(windows.step(core))
        assertEquals("tried again an hour on", 2, fetched.size)
        val waiting = windows.statusOf(w) as Windows.Status.Waiting
        assertEquals(again, waiting.waitSince)
        assertEquals(2, waiting.failures)
        assertEquals(1, windows.waits)
    }

    @Test
    fun twoWindowsUnderWayEachSayTheirOwnTimes() {
        // loadfacts' review, point 4: the status was the tiles' lane's while it fetched, whatever the place, so a place
        // whose window's data came showed another window's times
        val dataStarted = CountDownLatch(1)
        val tilesStarted = CountDownLatch(1)
        val release = CountDownLatch(1)
        val near = MapCore.Window(14, 8415, 5383)
        val far = MapCore.Window(14, 8416, 5383)
        val lanes = Windows(
            dir,
            fetch = { _, file -> dataStarted.countDown(); release.await(20, TimeUnit.SECONDS); file.writeBytes(whole()) },
            clock = { now },
            tiles = { x ->
                if (x == near) {
                    tilesStarted.countDown()
                    release.await(20, TimeUnit.SECONDS)
                    Windows.Tiled(nlPack, nlDate, "netherlands")
                } else {
                    null
                }
            },
        )
        val core = Core()
        core.wanted = listOf(w, near, far)
        // the nearest window's data from a server that takes its time, from t1
        val t1 = now
        val data = Thread { lanes.step(core) }.apply { start() }
        assertTrue(dataStarted.await(20, TimeUnit.SECONDS))
        // seven seconds on, the next window from its country's tiles, which take their time too
        now += 7_000L
        val t2 = now
        val tiles = Thread { lanes.step(core) }.apply { start() }
        assertTrue(tilesStarted.await(20, TimeUnit.SECONDS))
        try {
            // each window under way says its own lane's step, with its own times
            val ofW = lanes.statusOf(w) as Windows.Status.Fetching
            assertEquals(listOf(false, t1, t1), listOf(ofW.tiles, ofW.since, ofW.waitSince))
            val ofNear = lanes.statusOf(near) as Windows.Status.Fetching
            assertEquals(listOf(true, t2, t2), listOf(ofNear.tiles, ofNear.since, ofNear.waitSince))
            // a window no lane works on is in line while they work, with its own facts alone: no wait of its own begun
            assertEquals(Windows.Status.InLine(-1L, 0), lanes.statusOf(far))
        } finally {
            release.countDown()
            data.join(20_000)
            tiles.join(20_000)
        }
        assertEquals("pack 1", lanes.fileOf(w).readText())
        assertArrayEquals(nlPack, lanes.fileOf(near).readBytes())
    }

    @Test
    fun aWindowNoLaneWorksOnIsInLineWithNothingOfAnothersWhileItFetchesAndWhileItWaits() {
        // loadfacts' verdict of 14 Dec, mend 2: such a window took the lanes' status with another window's source,
        // step, next try, cause, server, turn and code
        val started = CountDownLatch(1)
        val release = CountDownLatch(1)
        val far = MapCore.Window(14, 8416, 5383)
        val busy =
            OverpassFailure(listOf(HostEnd("a.example", OverpassEnd.BUSY, 503, "HTTP 503")), null, "every one failed")
        val lanes = Windows(
            dir,
            fetch = { _, file ->
                file.writeBytes(ByteArray(4_096))
                started.countDown()
                release.await(20, TimeUnit.SECONDS)
                throw busy
            },
            clock = { now },
        )
        val core = Core()
        core.wanted = listOf(w, far)
        val data = Thread { lanes.step(core) }.apply { start() }
        assertTrue(started.await(20, TimeUnit.SECONDS))
        try {
            // the near window's data comes from Overpass, 4 KB of it so far: the far one is in line
            assertEquals(WaitSource.OVERPASS, (lanes.statusOf(w) as Windows.Status.Fetching).source)
            assertEquals(Windows.Status.InLine(-1L, 0), lanes.statusOf(far))
        } finally {
            release.countDown()
            data.join(20_000)
        }
        // the near window waits after its servers were busy: the far one is still in line, none of the near one's wait
        // in it
        val near = lanes.statusOf(w) as Windows.Status.Waiting
        assertEquals(listOf<Any?>(WaitCause.BUSY, "a.example", 503), listOf(near.cause, near.host, near.code))
        assertEquals(Windows.Status.InLine(-1L, 0), lanes.statusOf(far))
    }

    @Test
    fun theWindowOfAPlaceIsTheCoresOwnWindowOfThatTarget() {
        // the core's: tiles::tile_of(14, grid_round(lat), grid_round(lon)) of the camera's target
        // (World::want_windows), as rendertiles' Grid ports it; were the two to part, the place would read in line
        // beside its own window at work
        fun cores(p: LatLon) = MapCore.Window(14, Grid.col(Grid.round(p.lon), 14), Grid.row(Grid.round(p.lat), 14))
        val places = mutableListOf(
            LatLon(52.3739, 4.8838), LatLon(35.6812, 139.7671), LatLon(-33.8568, 151.2153), LatLon(40.7580, -73.9855),
            LatLon(-22.9519, -43.2105),
        )
        // either side of the canal ring's windows' edges, within a grid step: Mercator's tile of the point parted there
        val steps = listOf(-0.6e-7, -0.4e-7, -0.1e-7, 0.0, 0.1e-7, 0.4e-7, 0.6e-7)
        for (x in 8410..8418) for (d in steps) places += LatLon(52.3739, x / 16384.0 * 360.0 - 180.0 + d)
        for (y in 5379..5386) {
            val edge = Math.toDegrees(kotlin.math.atan(kotlin.math.sinh(Math.PI - 2.0 * Math.PI * y / 16384)))
            for (d in steps) places += LatLon(edge + d, 4.8838)
        }
        val parted = places.filter { Windows.windowAt(it) != cores(it) }
            .map { "$it: ${Windows.windowAt(it)}, the core's ${cores(it)}" }
        assertEquals("the places whose window is not the core's", emptyList<String>(), parted)
    }

    @Test
    fun aWindowThatFailedWhileOverpassWasOffSaysSoAndIsTriedOnceItIsOn() {
        // loadfacts' verdict of 14 Dec, mend 3: the failure was kept as OTHER, so once the user switched Overpass on
        // the wait read OTHER, and the window waited out its retry (5 min after a first failure, doubling at each one
        // while off)
        var off = true
        val ws = Windows(
            dir,
            fetch = { b, file ->
                fetched += b
                if (off) throw IOException("Overpass is switched off")
                file.writeBytes(whole())
            },
            clock = { now },
            overpassOff = { off },
        )
        val core = Core()
        core.wanted = listOf(w)
        assertFalse(ws.step(core))
        fun read() = MapStatusRule.windowsWait(true, { null }, { ws.statusOf(w) }) { off }!!
        assertEquals(WaitCause.SWITCHED_OFF, (ws.statusOf(w) as Windows.Status.Waiting).cause)
        assertEquals(WaitCause.SWITCHED_OFF, read().cause)
        // a minute on, the user switches Overpass on: the failure was the switch's, not OTHER
        now += 60_000L
        off = false
        assertEquals(WaitCause.SWITCHED_OFF, read().cause)
        // and the window is tried at the next step, no retry's wait
        assertTrue(ws.step(core))
        assertEquals(2, fetched.size)
        assertEquals(Windows.Status.Idle, ws.statusOf(w))
    }

    @Test
    fun aFailureOfTheServersReadsSwitchedOffWhileOverpassIsOffAndKeepsItsOwnCauseAndNextTryOnceOn() {
        var off = false
        val busy =
            OverpassFailure(listOf(HostEnd("a.example", OverpassEnd.BUSY, 503, "HTTP 503")), null, "every one failed")
        val ws = Windows(dir, fetch = { b, _ -> fetched += b; throw busy }, clock = { now }, overpassOff = { off })
        val core = Core()
        core.wanted = listOf(w)
        val start = now
        assertFalse(ws.step(core))
        fun read() = MapStatusRule.windowsWait(true, { null }, { ws.statusOf(w) }) { off }!!
        assertEquals(WaitCause.BUSY, read().cause)
        // switched off: off is why nothing comes now
        off = true
        assertEquals(WaitCause.SWITCHED_OFF, read().cause)
        // on again: its own cause, and its own next try, which a step before it waits out
        off = false
        val on = read()
        assertEquals(listOf<Any?>(WaitCause.BUSY, start + Windows.RETRY_MS), listOf(on.cause, on.nextTryMs))
        now += 60_000L
        assertFalse(ws.step(core))
        assertEquals(1, fetched.size)
    }
}
