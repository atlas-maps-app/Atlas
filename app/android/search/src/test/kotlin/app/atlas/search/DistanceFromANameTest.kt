package app.atlas.search

import app.atlas.geo.BBox
import app.atlas.geo.LatLon
import app.atlas.model.OsmId
import app.atlas.model.OsmType
import app.atlas.model.Place
import app.atlas.providers.Http
import app.atlas.providers.Overpass
import app.atlas.providers.OverpassArea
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
}
