package app.atlas.mapcore

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * The core's last hides ([HideSpans]), with its clock, the process's ticks, the memory, its worker and the core's last
 * first frame back in the test's hands: at an edge nothing but the clock and the core (the files on the worker, each
 * reading with its own clock); a span's CPU over its readings; its memory 3 s into it while it is open; its return the
 * core's record of its first frame back, matched by its count; what the core's last frame made afresh cost; the last
 * six spans kept.
 */
class HideSpansTest {
    private var now = 0L
    private var process = 0L
    private var core = 0L
    private var ticksRead = 0
    private var memoryRead = 0
    private var memoryNow: () -> HideSpans.Memory = { HideSpans.Memory(412.0, 96.0, 140.0, 61.0) }
    private val nan = Double.NaN

    /** The worker's jobs, each with when it is due; [work] runs those due, in their turn. */
    private val jobs = mutableListOf<Pair<Long, () -> Unit>>()
    private val worker = object : HideSpans.Worker {
        override fun run(job: () -> Unit) {
            jobs += now to job
        }

        override fun after(ms: Long, job: () -> Unit) {
            jobs += (now + ms * 1_000_000) to job
        }
    }

    /** Native.lastBack's slots: backs, returned, kept, ms, pipelines, begun ms, frame ms, afresh's pipelines and ms. */
    private var last: DoubleArray? = doubleArrayOf(0.0, nan, nan, nan, nan, nan, nan, nan, nan)
    private val hides = HideSpans(
        { now }, { ticksRead++; ProcStat.Ticks(process, core) }, 100, { memoryRead++; memoryNow() }, worker, { last },
    )

    private fun pass(seconds: Double) {
        now += Math.round(seconds * 1e9)
    }

    /**
     * The worker's jobs due by now, the earliest first (in the order given where due alike), as one thread runs them.
     */
    private fun work() {
        while (true) {
            val next = jobs.filter { it.first <= now }.minByOrNull { it.first } ?: return
            jobs.remove(next)
            next.second()
        }
    }

    @Test
    fun atAnEdgeNoFileIsReadAndASpansCpuIsItsTicksOverTheirOwnReadings() {
        hides.edge(true)
        assertEquals("the ticks are read on the worker, not at the edge", 0, ticksRead)
        pass(0.5)
        work() // the worker reads them 0.5 s after the hide: none so far
        assertEquals(1, ticksRead)
        pass(19.5)
        process += 300
        core += 40
        hides.edge(false)
        assertEquals("nor at the span's end", 1, ticksRead)
        pass(0.5)
        work() // read 20 s after the first reading
        assertEquals(2, ticksRead)
        val span = hides.spans().single()
        assertEquals(20.0, span.seconds, 1e-9) // the edges' own clock
        assertEquals(150.0, span.cpuMsPerS, 1e-9) // 300 ticks at 100 a second over the readings' 20 s
        assertEquals(20.0, span.coreMsPerS, 1e-9)
    }

    @Test
    fun theMemoryIsRead3sIntoTheHideWhileItIsOpen() {
        hides.edge(true)
        pass(2.9)
        work()
        assertEquals("not before 3 s", 0, memoryRead)
        pass(0.1)
        work()
        assertEquals(1, memoryRead)
        pass(3.0)
        hides.edge(false)
        work()
        val m = hides.spans().single().memory
        assertNotNull(m)
        assertEquals(412.0, m!!.pssMb, 0.0)
        assertEquals(96.0, m.graphicsMb, 0.0)
        assertEquals(140.0, m.nativeMb, 0.0)
        assertEquals(61.0, m.coreMb, 0.0)
    }

    @Test
    fun aHideUnder3sReadsNoMemory() {
        hides.edge(true)
        pass(2.5)
        hides.edge(false)
        pass(5.0)
        work()
        assertEquals(0, memoryRead)
        assertNull(hides.spans().single().memory)
    }

    @Test
    fun aMemoryAnsweredAfterTheSpanEndedIsNotKept() {
        // the read takes across the core's return
        memoryNow = {
            pass(0.3)
            hides.edge(false)
            HideSpans.Memory(300.0, 80.0, 120.0, 50.0)
        }
        hides.edge(true)
        pass(3.0)
        work()
        assertEquals(1, memoryRead)
        assertNull(hides.spans().single().memory)
    }

