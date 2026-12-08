package app.atlas.mapcore

import android.system.Os
import android.system.OsConstants
import java.io.File

/**
 * The process's CPU as /proc/self says it, for the core's hides ([HideSpans], MapBench's table): the whole process's
 * user and system time (`stat`'s utime and stime) and its core's threads' (each `task/<tid>/stat` whose name begins
 * `atlas-`), in clock ticks. The sums are apart from the files, so that the JVM tests hold them on made-up text.
 */
object ProcStat {
    /** The prefix of the core's threads' names (its workers, its frame loop's thread). */
    const val CORE_THREADS = "atlas-"

    /** Ticks of CPU so far: the whole process's and its core's threads'. */
    class Ticks(val process: Long, val core: Long)

    /**
     * A `stat` line's user and system time (its 14th and 15th fields), counted after the name's last closing
     * parenthesis, since a thread's name may hold spaces and parentheses; 0 where the line is not a whole one.
     */
    fun ticks(stat: String): Long {
        val close = stat.lastIndexOf(')')
        if (close < 0) return 0
        val fields = stat.substring(close + 1).trim().split(' ')
        if (fields.size < 13) return 0
        val user = fields[11].toLongOrNull() ?: return 0
        val system = fields[12].toLongOrNull() ?: return 0
        return user + system
    }

    /** A `stat` line's name: between its first opening and its last closing parenthesis ("" where it has none). */
    fun name(stat: String): String {
        val open = stat.indexOf('(')
        val close = stat.lastIndexOf(')')
        return if (open < 0 || close <= open) "" else stat.substring(open + 1, close)
    }

    /** The ticks of the threads among [stats] (each a thread's `stat` line) whose names begin with [prefix]. */
    fun threadTicks(stats: Sequence<String>, prefix: String = CORE_THREADS): Long =
        stats.filter { name(it).startsWith(prefix) }.sumOf(::ticks)

    /** ms of CPU a second, [ticks] over [seconds] at [perSecond] ticks a second; NaN over no time. */
    fun msPerSecond(ticks: Long, seconds: Double, perSecond: Long): Double =
        if (seconds <= 0 || perSecond <= 0) Double.NaN else ticks * 1000.0 / perSecond / seconds

    /** The clock's ticks a second (CLK_TCK: 100 on Android); 100 where it cannot be asked (the JVM's tests). */
    val perSecond: Long by lazy { runCatching { Os.sysconf(OsConstants._SC_CLK_TCK) }.getOrDefault(0L).takeIf { it > 0 } ?: 100L }

    /** Now, from /proc/self: the process's ticks and its core's threads'; 0 for what cannot be read. */
    fun read(): Ticks {
        val process = runCatching { ticks(File("/proc/self/stat").readText()) }.getOrDefault(0L)
        val tasks = File("/proc/self/task").listFiles().orEmpty()
        val core = threadTicks(tasks.asSequence().mapNotNull { runCatching { File(it, "stat").readText() }.getOrNull() })
        return Ticks(process, core)
    }
}
