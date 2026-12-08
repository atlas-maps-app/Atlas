package app.atlas.mapcore

/**
 * The core's last hides, for MapBench's table (Engine's hidetable, 8 December: whether the kept frame is worth keeping
 * until the process dies or is given up at BACKGROUND). Each span the core was hidden ([CoreHiding]'s answer, told
 * through [edge]): its length and its CPU over it ([ProcStat]: the whole process's and the core's threads', ms a
 * second), the memory at the hide (asked at once, answered off the main thread: total PSS, Graphics, Native Heap), and
 * the core's return after it ([lastReturn], `Native.lastReturn`'s slots: the frame kept or made afresh and how long it
 * took, the first frame's delay after the core was shown and its own time). The last [KEPT] spans, oldest first.
 *
 * A return is a span's own where it is the core's next after the span's end (its count one more than at the end): one
 * that came before belongs to an earlier window. It is read at the next hide or when the spans are asked for, by then
 * long come. Main thread, but for the memory's answer.
 */
class HideSpans(
    private val nowNs: () -> Long,
    private val ticks: () -> ProcStat.Ticks,
    private val perSecond: Long,
    private val memory: (answer: (Memory) -> Unit) -> Unit,
    private val lastReturn: () -> DoubleArray?,
) {
    /** The process's memory at a hide, MB: total PSS, Graphics, Native Heap (NaN where not said). */
    class Memory(val pssMb: Double, val graphicsMb: Double, val nativeMb: Double)

    /**
     * The core's return after a hide: the frame [kept] (its targets made again for the window come back, in [ms]) or
     * made afresh ([pipelines] made in [ms]), null where no window came back for the core to make one into; its first
     * frame [begunMs] after the core was shown again, its own [frameMs]. NaN where not known.
     */
    class Back(val kept: Boolean?, val ms: Double, val pipelines: Int, val begunMs: Double, val frameMs: Double)

    /** One span hidden: [seconds] long, the CPU over it, the [memory] at its start (null until answered), its [back]. */
    class Span(val seconds: Double, val cpuMsPerS: Double, val coreMsPerS: Double, val memory: Memory?, val back: Back?)

    private class Record(val startNs: Long, val from: ProcStat.Ticks) {
        var memory: Memory? = null
        var seconds = Double.NaN
        var cpu = Double.NaN
        var core = Double.NaN
        var returnsAtEnd = Double.NaN
        var backsAtEnd = Double.NaN
        var back: Back? = null
        val open: Boolean get() = seconds.isNaN()
    }

    private val records = ArrayDeque<Record>()

    /** The core hidden ([hidden]) or shown again: a span begins or ends. */
    @Synchronized
    fun edge(hidden: Boolean) {
        val now = nowNs()
        if (hidden) {
            records.lastOrNull()?.let(::settle)
            val record = Record(now, ticks())
            records.addLast(record)
            while (records.size > KEPT) records.removeFirst()
            memory { m -> synchronized(this) { record.memory = m } }
            return
        }
        val record = records.lastOrNull()?.takeIf { it.open } ?: return
        val to = ticks()
        val seconds = (now - record.startNs) / 1e9
        record.cpu = ProcStat.msPerSecond(to.process - record.from.process, seconds, perSecond)
        record.core = ProcStat.msPerSecond(to.core - record.from.core, seconds, perSecond)
        record.seconds = seconds
        val said = lastReturn()
        record.returnsAtEnd = said?.getOrNull(RETURNS) ?: Double.NaN
        record.backsAtEnd = said?.getOrNull(BACKS) ?: Double.NaN
    }

    /** The spans ended, the last [KEPT] at most, oldest first, each with its return where it came. */
    @Synchronized
    fun spans(): List<Span> {
        records.lastOrNull()?.let(::settle)
        return records.filter { !it.open }.map { Span(it.seconds, it.cpu, it.core, it.memory, it.back) }
    }

    /** [record]'s return, where the core's last is the next after its end. */
    private fun settle(record: Record) {
        if (record.open || record.back != null) return
        val said = lastReturn()?.takeIf { it.size >= SLOTS } ?: return
        val returned = said[RETURNS] == record.returnsAtEnd + 1
        val backed = said[BACKS] == record.backsAtEnd + 1
        if (!returned && !backed) return
        record.back = Back(
            kept = if (returned) said[RETURN_KEPT] == 1.0 else null,
            ms = if (returned) said[RETURN_MS] else Double.NaN,
            pipelines = if (returned) said[RETURN_PIPELINES].toInt() else 0,
            begunMs = if (backed) said[BACK_BEGUN_MS] else Double.NaN,
            frameMs = if (backed) said[BACK_FRAME_MS] else Double.NaN,
        )
    }

    companion object {
        /** The spans kept: the table shows the last five of them. */
        const val KEPT = 6

        /** `Native.lastReturn`'s slots: the core's returns so far (each the first renderer into a window attached). */
        const val RETURNS = 0

        /** The last return kept the frame (1) or made it afresh (0). */
        const val RETURN_KEPT = 1

        /** The last return's time, ms: the kept frame's targets made again, or the frame made afresh. */
        const val RETURN_MS = 2

        /** The pipelines the last return made (none where the kept frame's formats were the window's). */
        const val RETURN_PIPELINES = 3

        /** The first frames since the core was shown again, so far. */
        const val BACKS = 4

        /** The last of them began this long after the core was shown again, ms. */
        const val BACK_BEGUN_MS = 5

        /** Its own time, ms. */
        const val BACK_FRAME_MS = 6

        const val SLOTS = 7
    }
}
