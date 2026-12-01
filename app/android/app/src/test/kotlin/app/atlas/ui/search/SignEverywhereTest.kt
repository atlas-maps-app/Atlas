package app.atlas.ui.search

import androidx.compose.ui.graphics.asAndroidBitmap
import androidx.compose.ui.test.captureToImage
import androidx.compose.ui.test.hasTestTag
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.compose.ui.test.onRoot
import androidx.compose.ui.semantics.getOrNull
import androidx.compose.ui.test.SemanticsMatcher
import androidx.compose.ui.test.hasClickAction
import androidx.compose.ui.unit.dp
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import app.atlas.Services
import app.atlas.geo.LatLon
import app.atlas.mapview.Marker
import app.atlas.mapview.MarkerStyle
import app.atlas.model.OsmId
import app.atlas.model.OsmType
import app.atlas.model.Place
import app.atlas.nav.AtlasRoot
import app.atlas.nav.BackStackNavigator
import app.atlas.nav.Dest

import app.atlas.services.PlaceOrigin
import app.atlas.providers.Freshness
import app.atlas.search.MemoryPlaces
import app.atlas.testing.settle
import app.atlas.testing.shotsDir
import app.atlas.testing.testServices
import app.atlas.ui.eat.AreaRatings
import app.atlas.ui.eat.EatArea
import app.atlas.ui.eat.EatMapModel
import app.atlas.ui.eat.EatMapView
import app.atlas.ui.eat.EatPlace
import app.atlas.ui.eat.EatTab
import app.atlas.ui.eat.eatPins
import app.atlas.ui.home.openedPin
import app.atlas.ui.kit.BrandSigns
import app.atlas.ui.kit.markOf
import app.atlas.ui.kit.signOf
import com.github.takahirom.roborazzi.captureRoboImage
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import java.io.File
import java.time.LocalDateTime
import java.time.ZoneId
import androidx.compose.ui.semantics.SemanticsProperties
import app.atlas.ui.home.HomeHighlights
import app.atlas.ui.home.Highlight
import app.atlas.ui.home.HighlightKind
import app.atlas.places.Brands

/**
 * One rule wherever a place is pinned or tiled by itself: a chain with a colour of its own on its sign ([signOf]), any
 * other place on its kind's mark ([markOf]), as among the search's pins. The place's page pins it so on its own map, the
 * Map home its opened place, What's here the spot's tile, Eat's map each chain. A chain with a logo (Albert Heijn, at
 * Eat McDonald's) and one with a colour and no logo (Jumbo, at Eat New York Pizza) wear their sign; a chain whose colour
 * is not known (Ekoplaza, at Eat Bram Ladage) and a place of no chain wear what they wore before.
 */
@RunWith(RobolectricTestRunner::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], qualifiers = "w412dp-h915dp-xhdpi")
class SignEverywhereTest {
    @get:Rule
    val compose = createComposeRule()

    private val here = Services.WESTERKERK
    private val nl = "NL"

    private fun place(id: Long, north: Double, east: Double, tags: Map<String, String>) =
        Place(OsmId(OsmType.NODE, id), LatLon(here.lat + north, here.lon + east), tags)

    private val hours = "Mo-Su 08:00-22:00"
    private val ah = place(1, 0.0008, -0.0012, mapOf("shop" to "supermarket", "name" to "Albert Heijn", "brand" to "Albert Heijn", "brand:wikidata" to "Q1653985", "opening_hours" to hours))
    private val jumbo = place(2, 0.0012, 0.0, mapOf("shop" to "supermarket", "name" to "Jumbo", "brand" to "Jumbo", "brand:wikidata" to "Q2262314", "opening_hours" to hours))
    private val eko = place(3, 0.0008, 0.0012, mapOf("shop" to "supermarket", "name" to "Ekoplaza", "brand" to "Ekoplaza", "brand:wikidata" to "Q47017915"))
    private val buurt = place(4, -0.0008, 0.0006, mapOf("shop" to "supermarket", "name" to "Buurtsuper", "opening_hours" to hours))
    private val shops = listOf(ah, jumbo, eko, buurt)

