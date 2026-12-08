package app.atlas.ui.kit

import android.content.res.Resources
import android.os.SystemClock
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.SemanticsPropertyKey
import androidx.compose.ui.semantics.SemanticsPropertyReceiver
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.collapse
import androidx.compose.ui.semantics.expand
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.text
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import app.atlas.R
import kotlinx.coroutines.delay

/**
 * A wait's timing, the same on every screen (the loading states, 1 Dec 2026, K1):
 * - nothing for the first [DELAY_MS] (the app's screens; the map's chip passes 1 s): most waits end before it, and a
 *   line that flashes for a frame is worse than none;
 * - a state that needs the person (offline, waiting for Wi-Fi, a failure) shows at once;
 * - once shown, a wait goes in the frame its work ends: no shortest time on screen, which would hold a ready answer back;
 * - the time gone by, coarse ([elapsed]), from [ELAPSED_FROM_MS], for a wait whose length nobody knows; never a fraction;
 * - a stall is said in words after [STALL_MS] with nothing moved, not shown by motion: the kit's waits are still,
 *   quiet rows, with no shimmer and no ring, and nothing of theirs loops.
 */
object Waits {
    const val DELAY_MS = 400L
    const val ELAPSED_FROM_MS = 5_000L
    const val STALL_MS = 10_000L

    /**
     * Where a wait stands at [nowMs]: begun at [sinceMs], its work last moved at [movedAtMs] (null: it has no sign of
     * moving but its end, so a stall counts from its start), shown at once where [needsPerson], else after [delayMs];
     * stalled after [stallMs] with nothing moved (null: never, for work known to be long with no sign of moving, such
     * as a map built on the phone). All times are on one clock.
     */
    fun at(sinceMs: Long, nowMs: Long, movedAtMs: Long? = null, needsPerson: Boolean = false, delayMs: Long = DELAY_MS, stallMs: Long? = STALL_MS): WaitNow {
        val elapsed = (nowMs - sinceMs).coerceAtLeast(0L)
        val still = nowMs - (movedAtMs ?: sinceMs)
        return WaitNow(shown = needsPerson || elapsed >= delayMs, elapsedMs = elapsed, stalled = !needsPerson && stallMs != null && still >= stallMs)
    }

    /**
     * The next moment at which what the wait shows changes, after [nowMs]: the end of its delay, the first or next
     * step of the time gone by (where [counts]), the start of a stall; null if nothing more will change by itself.
     * A wait sleeps until then: no frame is asked for between.
     */
    fun nextChange(sinceMs: Long, nowMs: Long, movedAtMs: Long? = null, needsPerson: Boolean = false, delayMs: Long = DELAY_MS, counts: Boolean = true, stallMs: Long? = STALL_MS): Long? {
        val w = at(sinceMs, nowMs, movedAtMs, needsPerson, delayMs, stallMs)
        val times = buildList {
            if (!w.shown) add(sinceMs + delayMs)
            if (counts && w.shown) {
                val e = w.elapsedMs
                add(
                    sinceMs + when {
                        e < ELAPSED_FROM_MS -> ELAPSED_FROM_MS
                        e < 60_000L -> (e / 1_000 + 1) * 1_000
                        else -> (e / 60_000 + 1) * 60_000
                    },
                )
            }
            if (!needsPerson && stallMs != null && !w.stalled) add((movedAtMs ?: sinceMs) + stallMs)
        }
        return times.filter { it > nowMs }.minOrNull()
    }

    /**
     * The time gone by as it is said: null under [ELAPSED_FROM_MS], whole seconds under a minute, then whole minutes, then
     * hours and minutes ("1 h" alone in a whole hour's first minute).
     */
    fun elapsed(res: Resources, ms: Long): String? {
        if (ms < ELAPSED_FROM_MS) return null
        val s = ms / 1_000
        val h = (s / 3_600).toInt()
        val m = (s % 3_600 / 60).toInt()
        return when {
            s < 60 -> res.getString(R.string.kit_wait_seconds, s.toInt())
            s < 3_600 -> res.getString(R.string.kit_wait_minutes, (s / 60).toInt())
            m == 0 -> res.getString(R.string.kit_wait_hour, h)
            else -> res.getString(R.string.kit_wait_hours, h, m)
        }
    }

    /** What the eye reads: [words], the stall said where there is one, and the time gone by where [counts]. */
    fun line(res: Resources, words: String, now: WaitNow, counts: Boolean = true, stalledWords: String? = null): String =
        listOfNotNull(
            words,
            if (now.stalled) stalledWords ?: res.getString(R.string.kit_wait_stalled) else null,
            if (counts) elapsed(res, now.elapsedMs) else null,
        ).joinToString(" · ")

