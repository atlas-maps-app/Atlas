package app.atlas.ui.mine

import androidx.activity.ComponentActivity
import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.semantics.getOrNull
import androidx.compose.ui.test.junit4.v2.createAndroidComposeRule
import androidx.compose.ui.test.onAllNodesWithText
import androidx.lifecycle.Lifecycle
import app.atlas.R
import app.atlas.Services
import app.atlas.nav.AtlasRoot
import app.atlas.nav.BackStackNavigator
import app.atlas.nav.Dest
import app.atlas.providers.Overpass
import app.atlas.providers.Wikipedia
import app.atlas.services.SettingsKeys
import app.atlas.testing.settle
import app.atlas.testing.testServices
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import java.time.Clock
import java.time.Instant
import java.time.ZoneId

/**
 * The Privacy screen's count ([Services.asked]): every source asked or held back since Atlas started is shown, the
 * ones not asked now under their own heading; each row's line says what holds, in one order; the head says once since
 * when it counts, and that nothing of it is kept; a time not of today carries its date; and the screen reads the count
 * again when it comes back to the front.
 */
@RunWith(RobolectricTestRunner::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], qualifiers = "w412dp-h915dp-xhdpi")
class PrivacyCountTest {
    @get:Rule
    val compose = createAndroidComposeRule<ComponentActivity>()

    /** A clock the test moves: the app's "now" and the count's. */
    private class Moving(var at: Instant, private val zone: ZoneId = ZoneId.of("Europe/Amsterdam")) : Clock() {
        override fun getZone(): ZoneId = zone
        override fun withZone(zone: ZoneId): Clock = Moving(at, zone)
        override fun instant(): Instant = at
    }

    private fun services(off: Set<String> = emptySet(), clock: Clock? = null): Services =
        (if (clock != null) testServices(clock = clock) else testServices()).apply {
            runBlocking { settings.set(SettingsKeys.PROVIDERS_OFF, off.takeIf { it.isNotEmpty() }) }
        }

    private fun show(services: Services) {
        compose.setContent { AtlasRoot(services, BackStackNavigator(listOf(Dest.Home(), Dest.Privacy))) }
        compose.settle(30_000)
    }

    private fun texts(part: String): List<String> = compose.onAllNodesWithText(part, substring = true).fetchSemanticsNodes()
        .map { n -> n.config.getOrNull(SemanticsProperties.Text).orEmpty().joinToString("") }

    private fun shown(text: String) = assertTrue(text, texts(text).isNotEmpty())

    private fun notShown(text: String) = assertTrue("$text: ${texts(text)}", texts(text).isEmpty())

    /** A card's label, which [CardLabel] draws in capitals. */
    private fun label(text: String) = text.uppercase()

    private fun name(id: String) = SourcesModel.ALL.first { it.id == id }.name

    /** The time of [services]' "now" as the screen writes it: by Atlas's setting, 24 hours unless [twelve]. */
    private fun at(services: Services, twelve: Boolean = false) =
        services.clock.instant().atZone(services.clock.zone).let { SettingsModel.clock(it.hour, it.minute, twelve) }

    // H9: every source asked or held back since the start is shown.

    @Test
    fun aSourceAskedAndThenSwitchedOffIsListedWithItsCount() {
        val s = services(off = setOf(Wikipedia.ID))
        repeat(3) { s.asked.sent(Wikipedia.ID) }
        show(s)
        shown(label("Not asked now"))
        shown(name(Wikipedia.ID))
        shown("asked 3 times")
        notShown("held back")
    }

    @Test
    fun aSourceOffAndNeverAskedNorHeldBackIsNotListedAndNoHeadingIsEmpty() {
        val s = services(off = setOf(Wikipedia.ID))
        show(s)
        notShown(label("Not asked now"))
        notShown(name(Wikipedia.ID))
    }

