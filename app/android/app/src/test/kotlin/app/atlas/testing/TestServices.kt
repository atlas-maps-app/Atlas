package app.atlas.testing

import android.content.Context
import org.robolectric.RuntimeEnvironment
import app.atlas.Services
import app.atlas.ServicesConfig
import app.atlas.search.PlaceSource
import app.atlas.search.PlaceStore
import java.io.File
import java.nio.file.Files
import java.time.Clock
import java.time.Instant
import java.time.ZoneId
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject

/**
 * A [Services] for tests and screenshots: its own temporary folder, no network, the bundled pack of the Westerkerk (the
 * map's and the features' data, installed on first use), and the demo location there. Feature tests build theirs with this and add what they need.
 */
fun testServices(
    context: Context = RuntimeEnvironment.getApplication(),
    root: File = TempFiles.dir("atlas-test"),
    demo: Boolean = true,
    /** Attach the place store of `data/ams/raw.json` (the canal ring around the Westerkerk, every tag). */
    places: Boolean = false,
    /** The app's "now": by default a fixed autumn evening in Amsterdam, so screenshots come out the same each run. */
    clock: Clock = Fixtures.evening,
    /** Place sources of a test's own, in place of the extract's store. */
    stores: List<PlaceSource>? = null,
    /** A router of a test's own, in place of the routing data's. */
    router: app.atlas.route.Router? = null,
    /** Overpass's servers in place of the public ones (a mock's). */
    overpass: List<String>? = null,
    /**
     * A network of the test's own ([TestNetwork]): the app then reads it as the phone's, online where it says so. Without
     * one the app is offline. The guard still holds every name but this machine's.
     */
    network: app.atlas.services.Connectivity? = null,
    /** A weather of the test's own (Open-Meteo's and MET Norway's mocks), in place of the public services'. */
    weather: app.atlas.providers.Weather? = null,
): Services = Services(
    context,
    ServicesConfig(
        root = root,
        demoLocation = if (demo) Services.WESTERKERK else null,
        offline = network == null,
        connectivity = network,
        mapEngine = false,
        placeStores = stores ?: if (places) listOf(Fixtures.amsStore) else emptyList(),
        clock = clock,
        router = router,
        overpassEndpoints = overpass,
        weather = weather,
    ),
)

/** A network a test sets as it goes: online on Wi-Fi to begin with. */
class TestNetwork(online: Boolean = true, metered: Boolean = false) : app.atlas.services.Connectivity {
    override val online = kotlinx.coroutines.flow.MutableStateFlow(online)
    override val metered = kotlinx.coroutines.flow.MutableStateFlow(metered)
}

/**
 * The test run's temporary folders and files, deleted when the test JVM exits: folders with what they hold (deleteOnExit
 * leaves a folder that is not empty), and a database with SQLite's -wal, -shm and -journal files beside it (each run
 * left 6 MB of them in the temporary folder, every builder's run another few hundred MB).
 */
object TempFiles {
    private val paths = java.util.Collections.synchronizedList(ArrayList<File>())

    init {
        Runtime.getRuntime().addShutdownHook(Thread { synchronized(paths) { paths.asReversed().forEach { it.deleteRecursively() } } })
    }

    /** A new empty folder named [prefix]…, gone at exit. */
    fun dir(prefix: String): File = Files.createTempDirectory(prefix).toFile().also { paths += it }

    /** A path for a new file named [prefix]…[suffix] (not created), gone at exit with SQLite's files beside it. */
    fun file(prefix: String, suffix: String): File = File.createTempFile(prefix, suffix).apply { delete() }.also { f ->
        paths += f
        for (side in listOf("-wal", "-shm", "-journal")) paths += File(f.path + side)
    }
}

/** Test data shared by every test in the run. */
object Fixtures {
    /**
     * Tuesday 13 October 2026, 19:30 in Amsterdam (17:30 UTC): just after sunset, dinner time, and the moment the
     * providers' forecast fixture was fetched.
     */
    val evening: Clock = Clock.fixed(Instant.parse("2026-10-13T17:30:00Z"), ZoneId.of("Europe/Amsterdam"))

    /** The repository's root (`atlas.repo`). */
    val repo: File get() = File(System.getProperty("atlas.repo") ?: "../..")

    /**
     * Tests that open it must run under Robolectric (`@RunWith(RobolectricTestRunner::class)`): SQLite's native library
     * can belong to one class loader only, and the screen tests already load it in Robolectric's.
     *
     * The Overpass extract around the Westerkerk (`data/ams/raw.json`, 8.7 MB, full tags) imported once per test run
     * into a temporary place store, through the store's own import.
     */
    val amsStore: PlaceStore by lazy {
        val file = TempFiles.file("ams", ".db")
        PlaceStore.open(file).also { it.importOverpass(File(repo, "data/ams/raw.json"), regionName = "Amsterdam") }
    }
}

/**
 * Keeps a real Open-Meteo forecast (the providers' fixture) on the test phone for the Westerkerk, as if fetched now (by the app's clock),
 * so screens that show the weather offline have one; with [rainMm], that much rain in each of its quarters (the fixture's
 * evening is dry). Returns false when the fixture is not there.
 */
fun Services.keepFixtureForecast(rainMm: Double = 0.0): Boolean {
    val repo = System.getProperty("atlas.repo") ?: return false
    val fixture = File(repo, "app/android/providers/src/test/resources/fixtures/meteo_forecast.json").takeIf { it.isFile } ?: return false
    val dir = File(dirs.providers, "weather").apply { mkdirs() }
    val at = Services.WESTERKERK
    val name = String.format(java.util.Locale.ROOT, "forecast_%.2f_%.2f.json", at.lat, at.lon)
    val json = fixture.readText().let { if (rainMm > 0) rained(it, rainMm) else it }
    File(dir, name).writeText("${clock.instant().epochSecond}\n$json")
    return true
}

/** The forecast [json] with [mm] of rain in each of its quarters. */
private fun rained(json: String, mm: Double): String {
    val all = Json.parseToJsonElement(json).jsonObject
    val quarters = all.getValue("minutely_15").jsonObject
    val wet = JsonArray(quarters.getValue("precipitation").jsonArray.map { JsonPrimitive(mm) })
    return JsonObject(all + ("minutely_15" to JsonObject(quarters + ("precipitation" to wet)))).toString()
}
