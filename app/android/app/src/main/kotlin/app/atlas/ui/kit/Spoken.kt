package app.atlas.ui.kit

import android.content.res.Resources
import androidx.compose.runtime.Composable
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.ProgressBarRangeInfo
import androidx.compose.ui.semantics.SemanticsPropertyReceiver
import androidx.compose.ui.semantics.error
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.progressBarRangeInfo
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.text
import androidx.compose.ui.text.AnnotatedString
import app.atlas.R

/**
 * What TalkBack hears of a wait (the loading states, 1 Dec 2026, K4): its state, not its ticks.
 *
 * - The status is a polite live region: TalkBack says it when its words change, without taking the person's focus.
 *   Its words are the state's (started, waiting and why, slow, done, failed), never the time gone by, which changes
 *   every second: a live region speaks at every change of its text, so what it speaks is a line of its own
 *   ([spokenStatus]), apart from what the eye reads.
 * - Progress is spoken at most every [Milestones.STEP] % and [Milestones.APART_MS] apart ([Milestones]), as part of that
 *   line; the bar itself carries range semantics ([progressRange]), which TalkBack reads when the person goes to it.
 * - A failure carries error semantics.
 * - No `announceForAccessibility`, which Android 16 deprecates.
 */
object Milestones {
    const val STEP = 25
    const val APART_MS = 10_000L

    /** The share last spoken, and when. */
    data class Spoken(val percent: Int, val atMs: Long)

    /**
     * What should be spoken of [share] at [nowMs], having last spoken [last]: a new milestone (a multiple of [STEP]
     * above the last, at least [APART_MS] after it), or [last] as it was. The first call takes the milestone the job
     * stands at as said: it is the status's first words, not a change. A share below the last milestone spoken is a
     * new run (a retry, a part started again): its milestone is said at once, as that run's first words.
     */
    fun next(last: Spoken?, share: Float, nowMs: Long): Spoken {
        val percent = (fraction(share) * 100f).toInt() / STEP * STEP
        if (last == null || percent < last.percent) return Spoken(percent, nowMs)
        return if (percent > last.percent && nowMs - last.atMs >= APART_MS) Spoken(percent, nowMs) else last
    }
}

/**
 * The milestone of [fraction] to speak now ([Milestones.next]), kept across recompositions; null for a job without
 * a share. Read again at each change of [fraction], so a milestone held back by the 10 s comes with the next move.
 * A share that goes null ends its run: the last milestone is forgotten, and the next share is a new run's first words.
 */
@Composable
fun rememberSpokenPercent(fraction: Float?, clock: () -> Long = LocalWaitClock.current): Int? {
    val held = remember { SpokenHolder() }
    if (fraction == null) {
        SideEffect { held.last = null }
        return null
    }
    val next = Milestones.next(held.last, fraction, clock())
    SideEffect { held.last = next }
    return next.percent
}

private class SpokenHolder {
    var last: Milestones.Spoken? = null
}

/** The words TalkBack speaks for a status: [words], and the share of the work when there is one ("…, 50 percent"). */
fun spokenWords(res: Resources, words: String, percent: Int?): String =
    if (percent == null || percent <= 0) words else res.getString(R.string.kit_spoken_progress, words, percent)

/**
 * The status as TalkBack hears it: [spoken] as the node's text, in a polite live region (spoken when it changes), and as
 * an error where [failed]. Null says nothing yet (a wait before its delay), the node kept so that its first words are a
 * change TalkBack hears.
 */
fun SemanticsPropertyReceiver.spokenStatus(spoken: String?, failed: Boolean = false) {
    liveRegion = LiveRegionMode.Polite
    if (spoken != null) {
        text = AnnotatedString(spoken)
        if (failed) error(spoken)
    }
}

/** A bar's range for TalkBack: [share] of the work done, or an indeterminate one where nothing can be counted. */
fun Modifier.progressRange(share: Float?): Modifier = semantics {
    progressBarRangeInfo = if (share == null) ProgressBarRangeInfo.Indeterminate else ProgressBarRangeInfo(fraction(share), 0f..1f)
}