    private val mcd = place(11, 0.0008, -0.0012, mapOf("amenity" to "fast_food", "cuisine" to "burger", "name" to "McDonald's", "brand" to "McDonald's", "brand:wikidata" to "Q38076", "opening_hours" to "Mo-Su 07:00-23:00"))
    private val nyp = place(12, 0.0012, 0.0, mapOf("amenity" to "fast_food", "cuisine" to "pizza", "name" to "New York Pizza", "brand" to "New York Pizza", "brand:wikidata" to "Q2639128", "opening_hours" to "Mo-Su 16:00-23:00"))
    private val bram = place(13, 0.0008, 0.0012, mapOf("amenity" to "fast_food", "name" to "Bram Ladage", "brand" to "Bram Ladage", "brand:wikidata" to "Q2216467", "opening_hours" to "Mo-Su 10:00-21:00"))
    private val ali = place(14, -0.0008, 0.0006, mapOf("amenity" to "fast_food", "cuisine" to "kebab", "name" to "Snackbar Ali", "opening_hours" to "Mo-Su 12:00-02:00"))
    private val eateries = listOf(mcd, nyp, bram, ali)

    private val bench = place(99, -0.003, 0.0, mapOf("amenity" to "bench"))

    /** [m] wears [p]'s chain's sign: a brand pin, the brand's id its logo, the sign's colour its own. */
    private fun assertSign(what: String, m: Marker, p: Place, brand: String) {
        assertEquals("$what: style", MarkerStyle.BRAND, m.style)
        assertEquals("$what: logo", brand, m.logo)
        assertEquals("$what: colour", BrandSigns.argb(signOf(p, nl)).toLong() and 0xFFFFFFFFL, m.colour)
    }

    /** [m] wears [p]'s kind's mark, as before: a pin of [markOf]'s symbol on its colour, or on [colour] where given. */
    private fun assertMark(what: String, m: Marker, p: Place, colour: Long? = null) {
        val (symbol, own) = markOf(p, nl)
        assertEquals("$what: style", MarkerStyle.PIN, m.style)
        assertNull("$what: logo", m.logo)
        assertEquals("$what: symbol", symbol, m.symbol)
        assertEquals("$what: colour", colour ?: (own.toLong() and 0xFFFFFFFFL), m.colour)
    }

    /** What every pin keeps: its id, chosen or not, its priority, its place. */
    private fun assertKept(what: String, m: Marker, p: Place, selected: Boolean, priority: Int) {
        assertEquals("$what: id", p.key, m.id)
        assertEquals("$what: chosen", selected, m.selected)
        assertEquals("$what: priority", priority, m.priority)
        assertEquals("$what: place", p, m.place)
    }

    @Test
    fun thePlacesPageWearsTheRuleOnItsPin() {
        for (p in shops) assertKept(p.tags["name"]!!, placePin(p, nl), p, selected = true, priority = 1_000)
        assertSign("Albert Heijn", placePin(ah, nl), ah, "albertheijn-1cf55d")
        assertSign("Jumbo", placePin(jumbo, nl), jumbo, "jumbo-1cf55d")
        assertMark("Ekoplaza", placePin(eko, nl), eko)
        assertMark("Buurtsuper", placePin(buurt, nl), buurt)
    }

    @Test
    fun theMapHomesOpenedPlaceWearsTheRule() {
        for (p in shops) assertKept(p.tags["name"]!!, openedPin(p, nl), p, selected = true, priority = 1_000)
        assertSign("Albert Heijn", openedPin(ah, nl), ah, "albertheijn-1cf55d")
        assertSign("Jumbo", openedPin(jumbo, nl), jumbo, "jumbo-1cf55d")
        assertMark("Ekoplaza", openedPin(eko, nl), eko)
        assertMark("Buurtsuper", openedPin(buurt, nl), buurt)
    }

    @Test
    fun whatsHeresSpotTileWearsTheRule() {
        assertEquals("albertheijn-1cf55d", spotLookOf(ah, nl).sign?.id)
        assertEquals("jumbo-1cf55d", spotLookOf(jumbo, nl).sign?.id)
        for (p in listOf(eko, buurt)) {
            val look = spotLookOf(p, nl)
            val (symbol, colour) = markOf(p, nl)
            assertNull("${p.tags["name"]}: no sign", look.sign)
            assertEquals(symbol, look.symbol)
            assertEquals(colour, look.colour)
        }
    }

