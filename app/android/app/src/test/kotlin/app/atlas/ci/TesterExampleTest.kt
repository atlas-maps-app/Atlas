package app.atlas.ci

import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.semantics.getOrNull
import androidx.compose.ui.test.SemanticsMatcher
import androidx.compose.ui.test.assert
import androidx.compose.ui.test.assertIsFocused
import androidx.compose.ui.test.assertIsNotFocused
import androidx.compose.ui.test.hasContentDescription
import androidx.compose.ui.test.hasSetTextAction
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performTextInput
import app.atlas.Services
import app.atlas.nav.AtlasRoot
import app.atlas.nav.BackStackNavigator
import app.atlas.nav.Dest
import app.atlas.providers.Photon
import app.atlas.search.SearchContext
import app.atlas.search.SearchEngine
import app.atlas.search.SearchItem
import app.atlas.testing.settle
import app.atlas.testing.testServices
import java.text.Normalizer
import kotlinx.coroutines.runBlocking
import java.util.Locale
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode

/**
 * What `ci/tester-example.flow`'s search assumes of Atlas's search sheet (the app maintainer, 19 November, A2), held
 * on the screens [app.atlas.ui.search.SearchScreensTest] draws: the home's bar opens the sheet with no field focused;
 * the field is the node `search_title` describes ("Search") and takes text once tapped; with no region and no answer,
 * the query's row shows ("cafe", "read as a query · 0 places", not `search_nothing`) and nothing says "Netherlands";
 * with no region and Photon's answer, the engine's online place has the label whose country is last ("Netherlands");
 * with a region, a row's line reads "<kind> · …" in one text. The texts are
 * looked for as the tester looks: any case, accents aside, within a node's text or description.
 */
@RunWith(RobolectricTestRunner::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], qualifiers = "w412dp-h915dp-xhdpi")
class TesterExampleTest {
    @get:Rule
    val compose = createComposeRule()

    private fun home(services: Services) {
        compose.setContent { AtlasRoot(services, BackStackNavigator(listOf(Dest.Home())), dark = false) }
        compose.settle(15_000)
    }

    /** As the tester folds: lower case, accents and curly quotes aside. */
    private fun fold(s: String) = Normalizer.normalize(s, Normalizer.Form.NFD).replace(Regex("\\p{M}+"), "")
        .replace('’', '\'').replace('‘', '\'').replace('“', '"').replace('”', '"').lowercase(Locale.ROOT)

    /** Every text and description on the screen, one entry a node (the unmerged tree: a row's lines each). */
    private fun texts(): List<String> = compose.onAllNodes(SemanticsMatcher("any node") { true }, useUnmergedTree = true)
        .fetchSemanticsNodes().flatMap { n ->
            (n.config.getOrNull(SemanticsProperties.Text)?.map { it.text }.orEmpty() +
                n.config.getOrNull(SemanticsProperties.ContentDescription).orEmpty() +
                listOfNotNull(n.config.getOrNull(SemanticsProperties.EditableText)?.text)).filter { it.isNotEmpty() }
        }

    private fun shows(text: String) = texts().any { fold(text) in fold(it) }

    /** Until [text] shows; where it never does, the failure names what the screen showed instead (and [also]). */
    private fun waitShows(text: String, timeout: Long = 15_000, also: () -> String = { "" }) {
        val end = System.currentTimeMillis() + timeout
        while (!shows(text) && System.currentTimeMillis() < end) {
            compose.waitForIdle()
            Thread.sleep(100)
        }
        assertTrue("\"$text\" not shown in $timeout ms; the screen showed ${texts()}${also()}", shows(text))
    }

    private val field = hasContentDescription("Search") and hasSetTextAction()

    /** The flow's search up to its wait: `tap "Search or ask"`, `tap "Search"`, `type "cafe"`. */
    private fun search() {
        compose.onNode(hasText("Search or ask") and !hasSetTextAction()).performClick()
        compose.settle(10_000)
        compose.onNode(field).assertIsNotFocused()
        compose.onNode(field).performClick()
        compose.onNode(field).assertIsFocused()
        compose.onNode(field).performTextInput("cafe")
        compose.settle(10_000)
    }

