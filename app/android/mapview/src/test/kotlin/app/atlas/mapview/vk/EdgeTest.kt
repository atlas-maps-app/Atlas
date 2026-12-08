package app.atlas.mapview.vk

import app.atlas.geo.BBox
import app.atlas.mapcore.AtTarget
import app.atlas.mapcore.MapCore
import app.atlas.mapview.CountryTiles
import app.atlas.mapview.MapController
import app.atlas.mapview.MapEngine
import app.atlas.mapview.MapStatus
import app.atlas.mapview.MapWait
import app.atlas.mapview.NoDataWhy
import app.atlas.mapview.WaitCause
import app.atlas.mapview.WaitSource
import app.atlas.mapview.vk.MapPlace.DRAWN
import app.atlas.mapview.vk.MapPlace.NEAR
import app.atlas.mapview.vk.MapPlace.WINDOWS
import app.atlas.mapview.vk.MapPlace.WORLD
import app.atlas.render.data.HostEnd
import app.atlas.render.data.OverpassEnd
import app.atlas.tiles.WorldIndex
import org.junit.After
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.ByteArrayOutputStream
import java.io.File
import java.nio.ByteBuffer
import java.nio.file.Files
import java.time.Instant

/**
 * The edge of the windows on the phone (the user, 30 October, on alpha 21: today's map there "looks different then the
 * engine", "the dark green is a different green"): the core draws every place (ENGINE.md step 3; today's map left the
 * phone on 5 November). Where a place's window has not come, its camera names the window nearest the place, so it draws
 * the windows it has around it (its own cover), and the map says what the windows are doing: taking the place from the
 * country's tiles, getting its data, building it, waiting, or that it is not on the phone offline ([MapPlace.WINDOWS]);
 * beyond the windows' reach, that a nearer view shows the map ([MapPlace.NEAR]); beyond the levels' reach, that the
 * world is on its way ([MapPlace.WORLD]).
 */
class EdgeTest {
    private val dir: File = Files.createTempDirectory("edge").toFile()
    private val windows = File(dir, "windows").apply { mkdirs() }

    /**
     * The Netherlands as packs-latest lists its tiles (packs-20261029): its pack's box, its tiles this core's, so they
     * hold its frame cells' levels.
     */
    private val netherlands = CountryTiles("netherlands", "Netherlands", BBox(2.9361, 50.7475, 7.2305, 54.0179), levels = true)

    @After
    fun clean() {
        dir.deleteRecursively()
        MapEngine.countries = emptyList()
        MapEngine.countryHolds = null
    }

    /**
     * Window 14/[x]/5383 as the core writes it (PackListTest's): its box 0.02° wide from 4.87° east, no views; or a
     * frame cell's level's tile [z]/[x]/[y] with the box given.
     */
    private fun window(
        x: Int,
        z: Int = 14,
        y: Int = 5383,
        west: Double = 4.87 + (x - 8414) * 0.02,
        wide: Double = 0.02,
        south: Double = 52.36,
        north: Double = 52.38,
    ) {
        val manifest = """{"format":"atlas-pack","version":3,"layout":"render-tiles","payload":1,"id":"window","profile":"region",
            |"bbox":{"west":$west,"south":$south,"east":${west + wide},"north":$north},"origin":{"lat":52.3667,"lon":4.8516},
            |"tz":"Europe/Amsterdam","chunks":1,"config":{"views":{}}}""".trimMargin().toByteArray()
        val out = ByteArrayOutputStream()
        out.write("ATLASPCK".toByteArray(Charsets.US_ASCII))
        out.write(byteArrayOf(0, 3, 0, 0))
        out.write(ByteBuffer.allocate(8).putInt(manifest.size).putInt(0).array())
        out.write(manifest)
        out.write(ByteArray(48) { it.toByte() })
        File(windows, "$z-$x-$y.atlas").writeBytes(out.toByteArray())
    }

    /** The two windows of the canal ring's south (4.87° to 4.91° east), as on a phone that has taken nothing else yet. */
    private fun twoWindows(): PackList {
        window(8414)
        window(8415)
        return PackList(windows = { windows }).also { it.load() }
    }

    @Test
    fun beyondTheLastWindowWithinTheCountryTheCoreDrawsItsOwnCoverWhileTheWindowComes() {
        val list = twoWindows()
        MapEngine.countries = listOf(netherlands)
        // the Plantage, east of the last window: no window holds it, the country's tiles do
        val lat = 52.3662
        val lon = 4.9150
        assertNull(list.choose(lat, lon))
        // its window wanted (the core's fact at the target): the windows' place, whatever draws there meanwhile (its
        // frame cell's level, standing in or coming, the world under the cover, nothing), and the windows' line
        for (drawn in AtTarget.Drawn.entries) {
            for (standIn in listOf(false, true)) {
                val at = AtTarget.of(drawn, AtTarget.Wants.WINDOW, AtTarget.Reach.WINDOWS, standIn)
                assertEquals("$at", WINDOWS, MapPlace.of(at, levels = true))
            }
        }
        // the camera names the window nearest the place, which the core draws with its frame cell's pack: its own cover
        assertEquals("window/14/8415/5383", list.named(lat, lon)?.id)
        // on a window, as before: its own, drawn, nothing wanted
        assertEquals("window/14/8414/5383", list.named(52.37, 4.88)?.id)
        assertEquals(DRAWN, MapPlace.of(AtTarget.of(AtTarget.Drawn.WINDOW, AtTarget.Wants.NOTHING, AtTarget.Reach.WINDOWS), levels = true))
    }