    /**
     * What TalkBack hears: the state's words and the stall, never the seconds, which change too often for a live region;
     * joined with a comma, where TalkBack may read the eye's middle dot aloud.
     */
    fun spoken(res: Resources, words: String, now: WaitNow, stalledWords: String? = null): String =
        listOfNotNull(words, if (now.stalled) stalledWords ?: res.getString(R.string.kit_wait_stalled) else null).joinToString(", ")
}

/** Where a wait stands: [shown] or not yet, how long it has run, and whether its work has stood still too long. */
data class WaitNow(val shown: Boolean, val elapsedMs: Long, val stalled: Boolean)

/**
 * The clock the kit's waits read, in milliseconds: the phone's time since boot, which a change of the clock in Settings
 * does not move. A fact that names when its wait began (the map's, a download's) is on this clock, or the screen hands
 * its own. Tests provide the test's clock.
 */
val LocalWaitClock = staticCompositionLocalOf<() -> Long> { { SystemClock.elapsedRealtime() } }

/**
 * The mark of a wait that ends by itself in the semantics, set from its first frame, before it shows (and while it
 * shows): the tests' `settle()` waits until no node bears it, so a screenshot shows the answer, not a wait still under
 * its delay. Its value is what the wait is for, by which a picture of a wait that stands (a map built on the phone)
 * names the one it expects to stay, and a failing test says what it waited for. A wait that needs the person (offline,
 * waiting for Wi-Fi) bears none: the screen is at rest until they act.
 */
val WaitMark = SemanticsPropertyKey<String>("AtlasWait")
var SemanticsPropertyReceiver.waitMark by WaitMark

/** Marks a node as a wait for [what] ([WaitMark]), for a wait that draws itself rather than through [WaitLine]. */
fun Modifier.waitMark(what: String): Modifier = semantics { waitMark = what }

/**
 * Where a wait begun at [since] (on [clock]; by default when this first composes) stands now, recomposed only when
 * that changes ([Waits.nextChange]): its delay ending, the time gone by stepping on (where [counts]), a stall. A screen
 * with a model passes [since] (see [WaitLine]); the default is for a wait that lives and ends with its composition.
 *
 * The clock is read whenever the wait is told something new ([since], [movedAt], [needsPerson]…) and at each of its
 * wakes, never kept from an earlier moment: work whose [movedAt] changes many times a second still shows after its
 * delay, and its time gone by goes on.
 */
@Composable
fun rememberWait(
    since: Long? = null,
    movedAt: Long? = null,
    needsPerson: Boolean = false,
    delayMs: Long = Waits.DELAY_MS,
    counts: Boolean = true,
    stallMs: Long? = Waits.STALL_MS,
    clock: () -> Long = LocalWaitClock.current,
): WaitNow {
    val begun = remember { clock() }
    val start = since ?: begun
    // the last wake's moment: what the wait shows after it is at least where that wake was meant for
    var woke by remember { mutableLongStateOf(Long.MIN_VALUE) }
    val now = remember(start, movedAt, needsPerson, delayMs, counts, stallMs, woke) { maxOf(clock(), woke) }
    LaunchedEffect(start, movedAt, needsPerson, delayMs, counts, stallMs, woke) {
        // the next change after the moment this frame shows, so that one passed since is taken at once
        val wake = Waits.nextChange(start, now, movedAt, needsPerson, delayMs, counts, stallMs) ?: return@LaunchedEffect
        delay(wake - clock())
        woke = wake
    }
    return Waits.at(start, now, movedAt, needsPerson, delayMs, stallMs)
}

/**
 * A wait's line, still and quiet: [words] in the screen's own voice ("Looking…", "Waiting for Wi-Fi"), nothing before
 * its delay, then the words with the time gone by and a stall said ([Waits]). With a [failure] it says that instead, at
 * once, in plain words with the next step ([Problem]), a "Try again" where [onRetry] is given, and the raw text behind
 * a details line.
 *
 * One node for every state, waiting or failed, marked as a wait from its first frame ([WaitMark]) while it waits for
 * its work, not where it [needsPerson]; for TalkBack a polite live region whose words change with the state, never
 * with the seconds ([spokenStatus]).
 *
 * [since] is when the work began, stamped by the screen's model when it starts the work, so that a row scrolled away
 * and back, or a screen turned, goes on counting. Left out, the wait begins when the line first composes and again in
 * the frame a [failure] is taken away (a retry is a new wait: its delay, its count and its stall start again): that is
 * only for a wait that lives and ends with its composition.
 */