    @Test
    fun eatsPinsWearTheRule() {
        val zone = ZoneId.of("Europe/Amsterdam")
        val area = EatArea(here, EatArea.RADIUS_M, eateries.map { EatPlace.of(it, here, "en")!! }.sortedBy { it.distanceM }, PlaceOrigin.STORE, loading = false, local = PlaceLocale(nl, zone))
        val at = LocalDateTime.of(2026, 10, 13, 19, 30)
        val view = EatMapView(EatTab.TRENDING, area.places, ranked = true, filterCounts = emptyMap(), fresh = mapOf(ali.key to Freshness(Freshness.Kind.NEW, null, ali.key)))
        val ratings = AreaRatings(emptyMap(), AreaRatings.State.OFFLINE)
        val pins = eatPins(area.places, nyp.key, view, at, area, ratings).associateBy { it.id }
        for ((i, e) in area.places.withIndex()) {
            val m = pins.getValue(e.key)
            val name = e.place.tags["name"]!!
            val chosen = e.key == nyp.key
            assertKept(name, m, e.place, chosen, area.places.size - i + if (chosen) 1_000 else 0)
            assertEquals("$name: ring", EatMapModel.ring(e, at, area), m.ring)
        }
        assertEquals("Snackbar Ali: its sparkle", "ui-sparkles", pins.getValue(ali.key).badge)
        assertNotNull("New York Pizza: its ring", pins.getValue(nyp.key).ring)
        assertSign("McDonald's", pins.getValue(mcd.key), mcd, "mcdonalds-d35a75")
        assertSign("New York Pizza", pins.getValue(nyp.key), nyp, "newyorkpizza-29392a")
        // the board's dark pin, as before
        assertMark("Bram Ladage", pins.getValue(bram.key), bram, 0xFF14161B)
        assertMark("Snackbar Ali", pins.getValue(ali.key), ali, 0xFF14161B)
    }

    /**
     * The Map home's branch pin: a chain with a colour of its own on its sign's colour and id, as [signPin]; any other as
     * on `app` (579703f6): the highlight's brown, and the brand's id where [Brands.forTags] knows one. Every one keeps the
     * highlight's id, priority, no badge, its brand style and its kind's symbol.
     */
    @Test
    fun theMapHomesBranchPinWearsTheRule() {
        fun branch(p: Place) = HomeHighlights.markers(listOf(Highlight(HighlightKind.BRANCH, p)), nl).single()
        for (p in shops) {
            val m = branch(p)
            val name = p.tags["name"]!!
            assertEquals("$name: id", "hl:branch:${p.key}", m.id)
            assertEquals("$name: priority", HighlightKind.BRANCH.priority, m.priority)
            assertNull("$name: badge", m.badge)
            assertEquals("$name: style", MarkerStyle.BRAND, m.style)
            assertEquals("$name: symbol", markOf(p, nl).first, m.symbol)
            assertEquals("$name: place", p, m.place)
        }
        assertSign("Albert Heijn", branch(ah), ah, "albertheijn-1cf55d")
        assertSign("Jumbo", branch(jumbo), jumbo, "jumbo-1cf55d")
        val brown = HighlightKind.BRANCH.colour!!
        assertEquals("Ekoplaza: colour", brown, branch(eko).colour)
        assertEquals("Ekoplaza: logo", Brands.forTags(eko.tags, nl)!!.id, branch(eko).logo)
        assertEquals("Buurtsuper: colour", brown, branch(buurt).colour)
        assertNull("Buurtsuper: logo", branch(buurt).logo)
    }

    // the pictures

    private fun show(vararg dest: Dest, places: List<Place>, dark: Boolean = false) {
        val s = testServices(stores = listOf(MemoryPlaces(places + bench, country = null)))
        compose.setContent { AtlasRoot(s, BackStackNavigator(listOf(Dest.Home()) + dest), dark = dark) }
        compose.settle(15_000)
    }

    /** Lets the screen settle: capture until three frames in a row come out the same, as [ColourOnlyBrandsTest] does. */
    private fun capture(name: String) {
        val end = System.currentTimeMillis() + 30_000
        var last: android.graphics.Bitmap? = null
        var same = 0
        while (System.currentTimeMillis() < end && same < 3) {
            compose.waitForIdle()
            val now = compose.onRoot().captureToImage().asAndroidBitmap()
            if (last != null && now.sameAs(last)) same++ else same = 0
            last = now
            Thread.sleep(120)
        }
        val f = File(shotsDir, "$name.png")
        compose.onRoot().captureRoboImage(f.absolutePath)
        assertTrue(f.isFile && f.length() > 1000)
    }

