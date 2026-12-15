package app.atlas.search

import app.atlas.geo.BBox
import app.atlas.geo.LatLon
import app.atlas.model.OsmId
import app.atlas.model.OsmType
import app.atlas.model.Place
import app.atlas.providers.Geocoder
import app.atlas.providers.Http
import app.atlas.providers.Overpass
import app.atlas.providers.OverpassArea
import app.atlas.providers.ProviderInfo
import app.atlas.providers.ProviderState
import kotlinx.coroutines.runBlocking
import mockwebserver3.Dispatcher
import mockwebserver3.MockResponse
import mockwebserver3.MockWebServer
import mockwebserver3.RecordedRequest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.net.URLDecoder

/**
 * A distance from a name (the reviewer's finding 5; Search's brief `batch-4-distance.md`): a name the stores resolve as
 * an area is that area grown by the distance, any other target is read as "near" reads its own, and where one place is
 * named so whole, it is the target and not those whose name only begins so. Each line through the engine, which
 * resolves the areas as it does for "in <name>".
 */
class DistanceFromANameTest {
    private var id = 0L

    private fun at(lat: Double, lon: Double, vararg tags: Pair<String, String>, bbox: BBox? = null) =
        Place(OsmId(OsmType.NODE, ++id), LatLon(lat, lon), mapOf(*tags), bbox)

    private fun bakery(name: String, lat: Double, lon: Double) = at(lat, lon, "shop" to "bakery", "name" to name)

    private fun cafe(name: String, lat: Double, lon: Double) = at(lat, lon, "amenity" to "cafe", "name" to name)

    // a degree of latitude is about 111.2 km
    private val world: List<Place> = listOf(
        // Amsterdam, a city with its box, and the Jordaan in it, a quarter with its own
        at(52.38, 4.88, "place" to "city", "name" to "Amsterdam", bbox = BBox(4.80, 52.34, 4.96, 52.42)),
        at(52.3775, 4.88, "place" to "neighbourhood", "name" to "Jordaan", bbox = BBox(4.870, 52.370, 4.890, 52.385)),
        bakery("J1", 52.378, 4.880), // in the Jordaan
        bakery("J2", 52.3875, 4.880), // 280 m north of it
        bakery("J4", 52.392, 4.880), // 780 m north of it
        bakery("J3", 52.41, 4.880), // 2.8 km north of it, in Amsterdam
        bakery("A1", 52.43, 4.880), // 1.1 km north of Amsterdam's box
        bakery("A2", 52.45, 4.880), // 3.3 km north of it
        // a museum, with a bakery 1 km and one 3 km from it
        at(52.25, 4.90, "tourism" to "museum", "name" to "Rijksmuseum"),
        bakery("B1", 52.259, 4.90),
        bakery("B2", 52.277, 4.90),
        // a town hall, a bakery 200 m and one 1.1 km from it
        at(52.20, 5.00, "amenity" to "townhall", "name" to "Stadhuis"),
        bakery("T1", 52.2018, 5.00),
        bakery("T2", 52.21, 5.00),
        // a terminal with a number in its name, a café 55 m and one 4 km from it
        at(52.31, 4.76, "aeroway" to "terminal", "name" to "Schiphol Terminal 2"),
        cafe("C1", 52.3105, 4.76),
        cafe("C2", 52.346, 4.76),
        // a street in Utrecht whose name begins with "Amsterdam", and a bakery by it
        at(52.10, 5.10, "highway" to "residential", "name" to "Amsterdamsestraatweg"),
        bakery("U1", 52.1004, 5.10),
        // a town the stores hold only as a place, not an area, and a street whose name begins with it
        at(52.38, 4.63, "tourism" to "attraction", "name" to "Haarlem"),
        bakery("H1", 52.389, 4.63),
        at(52.395, 4.70, "highway" to "residential", "name" to "Haarlemmerweg"),
        bakery("H2", 52.3954, 4.70),
        // The Hague (Den Haag) with its box and a bakery in it; far from it a jeweller with a bakery 100 m away
        at(52.08, 4.31, "place" to "city", "name" to "Den Haag", bbox = BBox(4.22, 52.02, 4.40, 52.13)),
        bakery("D1", 52.08, 4.31),
        at(51.90, 4.60, "shop" to "jewelry", "name" to "Juwelier"),
        bakery("G1", 51.9009, 4.60),
    )