    @Test
    fun beyondTheReachOfWhatIsOnThePhoneTheMapSaysWhyItIsEmpty() {
        // within a country the core draws its frame cells' levels beyond the windows' reach (ENGINE.md one pack per
        // country, step 7): one not on the phone yet is wanted, and comes as windows do
        assertEquals(WINDOWS, MapPlace.of(AtTarget.of(AtTarget.Drawn.NOTHING, AtTarget.Wants.LEVEL, AtTarget.Reach.LEVELS), levels = true))
        assertEquals(WINDOWS, MapPlace.of(AtTarget.of(AtTarget.Drawn.WORLD, AtTarget.Wants.LEVEL, AtTarget.Reach.LEVELS), levels = true))
        // the place's level drawn: drawn, however far (the L13 that holds the target from 10 km, the core's cover)
        assertEquals(DRAWN, MapPlace.of(AtTarget.of(AtTarget.Drawn.LEVEL, AtTarget.Wants.NOTHING, AtTarget.Reach.LEVELS), levels = true))
        // 10 km over window 8414 with levels off (a country's tiles of another core): the core draws the window's own
        // tile to its cover's 12 km, nothing wanted, so the place is drawn (it was NEAR, "Zoom in", from 9 km on)
        assertEquals(DRAWN, MapPlace.of(AtTarget.of(AtTarget.Drawn.WINDOW, AtTarget.Wants.NOTHING, AtTarget.Reach.LEVELS), levels = true))
        // a place still coming from the phone's own tiles (its tile not resident, another standing in): drawn, the
        // picture's status says it is loading
        assertEquals(DRAWN, MapPlace.of(AtTarget.of(AtTarget.Drawn.WINDOW, AtTarget.Wants.NOTHING, AtTarget.Reach.WINDOWS, standIn = true), levels = true))
        // Lille, south of the Netherlands' box (CI's away script): from 430 m its window is wanted; from 6 km nothing is
        // drawn and none wanted, beyond the windows' 4.7 km, so a nearer view shows the map (it was WINDOWS to 9 km,
        // with no line while nothing came)
        assertEquals(WINDOWS, MapPlace.of(AtTarget.of(AtTarget.Drawn.NOTHING, AtTarget.Wants.WINDOW, AtTarget.Reach.WINDOWS), levels = true))
        assertEquals(NEAR, MapPlace.of(AtTarget.of(AtTarget.Drawn.NOTHING, AtTarget.Wants.NOTHING, AtTarget.Reach.LEVELS), levels = true))
        // beyond the cover's reach, nothing drawn: the world's place
        assertEquals(WORLD, MapPlace.of(AtTarget.of(AtTarget.Drawn.NOTHING, AtTarget.Wants.NOTHING, AtTarget.Reach.WORLD), levels = true))
        // before any frame said a place: drawn, the picture's status (the start's paper)
        assertEquals(DRAWN, MapPlace.of(AtTarget.NONE, levels = true))
        // with nothing listed, the camera names no pack
        assertNull(PackList(windows = { File(dir, "none") }).also { it.load() }.named(52.37, 4.88))
    }

    @Test
    fun whereTheCoreDrawsAndWantsNothingWithinTheWindowsReachThePlaceIsTheWindowsAndTheyTellWhy() {
        // nothing drawn, nothing wanted, within the windows' reach: the core wants a window wherever no pack has the
        // place, so this comes only inside a pack's box where its data has nothing, or from a frame before the windows
        // wanted were looked at again; it reads WINDOWS, and the windows' status says what comes
        val odd = AtTarget.of(AtTarget.Drawn.NOTHING, AtTarget.Wants.NOTHING, AtTarget.Reach.WINDOWS)
        assertEquals(1, odd.packed)
        assertEquals(WINDOWS, MapPlace.of(odd, levels = true))
        // no windows in this process: no map data comes
        val none = MapStatusRule.place(WINDOWS, online = { true }, windowsOn = { false }, windows = { null })
        assertEquals(MapStatus.NoData(MapController.NO_DATA, NoDataWhy.NO_DATA), none)
        // the windows resting: no status of the place's, so the map says the picture's
        assertNull(MapStatusRule.place(WINDOWS, online = { true }, windowsOn = { true }, windows = { null }))
        // and under it, what shows: nothing
        assertEquals(MapWait.Under.NOTHING, MapStatusRule.under(odd))
    }

