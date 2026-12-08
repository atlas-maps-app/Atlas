package app.atlas.ui.local

import androidx.compose.ui.graphics.Color
import androidx.compose.ui.semantics.SemanticsActions
import androidx.compose.ui.semantics.SemanticsNode
import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.semantics.getOrNull
import androidx.compose.ui.test.SemanticsMatcher
import androidx.compose.ui.test.hasContentDescription
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.compose.ui.test.onRoot
import androidx.compose.ui.text.TextLayoutResult
import app.atlas.Services
import app.atlas.nav.AtlasRoot
import app.atlas.nav.BackStackNavigator
import app.atlas.nav.Dest
import app.atlas.providers.Http
import app.atlas.providers.Weather
import app.atlas.testing.Fixtures
import app.atlas.testing.TempFiles
import app.atlas.testing.settle
import app.atlas.testing.shotsDir
import app.atlas.testing.testServices
import com.github.takahirom.roborazzi.captureRoboImage
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonNull
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import mockwebserver3.Dispatcher
import mockwebserver3.MockResponse
import mockwebserver3.MockWebServer
import mockwebserver3.RecordedRequest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import java.io.File
import java.time.DayOfWeek
import java.time.Instant
import java.time.LocalDate
import java.time.ZoneId
import java.time.ZoneOffset
import java.time.format.TextStyle
import java.util.Locale

/**
 * A number the forecast does not have reads "–", never a figure and never a crash (App's brief of 7 December 2026):
 * Open-Meteo's nulls and MET Norway's days without a number come to the screens as NaN, and `roundToInt()` threw on
 * them while Soon's week was composed, which takes the app down.
 */
@RunWith(RobolectricTestRunner::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], qualifiers = "w412dp-h915dp-xhdpi")
class UnknownNumbersTest {
    @get:Rule
    val compose = createComposeRule()

    /** The Open-Meteo fixture's week, 13 to 19 October, as Soon's columns show it: description, high, rain. */
    private val week = listOf(
        Triple("Tuesday 13: 19°, 92%", "19°", "92%"),
        Triple("Wednesday 14: 18°, 0%", "18°", "0%"),
        Triple("Thursday 15: 20°, 0%", "20°", "0%"),
        Triple("Friday 16: 18°, 59%", "18°", "59%"),
        Triple("Saturday 17: 13°, 61%", "13°", "61%"),
        Triple("Sunday 18: 12°, 16%", "12°", "16%"),
        Triple("Monday 19: 14°, 16%", "14°", "16%"),
    )

    /** Keeps the Open-Meteo fixture as the phone's forecast (as `keepFixtureForecast` does), changed by [edit]. */
    private fun Services.keepForecast(edit: (JsonObject) -> JsonObject) {
        val fixture = File(Fixtures.repo, "app/android/providers/src/test/resources/fixtures/meteo_forecast.json").readText()
        val json = edit(Json.parseToJsonElement(fixture).jsonObject)
        val dir = File(dirs.providers, "weather").apply { mkdirs() }
        val name = String.format(Locale.ROOT, "forecast_%.2f_%.2f.json", Services.WESTERKERK.lat, Services.WESTERKERK.lon)
        File(dir, name).writeText("${clock.instant().epochSecond}\n$json")
    }

    /** The Open-Meteo fixture kept with its daily [field] null on [days]. */
    private fun Services.keepForecastWithNull(field: String, vararg days: Int) = keepForecast { all ->
        val daily = all.getValue("daily").jsonObject
        val column = daily.getValue(field).jsonArray.toMutableList().also { c -> days.forEach { c[it] = JsonNull } }
        JsonObject(all + ("daily" to JsonObject(daily + (field to JsonArray(column)))))
    }

    /** The Open-Meteo fixture kept with its current conditions' [field] null. */
    private fun Services.keepForecastWithNullNow(field: String) = keepForecast { all ->
        JsonObject(all + ("current" to JsonObject(all.getValue("current").jsonObject + (field to JsonNull))))
    }

    /** [dest] over the map's home, through the real navigation, as `LocalScreenshotTest` shows it. */
    private fun show(s: Services, dest: Dest = Dest.Soon) {
        LocalFixtures.answerWith(s)
        compose.setContent { AtlasRoot(s, BackStackNavigator(listOf(Dest.Home(), dest))) }
        compose.settle(30_000)
    }

    private val dayNames = DayOfWeek.entries.map { it.getDisplayName(TextStyle.FULL, Locale.getDefault()) }