    @Test
    fun aRowSaysWhatWasAskedThenWhatWasHeldBackThenTheHostsBeyondThreeAtMost() {
        val s = services()
        repeat(3) { s.asked.sent(SourcesModel.PANORAMAX.id) }
        for (h in listOf("e.example", "a.example", "d.example", "b.example", "c.example")) s.asked.sent(SourcesModel.PANORAMAX.id, beyond = h)
        repeat(2) { s.asked.refused(SourcesModel.PANORAMAX.id) }
        show(s)
        val line = texts("also at a.example").single()
        val asked = line.indexOf("asked 8 times")
        val held = line.indexOf("held back 2 times")
        val hosts = line.indexOf("also at a.example, b.example, c.example and 2 more")
        assertTrue(line, asked >= 0 && held > asked && hosts > held)
        assertFalse(line, "d.example" in line || "e.example" in line)
    }

    @Test
    fun exactlyThreeHostsBeyondAreNamedWithNoMore() {
        val s = services()
        for (h in listOf("c.example", "a.example", "b.example")) s.asked.sent(SourcesModel.PANORAMAX.id, beyond = h)
        show(s)
        val line = texts("also at a.example").single()
        assertTrue(line, line.endsWith("also at a.example, b.example, c.example"))
        assertFalse(line, "more" in line)
    }

    @Test
    fun aSourceOnThatWasOnlyHeldBackNeverReadsNotAsked() {
        val s = services()
        s.asked.refused(Overpass.INFO.id)
        show(s)
        shown("held back 1 time")
        assertTrue(texts("held back").none { "not asked" in it })
        shown("not asked")
    }

    // H10: the words say what is counted, and since when.

    @Test
    fun theHeadSaysOnceSinceWhenAndNoRowSaysSinceAtlasWasOpened() {
        val s = services()
        repeat(2) { s.asked.sent(Overpass.INFO.id) }
        show(s)
        val t = at(s)
        shown("Counted since Atlas started, at $t. Nothing of it is kept.")
        assertEquals(1, texts("Counted since").size)
        shown("asked 2 times, last at $t")
        notShown("since Atlas was opened")
    }

    @Test
    fun aTimeNotOfTodayCarriesItsDate() {
        val clock = Moving(Instant.parse("2026-10-12T08:05:00Z"))
        val s = services(clock = clock)
        s.asked.sent(Overpass.INFO.id)
        clock.at = Instant.parse("2026-10-13T17:30:00Z")
        show(s)
        // the test's language is American English, which writes the month first; the time by Atlas's setting, 24 hours
        shown("Counted since Atlas started, on Oct 12 at 10:05. Nothing of it is kept.")
        shown("asked 1 time, last on Oct 12 at 10:05")
    }

    /** By Atlas's own setting (Settings, "24h / 12h"), as Weather, Watch, Power and Layers write theirs: not by the locale. */
    @Test
    @Config(qualifiers = "en-rUS-w412dp-h915dp-xhdpi")
    fun aTimeOfDayIsWrittenAsTheAppWritesOne() {
        val s = services()
        s.asked.sent(Overpass.INFO.id)
        show(s)
        shown("asked 1 time, last at 19:30")
        runBlocking { s.settings.set(MineKeys.CLOCK_12, true) }
        compose.settle(30_000)
        shown("asked 1 time, last at 7:30 pm")
        shown("Counted since Atlas started, at 7:30 pm.")
    }

    /** A real date in each language, as the screen writes it: the day and its month in the language's order and marks. */
    @Test
    fun eachLanguageWritesADateAsItWritesOne() {
        val app = RuntimeEnvironment.getApplication()
        val zone = ZoneId.of("Europe/Amsterdam")
        val asked = Instant.parse("2026-10-12T08:05:00Z").toEpochMilli()
        val now = Instant.parse("2026-10-13T17:30:00Z")
        val want = linkedMapOf(
            "en-US" to "on Oct 12 at 10:05", "en-GB" to "on 12 Oct at 10:05", "de" to "am 12. Okt. um 10:05",
            "fr" to "le 12 oct. à 10:05", "nl" to "op 12 okt. om 10:05",
        )
        compose.setContent {
            androidx.compose.foundation.layout.Column {
                for (tag in want.keys) {
                    val c = android.content.res.Configuration(app.resources.configuration).apply { setLocale(java.util.Locale.forLanguageTag(tag)) }
                    val ctx = app.createConfigurationContext(c)
                    androidx.compose.runtime.CompositionLocalProvider(
                        androidx.compose.ui.platform.LocalContext provides ctx, androidx.compose.ui.platform.LocalConfiguration provides c,
                    ) { androidx.compose.foundation.text.BasicText("$tag: " + askedAt(asked, now, zone, twelve = false)) }
                }
            }
        }
        compose.waitForIdle()
        for ((tag, line) in want) assertEquals(tag, listOf("$tag: $line"), texts("$tag: "))
    }