    private val store = MemoryPlaces(world, country = null)
    private val ctx = SearchContext(location = LatLon(52.30, 4.85), lang = "en", now = Fixtures.saturday, hours = Nowhere)

    private fun search(text: String, engine: SearchEngine = SearchEngine(store), c: SearchContext = ctx) = runBlocking { engine.search(text, c) }

    private fun names(text: String): Set<String> = search(text).places.mapNotNull { it.hit.record.name() }.toSet()

    /** What the engine sends a local server for [text], online, where no place offline is of the kind. */
    private fun onlineQueries(text: String): List<String> {
        val queries = ArrayList<String>()
        MockWebServer().use { server ->
            server.dispatcher = object : Dispatcher() {
                override fun dispatch(request: RecordedRequest): MockResponse {
                    synchronized(queries) { queries += URLDecoder.decode(request.body?.utf8()?.removePrefix("data=") ?: "", "UTF-8") }
                    return MockResponse.Builder().code(200).body("""{"elements":[]}""").build()
                }
            }
            server.start()
            val overpass = Overpass(Http(policies = emptyMap()), listOf(server.url("/api/interpreter").toString()))
            search(text, SearchEngine(store, overpass = overpass), ctx.copy(online = true))
        }
        return queries
    }

    // ------------------------------------------------------------------------------------------ part 1: the engine

    /**
     * A name the stores resolve as an area is that area grown by the distance (part 1): the natural parser's
     * `Near(…, Name)` for a quarter and a town, through the engine.
     */
    @Test
    fun aDistanceFromAnAreaIsTheAreaGrownByIt() {
        // the bakery inside the Jordaan and those within 2 km of its edge, not one beyond
        assertEquals(setOf("J1", "J2", "J4"), names("bakeries within 2 km of Jordaan"))
        assertNull(search("bakeries within 2 km of Jordaan").unresolvedArea)
        // the town's bakeries and those within 2 km of its box; not the one by Amsterdamsestraatweg in Utrecht
        assertEquals(setOf("J1", "J2", "J3", "J4", "A1"), names("bakeries within 2 km of Amsterdam"))
    }

    /** Online the area's case sends the grown box, not the name. */
    @Test
    fun onlineTheAreaSendsItsGrownBox() {
        val box = BBox(4.870, 52.370, 4.890, 52.385).buffer(2000.0)
        val jordaan = onlineQueries("butchers within 2 km of Jordaan").first()
        assertTrue(jordaan, OverpassArea.Box(box).clause() in jordaan)
        assertFalse(jordaan, "Jordaan" in jordaan)
    }

    /**
     * Online, a near-name is not sent to the geocoder: it resolves from the stores alone (Search's mend E1a, 1 December).
     * The geocoder here answers one bakery's point, far from every fixture, for any name. Kept as an area, that hit
     * stood for every place of the name, and the line found what lay around it, or nothing; and the name left the phone
     * once more than on today's app. The line finds what the same engine finds with no geocoder, and the geocoder is
     * never asked for the name by itself.
     */
    @Test
    fun onlineANearNameIsNotSentToTheGeocoder() {
        val far = AnyName()
        val online = ctx.copy(online = true)
        for ((line, name, want) in listOf(
            Triple("bakeries near Rijksmuseum", "Rijksmuseum", "B1"),
            Triple("bakeries within 2 km of Haarlem", "Haarlem", "H1"),
        )) {
            val alone = search(line, SearchEngine(store), online).places.mapNotNull { it.hit.record.name() }.toSet()
            assertTrue("$line: $alone", want in alone)
            val got = search(line, SearchEngine(store, geocoder = far), online).places.mapNotNull { it.hit.record.name() }.toSet()
            assertEquals(line, alone, got)
            assertFalse("${far.asked}", far.asked.any { it.trim().equals(name, ignoreCase = true) })
        }
        // an area in the stores is grown by the distance, online as offline
        val jordaan = search("bakeries within 2 km of Jordaan", SearchEngine(store, geocoder = far), online)
        assertEquals(setOf("J1", "J2", "J4"), jordaan.places.mapNotNull { it.hit.record.name() }.toSet())
        assertFalse("${far.asked}", far.asked.any { it.trim().equals("Jordaan", ignoreCase = true) })
    }

