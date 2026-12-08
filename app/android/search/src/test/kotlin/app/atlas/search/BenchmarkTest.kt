package app.atlas.search

import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File
import java.lang.management.ManagementFactory

/**
 * Timings on the real Amsterdam extracts: the import, typical queries through the evaluator, and the search box.
 *
 * Each query runs repeatedly, warmed up, timed on two clocks: the wall's, and the CPU time of the JVM's own threads
 * (each one's difference around the run, summed: the test's thread for the evaluator, the thread the search box does
 * its work on); the medians count. On CI (`atlas.ci`) the budget is the wall's alone, as it always was: the slowest
 * median under 150 ms a query through the evaluator, 300 ms through the search box. Off CI the work is judged by its
 * CPU time, the slowest median under 50 ms and 100 ms, and the wall's median only under CI's budget (Search's F4).
 * Why: on a machine that runs other suites beside this one the wall counts their turns too (a right tree once failed
 * at a median of 50.72 ms against 50, where the same line ran at 13 to 26 ms in five other runs), and the threads'
 * CPU time counts the query's own work. Not the process's CPU time: it counts the JVM's collector and compiler too,
 * which here doubled it (the slowest line at 38 to 51 ms where the wall read 17 to 25), and a query asleep gained
 * their work. The price, accepted: off CI a query that waits rather than works passes up to CI's budget (60 ms
 * asleep in each query passes; 60 ms of work fails). Where the JVM gives no thread CPU time (it cannot measure it,
 * or it answers below 0) the wall's check at CI's budget is all, and the report says so.
 */
class BenchmarkTest {
    private val ci = System.getProperty("atlas.ci") != null

    private val threads = ManagementFactory.getThreadMXBean().takeIf { it.isThreadCpuTimeSupported && it.isThreadCpuTimeEnabled }

    /** The CPU time each of the JVM's live threads has used so far, in ns, by its id; null where the JVM gives none. */
    private fun cpuNanos(): Map<Long, Long>? {
        val mx = threads ?: return null
        if (mx.currentThreadCpuTime < 0) return null
        return mx.allThreadIds.associateWith { mx.getThreadCpuTime(it) }.filterValues { it >= 0 }
    }

    /** The CPU time the threads used from [before] to [after], in ms; a thread begun in between counts whole. */
    private fun cpuUsedMs(before: Map<Long, Long>, after: Map<Long, Long>): Double =
        after.entries.sumOf { (id, t) -> t - (before[id] ?: 0L) } / 1e6

    /** The medians of a query's runs in ms: the wall's, with its p95, and the CPU time's (null where the JVM gives none). */
    private class Timing(val wall: Double, val wallP95: Double, val cpu: Double?)

    private fun timeMs(runs: Int = 15, block: () -> Unit): Timing {
        repeat(3) { block() }
        val wall = DoubleArray(runs)
        val cpu = DoubleArray(runs)
        var cpuKnown = true
        for (r in 0 until runs) {
            val c0 = cpuNanos()
            val s = System.nanoTime()
            block()
            wall[r] = (System.nanoTime() - s) / 1e6
            val c1 = cpuNanos()
            if (c0 == null || c1 == null) cpuKnown = false else cpu[r] = cpuUsedMs(c0, c1)
        }
        wall.sort()
        cpu.sort()
        return Timing(wall[runs / 2], wall[(runs * 95 / 100).coerceAtMost(runs - 1)], if (cpuKnown) cpu[runs / 2] else null)
    }

    private fun ms(v: Double?) = v?.let { "%6.2f ms".format(it) } ?: "     n/a"

    /**
     * The slowest medians of a suite against its budget: off CI the CPU time's under [cpuMs] and the wall's under CI's
     * [wallMs]; on CI, or where the JVM gives no CPU time, the wall's alone under [wallMs]. The report says which.
     */
    private fun underBudget(report: StringBuilder, timings: List<Timing>, cpuMs: Double, wallMs: Double) {
        val wall = timings.maxOf { it.wall }
        val cpu = if (timings.all { it.cpu != null }) timings.maxOf { it.cpu ?: 0.0 } else null
        if (!ci && cpu != null) {
            report.append("off CI, judged by CPU time: slowest CPU median %.2f ms (budget %.0f), slowest wall median %.2f ms (CI's budget %.0f)\n".format(cpu, cpuMs, wall, wallMs))
            println(report)
            assertTrue("slowest CPU median $cpu ms", cpu < cpuMs)
            assertTrue("slowest wall median $wall ms", wall < wallMs)
        } else {
            report.append((if (ci) "on CI" else "no CPU time from this JVM") + ", judged by the wall: slowest median %.2f ms (budget %.0f)\n".format(wall, wallMs))
            println(report)
            assertTrue("slowest median $wall ms", wall < wallMs)
        }
    }

