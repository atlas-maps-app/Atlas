package app.atlas.ui.kit

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import kotlin.math.abs

/** K3: the time left, shown once it can be trusted, smoothed, and not at all while the job stands still. */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34])
class TimeLeftTest {
    private val mb = 1_000_000L
    private var t = 0L
    private val left = TimeLeft { t }

    /** Runs the job a second at a time with [doneAt] (bytes done at second s) and gives what was shown each second. */
    private fun run(seconds: Int, total: Long, doneAt: (Int) -> Long): List<Long?> = (0..seconds).map { s ->
        t = s * 1_000L
        left.update(doneAt(s), total)
    }

    @Test
    fun aSteadyRateIsShownOnceTrustedAndCountsDown() {
        val shown = run(90, 100 * mb) { it * mb }
        // not before 5 s, nor before 5 % of it: here both come at 5 s
        for (s in 0..4) assertNull("at $s s", shown[s])
        for (s in 5..90) {
            val v = shown[s]
            assertNotNull("at $s s", v)
            // met, not trailed: the last estimate is counted down by the clock before it is smoothed
            assertTrue("at $s s: $v, true ${100 - s}", abs(v!! - (100 - s)) <= 1)
        }
    }

    /** Half done in a second shows no time before 5 s: an early rate is a guess, however much it has done. */
    @Test
    fun halfDoneInASecondShowsNoTimeBeforeFiveSeconds() {
        // 50 MB of 100 in the first second, then 2 MB a second
        val shown = run(6, 100 * mb) { s -> if (s == 0) 0L else (48 + 2 * s) * mb }
        for (s in 0..4) assertNull("at $s s", shown[s])
        assertNotNull(shown[5])
    }

    @Test
    fun aSmallShareIsNotTrustedEvenLate() {
        // 0.1 MB a second of 100 MB: 5 % only at 50 s
        val shown = run(60, 100 * mb) { it * mb / 10 }
        for (s in 0..49) assertNull("at $s s", shown[s])
        assertNotNull(shown[50])
    }

    /** A job resumed at 60 %: its 5 % is of the 40 % it has left, not of the whole, which it passed before it began. */
    @Test
    fun aResumedJobsShareIsOfWhatItHasLeft() {
        // 0.1 MB a second from 60 MB of 100: 5 % of the 40 MB left is 2 MB, at 20 s
        val shown = run(25, 100 * mb) { 60 * mb + it * mb / 10 }
        for (s in 0..19) assertNull("at $s s", shown[s])
        assertNotNull(shown[20])
    }

    @Test
    fun aJumpyRateIsSmoothed() {
        // bursts: 3 MB every third second, nothing between, 1 MB a second on the whole
        val shown = run(150, 200 * mb) { (it / 3 + 1) * 3 * mb }
        var last: Long? = null
        for (s in 5..150) {
            val v = shown[s] ?: continue
            if (last != null) assertTrue("at $s s it rose from $last to $v", v - last <= 2)
            last = v
            val truth = 200 - (s / 3 + 1) * 3
            if (s >= 30) assertTrue("at $s s: $v, true $truth", abs(v - truth) <= 0.15 * truth + 2)
        }
    }

    @Test
    fun aSlowdownIsFollowedSlowlyAndThenMet() {
        // 1 MB a second for 40 s, then 0.2 MB a second: the estimate rises by a tenth of the way at a time, not at once
        // (without the smoothing it shows 215 s at 50 s and 770 s at 70 s; with a third of the way, 199 s and 622 s)
        val shown = run(400, 200 * mb) { s -> if (s <= 40) s * mb else 40 * mb + (s - 40) * mb / 5 }
        assertTrue("${shown[40]}", abs(shown[40]!! - 160) <= 1)
        assertTrue("${shown[50]}", shown[50]!! in 165..185)
        assertTrue("${shown[70]}", shown[70]!! in 380..500)
        // and the truth is met once the window holds only the slow rate: 640 s left at 200 s
        assertTrue("${shown[200]}", abs(shown[200]!! - 640) <= 32)
    }