    @Test
    fun theFactsIntIsTheCoresBitForBit() {
        // scene/AtTarget.hpp's layout (at_target_test pins the same ints): bit 0 known, 1-2 drawn, 3 stand-in, 4-5 wants,
        // 6-7 reach
        assertEquals(1 or (3 shl 1) or (1 shl 6), AtTarget.of(AtTarget.Drawn.WINDOW, AtTarget.Wants.NOTHING, AtTarget.Reach.LEVELS).packed)
        assertEquals(1 or (1 shl 6), AtTarget.of(AtTarget.Drawn.NOTHING, AtTarget.Wants.NOTHING, AtTarget.Reach.LEVELS).packed)
        assertEquals(1 or (2 shl 4), AtTarget.of(AtTarget.Drawn.NOTHING, AtTarget.Wants.WINDOW, AtTarget.Reach.WINDOWS).packed)
        assertEquals(1 or (2 shl 1) or (1 shl 3) or (2 shl 4), AtTarget.of(AtTarget.Drawn.LEVEL, AtTarget.Wants.WINDOW, AtTarget.Reach.WINDOWS, standIn = true).packed)
        assertEquals(1 or (1 shl 1) or (2 shl 6), AtTarget.of(AtTarget.Drawn.WORLD, AtTarget.Wants.NOTHING, AtTarget.Reach.WORLD).packed)
        val at = AtTarget(1 or (2 shl 1) or (1 shl 3) or (1 shl 4) or (1 shl 6))
        assertTrue(at.known)
        assertEquals(AtTarget.Drawn.LEVEL, at.drawn)
        assertTrue(at.standIn)
        assertEquals(AtTarget.Wants.LEVEL, at.wants)
        assertEquals(AtTarget.Reach.LEVELS, at.reach)
        assertFalse(AtTarget.NONE.known)
        assertEquals(0, AtTarget.NONE.packed)
    }

    @Test
    fun whileAWindowComesTheWaitSaysWhatShowsUnderIt() {
        // the core's fact at the target: the world under the cover, the country's levels, or nothing
        val world = AtTarget.of(AtTarget.Drawn.WORLD, AtTarget.Wants.WINDOW, AtTarget.Reach.WINDOWS)
        val level = AtTarget.of(AtTarget.Drawn.LEVEL, AtTarget.Wants.WINDOW, AtTarget.Reach.WINDOWS, standIn = true)
        val nothing = AtTarget.of(AtTarget.Drawn.NOTHING, AtTarget.Wants.WINDOW, AtTarget.Reach.WINDOWS)
        assertEquals(MapWait.Under.WORLD, MapStatusRule.under(world))
        assertEquals(MapWait.Under.LEVELS, MapStatusRule.under(level))
        assertEquals(MapWait.Under.NOTHING, MapStatusRule.under(nothing))
        assertNull(MapStatusRule.under(AtTarget.NONE))
    }

    @Test
    fun theWorldIsListedOnceItsHeadsAreOnThePhoneAndWhereItDrawsTheCameraThePlaceIsDrawn() {
        // the world's folder as WorldFetch keeps it: the index (one fine pack) and the globe (ENGINE.md step 6); the pack
        // is listed once its head is in the world's cache, as a remote pack of its SHA-256 and length
        val world = File(dir, "world").apply { mkdirs() }
        val sha = ByteArray(WorldIndex.HASH_BYTES) { it.toByte() }
        val fine = WorldIndex.Entry(6, 33, 21, 9, 11, 0, 20, 80, 1, IntArray(4), sha)
        File(world, "world.idx").outputStream().use { WorldIndex(Instant.EPOCH, listOf(WorldIndex.Part("world-mid.000", 100)), listOf(fine)).write(it) }
        File(world, PackList.WORLD_GLOBE).writeBytes(ByteArray(10))
        var held = false
        val asked = ArrayList<ByteArray>()
        val list = PackList(windows = { windows }, world = { world }, worldHeld = { ids -> asked += ids; BooleanArray(ids.size) { held } })
        list.load()
        // the globe alone while the pack's head is not on the phone
        assertEquals(listOf("world-globe 4"), list.worldRefs.map { "${it.id} ${it.kind}" })
        assertArrayEquals(sha, asked.single())
        held = true
        val revision = list.revision
        list.load()
        assertTrue(list.revision > revision)
        assertTrue(list.hasWorld)
        assertEquals(
            listOf("world/6/33/21 3 0 80", "world-globe 4"),
            list.worldRefs.map { r -> if (r.kind == MapCore.PackRef.WORLD_MID) "${r.id} ${r.kind} ${r.offset} ${r.length}" else "${r.id} ${r.kind}" },
        )
        val ref = list.refs().first { it.id == "world/6/33/21" }
        assertEquals("", ref.path)
        assertArrayEquals(sha, ref.identity)
        // beyond the world's start the core draws every camera from it, in a country or not, over land or the open sea:
        // the world drawn at the target, the place drawn (the core's fact; the world is no pack a camera names)
        assertNull(list.named(50.6292, 3.0573))
        assertEquals(DRAWN, MapPlace.of(AtTarget.of(AtTarget.Drawn.WORLD, AtTarget.Wants.NOTHING, AtTarget.Reach.WORLD), levels = true))
        // where no country's levels are (the camera's flag: MapEngine.worldUnder) the world lies under the cover from
        // every distance, so beyond the windows' reach the world draws the camera where it has the place's fine pack
        assertEquals(DRAWN, MapPlace.of(AtTarget.of(AtTarget.Drawn.WORLD, AtTarget.Wants.NOTHING, AtTarget.Reach.LEVELS), levels = true))
        // and within the windows' reach the window is wanted over it
        assertEquals(WINDOWS, MapPlace.of(AtTarget.of(AtTarget.Drawn.WORLD, AtTarget.Wants.WINDOW, AtTarget.Reach.WINDOWS), levels = true))
        // where the world has no fine pack of the place, nothing drawn there: a nearer view shows the map
        assertEquals(NEAR, MapPlace.of(AtTarget.of(AtTarget.Drawn.NOTHING, AtTarget.Wants.NOTHING, AtTarget.Reach.LEVELS), levels = true))
        // a new version's index names the pack by another SHA-256: listed anew once that head is on the phone
        val again = WorldIndex.Entry(6, 33, 21, 9, 11, 0, 20, 80, 1, IntArray(4), ByteArray(WorldIndex.HASH_BYTES) { 7 })
        File(world, "world.idx").outputStream().use { WorldIndex(Instant.EPOCH, listOf(WorldIndex.Part("world-mid.000", 100)), listOf(again)).write(it) }
        val before = list.revision
        list.load()
        assertTrue(list.revision > before)
        assertArrayEquals(again.sha256, list.refs().first { it.id == "world/6/33/21" }.identity)
        // with no head in the cache and without the globe, the world is gone
        held = false
        File(world, PackList.WORLD_GLOBE).delete()
        list.load()
        assertFalse(list.hasWorld)
        // so nothing draws beyond the world's start: the world's place, on its way or with the first connection
        assertEquals(WORLD, MapPlace.of(AtTarget.of(AtTarget.Drawn.NOTHING, AtTarget.Wants.NOTHING, AtTarget.Reach.WORLD), levels = true))
    }