    @Test
    fun importTakesSeconds() {
        val store = PlaceStore.open(File(Fixtures.dir, "bench.db"))
        val t0 = System.nanoTime()
        val stats = store.importOverpass(Fixtures.ams)
        val ms = (System.nanoTime() - t0) / 1e6
        println("import ams/raw.json (8.7 MB): ${"%.0f".format(ms)} ms, ${stats.elements} elements, ${stats.places} places, ${stats.trees} trees; file ${File(Fixtures.dir, "bench.db").length() / 1024} KB")
        println("fixture imports: " + Fixtures.importStats.entries.joinToString { "${it.key} ${it.value.millis} ms / ${it.value.places} places" })
        assertTrue("import took $ms ms", ms < 15_000)
        store.close()
    }

    @Test
    fun filingAnewTakesLessThanTheImport() {
        // the canal ring filed under the rules of 5 November, opened under today's: what a phone does once after an update
        val f = File(Fixtures.dir, "refile.db")
        val stats = PlaceStore.open(f, StoreFilingTest.FIFTH_OF_NOVEMBER).use { it.importOverpass(Fixtures.ams) }
        val t0 = System.nanoTime()
        val refiled = PlaceStore.open(f).use { it.refiled }
        val ms = (System.nanoTime() - t0) / 1e6
        println("filing ams/raw.json anew: ${"%.0f".format(ms)} ms, $refiled of ${stats.places} places filed otherwise; the import took ${stats.millis} ms")
        assertTrue("$refiled places filed anew", refiled > 0)
        assertTrue("filing anew took $ms ms, the import ${stats.millis} ms", ms < stats.millis)
    }

    @Test
    fun typicalQueriesUnderBudget() {
        val evaluator = OfflineEvaluator(Fixtures.store)
        val ctx = Fixtures.context()
        val queries = linkedMapOf(
            "cafe near bicycle rental 200m" to QueryParser.parse("cafe near bicycle rental 200m").query,
            "café, dock and park chain" to QueryParser.parse("café 200 m from a bike dock and 400 m from a park").query,
            "vegan restaurant open now" to QueryParser.parse("vegan restaurant open now").query,
            "toilets wheelchair" to QueryParser.parse("toilets wheelchair").query,
            "amenity=cafe and outdoor_seating=yes" to QueryParser.parse("amenity=cafe and outdoor_seating=yes").query,
            "restaurant within 500 m" to QueryParser.parse("restaurant within 500 m").query,
            "eat (category group)" to Query.Category("eat"),
            "name: westerkrk" to Query.Name("westerkrk"),
            "name: albert hein" to Query.Name("albert hein"),
            "brand: Albert Heijn" to Query.Brand("albertheijn-1cf55d"),
            "café not near a bar" to QueryParser.parse("café not near a bar").query,
        )
        val report = StringBuilder("evaluator, median / p95 over 15 runs, and the median of the CPU time:\n")
        val timings = ArrayList<Timing>()
        for ((label, q) in queries) {
            var total = 0
            val t = timeMs { total = evaluator.run(q, ctx).total }
            report.append("  %-40s %6.2f ms  %6.2f ms  cpu %s  (%d matches)\n".format(label, t.wall, t.wallP95, ms(t.cpu), total))
            timings += t
        }
        underBudget(report, timings, cpuMs = 50.0, wallMs = 150.0)
    }

    @Test
    fun theSearchBoxUnderBudget() = runBlocking {
        val engine = SearchEngine(Fixtures.store)
        val ctx = SearchContext(location = Fixtures.westerkerk, now = Fixtures.saturday, hours = Nowhere)
        val texts = listOf(
            "pharm", "apotheek", "westerkrk", "albert hein", "prinsengracht 263", "52.3745, 4.8838", "cafe near bicycle rental 200m",
            "quiet café with an outlet, then dinner", "restaurant", "picture hooks", "where can I buy batteries",
        )
        val report = StringBuilder("search box, median / p95 over 15 runs, and the median of the CPU time:\n")
        val timings = ArrayList<Timing>()
        for (t in texts) {
            val timing = timeMs { runBlocking { engine.search(t, ctx) } }
            report.append("  %-40s %6.2f ms  %6.2f ms  cpu %s\n".format(t, timing.wall, timing.wallP95, ms(timing.cpu)))
            timings += timing
        }
        underBudget(report, timings, cpuMs = 100.0, wallMs = 300.0)
    }
}