    private fun description(n: SemanticsNode): String? = n.config.getOrNull(SemanticsProperties.ContentDescription)?.firstOrNull()

    /** The week's columns, left to right: each one's description and last two lines (the high, the chance of rain). */
    private fun columns(): List<Triple<String, String, String>> =
        compose.onAllNodes(SemanticsMatcher("a day of the week") { n -> description(n)?.let { d -> dayNames.any { d.startsWith("$it ") } } == true })
            .fetchSemanticsNodes().map { n ->
                // the column is clickable, so its lines are merged into it; without that they are its children
                val lines = (n.config.getOrNull(SemanticsProperties.Text) ?: n.children.flatMap { it.config.getOrNull(SemanticsProperties.Text).orEmpty() })
                    .map { it.text }
                Triple(description(n)!!, lines[lines.size - 2], lines.last())
            }

    /** The colour the day column described as [column] draws its chance of rain in: its last line. */
    private fun rainColour(column: String): Color {
        val node = compose.onNode(hasContentDescription(column), useUnmergedTree = true).fetchSemanticsNode()
        val rain = node.children.last { it.config.contains(SemanticsProperties.Text) }
        val layouts = ArrayList<TextLayoutResult>()
        rain.config[SemanticsActions.GetTextLayoutResult].action!!.invoke(layouts)
        return layouts.single().layoutInput.style.color
    }

    @Test
    fun aDayWithNoChanceOfRainReadsADash() {
        // Thursday 15's precipitation_probability_max null: Open-Meteo's nulls are read as NaN (Weather.kt, `column`)
        val s = testServices(places = true).apply { keepForecastWithNull("precipitation_probability_max", 2) }
        show(s)
        assertEquals(week.toMutableList().apply { this[2] = Triple("Thursday 15: 20°", "20°", "–") }, columns())
        assertEquals("an unknown chance is not tinted as rain", Color(0xFF8A8170), rainColour("Thursday 15: 20°"))
        assertEquals("a known one as before", Color(0xFF2E7BC4), rainColour("Friday 16: 18°, 59%"))
        // Thursday, the best with all its numbers, is not known to be dry: the best is the best of the days known
        assertEquals("the note", 1, compose.onAllNodes(hasText("Wednesday is the one")).fetchSemanticsNodes().size)
        repeat(4) { compose.waitForIdle(); Thread.sleep(120) }
        compose.settle()
        val f = File(shotsDir, "soon_unknown_day.png")
        compose.onRoot().captureRoboImage(f.absolutePath)
        assertTrue(f.isFile && f.length() > 1000)
        s.close()
    }

    /** A week whose every chance of rain is unknown has no best day: the first is ringed, and not called the one. */
    @Test
    fun aWeekWithNoChanceOfRainKnownHasNoBestDay() {
        val s = testServices(places = true).apply { keepForecastWithNull("precipitation_probability_max", 0, 1, 2, 3, 4, 5, 6) }
        show(s)
        assertEquals(List(7) { "–" }, columns().map { it.third })
        assertEquals("no day is the one", 0, compose.onAllNodes(hasText("is the one", substring = true)).fetchSemanticsNodes().size)
        s.close()
    }

    @Test
    fun aDayWithNoHighReadsADash() {
        val s = testServices(places = true).apply { keepForecastWithNull("temperature_2m_max", 2) }
        show(s)
        assertEquals(week.toMutableList().apply { this[2] = Triple("Thursday 15: 0%", "–", "0%") }, columns())
        s.close()
    }

    /**
     * MET Norway answering for Open-Meteo, its days from the 16th on in six-hour steps that give no chance of rain:
     * `MetNorway` reads such a step's chance, and so the day's highest chance, as NaN. Those days read "–" for it,
     * and the three before them their figures.
     */
    @Test
    fun metNorwaysDaysWithNoChanceOfRainReadADash() {
        val server = MockWebServer()
        server.dispatcher = object : Dispatcher() {
            override fun dispatch(request: RecordedRequest): MockResponse =
                // Open-Meteo cannot answer, so MET Norway does (Weather.forecast)
                if (request.url.encodedPath == "/weatherapi/locationforecast/2.0/complete") MockResponse.Builder().body(metAnswer()).build()
                else MockResponse.Builder().code(503).build()
        }
        server.start()
        try {
            val base = server.url("/").toString()
            val weather = Weather(Http(), TempFiles.dir("atlas-weather"), base = base, metBase = base, zone = { ZoneId.of("Europe/Amsterdam") }, clock = { Fixtures.evening.instant() })
            val s = testServices(places = true, weather = weather)
            s.local.onlineOverride = true
            show(s)
            val expected = listOf(
                Triple("Tuesday 13: 11°, 10%", "11°", "10%"), Triple("Wednesday 14: 12°, 20%", "12°", "20%"), Triple("Thursday 15: 13°, 30%", "13°", "30%"),
                Triple("Friday 16: 14°", "14°", "–"), Triple("Saturday 17: 15°", "15°", "–"), Triple("Sunday 18: 16°", "16°", "–"), Triple("Monday 19: 17°", "17°", "–"),
            )
            assertEquals(expected, columns())
            s.close()
        } finally {
            server.close()
        }
    }