    @Test
    fun theTerrainsPacksAreListedOnceTheirHeadsAreOnThePhoneApartFromTheMap() {
        // the terrain's folder as TerrainFetch keeps it (ENGINE.md part 6, step 2): two regions' indexes, Amsterdam's
        // L9 block in each (a border's block two regions hold), and terrain.json beside them; a pack is listed once its
        // head is in the world's cache, as a remote terrain pack of its SHA-256 and length, its id the core's
        val terrain = File(dir, "terrain").apply { mkdirs() }
        val nl = ByteArray(WorldIndex.HASH_BYTES) { 1 }
        val de = ByteArray(WorldIndex.HASH_BYTES) { 2 }
        fun index(region: String, vararg entries: WorldIndex.Entry) =
            File(terrain, "$region-terrain.idx").outputStream().use { WorldIndex(Instant.EPOCH, listOf(WorldIndex.Part("$region-terrain.000", 1_000)), entries.toList()).write(it) }
        index("netherlands", WorldIndex.Entry(9, 262, 168, 12, 14, 0, 0, 400, 21, IntArray(4), nl), WorldIndex.Entry(9, 263, 168, 12, 14, 0, 400, 300, 21, IntArray(4), ByteArray(32) { 3 }))
        index("germany", WorldIndex.Entry(9, 262, 168, 12, 14, 0, 100, 500, 21, IntArray(4), de))
        File(terrain, "terrain.json").writeText("{}")
        File(terrain, "netherlands-terrain.idx.download").writeBytes(ByteArray(10))
        val held = HashSet<List<Byte>>()
        val list = PackList(windows = { windows }, worldHeld = { ids -> BooleanArray(ids.size) { ids[it].toList() in held } }, terrain = { terrain })
        list.load()
        assertEquals(emptyList<MapCore.PackRef>(), list.terrainRefs)
        held += nl.toList()
        held += de.toList()
        val revision = list.revision
        list.load()
        assertTrue(list.revision > revision)
        assertEquals(
            listOf("terrain/germany-terrain/9/262/168 5 0 500", "terrain/netherlands-terrain/9/262/168 5 0 400"),
            list.terrainRefs.map { "${it.id} ${it.kind} ${it.offset} ${it.length}" },
        )
        val ref = list.refs().first { it.id == "terrain/netherlands-terrain/9/262/168" }
        assertEquals("", ref.path)
        assertArrayEquals(nl, ref.identity)
        // the terrain is no world, no pack a camera names, and holds no camera's target
        assertFalse(list.hasWorld)
        assertNull(list.named(52.37, 4.88))
        assertNull(list.choose(52.37, 4.88))
        // the same heads again: nothing new for the core; a region's index gone (a new release that no longer names it)
        val same = list.revision
        list.load()
        assertEquals(same, list.revision)
        File(terrain, "germany-terrain.idx").delete()
        list.load()
        assertTrue(list.revision > same)
        assertEquals(listOf("terrain/netherlands-terrain/9/262/168"), list.terrainRefs.map { it.id })
    }

