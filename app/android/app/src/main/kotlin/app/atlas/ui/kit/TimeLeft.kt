package app.atlas.ui.kit

import android.content.res.Resources
import app.atlas.R
import kotlin.math.max
import kotlin.math.roundToLong

/**
 * The time left of a job whose size is known (the loading states, 1 Dec 2026, K3): a download's bytes, never a server's
 * answer, whose length nobody knows (its wait says the time gone by instead, [WaitWords]).
 *
 * - Nothing until the job has run [TRUST_AFTER_MS] and done [TRUST_SHARE] of the work it had left when first fed: an
 *   early rate is a guess, and a job resumed part way (its layers on the phone counted as done) brings no evidence.
 * - The rate is that of the last [WINDOW_MS] of work, up to its last move: a job that slows down is seen to, and one
 *   that comes in bursts (a part written whole) does not seem to slow between them.
 * - Smoothed as Firefox's downloads are: towards a lower estimate by 30 % of the way, towards a higher one by 10 %, and
 *   at once to one under half the last (a job that starts slowly, then flows). The last estimate is first counted down
 *   by the time gone since, so that a steady job is not trailed by the smoothing.
 * - Nothing while the job has stood still [Waits.STALL_MS]: its wait says so in words, and a time that only grows
 *   is no answer.
 *
 * Feed it with [update] at each change of the work done, and ask it with [current] between: a job that stands still
 * sends no change, and only a question at a later time can lose its estimate. The clock is handed in ([now],
 * milliseconds on any one clock), so a test runs it on numbers. One per job: a job started anew (a resumed download
 * whose bar starts again) is a new one.
 */
class TimeLeft(private val now: () -> Long) {
    private var start = Long.MIN_VALUE
    private var first = 0L
    private val samples = ArrayDeque<Pair<Long, Long>>() // (when, done)
    private var movedAt = Long.MIN_VALUE
    private var shown: Double? = null
    private var shownAt = 0L
    private var finished = false

    /**
     * [done] of [total] at this moment: the seconds left as they should be said, or null while they cannot be trusted
     * (too early, too little done, the job standing still, or no total).
     */
    fun update(done: Long, total: Long): Long? {
        val t = now()
        if (start == Long.MIN_VALUE) {
            start = t
            first = done
        }
        val last = samples.lastOrNull()
        if (last == null || done != last.second) {
            if (last == null || done > last.second) movedAt = t
            samples.addLast(t to done)
        }
        while (samples.size > 2 && samples[1].first <= t - WINDOW_MS) samples.removeFirst()
        finished = total > 0 && done >= total
        if (total <= 0 || done >= total) {
            shown = null
            return if (finished) 0L else null
        }
        // the share of what this one has seen done, not of the whole job
        if (t - start < TRUST_AFTER_MS || done - first < (total - first) * TRUST_SHARE) return null
        if (t - movedAt >= Waits.STALL_MS) {
            shown = null
            return null
        }
        val (t0, d0) = samples.first()
        val (t1, d1) = samples.last()
        val rate = if (t1 > t0) (d1 - d0).toDouble() / (t1 - t0) else 0.0 // per millisecond
        if (rate <= 0.0) {
            shown = null
            return null
        }
        val raw = (total - done) / rate / 1_000.0
        // the last estimate, counted down by the clock since: a steady job's estimate is then met, not trailed
        val s = shown?.let { it - (t - shownAt) / 1_000.0 }
        val next = when {
            s == null || s <= 0.0 || raw <= s / 2 -> raw
            raw < s -> s + DOWN * (raw - s)
            else -> s + UP * (raw - s)
        }
        shown = next
        shownAt = t
        return max(0L, next.roundToLong())
    }

    /**
     * What it says at this moment, with no new sample: the last estimate counted down by the time gone since, 0 once the
     * job is done, or null where [update] last said nothing and once the job has stood still [Waits.STALL_MS]. The card's
     * figure (M6) asks it each time its wait wakes ([rememberWait] fed the bytes' last move: each second while it counts,
     * and at the stall), as the engine publishes its bytes only when they change: a stalled download loses its
     * "about 2 min left" though no sample comes.
     */
    fun current(): Long? {
        if (finished) return 0L
        val s = shown ?: return null
        val t = now()
        if (t - movedAt >= Waits.STALL_MS) return null
        return max(0L, (s - (t - shownAt) / 1_000.0).roundToLong())
    }

    companion object {
        const val TRUST_AFTER_MS = 5_000L
        const val TRUST_SHARE = 0.05
        const val WINDOW_MS = 30_000L
        const val DOWN = 0.3
        const val UP = 0.1

        /** Under this, "a few seconds". */
        const val FEW_S = 4L

        /**
         * [seconds] left, rounded as they are said: "a few seconds" under [FEW_S], then to 5 s, from a minute to whole
         * minutes, from 10 min to 5 min, from an hour to 10 min. Never "about 0 min".
         */
        fun rounded(seconds: Long): Long = when {
            seconds < FEW_S -> 0L
            seconds < 60 -> max(5L, (seconds + 2) / 5 * 5)
            seconds < 600 -> (seconds + 30) / 60 * 60
            seconds < 3_600 -> (seconds + 150) / 300 * 300
            else -> (seconds + 300) / 600 * 600
        }

        /** [seconds] left in words: "a few seconds left", "about 45 s left", "about 4 min left", "about 1 h 20 min left". */
        fun words(res: Resources, seconds: Long): String {
            val r = rounded(seconds)
            return when {
                r == 0L -> res.getString(R.string.kit_left_few)
                r < 60 -> res.getString(R.string.kit_left_seconds, r.toInt())
                r < 3_600 -> res.getString(R.string.kit_left_minutes, (r / 60).toInt())
                r % 3_600 == 0L -> res.getString(R.string.kit_left_hours, (r / 3_600).toInt())
                else -> res.getString(R.string.kit_left_hours_minutes, (r / 3_600).toInt(), (r % 3_600 / 60).toInt())
            }
        }
    }
}