    /**
     * [p]'s page, and its head as drawn: the [TileMark] of its 52 dp tile, [head]. A chain's sign by its brand's id; the
     * place's own tile, as on `app` (579703f6) for any place with no logo, by its letter and its colour ([markOf]'s).
     */
    private fun page(p: Place, name: String, head: String, dark: Boolean = false) {
        show(Dest.Place.of(p), places = shops, dark = dark)
        compose.waitUntil(20_000) { compose.onAllNodes(hasText(p.tags["name"]!!)).fetchSemanticsNodes().isNotEmpty() }
        capture("sign_page_$name")
        val side = with(compose.density) { 52.dp.roundToPx() }
        val tiles = compose.onAllNodes(SemanticsMatcher.keyIsDefined(TileMark), useUnmergedTree = true).fetchSemanticsNodes()
            .filter { it.size.width == side && it.size.height == side }.map { it.config[TileMark] }
        assertEquals("${p.tags["name"]}: the page's head", listOf(head), tiles)
    }

    /** The place's own tile on its page's head: its name's first letter on its mark's colour. */
    private fun letter(p: Place) = "letter:${p.tags["name"]!!.first()}:${Integer.toHexString(markOf(p, nl).second)}"

    @Test fun aLogoChainsPage() = page(ah, "logo", "sign:albertheijn-1cf55d")
    @Test fun aColourOnlyChainsPage() = page(jumbo, "colour_only", "sign:jumbo-1cf55d")
    @Test fun aColourOnlyChainsPageAtNight() = page(jumbo, "colour_only_dark", "sign:jumbo-1cf55d", dark = true)
    @Test fun aPageOfAChainOfUnknownColour() = page(eko, "unknown_colour", letter(eko))
    @Test fun aPageOfNoChain() = page(buurt, "no_chain", letter(buurt))

    private fun opened(p: Place, name: String, dark: Boolean = false) {
        show(Dest.Category("preset:shop/supermarket"), places = shops, dark = dark)
        val row = hasTestTag(PLACE_TAG) and hasText(p.tags["name"]!!)
        compose.waitUntil(20_000) { compose.onAllNodes(row).fetchSemanticsNodes().isNotEmpty() }
        compose.onNode(row).performClick()
        compose.settle(15_000)
        capture("sign_opened_$name")
    }

    @Test fun aLogoChainOpenedOnTheMap() = opened(ah, "logo")
    @Test fun aColourOnlyChainOpenedOnTheMap() = opened(jumbo, "colour_only")
    @Test fun aColourOnlyChainOpenedOnTheMapAtNight() = opened(jumbo, "colour_only_dark", dark = true)
    @Test fun aPlaceOfNoChainOpenedOnTheMap() = opened(buurt, "no_chain")

    /**
     * The place alone, at the one point about the Westerkerk where What's here takes a place as its spot and not a
     * building of the bundled map; the spot's card then names it.
     */
    private fun spot(p: Place, name: String, sign: String?) {
        val at = p.copy(location = jumbo.location)
        show(Dest.WhatsHere(at.location.lat, at.location.lon), places = listOf(at))
        compose.waitUntil(20_000) { compose.onAllNodes(hasText(p.tags["name"]!!) and hasText("At this spot", substring = true, ignoreCase = true)).fetchSemanticsNodes().isNotEmpty() }
        capture("sign_spot_$name")
        // the tile as drawn: a chain's spot tile is its sign at the spot's 48 dp, and a place of no chain's draws no sign
        val signs = compose.onAllNodes(SemanticsMatcher.keyIsDefined(TileMark), useUnmergedTree = true).fetchSemanticsNodes()
            .filter { it.config[TileMark].startsWith("sign:") }
        if (sign == null) {
            assertTrue("${p.tags["name"]}: no sign is drawn, but ${signs.map { it.config[TileMark] }}", signs.isEmpty())
        } else {
            val side = with(compose.density) { 48.dp.roundToPx() }
            val tiles = signs.filter { it.size.width == side && it.size.height == side }.map { it.config[TileMark] }
            assertEquals("${p.tags["name"]}: the spot's 48 dp tile", listOf("sign:$sign"), tiles)
        }
    }

    @Test fun aLogoChainsSpot() = spot(ah, "logo", "albertheijn-1cf55d")
    @Test fun aColourOnlyChainsSpot() = spot(jumbo, "colour_only", "jumbo-1cf55d")
    @Test fun aSpotOfNoChain() = spot(buurt, "no_chain", null)