@Composable
fun WaitLine(
    words: String,
    modifier: Modifier = Modifier,
    since: Long? = null,
    movedAt: Long? = null,
    needsPerson: Boolean = false,
    counts: Boolean = true,
    stalledWords: String? = null,
    stallMs: Long? = Waits.STALL_MS,
    delayMs: Long = Waits.DELAY_MS,
    failure: Failure? = null,
    onRetry: (() -> Unit)? = null,
    style: TextStyle = Atlas.type.caption,
    colour: Color = Atlas.colors.inkSoft,
    textAlign: TextAlign? = null,
) {
    val res = LocalContext.current.resources
    val failed = failure != null
    val clock = LocalWaitClock.current
    val begun = remember(failed) { clock() }
    val now = rememberWait(since ?: begun, movedAt, needsPerson || failed, delayMs, counts && !failed, stallMs, clock)
    // once shown, the line stays while it is the same wait: a person's state that ends, or a new step of the work (a
    // later [since]), does not blink it out; a failure taken away starts a new wait, with its delay
    var shownOnce by remember(failed) { mutableStateOf(false) }
    if (now.shown && !shownOnce) SideEffect { shownOnce = true }
    val shown = failed || now.shown || shownOnce
    val seen = if (failure != null) "${failure.kind.words(res)} · ${failure.kind.next(res)}" else Waits.line(res, words, now, counts, stalledWords)
    val heard = if (failure != null) "${failure.kind.words(res)}, ${failure.kind.next(res)}" else Waits.spoken(res, words, now, stalledWords)
    Column(modifier.fillMaxWidth()) {
        Text(
            seen,
            Modifier
                .fillMaxWidth()
                .alpha(if (shown) 1f else 0f)
                .clearAndSetSemantics {
                    if (!failed && !needsPerson) waitMark = words
                    spokenStatus(if (shown) heard else null, failed)
                },
            style = style,
            color = if (failed) Atlas.colors.alert else colour,
            textAlign = textAlign,
        )
        if (failure != null) FailureActions(failure, onRetry, where = words, textAlign = textAlign)
    }
}

/**
 * A failure's actions: "Try again" where there is a way to ([onRetry]), as the kit's pill, and "Details", which shows
 * the raw text (selectable, for a report), each at least 44 dp high; and the raw text logged once, as from [where].
 * For TalkBack "Details" says whether it is open (it can expand or collapse, which TalkBack says in its own words), and
 * what opens is a polite live region's change, so it is heard.
 * Under [WaitLine]'s words, or as the action of a failure that takes the screen:
 * `StateMessage(f.kind.symbol, f.kind.words(res), text = f.kind.next(res), tint = Atlas.colors.alert,
 * action = { FailureActions(f, onRetry, where = "Eat", textAlign = TextAlign.Center) })`.
 */
@Composable
fun FailureActions(failure: Failure, onRetry: (() -> Unit)?, where: String, modifier: Modifier = Modifier, textAlign: TextAlign? = null) {
    var open by rememberSaveable(failure.details) { mutableStateOf(false) }
    LaunchedEffect(failure) { failure.log(where) }
    val c = Atlas.colors
    val centred = textAlign == TextAlign.Center
    Column(modifier.fillMaxWidth(), horizontalAlignment = if (centred) Alignment.CenterHorizontally else Alignment.Start) {
        Row(Modifier.padding(top = 6.dp), horizontalArrangement = Arrangement.spacedBy(12.dp), verticalAlignment = Alignment.CenterVertically) {
            // ink on the day's paper and on the night's alike, where the pill's own default stays dark
            if (onRetry != null) PillButton(onClick = onRetry, background = c.ink) { Text(stringResource(R.string.kit_retry), style = Atlas.type.label) }
            // at least 44 dp each way, its words on the line's start edge where it stands alone
            Box(
                Modifier
                    .heightIn(min = 44.dp)
                    .widthIn(min = 44.dp)
                    .clickable(role = Role.Button) { open = !open }
                    .semantics { if (open) collapse { open = false; true } else expand { open = true; true } },
                contentAlignment = if (centred) Alignment.Center else Alignment.CenterStart,
            ) {
                Text(stringResource(R.string.kit_problem_details), style = Atlas.type.label, color = c.inkSoft)
            }
        }
        // kept while the failure shows, empty while closed: what opens is a change of a live region, which TalkBack says
        Box(Modifier.clearAndSetSemantics { liveRegion = LiveRegionMode.Polite; if (open) text = AnnotatedString(failure.details) }) {
            if (open) SelectionContainer { Text(failure.details, Modifier.padding(top = 4.dp), style = Atlas.type.mono, color = c.inkSoft, textAlign = textAlign) }
        }
    }
}