    /** A geocoder that answers one bakery's point, far from every fixture, for any name, and says what it was asked. */
    private class AnyName : Geocoder {
        val asked = ArrayList<String>()
        override val info = ProviderInfo("test-anyname", "Any name", "", "", "")
        override val typeahead = false
        override fun state() = ProviderState.READY
        override suspend fun search(text: String, near: LatLon?, lang: String?, limit: Int, box: BBox?): List<Place> {
            synchronized(asked) { asked += text }
            return listOf(Place(OsmId(OsmType.NODE, 990_001), LatLon(51.0, 3.0), mapOf("shop" to "bakery", "name" to "Far")))
        }
        override suspend fun reverse(at: LatLon, lang: String?): Place? = null
    }

    // ------------------------------------------------------------------------------------- part 2: the evaluator

    /**
     * Where one place is named so whole, it is the target, not those whose name only begins so (part 2): a town the
     * stores hold only as a place, through the engine and by the evaluator alone.
     */
    @Test
    fun thePlaceNamedSoWholeIsTheTarget() {
        assertEquals(setOf("H1"), names("bakeries within 2 km of Haarlem"))
        val q = QueryParser.parse("bakeries within 2 km of Haarlem", now = Fixtures.saturday).query
        val hits = OfflineEvaluator(store).run(q, EvalContext(location = ctx.location, now = Fixtures.saturday, hours = Nowhere)).hits
        assertEquals(setOf("H1"), hits.mapNotNull { it.record.name() }.toSet())
    }

    // ---------------------------------------------------------------------------------- part 3: the power parser

    @Test
    fun aPlaceByItsName() {
        assertEquals(setOf("B1"), names("shop=bakery within 2km of Rijksmuseum"))
        assertEquals(setOf("B1"), names("shop=bakery within 2km of the Rijksmuseum"))
        assertEquals(setOf("B1"), names("shop=bakery around Rijksmuseum 2km"))
    }

    /**
     * D3's article (Search's M9): "the" is dropped only where the name with it names nothing, and what is left of a name
     * is never read as a kind. "Of The Hague" is the town, the lexicon's Den Haag, not "Hague" read as "bague" (rings:
     * jewellers, watch shops, department stores); "of the Rijksmuseum" holds.
     */
    @Test
    fun theArticleIsDroppedOnlyWhereTheNameWithItNamesNothing() {
        val q = QueryParser.parse("shop=bakery within 2km of The Hague", now = Fixtures.saturday).query
        assertEquals("$q", Query.Name("Den Haag"), (q as Query.Near).other)
        assertEquals(setOf("D1"), names("shop=bakery within 2km of The Hague"))
        assertEquals(Query.Name("Rijksmuseum"), (QueryParser.parse("shop=bakery within 2km of the Rijksmuseum", now = Fixtures.saturday).query as Query.Near).other)
        assertEquals(setOf("B1"), names("shop=bakery within 2km of the Rijksmuseum"))
    }

    /**
     * Without the article too a target read only by a guess is a name (Search's F3): "Hague" is no "bague", as a kind
     * misspelt alone is no kind ("supermakret"). A guess beside a kind's word written as it stands is the kind, with the
     * article or without ("train staton": the station); kinds, tags and names read as before.
     */
    @Test
    fun aTargetReadOnlyByAGuessIsAName() {
        fun near(target: String) = QueryParser.parse("shop=bakery within 2km of $target", now = Fixtures.saturday).query as Query.Near
        assertEquals(Query.Near(Query.tags("shop=bakery"), Query.Name("Hague"), 2000.0), near("Hague"))
        assertEquals(Query.Name("supermakret"), near("supermakret").other)
        for (t in listOf("train staton", "the train staton", "stadhuis", "the park", "the station", "amenity=townhall")) {
            assertFalse("$t: ${near(t).other}", near(t).other is Query.Name)
        }
        for ((t, name) in listOf(
            "Jordaan" to "Jordaan", "Rijksmuseum" to "Rijksmuseum", "Amsterdam" to "Amsterdam", "Nowhere" to "Nowhere",
            "The Hague" to "Den Haag", "the hague" to "Den Haag",
        )) assertEquals(t, Query.Name(name), near(t).other)
    }

