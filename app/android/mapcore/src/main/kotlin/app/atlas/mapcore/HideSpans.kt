package app.atlas.mapcore

/**
 * The core's last hides, for MapBench's table (Engine's hidetable, 8 and 14 December: whether the kept frame is worth
 * keeping until the process dies or is given up at BACKGROUND). Each span the core was hidden ([CoreHiding]'s answer,
 * told through [edge]): its length, its CPU over it ([ProcStat]: the whole process's and the core's threads', ms a
 * second), the memory [MEMORY_MS] into it, with the window gone (total PSS, Graphics, Native Heap, and the core's own
 * GPU memory), and the core's return after it as the core made it whole at its first frame back ([lastBack],
 * `Native.lastBack`'s slots: whether a window came back, the frame kept or made afresh and how long that took, the
 * first frame's delay after the core was shown and its own time). The last [KEPT] spans, oldest first; and what the
 * core's last frame made afresh cost ([afresh]), the other side of the scale.
 *
 * At an edge the calling thread (the main thread, whose ON_START is the return's critical path) reads the clock and
 * asks the core once ([lastBack]: its first frames back so far, before the core is told), nothing else. Every file is
 * read by [worker], its jobs in the order given: each reading of the ticks with the clock of its own reading, so that a
 * span's CPU is the ticks' difference over the readings' own interval; the memory only while the span is still open,
 * and kept only where it still is at the answer. A span's return is the core's next first frame back after its end (the
 * count one more than at the end), read at the next hide or when the spans are asked for.
 */
