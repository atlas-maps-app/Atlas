package app.atlas.ui.home

import app.atlas.geo.Geo
import app.atlas.mapview.MarkerStyle
import app.atlas.model.Place
import app.atlas.places.Brands
import app.atlas.places.PlaceFamily
import app.atlas.places.Symbols
import app.atlas.search.Regions
import app.atlas.testing.Fixtures
import app.atlas.testing.Nowhere
import app.atlas.ui.kit.BrandSigns
import app.atlas.ui.kit.markOf
import app.atlas.ui.kit.signOf
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import java.time.LocalDateTime

/** The home's highlights at the Westermarkt, from the real Amsterdam place store. */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34])
class HomeHighlightsTest {
    private val westermarkt = app.atlas.Services.WESTERKERK

    /** Thursday 15 October 2026, 16:00. */
    private val thursday = LocalDateTime.of(2026, 10, 15, 16, 0)

    private fun names(list: List<Highlight>, kind: HighlightKind) = list.filter { it.kind == kind }.map { it.place.tags["name"] }

    /**
     * A kind of place among the highlights wears the colour its pin has on every other screen, its family's: the Anne
     * Frank Huis Culture & sights', the Westermarkt stop Getting around's, the chargers Charge's (the board's purple and
     * blue had come to read as Fun and Water). The saved place and the landmark's star keep the board's, and so does a
     * chain's tile, but for a chain with a colour of its own, which wears its sign's ([signOf]): Bagels & Beans' brown.
     */
    @Test
    fun aKindOfPlaceWearsItsFamilysColour() {
        val h = HomeHighlights.pick(Fixtures.amsStore, westermarkt, thursday, hours = Nowhere)
        val markers = HomeHighlights.markers(h, country = null)
        fun argb(c: Int) = c.toLong() and 0xFFFFFFFFL
        for ((hl, m) in h.zip(markers)) {
            val sign = if (hl.kind == HighlightKind.BRANCH) signOf(hl.place, null) else null
            val want = sign?.let { argb(BrandSigns.argb(it)) } ?: hl.kind.colour ?: argb(Symbols.colourFor(hl.place.tags))
            assertEquals("${hl.kind} ${hl.place.tags["name"]}", want, m.colour)
        }
        fun colourOf(kind: HighlightKind) = markers[h.indexOfFirst { it.kind == kind }].colour
        assertEquals(argb(PlaceFamily.CULTURE.colour), colourOf(HighlightKind.MUSEUM))
        assertEquals(argb(PlaceFamily.TRANSPORT.colour), colourOf(HighlightKind.TRANSIT))
        assertEquals(argb(PlaceFamily.CHARGE.colour), colourOf(HighlightKind.CHARGER))
    }

    /**
     * A café branch whose chain no index holds (its brand tag is all there is) wears its kind's pin on the home's map,
     * the cup on the café's own brown as on every other screen ([markOf]), never the chain's brown tile with a "?" for
     * the logo nobody has (the user's notes, 2 December).
     */
    @Test
    fun aChainNoIndexHoldsWearsItsKindsPin() {
        val tags = mapOf("amenity" to "cafe", "name" to "Kopje Nergens", "brand" to "Kopje Nergens", "opening_hours" to "Mo-Su 08:00-18:00")
        val cafe = Place(null, app.atlas.geo.LatLon(52.37480, 4.88420), tags)
        assertNull("no index holds the chain", Brands.forTags(tags, "nl"))
        val m = HomeHighlights.markers(listOf(Highlight(HighlightKind.BRANCH, cafe)), country = "nl").single()
        assertEquals(MarkerStyle.PIN, m.style)
        assertEquals("maki-cafe", m.symbol)
        assertEquals("the café's own brown (kind_colours.tsv)", 0xFF5E371AL, m.colour)
        assertEquals("as on every other screen", markOf(cafe, "nl"), m.symbol to m.colour.toInt())
        assertNull(m.logo)
        assertEquals(HighlightKind.BRANCH.priority, m.priority)
    }

    @Test
    fun theWestermarktsHighlightsAreRealPlaces() {
        val h = HomeHighlights.pick(Fixtures.amsStore, westermarkt, thursday, hours = Nowhere)
        assertEquals(listOf("Westerkerk"), names(h, HighlightKind.SIGHT))
        // The nearest museum open now (until 22:00), next door to the Westerkerk.
        assertEquals(listOf("Anne Frank Huis"), names(h, HighlightKind.MUSEUM))
        assertEquals(listOf("Westermarkt"), names(h, HighlightKind.TRANSIT))
        assertEquals(listOf("Bagels & Beans"), names(h, HighlightKind.BRANCH))
        val chargers = h.filter { it.kind == HighlightKind.CHARGER }
        assertEquals(2, chargers.size)
        // The sockets as mapped (capacity=2), nearest first.
        assertTrue(chargers.all { it.value == "2" })
        assertTrue(Geo.distance(chargers[0].place.location, westermarkt) <= Geo.distance(chargers[1].place.location, westermarkt))
        // Each place once.
        assertEquals(h.size, h.map { it.place.key }.toSet().size)
    }

    @Test
    fun closedPlacesStepAside() {
        // At 7:00 the museums and Bagels & Beans are shut: the landmark, the stop and the chargers stay.
        val h = HomeHighlights.pick(Fixtures.amsStore, westermarkt, thursday.withHour(7), hours = Nowhere)
        assertTrue(names(h, HighlightKind.MUSEUM).isEmpty())
        assertTrue(names(h, HighlightKind.BRANCH).isEmpty())
        assertEquals(listOf("Westerkerk"), names(h, HighlightKind.SIGHT))
        assertEquals(listOf("Westermarkt"), names(h, HighlightKind.TRANSIT))
    }

    @Test
    fun savedPlacesComeFirstWithTheWalkOnTheNearest() {
        val near = Place(null, app.atlas.geo.LatLon(52.37480, 4.88420), mapOf("name" to "Near", "amenity" to "restaurant"))
        val far = Place(null, app.atlas.geo.LatLon(52.37600, 4.88700), mapOf("name" to "Far", "amenity" to "restaurant"))
        val away = Place(null, app.atlas.geo.LatLon(52.40000, 4.90000), mapOf("name" to "Away", "amenity" to "restaurant"))
        val h = HomeHighlights.pick(Regions(), westermarkt, thursday, saved = listOf(far, away, near), hours = Nowhere)
        assertEquals(listOf("Near", "Far"), names(h, HighlightKind.SAVED))
        assertTrue(h[0].value!!.endsWith("′"))
        assertNull(h[1].value)
        val m = HomeHighlights.markers(h, country = null)
        assertEquals(MarkerStyle.PIN, m[0].style)
        assertEquals("Near", m[0].label)
        assertEquals("ui-check", m[0].badge)
    }

    @Test
    fun anEmptyPhoneHasNoHighlights() {
        assertTrue(HomeHighlights.pick(Regions(), westermarkt, thursday, hours = Nowhere).isEmpty())
    }
}