    @Test
    fun theHomesBarOpensTheSheetWithItsFieldUnfocusedAndTheFieldIsSearch() {
        home(testServices())
        compose.onNode(hasText("Search or ask") and !hasSetTextAction()).performClick()
        compose.settle(10_000)
        compose.onNode(field).assertIsNotFocused()
        // `tap "Search"` takes the text that is "Search" itself first: the field alone
        val exact = texts().filter { fold(it) == "search" }
        assertEquals("the one node that is \"Search\" is the field: $exact", 1, compose.onAllNodes(field).fetchSemanticsNodes().size)
        assertEquals(listOf("Search"), exact)
        compose.onNode(field).performClick()
        compose.onNode(field).assertIsFocused()
        compose.onNode(field).performTextInput("cafe")
        compose.onNode(field).assert(hasText("cafe"))
    }

    @Test
    fun withNoRegionAndNoAnswerTheSheetShowsTheQuerysRowAndNoNetherlands() {
        home(testServices())
        search()
        // not search_nothing ("Nothing here for …"): "cafe" reads as a query (a kind), so the sheet's row is the query's
        // the row's name is "cafe", its line the query's, two texts
        waitShows("read as a query · 0 places")
        assertTrue("search_nothing is not what shows: ${texts()}", !shows("Nothing here for"))
        assertTrue("no text of the sheet's says Netherlands: ${texts()}", !shows("Netherlands"))
    }

    /**
     * The search the home's sheet makes, with no region and online, asked of the engine itself: the sheet's screens
     * take their model from the nav entry's own store, which a test cannot hand one, and the search's screens are the
     * search maintainer's. The row's drawing of the label is `SearchTyped`'s (its line is `extra["label"]` in the
     * kind's place), read, not run, here.
     */
    @Test
    fun withNoRegionPhotonsAnswerIsAPlaceWhoseLabelEndsInNetherlands() {
        val server = mockwebserver3.MockWebServer()
        server.dispatcher = object : mockwebserver3.Dispatcher() {
            override fun dispatch(request: mockwebserver3.RecordedRequest) = mockwebserver3.MockResponse.Builder()
                .addHeader("Content-Type", "application/json").body(PHOTON).build()
        }
        server.start()
        try {
            val s = testServices()
            val engine = SearchEngine(s.placeStores, geocoder = Photon(s.http, server.url("/").toString().trimEnd('/')))
            val got = runBlocking { engine.search("cafe", SearchContext(location = Services.WESTERKERK, lang = "en", online = true)) }
            val online = got.items.filterIsInstance<SearchItem.Online>()
            assertEquals(got.items.toString(), 1, online.size)
            val label = online.single().place.extra["label"].toString()
            assertEquals("Café Westerkerk, Westermarkt 1, Amsterdam, Netherlands", label)
            assertTrue(label, fold(label).endsWith("netherlands"))
            assertTrue("no kind in the label: $label", "cafe ·" !in fold(label))
            assertEquals(1, server.requestCount)
        } finally {
            server.close()
        }
    }

    @Test
    fun withARegionARowsLineReadsItsKindThenADotInOneText() {
        home(testServices(places = true))
        search()
        compose.waitUntil(15_000) { texts().any { "cafe · " in fold(it) } }
        val lines = texts().filter { "cafe · " in fold(it) }
        assertTrue(lines.toString(), lines.isNotEmpty())
        assertTrue("no text of the sheet's says Netherlands: ${texts()}", !shows("Netherlands"))
    }

    private companion object {
        /** Photon's answer for a café at the Westerkerk, as photon.komoot.io gives it in English. */
        const val PHOTON = """{"type":"FeatureCollection","features":[{"type":"Feature","geometry":{"type":"Point",
            "coordinates":[4.8838,52.3746]},"properties":{"osm_type":"N","osm_id":4242,"osm_key":"amenity","osm_value":"cafe",
            "name":"Café Westerkerk","street":"Westermarkt","housenumber":"1","postcode":"1016 DK","city":"Amsterdam",
            "country":"Netherlands","countrycode":"NL","type":"house"}}]}"""
    }
}