    @Test
    fun aStalledJobShowsNoTimeUntilItMovesAgain() {
        // 1 MB a second for 20 s, then nothing for 25 s, then on again
        val shown = run(60, 100 * mb) { s -> (if (s <= 20) s else if (s <= 45) 20 else 20 + s - 45) * mb }
        assertNotNull(shown[20])
        for (s in 30..45) assertNull("stalled since 20 s, at $s s", shown[s])
        assertNotNull("moving again", shown[47])
    }

    /**
     * Fed only at each change of the work done, as the engine publishes it, and asked between: once the job has stood
     * still 10 s it says nothing, though no sample came to say so.
     */
    @Test
    fun askedBetweenChangesItLosesItsTimeInAStall() {
        // 1 MB a second for 20 s, then nothing: no more samples
        val shown = run(20, 100 * mb) { it * mb }
        assertTrue("${shown[20]}", abs(shown[20]!! - 80) <= 1)
        t = 25_000
        val counted = left.current()
        assertTrue("counted down by the clock: $counted", counted != null && abs(counted - 75) <= 1)
        t = 29_900
        assertNotNull(left.current())
        t = 31_000
        assertNull("11 s after the last change", left.current())
        // and done is done, asked at any time
        t = 32_000
        assertEquals(0L, left.update(100 * mb, 100 * mb))
        t = 60_000
        assertEquals(0L, left.current())
    }

    @Test
    fun askedBeforeItCanBeTrustedItSaysNothing() {
        run(3, 100 * mb) { it * mb }
        assertNull(left.current())
    }

    @Test
    fun aJobThatSpeedsUpIsFollowedAtOnce() {
        // 0.5 MB a second for 20 s, then 10 MB a second: the estimate falls by more than half, and is taken as it is
        val shown = run(30, 150 * mb) { s -> if (s <= 20) s * mb / 2 else 10 * mb + (s - 20) * 10 * mb }
        val before = shown[20]!!
        assertTrue("$before", before > 250)
        assertTrue("${shown[23]}", shown[23]!! < before / 2)
    }

    @Test
    fun noTimeWithoutATotalAndNoneLeftWhenDone() {
        t = 10_000
        assertNull(left.update(50 * mb, 0))
        assertEquals(0L, left.update(100 * mb, 100 * mb))
    }

    @Test
    fun roundedAsItIsSaid() {
        assertEquals(0L, TimeLeft.rounded(3))
        assertEquals(5L, TimeLeft.rounded(4))
        assertEquals(45L, TimeLeft.rounded(44))
        assertEquals(60L, TimeLeft.rounded(59))
        assertEquals(240L, TimeLeft.rounded(4 * 60 + 25))
        assertEquals(900L, TimeLeft.rounded(14 * 60 + 40))
        assertEquals(4_800L, TimeLeft.rounded(80 * 60 + 2))
    }

    @Test
    fun theWordsInFourLanguages() {
        val nb = " "
        val en = KitWords.res("en")
        assertEquals("a few seconds left", TimeLeft.words(en, 2))
        assertEquals("about 45${nb}s left", TimeLeft.words(en, 44))
        assertEquals("about 4${nb}min left", TimeLeft.words(en, 4 * 60 + 10))
        assertEquals("about 1${nb}h left", TimeLeft.words(en, 3_610))
        assertEquals("about 1${nb}h 20${nb}min left", TimeLeft.words(en, 80 * 60))
        assertEquals("nog ongeveer 4${nb}min", TimeLeft.words(KitWords.res("nl"), 240))
        assertEquals("noch etwa 4${nb}Min.", TimeLeft.words(KitWords.res("de"), 240))
        assertEquals("encore quelques secondes", TimeLeft.words(KitWords.res("fr"), 1))
        KitWords.assertInFourLanguages("strings_kit_left.xml")
    }
}
