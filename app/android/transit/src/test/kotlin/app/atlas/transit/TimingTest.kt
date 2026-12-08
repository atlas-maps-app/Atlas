package app.atlas.transit

import java.io.File
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Test

/**
 * The façade timed on a country's timetable: `-Datlas.transit.file=<file>` names it (and `-Datlas.transit.pairs`
 * how many pairs of stops are asked, 40 where it does not), and without it this is skipped. What it prints is this
 * machine's, through JNI on a JVM: an Android phone's numbers come from a phone. It holds only that the file
 * opens within a phone's bounds and that every question has an answer.
 *
 *   gw :transit:testDebugUnitTest --tests 'app.atlas.transit.TimingTest' -Datlas.transit.file=$HOME/atlas/var/transit/nl.tt
 */
class TimingTest {
    private fun ms(nanos: Long): String = "%.1f".format(nanos / 1e6)

    /** The time of [times] calls, each: the fewest, the middle one and the most, in milliseconds. */
    private fun spread(nanos: List<Long>): String {
        val sorted = nanos.sorted()
        return "${ms(sorted.first())} / ${ms(sorted[sorted.size / 2])} / ${ms(sorted.last())} ms (fewest / middle / most of ${sorted.size})"
    }

    @Test
    fun aCountrysTimetableThroughTheFacade() {
        val path = System.getProperty("atlas.transit.file")
        assumeTrue("no -Datlas.transit.file: nothing is timed", path != null)
        val file = File(path!!)
        assertTrue("no timetable $file", file.isFile)
        val pairs = System.getProperty("atlas.transit.pairs")?.toInt() ?: 40
        Host.library()

        // opening: the file's checks and the index, each time anew (the system has the file's pages after the first)
        val opening = (0 until 5).map {
            val began = System.nanoTime()
            val opened = Timetable.open(file.path, Bounds.PHONE)
            val took = System.nanoTime() - began
            (opened as? Opened.Open ?: error("$file was not opened: ${(opened as Opened.Refused).why}, ${opened.said}")).timetable.close()
            took
        }
        println("$file (${file.length()} bytes), opened within a phone's bounds: the first time ${ms(opening.first())} ms, then ${spread(opening.drop(1))}")

        Host.open(file, Bounds.PHONE).use { t ->
            with(Host) {
                println("from ${t.firstDay}, ${t.days} days, ${t.stops} stops, ${t.lines} lines, ${t.routes} routes, ${t.trips} trips; ${t.meta("feed_version")}")
                val served = t.served()
                assertTrue("${served.size} stops that a route calls at", served.size >= 2)
                // pairs spread over the file's stops, the same every run: a stop and one far from it in the list
                val asked = (0 until pairs).map { i ->
                    val a = served[(i.toLong() * 7919 % served.size).toInt()]
                    val z = served[((i.toLong() * 104_729 + served.size / 2) % served.size).toInt()]
                    a to z
                }.filter { it.first != it.second }
                val day = minOf(1, t.days - 1)
                for ((what, shape) in listOf<Pair<String, (Query) -> Query>>(
                    "one moment, at 08:00" to { q -> q },
                    "two hours from 08:00" to { q -> q.copy(window = 7200) },
                    "arriving by 18:00" to { q -> q.copy(time = hm(18, 0), arriveBy = true) },
                )) {
                    val times = ArrayList<Long>()
                    var journeys = 0
                    var cut = 0
                    var outside = 0
                    var stepsK = 0L
                    var labels = 0
                    for ((a, z) in asked) {
                        val q = shape(Query(Place.Stop(a), Place.Stop(z), day = day, time = hm(8, 0)))
                        val began = System.nanoTime()
                        val planned = t.plan(q)
                        times += System.nanoTime() - began
                        val answer = planned.answered ?: error("$a to $z: no answer: ${(planned as Planned.Refused).why}, ${planned.said}")
                        journeys += answer.journeys.size
                        if (answer.cutShort) cut++
                        if (answer.outside) outside++
                        stepsK += answer.stepsK
                        labels = maxOf(labels, answer.labels)
                    }
                    println(
                        "$what, ${asked.size} pairs: ${spread(times)}; $journeys journeys, $cut cut short, $outside past the file's days; " +
                            "${stepsK / asked.size},000 steps a pair, $labels labels at the most",
                    )
                }
                // the working memory given back, and the plan after it, which makes it again
                val q = Query(Place.Stop(asked[0].first), Place.Stop(asked[0].second), day = day, time = hm(8, 0))
                val warm = (0 until 5).map { System.nanoTime().let { began -> t.plan(q); System.nanoTime() - began } }
                assertTrue(t.trim())
                val cold = System.nanoTime().let { began -> t.plan(q); System.nanoTime() - began }
                println("the first pair again: ${spread(warm)}; after the working memory was given back ${ms(cold)} ms")
            }
        }
    }
}