class HideSpans(
    private val nowNs: () -> Long,
    private val ticks: () -> ProcStat.Ticks,
    private val perSecond: Long,
    private val memory: () -> Memory,
    private val worker: Worker,
    private val lastBack: () -> DoubleArray?,
) {
    /** Where the files are read, off the main thread: one thread, its jobs in the order they are due. */
    interface Worker {
        /** [job] next. */
        fun run(job: () -> Unit)

        /** [job] [ms] from now. */
        fun after(ms: Long, job: () -> Unit)
    }

    /**
     * The process's memory in a hide, MB: total PSS, Graphics, Native Heap, the core's own GPU memory (NaN where not
     * said).
     */
    class Memory(val pssMb: Double, val graphicsMb: Double, val nativeMb: Double, val coreMb: Double)

    /**
     * The core's return after a hide, as it was at its first frame back: the frame [kept] (its targets made again for
     * the window come back, in [ms]) or made afresh ([pipelines] made in [ms]), null where no window came back (the
     * same one); that frame [begunMs] after the core was shown again, its own [frameMs]. NaN where not known.
     */
    class Back(val kept: Boolean?, val ms: Double, val pipelines: Int, val begunMs: Double, val frameMs: Double)

    /** The core's last frame made afresh (this start, or a return without the kept frame): [pipelines] in [ms]. */
    class Afresh(val pipelines: Int, val ms: Double)

    /** One span hidden: [seconds] long, the CPU over it, the [memory] in it (null where not read), its [back]. */
    class Span(val seconds: Double, val cpuMsPerS: Double, val coreMsPerS: Double, val memory: Memory?, val back: Back?)

    /** The ticks so far, read at [ns]. */
    private class Reading(val ns: Long, val ticks: ProcStat.Ticks)

    private class Record(val startNs: Long) {
        var from: Reading? = null
        var to: Reading? = null
        var memory: Memory? = null
        var seconds = Double.NaN
        var backsAtEnd = Double.NaN
        var back: Back? = null
        val open: Boolean get() = seconds.isNaN()
    }

    private val records = ArrayDeque<Record>()

    /** The core hidden ([hidden]) or shown again: a span begins or ends. The clock and one call into the core. */
    @Synchronized
    fun edge(hidden: Boolean) {
        val now = nowNs()
        val said = lastBack()
        if (hidden) {
            records.lastOrNull()?.let { settle(it, said) }
            val record = Record(now)
            records.addLast(record)
            while (records.size > KEPT) records.removeFirst()
            worker.run { read(record, start = true) }
            worker.after(MEMORY_MS) { remember(record) }
            return
        }
        val record = records.lastOrNull()?.takeIf { it.open } ?: return
        record.seconds = (now - record.startNs) / 1e9
        record.backsAtEnd = said?.getOrNull(BACKS) ?: Double.NaN
        worker.run { read(record, start = false) }
    }

    /** On the worker: the ticks at [record]'s start or end, with the clock of the reading. */
    private fun read(record: Record, start: Boolean) {
        val reading = Reading(nowNs(), ticks())
        synchronized(this) {
            if (start) record.from = reading else record.to = reading
        }
    }

    /** On the worker: the memory in [record], read only while it is open and kept only where it still is. */
    private fun remember(record: Record) {
        if (!synchronized(this) { record.open }) return
        val m = memory()
        synchronized(this) {
            if (record.open) record.memory = m
        }
    }

    /** The spans ended, the last [KEPT] at most, oldest first, each with its return where it came. */
    @Synchronized
    fun spans(): List<Span> {
        records.lastOrNull()?.let { settle(it, lastBack()) }
        return records.filter { !it.open }.map { Span(it.seconds, cpu(it) { t -> t.process }, cpu(it) { t -> t.core }, it.memory, it.back) }
    }

    /** The core's last frame made afresh, or null before any. */
    fun afresh(): Afresh? {
        val said = lastBack()?.takeIf { it.size >= SLOTS } ?: return null
        if (said[AFRESH_MS].isNaN()) return null
        return Afresh(said[AFRESH_PIPELINES].toInt(), said[AFRESH_MS])
    }

    /**
     * [record]'s CPU, ms a second: [of] the ticks' difference over its two readings' own interval; NaN without both.
     */
    private fun cpu(record: Record, of: (ProcStat.Ticks) -> Long): Double {
        val from = record.from ?: return Double.NaN
        val to = record.to ?: return Double.NaN
        return ProcStat.msPerSecond(of(to.ticks) - of(from.ticks), (to.ns - from.ns) / 1e9, perSecond)
    }

    /** [record]'s return, where the core's last first frame back ([said]) is the next after its end. */
    private fun settle(record: Record, said: DoubleArray?) {
        if (record.open || record.back != null) return
        val s = said?.takeIf { it.size >= SLOTS } ?: return
        if (s[BACKS] != record.backsAtEnd + 1) return
        val returned = s[BACK_RETURNED] == 1.0
        record.back = Back(
            kept = if (returned) s[BACK_KEPT] == 1.0 else null,
            ms = if (returned) s[BACK_MS] else Double.NaN,
            pipelines = if (returned) s[BACK_PIPELINES].toInt() else 0,
            begunMs = s[BACK_BEGUN_MS],
            frameMs = s[BACK_FRAME_MS],
        )
    }

    companion object {
        /** The spans kept: the table shows the last five of them. */
        const val KEPT = 6

        /**
         * How long into a hide its memory is read: the window's surface gone, well before a cached app is frozen (10
         * s).
         */
        const val MEMORY_MS = 3000L

        /** `Native.lastBack`'s slots: the first frames back so far, each the first after the core was shown again. */
        const val BACKS = 0

        /**
         * The last of them: a window came back since its hide (1: the rest of its return is that window's), or not (0).
         */
        const val BACK_RETURNED = 1

        /** That return kept the frame (1) or made it afresh (0). */
        const val BACK_KEPT = 2

        /** Its time, ms: the kept frame's targets made again, or the frame made afresh. */
        const val BACK_MS = 3

        /** The pipelines it made (none where the kept frame's formats were the window's). */
        const val BACK_PIPELINES = 4

        /** The first frame back began this long after the core was shown again, ms. */
        const val BACK_BEGUN_MS = 5

        /** Its own time, ms. */
        const val BACK_FRAME_MS = 6

        /** The core's last frame made afresh: its pipelines (NaN before any). */
        const val AFRESH_PIPELINES = 7

        /** Its time, ms. */
        const val AFRESH_MS = 8

        const val SLOTS = 9

        /** The core's own GPU memory in its stats line (`… graphics <MB> MB`), MB; NaN where it says none. */
        fun graphicsMb(stats: String): Double = Regex("""graphics ([0-9.]+) MB""").find(stats)?.groupValues?.get(1)?.toDoubleOrNull() ?: Double.NaN
    }
}