    @Test
    fun theReturnIsTheCoresRecordOfItsFirstFrameBackByItsCount() {
        hides.edge(true)
        pass(5.0)
        hides.edge(false)
        // a window came back: the frame kept, its targets in 3.5 ms; its first frame 41 ms after the core was shown,
        // its own 12 ms
        last = doubleArrayOf(1.0, 1.0, 1.0, 3.5, 0.0, 41.0, 12.0, 64.0, 820.0)
        val back = hides.spans().single().back
        assertNotNull(back)
        assertEquals(true, back!!.kept)
        assertEquals(3.5, back.ms, 0.0)
        assertEquals(41.0, back.begunMs, 0.0)
        assertEquals(12.0, back.frameMs, 0.0)
        // the next hide's return made the frame afresh: 64 pipelines in 820 ms
        hides.edge(true)
        pass(5.0)
        hides.edge(false)
        last = doubleArrayOf(2.0, 1.0, 0.0, 820.0, 64.0, 900.0, 30.0, 64.0, 820.0)
        val both = hides.spans()
        assertEquals(listOf(true, false), both.map { it.back?.kept })
        assertEquals(64, both[1].back!!.pipelines)
        assertEquals(820.0, both[1].back!!.ms, 0.0)
    }

    @Test
    fun anotherWindowAfterTheFirstFrameBackLeavesTheSpansLineAsItWas() {
        hides.edge(true)
        pass(5.0)
        hides.edge(false)
        last = doubleArrayOf(1.0, 1.0, 1.0, 3.5, 0.0, 41.0, 12.0, 64.0, 820.0)
        // VK bench's surface attached since (its own frame made afresh): the core's record of the hide's return is as
        // it was at its first frame back
        last = doubleArrayOf(1.0, 1.0, 1.0, 3.5, 0.0, 41.0, 12.0, 70.0, 900.0)
        val back = hides.spans().single().back!!
        assertEquals(true, back.kept)
        assertEquals(3.5, back.ms, 0.0)
        assertEquals(70, hides.afresh()!!.pipelines)
    }

    @Test
    fun theSameWindowSaysNoKeptOrAfresh() {
        hides.edge(true)
        pass(2.0)
        hides.edge(false)
        last = doubleArrayOf(1.0, 0.0, nan, nan, nan, 16.0, 9.0, nan, nan)
        val back = hides.spans().single().back!!
        assertNull(back.kept)
        assertTrue(back.ms.isNaN())
        assertEquals(16.0, back.begunMs, 0.0)
    }

    @Test
    fun aFirstFrameBackBeforeTheSpanEndedIsNotItsOwn() {
        last = doubleArrayOf(3.0, 1.0, 1.0, 2.0, 0.0, 10.0, 5.0, nan, nan)
        hides.edge(true)
        pass(1.0)
        hides.edge(false)
        assertNull(hides.spans().single().back)
    }

    @Test
    fun whatTheCoresLastFrameMadeAfreshCost() {
        assertNull("none yet", hides.afresh())
        last = doubleArrayOf(0.0, nan, nan, nan, nan, nan, nan, 64.0, 820.0)
        val afresh = hides.afresh()!!
        assertEquals(64, afresh.pipelines)
        assertEquals(820.0, afresh.ms, 0.0)
    }

    @Test
    fun theLastSixSpansAreKeptOldestFirst() {
        for (k in 1..8) {
            hides.edge(true)
            pass(k.toDouble())
            hides.edge(false)
            pass(1.0)
        }
        assertEquals(listOf(3.0, 4.0, 5.0, 6.0, 7.0, 8.0), hides.spans().map { it.seconds })
    }

    @Test
    fun aSpanStillOpenIsNotShownAndAShowWithoutAHideIsNoSpan() {
        hides.edge(false)
        assertEquals(emptyList<HideSpans.Span>(), hides.spans())
        hides.edge(true)
        assertEquals(emptyList<HideSpans.Span>(), hides.spans())
    }

    @Test
    fun theCoresOwnGpuMemoryIsItsStatsLinesGraphics() {
        assertEquals(61.5, HideSpans.graphicsMb("vk frame 812 cpu 3.10 ms gpu 4.20 ms record 1.00 ms draws 40 triangles 90k graphics 61.5 MB"), 0.0)
        assertTrue(HideSpans.graphicsMb("vk no frames").isNaN())
    }
}