    /** The Sky's pill as it reads: the temperature and the wind now (`R.string.sky_pill`). */
    private fun skyPill(): String =
        compose.onAllNodes(hasText("° · wind ", substring = true)).fetchSemanticsNodes().single().config[SemanticsProperties.Text].joinToString("") { it.text }

    /**
     * The Sky's pill with a wind speed the forecast does not have (Open-Meteo's current `wind_speed_10m` null, read as
     * NaN): "–" for it, the direction and the temperature as they are. `roundToInt()` threw on it while the Sky was
     * composed.
     */
    @Test
    fun aWindSpeedTheForecastDoesNotHaveReadsADash() {
        val s = testServices(places = true).apply { keepForecastWithNullNow("wind_speed_10m") }
        show(s, Dest.Sky)
        assertEquals("17° · wind W – →", skyPill())
        s.close()
    }

    /** A wind direction the forecast does not have is not named: it was named "N" (`Astro.compass8` of NaN). */
    @Test
    fun aWindDirectionTheForecastDoesNotHaveIsNotNamed() {
        val s = testServices(places = true).apply { keepForecastWithNullNow("wind_direction_10m") }
        show(s, Dest.Sky)
        assertEquals("17° · wind 19 →", skyPill())
        s.close()
    }

    /** A wind the forecast has reads as before: the fixture's 283° and 19.4 km/h. */
    @Test
    fun aKnownWindReadsAsBefore() {
        val s = testServices(places = true).apply { keepForecast { it } }
        show(s, Dest.Sky)
        assertEquals("17° · wind W 19 →", skyPill())
        s.close()
    }

    /**
     * MET Norway's complete forecast for the Westerkerk as fetched on 13 October at 17:30 UTC: hourly steps to the end
     * of the 15th in Amsterdam, each with its chance of rain, then six-hour steps to the 19th with their highs and lows
     * and no chance of rain.
     */
    private fun metAnswer(): String {
        val zone = ZoneId.of("Europe/Amsterdam")
        val steps = ArrayList<String>()
        var t = Instant.parse("2026-10-13T16:00:00Z")
        while (t.atZone(zone).toLocalDate() <= LocalDate.of(2026, 10, 15)) {
            val k = t.atZone(zone).dayOfMonth - 13
            steps += """{"time":"$t","data":{"instant":{"details":{"air_temperature":${11 + k}.0,"wind_speed":3.0,"wind_from_direction":200.0}},""" +
                """"next_1_hours":{"summary":{"symbol_code":"cloudy"},"details":{"precipitation_amount":0.0,"probability_of_precipitation":${10 * (k + 1)}.0}}}}"""
            t = t.plusSeconds(3_600)
        }
        t = Instant.parse("2026-10-16T00:00:00Z")
        while (t.isBefore(Instant.parse("2026-10-20T00:00:00Z"))) {
            val k = t.atZone(ZoneOffset.UTC).dayOfMonth - 16
            steps += """{"time":"$t","data":{"instant":{"details":{"air_temperature":9.0,"wind_speed":4.0,"wind_from_direction":220.0}},""" +
                """"next_6_hours":{"summary":{"symbol_code":"rain"},"details":{"air_temperature_max":${14 + k}.0,"air_temperature_min":6.0,"precipitation_amount":0.5}}}}"""
            t = t.plusSeconds(6 * 3_600)
        }
        return """{"type":"Feature","geometry":{"type":"Point","coordinates":[4.8838,52.3745,2]},""" +
            """"properties":{"meta":{"updated_at":"2026-10-13T17:00:00Z"},"timeseries":[${steps.joinToString(",")}]}}"""
    }
}
