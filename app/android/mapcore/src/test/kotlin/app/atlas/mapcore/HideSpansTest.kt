package app.atlas.mapcore

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Test

/**
 * The core's last hides ([HideSpans]), with its clock, the process's ticks, the memory's answer and the core's last
 * return in the test's hands: a span's CPU over its time, its memory at the hide whenever it is answered, the core's
 * return matched to the span by its count, and the last six spans kept.
 */
class HideSpansTest {
    private var now = 0L
    private var process = 0L
    private var core = 0L
    private val asked = mutableListOf<(HideSpans.Memory) -> Unit>()
    private val nan = Double.NaN

    /** Native.lastReturn's slots: returns, kept, ms, pipelines, first frames back, begun ms, frame ms. */
    private var last: DoubleArray? = doubleArrayOf(0.0, nan, nan, nan, 0.0, nan, nan)
    private val hides = HideSpans({ now }, { ProcStat.Ticks(process, core) }, 100, { asked += it }, { last })

    private fun pass(seconds: Double) {
        now += (seconds * 1e9).toLong()
    }

    @Test
    fun aSpansCpuIsItsTicksOverItsTimeAndItsMemoryTheAnswerAskedAtTheHide() {
        hides.edge(true)
        asked.single()(HideSpans.Memory(412.0, 96.0, 140.0))
        pass(20.0)
        process += 300
        core += 40
        hides.edge(false)
        val span = hides.spans().single()
        assertEquals(20.0, span.seconds, 1e-9)
        assertEquals(150.0, span.cpuMsPerS, 1e-9) // 300 ticks at 100 a second over 20 s
        assertEquals(20.0, span.coreMsPerS, 1e-9)
        assertEquals(412.0, span.memory!!.pssMb, 0.0)
        assertEquals(96.0, span.memory!!.graphicsMb, 0.0)
        assertEquals(140.0, span.memory!!.nativeMb, 0.0)
        assertNull("no window came back yet", span.back)
    }

    @Test
    fun aMemoryAnsweredAfterTheSpanEndedIsStillItsOwn() {
        hides.edge(true)
        pass(1.0)
        hides.edge(false)
        asked.single()(HideSpans.Memory(300.0, nan, 120.0))
        assertEquals(300.0, hides.spans().single().memory!!.pssMb, 0.0)
    }

    @Test
    fun theReturnAfterASpanIsTheCoresNextOneByItsCount() {
        hides.edge(true)
        pass(5.0)
        hides.edge(false)
        // the window come back: its first frame kept the frame, its targets in 3.5 ms, begun 41 ms after the core was
        // shown, its own 12 ms
        last = doubleArrayOf(1.0, 1.0, 3.5, 0.0, 1.0, 41.0, 12.0)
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
        last = doubleArrayOf(2.0, 0.0, 820.0, 64.0, 2.0, 900.0, 30.0)
        val both = hides.spans()
        assertEquals(listOf(true, false), both.map { it.back?.kept })
        assertEquals(64, both[1].back!!.pipelines)
        assertEquals(820.0, both[1].back!!.ms, 0.0)
    }

    @Test
    fun aReturnThatCameBeforeTheSpanEndedIsNotItsOwn() {
        last = doubleArrayOf(3.0, 1.0, 2.0, 0.0, 3.0, 10.0, 5.0)
        hides.edge(true)
        pass(1.0)
        hides.edge(false)
        assertNull(hides.spans().single().back)
    }

    @Test
    fun aFirstFrameBackWithoutANewWindowSaysNoKeptOrAfresh() {
        hides.edge(true)
        pass(2.0)
        hides.edge(false)
        last = doubleArrayOf(0.0, nan, nan, nan, 1.0, 16.0, 9.0)
        val back = hides.spans().single().back!!
        assertNull(back.kept)
        assertEquals(16.0, back.begunMs, 0.0)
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
}