    @Test
    fun aTag() {
        assertEquals(setOf("T1"), names("shop=bakery within 500m of amenity=townhall"))
    }

    @Test
    fun aNameWithANumber() {
        // no distance of 2 m: the line reads as on today's app, the name an area
        val bare = QueryParser.parse("amenity=cafe around Schiphol Terminal 2", now = Fixtures.saturday).query
        val parts = ArrayList<Query>()
        bare.walk { parts += it }
        assertTrue("$bare", parts.any { it is Query.InArea && it.name == "Schiphol Terminal 2" })
        assertTrue("$bare", parts.none { it is Query.Near || it is Query.Within })
        assertEquals(setOf("C1"), names("amenity=cafe around Schiphol Terminal 2 500m"))
    }

    @Test
    fun aQuarterThatIsAnAreaOnly() {
        // the bakery inside it and those within the distance of its edge, not one beyond; as its natural twin
        assertEquals(setOf("J1", "J2", "J4"), names("shop=bakery within 2km of Jordaan"))
        assertEquals(setOf("J1", "J2"), names("shop=bakery around Jordaan 500m"))
        assertNull(search("shop=bakery within 2km of Jordaan").unresolvedArea)
    }

    @Test
    fun aTownTheResolverKnows() {
        assertEquals(names("bakeries within 2 km of Amsterdam"), names("shop=bakery within 2km of Amsterdam"))
        assertEquals(setOf("J1", "J2", "J3", "J4", "A1"), names("shop=bakery within 2km of Amsterdam"))
    }

    @Test
    fun aTownTheStoresHoldOnlyAsAPlace() {
        assertEquals(setOf("H1"), names("shop=bakery within 2km of Haarlem"))
    }

    @Test
    fun aNameNobodyKnows() {
        // none as asked: the sheet shows the bakeries that come closest, saying what was let go of (the owner's rule),
        // with the engine's line that the name is unresolved
        val r = search("shop=bakery within 2km of Nobody Knows This")
        val asked = r.items.filterIsInstance<SearchItem.Structured>().single()
        assertTrue("${asked.loosened}", asked.loosened.isNotEmpty())
        assertEquals("Nobody Knows This", r.unresolvedArea)
        // a place by its name is no unresolved area
        assertNull(search("shop=bakery within 2km of Rijksmuseum").unresolvedArea)
    }

    @Test
    fun withNoDistanceTheLineReadsAsToday() {
        val q = QueryParser.parse("shop=bakery around Jordaan", now = Fixtures.saturday).query
        val parts = ArrayList<Query>()
        q.walk { parts += it }
        assertTrue("$q", parts.any { it is Query.InArea && it.name == "Jordaan" } && parts.none { it is Query.Near })
    }

    /** Online the power line's area sends its grown box, and a name what the compiler's near set builds for a name. */
    @Test
    fun onlineThePowerLinesAsTheirTwins() {
        val box = BBox(4.870, 52.370, 4.890, 52.385).buffer(2000.0)
        val jordaan = onlineQueries("shop=butcher within 2km of Jordaan").first()
        assertTrue(jordaan, OverpassArea.Box(box).clause() in jordaan)
        assertFalse(jordaan, "Jordaan" in jordaan)
        // the name's letter rows, and the places within 2 km of what they find
        val museum = onlineQueries("shop=butcher within 2km of Rijksmuseum").first()
        assertTrue(museum, "name" in museum && "around." in museum && ":2000" in museum)
    }
}
