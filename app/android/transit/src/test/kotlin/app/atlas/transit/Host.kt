package app.atlas.transit

import java.io.File
import java.nio.file.Files

/**
 * The tests' side of the host build: the library (`:transit:transitHost` builds it, `-Datlas.transit.host` names
 * it), the planner's own test timetables (`planner/tests/data`), and what a test asks of a timetable more than once.
 */
object Host {
    /** Loads the host build as the process's library, the first time; every test begins here. */
    fun library() {
        val path = System.getProperty("atlas.transit.host") ?: error("atlas.transit.host names no host build of the planner's library")
        check(Native.library.load(path) == null) { "the host build did not load: ${Native.library.load(path)}" }
    }

    /** A timetable of the planner's own tests ("edges", "tiny", "utrecht-20261117"), as a file. */
    fun data(name: String): File =
        File(System.getProperty("atlas.transit.data") ?: error("atlas.transit.data names no folder of timetables"), "$name.tt")
            .also { check(it.isFile) { "no timetable $it" } }

    /** A folder of this test's own, under the test's temp folder (the build's: emptied before the task, removed after). */
    fun scratch(name: String): File = Files.createTempDirectory("transit-$name-").toFile()

    fun open(file: File, bounds: Bounds = Bounds.PLANNERS_OWN): Timetable {
        library()
        return when (val opened = Timetable.open(file.path, bounds)) {
            is Opened.Open -> opened.timetable
            is Opened.Refused -> error("$file was not opened: ${opened.why}, ${opened.said}")
        }
    }

    /** Why a file is not opened, as the C program's words have it: "not opened, reason 3", or "opened, reason 0". */
    fun opening(file: File, bounds: Bounds = Bounds.PLANNERS_OWN): String {
        library()
        return when (val opened = Timetable.open(file.path, bounds)) {
            is Opened.Open -> "opened, reason ${Wire.OPENED}".also { opened.timetable.close() }
            is Opened.Refused -> "not opened, ${opened.said}"
        }
    }

    fun Timetable.stopById(id: String): Int = (0 until stops).first { text(Wire.T_STOP_ID, it) == id }

    fun Timetable.tripById(id: String): Int = (0 until trips).first { text(Wire.T_TRIP_ID, it) == id }

    fun hm(hours: Int, minutes: Int): Int = hours * 3600 + minutes * 60

    /** The stops a route calls at: those a journey can begin or end at. */
    fun Timetable.served(): List<Int> {
        val seen = BooleanArray(stops)
        for (route in 0 until routes) {
            for (at in 0 until number(Wire.N_ROUTE_STOPS, route)) seen[number(Wire.N_ROUTE_STOP, route, at)] = true
        }
        return (0 until stops).filter { seen[it] && number(Wire.N_STOP_KIND, it) == 0 }
    }

    /**
     * A question on Utrecht's day that takes a while, as the interface's own tests ask it (`abi/src/tests.rs`,
     * `a_long_question`): two hours between two points, with wishes that cost and every option asked for.
     */
    fun aLongQuestion(t: Timetable): Query {
        val stops = t.served()
        val (a, z) = stops[stops.size / 7] to stops[stops.size * 5 / 7]
        return Query(
            from = Place.Point(t.number(Wire.N_STOP_LAT, a) + 2500, t.number(Wire.N_STOP_LON, a) - 1500),
            to = Place.Point(t.number(Wire.N_STOP_LAT, z) - 1500, t.number(Wire.N_STOP_LON, z) + 2500),
            day = 0, time = hm(7, 0), window = 7200, weigh = false, maxRides = 16, options = 1024, bag = 16,
            wishes = listOf(
                Wish(What.Mode(3), How.AVOID, 240),
                Wish(What.Stop(stops[stops.size / 2], passing = true), How.AVOID, 300),
            ),
        )
    }

    /**
     * [aLongQuestion] with as many wishes more as a query may have, each an outline of the most corners that lies
     * east of every stop and spans their latitudes. No stop is inside one, so the answer is the long question's;
     * and every stop is tried against every corner of each before the search begins, which is millions of steps.
     * For the tests that must find a plan still under way a moment after it began, whatever else the machine
     * does: this one takes forty times as long as the long question (and a slower machine slows the plan as it
     * slows the thread that is to stop it).
     */
    fun aVeryLongQuestion(t: Timetable): Query {
        val long = aLongQuestion(t)
        val lats = (0 until t.stops).map { t.number(Wire.N_STOP_LAT, it) }
        val east = (0 until t.stops).maxOf { t.number(Wire.N_STOP_LON, it) } + 10_000
        val (south, north) = lats.min() - 1000 to lats.max() + 1000
        val corners = What.Outline.MOST_CORNERS
        val outline = What.Outline(List(corners) { Pair(south + ((north - south).toLong() * it / (corners - 1)).toInt(), east + it % 2 * 1000) })
        return long.copy(wishes = long.wishes + List(Wire.MAX_WISHES - long.wishes.size) { Wish(outline, How.AVOID, 300) })
    }
}