    /**
     * What's here's "Nearest" rows wear the rule: the sign for a chain with a colour of its own, in the row's 40 dp with
     * its status light; else the row's tile as before, [RowTile] (on `app`, 579703f6, a row's tile carries no
     * [TileMark] at all: so Ekoplaza's and Buurtsuper's rows have none). The four about the Westerkerk, where the spot
     * is the church's building.
     */
    @Test
    fun whatsHeresNearestRowsWearTheRule() {
        show(Dest.WhatsHere(here.lat, here.lon), places = shops)
        val names = shops.map { it.tags["name"]!! }
        fun row(n: String) = hasText(n) and hasClickAction() and !hasText("At this spot", substring = true, ignoreCase = true)
        compose.waitUntil(20_000) { names.all { compose.onAllNodes(row(it)).fetchSemanticsNodes().isNotEmpty() } }
        // the sheet up to the farthest of them, Jumbo's, so that the picture shows the four
        compose.onNode(row("Jumbo")).performScrollTo()
        capture("sign_nearest")
        val tiles = names.associateWith { compose.onAllNodes(row(it)).fetchSemanticsNodes().single().config.getOrNull(TileMark) }
        assertEquals(
            mapOf("Albert Heijn" to "sign:albertheijn-1cf55d", "Jumbo" to "sign:jumbo-1cf55d", "Ekoplaza" to null, "Buurtsuper" to null),
            tiles,
        )
        // a sign keeps the row's 40 dp tile
        val side = with(compose.density) { 40.dp.roundToPx() }
        for (t in compose.onAllNodes(SemanticsMatcher.keyIsDefined(TileMark), useUnmergedTree = true).fetchSemanticsNodes()) {
            assertEquals("${t.config[TileMark]}: a row's tile", side to side, t.size.width to t.size.height)
        }
    }

    /**
     * Groceries' nearby rows (the kit's [NearbyList]) wear the rule: a chain with a colour of its own on its sign in the
     * row's 42 dp tile, no light, its letter not said; any other place on its kind's tile as on `app` (579703f6), which
     * marks nothing, so a sign is the only tile with a mark: Albert Heijn's and Jumbo's.
     */
    @Test
    fun groceriesNearbyRowsWearTheRule() {
        show(Dest.Groceries("nearby"), places = shops)
        val names = shops.map { it.tags["name"]!! }
        compose.waitUntil(20_000) { names.all { compose.onAllNodes(hasText(it) and hasClickAction()).fetchSemanticsNodes().isNotEmpty() } }
        capture("sign_groceries")
        val signed = SemanticsMatcher("a sign's tile") { it.config.getOrNull(SemanticsProperties.TestTag)?.startsWith("sign:") == true }
        val signs = compose.onAllNodes(signed, useUnmergedTree = true).fetchSemanticsNodes()
        assertEquals(setOf("sign:albertheijn-1cf55d", "sign:jumbo-1cf55d"), signs.map { it.config[SemanticsProperties.TestTag] }.toSet())
        assertEquals("one sign a chain", 2, signs.size)
        val side = with(compose.density) { 42.dp.roundToPx() }
        for (t in signs) assertEquals("${t.config[SemanticsProperties.TestTag]}: the row's tile", side to side, t.size.width to t.size.height)
        // what a row says is its name first, and no sign's letter
        for (n in names) {
            val said = compose.onAllNodes(hasText(n) and hasClickAction()).fetchSemanticsNodes().single().config[SemanticsProperties.Text].map { it.text }
            assertEquals("$n: what its row says first", n, said.first())
            assertTrue("$n: no letter said: $said", said.none { it.length == 1 })
        }
    }

    private fun eat(name: String, dark: Boolean = false) {
        show(Dest.Eat("map"), places = eateries, dark = dark)
        compose.waitUntil(20_000) { compose.onAllNodes(hasText("Trending")).fetchSemanticsNodes().isNotEmpty() }
        compose.waitUntil(20_000) { compose.onAllNodes(hasText("Snackbar Ali", substring = true)).fetchSemanticsNodes().isNotEmpty() }
        capture("sign_eat_$name")
    }

    @Test fun eatsMap() = eat("map")
    @Test fun eatsMapAtNight() = eat("map_dark", dark = true)
}
