package app.atlas.mapcore

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * The process's CPU from /proc/self ([ProcStat]), on made-up `stat` lines in the kernel's format: the user and system
 * time after the name (which may hold spaces and parentheses), the core's threads by their `atlas-` names, and ms a
 * second at the clock's rate.
 */
class ProcStatTest {
    /** A `stat` line as the kernel writes it: pid (name) state ppid … utime stime … (fields 14 and 15). */
    private fun stat(pid: Int, name: String, utime: Long, stime: Long) =
        "$pid ($name) S 1 $pid 0 0 -1 4194624 1200 0 3 0 $utime $stime 0 0 20 0 41 0 5321 1234567 890 18446744073709551615"

    @Test
    fun aStatLinesTicksAreItsUserAndSystemTime() {
        assertEquals(1234L + 567L, ProcStat.ticks(stat(4242, "app.atlas", 1234, 567)))
    }

    @Test
    fun aNameWithSpacesAndParenthesesIsReadToItsLastParenthesis() {
        val line = stat(7, "a (b) c", 10, 20)
        assertEquals(30L, ProcStat.ticks(line))
        assertEquals("a (b) c", ProcStat.name(line))
    }

    @Test
    fun theCoresThreadsAreThoseWhoseNamesBeginAtlas() {
        val threads = sequenceOf(
            stat(4242, "app.atlas", 100, 50),
            stat(4250, "atlas-worker-0", 7, 3),
            stat(4251, "RenderThread", 40, 10),
            stat(4252, "atlas-frames", 20, 5),
            stat(4253, "atlasish", 9, 9),
        )
        assertEquals(35L, ProcStat.threadTicks(threads))
    }

    @Test
    fun aLineThatIsNotAWholeStatCountsNothing() {
        assertEquals(0L, ProcStat.ticks(""))
        assertEquals(0L, ProcStat.ticks("4242 (cut"))
        assertEquals(0L, ProcStat.ticks("4242 (short) S 1 2"))
        assertEquals("", ProcStat.name("no name here"))
    }

    @Test
    fun msASecondIsTheTicksAtTheClocksRateOverTheTime() {
        // 300 ticks at 100 a second are 3000 ms of CPU; over 20 s, 150 ms a second
        assertEquals(150.0, ProcStat.msPerSecond(ticks = 300, seconds = 20.0, perSecond = 100), 1e-9)
        assertTrue(ProcStat.msPerSecond(ticks = 10, seconds = 0.0, perSecond = 100).isNaN())
    }
}