    @Test
    fun aLevelWantedWhereNoCountrysTilesHoldItIsNotOnItsWay() {
        // the core wants a frame cell's level wherever no pack on the phone holds the place (World::want_levels),
        // Lille's and Antwerp's too, but only a country's tiles hold one (MapEngine.levelsAt): elsewhere none comes.
        // CI's world script read "No map data here" under the cover and beyond the border at 12 km, and never rested
        val lille = doubleArrayOf(50.6292, 3.0573)
        val antwerp = doubleArrayOf(51.2194, 4.4025)
        val westerkerk = doubleArrayOf(52.3747, 4.8838)
        MapEngine.countries = listOf(netherlands)
        MapEngine.countryHolds = MapEngine.CountryHolds { c, lat, _ -> c.id == "netherlands" && lat > 51.3 }
        val nothing = AtTarget.of(AtTarget.Drawn.NOTHING, AtTarget.Wants.LEVEL, AtTarget.Reach.LEVELS)
        val world = AtTarget.of(AtTarget.Drawn.WORLD, AtTarget.Wants.LEVEL, AtTarget.Reach.LEVELS)
        // within the country's tiles: on its way, as a window
        assertEquals(WINDOWS, MapPlace.at(nothing, westerkerk[0], westerkerk[1]))
        assertEquals(WINDOWS, MapPlace.at(world, westerkerk[0], westerkerk[1]))
        // beyond them: nothing drawn, the map nearer (6 km over Lille); the world drawn, drawn, the picture's status
        assertEquals(NEAR, MapPlace.at(nothing, lille[0], lille[1]))
        assertEquals(NEAR, MapPlace.at(nothing, antwerp[0], antwerp[1]))
        assertEquals(DRAWN, MapPlace.at(world, antwerp[0], antwerp[1]))
        assertEquals(WORLD, MapPlace.at(AtTarget.of(AtTarget.Drawn.NOTHING, AtTarget.Wants.LEVEL, AtTarget.Reach.WORLD), lille[0], lille[1]))
        // a window wanted is on its way anywhere: the phone builds it
        assertEquals(WINDOWS, MapPlace.at(AtTarget.of(AtTarget.Drawn.NOTHING, AtTarget.Wants.WINDOW, AtTarget.Reach.WINDOWS), lille[0], lille[1]))
        // before the published list is read no country's tiles are known to hold anything: no level comes yet
        MapEngine.countries = emptyList()
        assertEquals(NEAR, MapPlace.at(nothing, westerkerk[0], westerkerk[1]))
    }

    @Test
    fun withinACountrysBoxBeyondItsBorderNoLevelsAreOnceItsTilesIndexSaysSo() {
        val antwerp = doubleArrayOf(51.2194, 4.4025)
        val westerkerk = doubleArrayOf(52.3747, 4.8838)
        MapEngine.countries = listOf(netherlands)
        // the box alone, until the country's tiles' index is on the phone: Antwerp counts as the Netherlands', its
        // levels on their way out to their reach, and no world under the cover
        MapEngine.countryHolds = MapEngine.CountryHolds { _, _, _ -> null }
        assertEquals(netherlands, MapEngine.levelsAt(antwerp[0], antwerp[1]))
        assertFalse(MapEngine.worldUnder(antwerp[0], antwerp[1]))
        // the index lists no window there (the country's data ends at its border, here drawn at 51.3° north)
        MapEngine.countryHolds = MapEngine.CountryHolds { c, lat, _ -> c.id == "netherlands" && lat > 51.3 }
        assertNull(MapEngine.levelsAt(antwerp[0], antwerp[1]))
        assertTrue(MapEngine.worldUnder(antwerp[0], antwerp[1]))
        assertEquals("the box still names the country", netherlands, MapEngine.countryAt(antwerp[0], antwerp[1]))
        assertEquals(netherlands, MapEngine.levelsAt(westerkerk[0], westerkerk[1]))
        assertFalse(MapEngine.worldUnder(westerkerk[0], westerkerk[1]))
        // a country without levels for this core has none anywhere, whatever its index lists
        MapEngine.countries = listOf(netherlands.copy(levels = false))
        assertTrue(MapEngine.worldUnder(westerkerk[0], westerkerk[1]))
        // and where two countries' boxes hold a place, the one whose tiles hold it has its levels
        val belgium = CountryTiles("belgium", "Belgium", BBox(2.5, 49.4, 6.5, 51.6), levels = true)
        MapEngine.countries = listOf(netherlands, belgium)
        MapEngine.countryHolds = MapEngine.CountryHolds { c, lat, _ -> if (c.id == "netherlands") lat > 51.3 else lat <= 51.3 }
        assertEquals(belgium, MapEngine.levelsAt(antwerp[0], antwerp[1]))
        assertFalse(MapEngine.worldUnder(antwerp[0], antwerp[1]))
    }

