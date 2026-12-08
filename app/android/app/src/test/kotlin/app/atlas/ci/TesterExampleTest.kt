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
import app.atlas.testing.Nowhere
import app.atlas.testing.settle
import app.atlas.testing.testServices
import java.io.File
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
 * looked for as the tester looks: any case, accents aside, within a node's text or description. The taps, the words
 * typed and the wait's words are the flow's own, read from the file (the app maintainer, 19 November, T3): a flow
 * that waits for the words it typed, or for what the query's own row shows, fails here.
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

    private val field = hasContentDescription(Flow.field) and hasSetTextAction()

    /** The flow's search up to its wait: its `tap` of the home's bar, its `tap` of the field, its `type`. */
    private fun search() {
        compose.onNode(hasText(Flow.bar) and !hasSetTextAction()).performClick()
        compose.settle(10_000)
        compose.onNode(field).assertIsNotFocused()
        compose.onNode(field).performClick()
        compose.onNode(field).assertIsFocused()
        compose.onNode(field).performTextInput(Flow.typed)
        compose.settle(10_000)
    }

    /**
     * `ci/tester-example.flow`'s search as it is written: the four lines from its tap of the home's bar, a tap, a tap,
     * a type and a wait, each line's quoted words (comments and blank lines aside, as tester.py reads them).
     */
    private object Flow {
        private val lines = File(System.getProperty("atlas.repo") ?: "../../..", "app/android/ci/tester-example.flow").readLines()
            .map { it.substringBefore('#').trim() }.filter { it.isNotEmpty() }
        private fun words(line: String) = Regex("\"([^\"]*)\"").find(line)?.groupValues?.get(1) ?: error("no quoted words in `$line`")
        private val at = lines.indexOfFirst { it.startsWith("tap ") && words(it) == "Search or ask" }
            .also { check(it >= 0) { "the flow has no tap of the home's bar" } }
        private fun line(i: Int, verb: String) = lines[at + i].also { check(it.startsWith("$verb ")) { "the flow's search: `$it` is no $verb" } }
        val bar = words(line(0, "tap"))
        val field = words(line(1, "tap"))
        val typed = words(line(2, "type"))
        val waits = words(line(3, "wait"))
    }

    @Test
    fun theHomesBarOpensTheSheetWithItsFieldUnfocusedAndTheFieldIsSearch() {
        home(testServices())
        compose.onNode(hasText(Flow.bar) and !hasSetTextAction()).performClick()
        compose.settle(10_000)
        compose.onNode(field).assertIsNotFocused()
        // the flow's tap of the field takes the text that is its words itself first: the field alone
        val exact = texts().filter { fold(it) == fold(Flow.field) }
        assertEquals("the one node that is \"${Flow.field}\" is the field: $exact", 1, compose.onAllNodes(field).fetchSemanticsNodes().size)
        assertEquals(listOf(Flow.field), exact)
        compose.onNode(field).performClick()
        compose.onNode(field).assertIsFocused()
        compose.onNode(field).performTextInput(Flow.typed)
        compose.onNode(field).assert(hasText(Flow.typed))
        // and the wait is not for the words typed: the field holds them, and so does the query's own row
        assertTrue("the flow waits for \"${Flow.waits}\", which the typed \"${Flow.typed}\" holds", fold(Flow.waits) !in fold(Flow.typed))
    }

    @Test
    fun withNoRegionAndNoAnswerTheSheetShowsTheQuerysRowAndNoNetherlands() {
        home(testServices())
        search()
        // not search_nothing ("Nothing here for …"): "cafe" reads as a query (a kind), so the sheet's row is the query's
        // the row's name is "cafe", its line the query's, two texts
        waitShows("read as a query · 0 places")
        assertTrue("search_nothing is not what shows: ${texts()}", !shows("Nothing here for"))
        // the flow's wait would pass on this sheet whatever the search found
        assertTrue("the flow's wait \"${Flow.waits}\" shows with no answer: ${texts()}", !shows(Flow.waits))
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
            val engine = SearchEngine(s.placeStores, geocoder = Photon(s.http(Photon.INFO.id), server.url("/").toString().trimEnd('/')))
            val got = runBlocking { engine.search(Flow.typed, SearchContext(location = Services.WESTERKERK, lang = "en", online = true, hours = Nowhere)) }
            val online = got.items.filterIsInstance<SearchItem.Online>()
            assertEquals(got.items.toString(), 1, online.size)
            val label = online.single().place.extra["label"].toString()
            assertEquals("Café Westerkerk, Westermarkt 1, Amsterdam, Netherlands", label)
            // the flow's wait finds it: the country, last
            assertTrue(label, fold(label).endsWith(fold(Flow.waits)))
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
        assertTrue("the flow's wait \"${Flow.waits}\" shows on a region's rows: ${texts()}", !shows(Flow.waits))
    }

    private companion object {
        /** Photon's answer for a café at the Westerkerk, as photon.komoot.io gives it in English. */
        const val PHOTON = """{"type":"FeatureCollection","features":[{"type":"Feature","geometry":{"type":"Point",
            "coordinates":[4.8838,52.3746]},"properties":{"osm_type":"N","osm_id":4242,"osm_key":"amenity","osm_value":"cafe",
            "name":"Café Westerkerk","street":"Westermarkt","housenumber":"1","postcode":"1016 DK","city":"Amsterdam",
            "country":"Netherlands","countrycode":"NL","type":"house"}}]}"""
    }
}