    @Test
    fun theScreenReadsTheCountAgainWhenItComesBack() {
        val s = services()
        repeat(2) { s.asked.sent(Overpass.INFO.id) }
        show(s)
        shown("asked 2 times")
        compose.activityRule.scenario.moveToState(Lifecycle.State.CREATED)
        s.asked.sent(Overpass.INFO.id)
        compose.activityRule.scenario.moveToState(Lifecycle.State.RESUMED)
        compose.settle(30_000)
        shown("asked 3 times")
    }

    /**
     * The trail's file is read whole by [TrailStore.count]: at opening, once; not again when the screen comes back. (With
     * the trail's switch on, its first value read adds one at opening, as before the count came.)
     */
    @Test
    fun comingBackReadsTheCountAgainAndNotTheTrail() {
        val s = services()
        s.mine.trail.record(Services.WESTERKERK, s.clock.instant())
        show(s)
        assertEquals("the trail read once at opening", 1, s.mine.trail.counted)
        compose.activityRule.scenario.moveToState(Lifecycle.State.CREATED)
        s.asked.sent(Overpass.INFO.id)
        compose.activityRule.scenario.moveToState(Lifecycle.State.RESUMED)
        compose.settle(30_000)
        shown("asked 1 time")
        assertEquals("and not on coming back", 1, s.mine.trail.counted)
    }

    /** The time a line is judged by is read again on coming back: past midnight, yesterday's time carries its date. */
    @Test
    fun comingBackAfterMidnightGivesYesterdaysTimeItsDate() {
        val clock = Moving(Instant.parse("2026-10-12T21:50:00Z"))
        val s = services(clock = clock)
        s.asked.sent(Overpass.INFO.id)
        clock.at = Instant.parse("2026-10-12T21:55:00Z")
        show(s)
        shown("asked 1 time, last at 23:50")
        compose.activityRule.scenario.moveToState(Lifecycle.State.CREATED)
        clock.at = Instant.parse("2026-10-12T22:10:00Z")
        compose.activityRule.scenario.moveToState(Lifecycle.State.RESUMED)
        compose.settle(30_000)
        shown("asked 1 time, last on Oct 12 at 23:50")
    }

    @Test
    fun everyLanguageSaysItWithoutSinceAtlasWasOpened() {
        val app = RuntimeEnvironment.getApplication()
        for (lang in listOf("en", "de", "fr", "nl")) {
            val c = android.content.res.Configuration(app.resources.configuration).apply { setLocale(java.util.Locale.forLanguageTag(lang)) }
            val r = app.createConfigurationContext(c).resources
            val at = r.getString(R.string.mine_asked_at, "14:02")
            val day = SettingsModel.dayMonth(java.time.LocalDate.of(2026, 10, 12), java.util.Locale.forLanguageTag(lang))
            val on = r.getString(R.string.mine_asked_on, day, "14:02")
            assertTrue("$lang: $on", day in on && "14:02" in on && "12" in day)
            val head = r.getString(R.string.mine_asked_since, at)
            assertTrue("$lang: $head", "14:02" in head)
            for (n in listOf(1, 2, 12)) {
                val asked = r.getQuantityString(R.plurals.mine_asked, n, n, at)
                val held = r.getQuantityString(R.plurals.mine_asked_refused, n, n, at)
                val more = r.getQuantityString(R.plurals.mine_asked_hosts_more, n, "a.example, b.example, c.example", n)
                for (line in listOf(asked, held)) assertTrue("$lang: $line", "$n" in line && "14:02" in line)
                assertTrue("$lang: $more", "$n" in more && "c.example" in more)
            }
            val words = listOf(
                r.getQuantityString(R.plurals.mine_asked, 2, 2, at), r.getString(R.string.mine_asked_none), r.getString(R.string.mine_privacy_held), head,
            )
            for (w in words) assertFalse("$lang: $w", listOf("since Atlas was opened", "seit Atlas offen ist", "sinds Atlas openging", "depuis l'ouverture d'Atlas").any { it in w })
        }
    }
}