    @Test
    fun theWaitNamesACountryOnlyWhereItsTilesIndexSaysTheyHoldThePlace() {
        // the notes of 6-3 (H1): the line said "from the Netherlands map" where the place was not the Netherlands', its
        // box reaching beyond the border (Antwerp)
        val antwerp = doubleArrayOf(51.2194, 4.4025)
        val westerkerk = doubleArrayOf(52.3747, 4.8838)
        val fromTiles = Windows.Status.Fetching(1_000L, tiles = true)
        fun line(at: DoubleArray) = Windows.line(true, fromTiles, 0L, MapEngine.countryNamedAt(at[0], at[1])?.name)
        MapEngine.countries = listOf(netherlands)
        // no index set: unknown, so none is named, though the box holds both places
        assertNull(MapEngine.countryNamedAt(westerkerk[0], westerkerk[1]))
        assertEquals("Getting this area's map…", line(westerkerk))
        // the country's tiles' index not on the phone: unknown
        MapEngine.countryHolds = MapEngine.CountryHolds { _, _, _ -> null }
        assertNull(MapEngine.countryNamedAt(westerkerk[0], westerkerk[1]))
        assertEquals("Getting this area's map…", line(antwerp))
        // the index says: the Westerkerk's tiles are the Netherlands', Antwerp's are not (the border here at 51.3° north)
        MapEngine.countryHolds = MapEngine.CountryHolds { c, lat, _ -> c.id == "netherlands" && lat > 51.3 }
        assertEquals(netherlands, MapEngine.countryNamedAt(westerkerk[0], westerkerk[1]))
        assertEquals("Getting this area from the Netherlands map…", line(westerkerk))
        assertNull("Antwerp, in the Netherlands' box beyond its border", MapEngine.countryNamedAt(antwerp[0], antwerp[1]))
        assertEquals("Getting this area's map…", line(antwerp))
        assertEquals("the box still names the country", netherlands, MapEngine.countryAt(antwerp[0], antwerp[1]))
        // two boxes hold Antwerp: the country whose tiles hold it is named
        val belgium = CountryTiles("belgium", "Belgium", BBox(2.5, 49.4, 6.5, 51.6), levels = true)
        MapEngine.countries = listOf(netherlands, belgium)
        MapEngine.countryHolds = MapEngine.CountryHolds { c, lat, _ -> if (c.id == "netherlands") lat > 51.3 else lat <= 51.3 }
        assertEquals(belgium, MapEngine.countryNamedAt(antwerp[0], antwerp[1]))
        assertEquals("Getting this area from the Belgium map…", line(antwerp))
    }

    @Test
    fun theCountryOfAPlaceIsThePublishedPackWhoseBoxHoldsIt() {
        MapEngine.countries = listOf(netherlands)
        assertEquals(netherlands, MapEngine.countryAt(52.3747, 4.8838)) // the Westerkerk
        assertEquals(netherlands, MapEngine.countryAt(50.8514, 5.6910)) // Maastricht, in the box's south-east
        assertNull(MapEngine.countryAt(50.6292, 3.0573)) // Lille
        assertNull(MapEngine.countryAt(48.8566, 2.3522)) // Paris
    }

    @Test
    fun aWholePictureWhoseTilesStillFadeIsReadyOnceItShows() {
        val fading = object : CorePicture {
            override val complete = false
            override val whole = true
        }
        val cover = StartCover()
        // the start's paper not yet fading from the picture: loading
        assertEquals(MapStatus.Loading(null), MapStatusRule.drawn(fading, cover))
        // its fade begun, the core's picture shows under it: ready, though tiles still fade in, and the paper too
        cover.update(0, coreReady = true)
        assertTrue(cover.showing)
        assertFalse(cover.started)
        assertEquals(MapStatus.Ready, MapStatusRule.drawn(fading, cover))
        // a picture that still lacks a tile is loading
        val lacking = object : CorePicture {
            override val complete = false
            override val whole = false
        }
        assertEquals(MapStatus.Loading(null), MapStatusRule.drawn(lacking, cover))
    }

    @Test
    fun whereTheStatusIsReadyThePictureSettlesOnlyOnceItIsCompleteAsBeforeReadyMeantWhole() {
        val fading = object : CorePicture {
            override val complete = false
            override val whole = true
        }
        val final = object : CorePicture {
            override val complete = true
            override val whole = true
        }
        // the start's paper gone: the core's picture shows alone
        val cover = StartCover()
        var now = 0L
        while (cover.update(now, coreReady = true)) now += 16L
        assertTrue(cover.started)
        // the windows' place while they rest: its status the picture's, ready at the whole picture though its tiles
        // still fade; settled only once the picture is complete, as where the core draws the place
        val ready = MapStatusRule.drawn(fading, cover)
        assertEquals(MapStatus.Ready, ready)
        assertFalse("a whole picture whose tiles still fade", MapStatusRule.settled(WINDOWS, ready, false, fading, cover))
        assertTrue("the complete picture", MapStatusRule.settled(WINDOWS, ready, false, final, cover))
        assertFalse(MapStatusRule.settled(DRAWN, ready, false, fading, cover))
        assertTrue(MapStatusRule.settled(DRAWN, ready, false, final, cover))
        // a place with no data settles as it did, whatever the picture; one whose window comes does not
        val zoomIn = MapStatus.NoData(MapController.ZOOM_IN, NoDataWhy.ZOOM_IN)
        assertTrue(MapStatusRule.settled(NEAR, zoomIn, false, fading, cover))
        assertFalse(MapStatusRule.settled(WINDOWS, MapStatus.Loading("Netherlands"), true, final, cover))
    }

    @Test
    fun whereTheCoreHasNoTilesTheMapSaysWhatThePlaceAndTheWindowsAre() {
        val none: () -> MapStatus? = { null }
        assertNull(MapStatusRule.place(DRAWN, { true }, { true }, none))
        assertEquals(MapStatus.NoData(MapController.ZOOM_IN, NoDataWhy.ZOOM_IN), MapStatusRule.place(NEAR, { true }, { true }, none))
        assertEquals(MapStatus.Downloading(MapController.WORLD, -1, -1), MapStatusRule.place(WORLD, { true }, { true }, none))
        assertEquals(
            MapStatus.NoData(MapController.WORLD_OFFLINE, NoDataWhy.WORLD_OFFLINE),
            MapStatusRule.place(WORLD, { false }, { true }, none),
        )
        assertEquals(MapStatus.NoData(MapController.NO_DATA, NoDataWhy.NO_DATA), MapStatusRule.place(WINDOWS, { true }, { false }, none))
        assertNull(MapStatusRule.place(WINDOWS, { true }, { true }, none))
        // the windows' place: offline, a pack coming, or what the windows do
        val since = 1_000L
        fun windows(s: Windows.Status?, online: Boolean = true, coming: MapEngine.PackComing? = null) =
            MapStatusRule.windows(online, { coming }, { "Netherlands" }, { s })
        assertEquals(MapStatus.NoData("offline, and this area is not on the phone yet", NoDataWhy.OFFLINE), windows(null, online = false))
        val paris = MapEngine.PackComing("Paris", 48.8, 2.2, 48.9, 2.5, 4_200_000L, 10_000_000L)
        assertEquals(MapStatus.Downloading("Paris", 4_200_000L, 10_000_000L), windows(Windows.Status.Idle, coming = paris))
        assertEquals(MapStatus.Downloading("Netherlands", -1, -1), windows(Windows.Status.Fetching(since, tiles = true)))
        assertEquals(MapStatus.Downloading("Netherlands", -1, -1, building = true), windows(Windows.Status.Fetching(since)))
        assertEquals(MapStatus.Downloading("Netherlands", -1, -1, building = true), windows(Windows.Status.Building(since)))
        assertEquals(
            MapStatus.Downloading("this area", -1, -1, building = true),
            MapStatusRule.windows(true, { null }, { null }, { Windows.Status.Building(since) }),
        )
        // the windows waiting after a failure: on its way still, never Ready (loadfacts); resting: nothing said here
        assertEquals(MapStatus.Loading("Netherlands"), windows(Windows.Status.Waiting(since + 150_000L, refused = false)))
        assertEquals(MapStatus.Loading("Netherlands"), windows(Windows.Status.Waiting(since + 86_400_000L, refused = true)))
        assertNull(windows(Windows.Status.Idle))
    }

    @Test
    fun whatTheMapWaitsForIsSaidBesideItAsFacts() {
        // the core's picture, until it is whole and shows; nothing once ready
        assertEquals(MapWait(MapWait.Phase.PICTURE), MapStatusRule.drawnWait(MapStatus.Loading(null)))
        assertNull(MapStatusRule.drawnWait(MapStatus.Ready))
        // the place: nothing comes where the core draws it or beyond the windows' reach; the world's map, on its way or
        // with the first connection
        val none: () -> MapWait? = { null }
        assertNull(MapStatusRule.placeWait(DRAWN, { true }, none))
        assertNull(MapStatusRule.placeWait(NEAR, { true }, none))
        assertEquals(MapWait(MapWait.Phase.WORLD), MapStatusRule.placeWait(WORLD, { true }, none))
        assertEquals(MapWait(MapWait.Phase.WORLD, cause = WaitCause.OFFLINE), MapStatusRule.placeWait(WORLD, { false }, none))
        assertNull(MapStatusRule.placeWait(WINDOWS, { true }, none))
        // the windows' place: offline, a pack coming, or what the windows do, every time on the windows' clock
        fun wait(s: Windows.Status?, online: Boolean = true, coming: MapEngine.PackComing? = null, off: Boolean = false) =
            MapStatusRule.windowsWait(online, { coming }, { s }) { off }
        assertEquals(MapWait(MapWait.Phase.OFFLINE, cause = WaitCause.OFFLINE), wait(null, online = false))
        val paris = MapEngine.PackComing("Paris", 48.8, 2.2, 48.9, 2.5, 4_200_000L, 10_000_000L)
        assertEquals(MapWait(MapWait.Phase.PACK, bytes = 4_200_000L, totalBytes = 10_000_000L), wait(Windows.Status.Idle, coming = paris))
        assertEquals(
            MapWait(MapWait.Phase.GETTING, source = WaitSource.TILES, sinceMs = 1_000L, stepSinceMs = 1_000L),
            wait(Windows.Status.Fetching(1_000L, tiles = true)),
        )
        assertEquals(
            MapWait(MapWait.Phase.GETTING, source = WaitSource.PACKS, sinceMs = 1_000L, stepSinceMs = 3_000L, failures = 1),
            wait(Windows.Status.Fetching(3_000L, source = WaitSource.PACKS, waitSince = 1_000L, failures = 1)),
        )
        assertEquals(
            MapWait(MapWait.Phase.GETTING, source = WaitSource.OVERPASS, sinceMs = 1_000L, stepSinceMs = 4_000L, bytes = 65_536L),
            wait(Windows.Status.Fetching(4_000L, waitSince = 1_000L, bytes = 65_536L)),
        )
        assertEquals(
            MapWait(MapWait.Phase.BUILDING, sinceMs = 1_000L, stepSinceMs = 9_000L),
            wait(Windows.Status.Building(9_000L, waitSince = 1_000L)),
        )
        val others = listOf(
            HostEnd("a.example", OverpassEnd.BUSY, 502, "HTTP 502"),
            HostEnd("b.example", OverpassEnd.NO_ANSWER, null, "timeout"),
        )
        assertEquals(
            MapWait(
                MapWait.Phase.WAITING, cause = WaitCause.LOST, sinceMs = 1_000L, host = "c.example", turn = 3, others = others,
                failures = 2, nextTryMs = 601_000L,
            ),
            wait(
                Windows.Status.Waiting(
                    601_000L, refused = false, cause = WaitCause.LOST, waitSince = 1_000L, failures = 2, host = "c.example", turn = 3,
                    others = others,
                ),
            ),
        )
        assertNull(wait(Windows.Status.Idle))
        // Overpass switched off in Settings: the wait after a failure is that, typed where the pill says it ("Overpass is
        // switched off"); the core's refusal stays the core's, and a fetch under way is no wait
        val failedOff = Windows.Status.Waiting(601_000L, refused = false, cause = WaitCause.OTHER, waitSince = 1_000L)
        assertEquals(WaitCause.SWITCHED_OFF, wait(failedOff, off = true)?.cause)
        assertEquals(WaitCause.OTHER, wait(failedOff)?.cause)
        assertEquals(WaitCause.CORE_REFUSED, wait(Windows.Status.Waiting(601_000L, refused = true), off = true)?.cause)
        assertNull(wait(Windows.Status.Fetching(4_000L), off = true)?.cause)
    }

    @Test
    fun whereThePlacesWindowHasNotComeTheMapSaysWhatTheWindowsAreDoing() {
        val since = 1_000L
        assertEquals("Getting this area from the Netherlands map…", Windows.line(true, Windows.Status.Fetching(since, tiles = true), 0L, "Netherlands"))
        assertEquals("Getting this area's map…", Windows.line(true, Windows.Status.Fetching(since, tiles = true), 0L, null))
        assertEquals("Getting this area from OpenStreetMap…", Windows.line(true, Windows.Status.Fetching(since), 0L, "Netherlands"))
        assertEquals("Building the map here…", Windows.line(true, Windows.Status.Building(since), 0L, "Netherlands"))
        // the place's own pack on its way (the app fetches it apart from the windows): which map, and how far
        assertEquals("Downloading the map of Paris… 42 %", Windows.packLine("Paris", 4_200_000L, 10_000_000L))
        assertEquals("Downloading the map of Paris… 0 %", Windows.packLine("Paris", 0L, 10_000_000L))
        assertEquals("Downloading the map of Paris…", Windows.packLine("Paris", 0L, -1L))
        assertEquals(
            "OpenStreetMap's servers are busy · trying again in 3 min",
            Windows.line(true, Windows.Status.Waiting(since + 150_000L, refused = false), 150_000L, "Netherlands"),
        )
        assertEquals("This area's data could not be built", Windows.line(true, Windows.Status.Waiting(since, refused = true), 0L, null))
        // with Overpass switched off in the sources, no server is waited for: no pack holds the place
        assertEquals(
            "No pack holds this area, and Overpass is switched off",
            Windows.line(true, Windows.Status.Waiting(since + 150_000L, refused = false), 150_000L, "Netherlands", overpassOff = true),
        )
        assertEquals("This area's data could not be built", Windows.line(true, Windows.Status.Waiting(since, refused = true), 0L, null, overpassOff = true))
        assertEquals("Offline · this area is not on the phone yet", Windows.line(false, null, 0L, "Netherlands"))
        assertEquals("Offline · this area is not on the phone yet", Windows.line(false, Windows.Status.Idle, 0L, null))
        // resting windows: nothing to say
        assertNull(Windows.line(true, Windows.Status.Idle, 0L, "Netherlands"))
        assertNull(Windows.line(true, null, 0L, "Netherlands"))
    }
}
