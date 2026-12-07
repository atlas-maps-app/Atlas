package app.atlas.ui.kit

import android.content.res.Resources
import android.system.ErrnoException
import android.system.OsConstants
import android.util.Log
import androidx.annotation.StringRes
import app.atlas.R
import app.atlas.providers.HttpException
import app.atlas.providers.NeedsKeyException
import app.atlas.providers.OsmRefusedException
import app.atlas.providers.OsmSignedOutException
import app.atlas.providers.SwitchedOffException
import app.atlas.tiles.HttpStatusException
import app.atlas.tiles.PackDownloader
import java.io.FileNotFoundException
import java.io.IOException
import java.io.InterruptedIOException
import java.net.ConnectException
import java.net.NoRouteToHostException
import java.net.SocketException
import java.net.UnknownHostException
import java.nio.file.NoSuchFileException

/**
 * What went wrong, in plain words with the next step (the loading states, 1 Dec 2026, K2), made from the exception's
 * type and fields, never from its message, which goes to the log and behind a details line.
 *
 * The kinds are this one list. Each entry has its words, its next step, its symbol and its test of a throwable; [of]
 * asks them in this order (the most particular first), across the throwable and its causes, and the first that knows
 * it wins. A kind is added (the map's, batch 3) as an entry of its own, without touching the others, and its words are
 * reached from the kind alone ([words], [next]), as the map's facts will reach them from their cause.
 */
enum class Problem(
    @StringRes val wordsRes: Int,
    @StringRes val nextRes: Int,
    val symbol: String,
    private val knows: (Throwable) -> Boolean,
    /** A string the next step names (the Settings row it sends the person to), or 0. */
    @StringRes private val nextArg: Int = 0,
) {
    /** The person switched the source off in Settings: the gate's own refusal (`providers/Http.kt`). */
    SWITCHED_OFF(R.string.kit_problem_switched_off, R.string.kit_problem_switched_off_next, "ui-sliders", { it is SwitchedOffException }, R.string.mine_settings_data),

    /** The source needs a key the person has not given (`Provider.kt`). */
    NEEDS_KEY(R.string.kit_problem_needs_key, R.string.kit_problem_needs_key_next, "ui-key", { it is NeedsKeyException }, R.string.mine_settings_data),

    /** OpenStreetMap no longer takes the sign-in (`OsmEdits.kt`). */
    SIGNED_OUT(R.string.kit_problem_signed_out, R.string.kit_problem_signed_out_next, "ui-user", { it is OsmSignedOutException }),

    /** A download whose bytes are not what was published (`PackDownloader.ChecksumException`). */
    DAMAGED(R.string.kit_problem_damaged, R.string.kit_problem_damaged_next, "ui-alert-triangle", { it is PackDownloader.ChecksumException }),

    /** No room left: the kit's own check ([NoSpaceException]) or the system's ENOSPC. */
    NO_SPACE(R.string.kit_problem_no_space, R.string.kit_problem_no_space_next, "ui-smartphone", { it is NoSpaceException || it is ErrnoException && it.errno == OsConstants.ENOSPC }),

    /**
     * No network: the kit's own [OfflineException], or a name or a host that cannot be reached at all (a connection's
     * failure as its cause tells it, [unreachable]).
     */
    OFFLINE(R.string.kit_problem_offline, R.string.kit_problem_offline_next, "ui-wifi-off", { it is OfflineException || it is UnknownHostException || it is ConnectException && unreachable(it) || it is NoRouteToHostException }),

    /**
     * A server that did not answer in time or refused the connection (ECONNREFUSED: the phone is online, the server's
     * port closed), or a connection lost while it answered (the map's NO_ANSWER and LOST).
     */
    NO_ANSWER(R.string.kit_problem_no_answer, R.string.kit_problem_no_answer_next, "ui-hourglass", { it is InterruptedIOException || it is SocketException }),

    /** A server busy or refusing for now: 429, 502, 503, 504 (the map's BUSY). */
    BUSY(R.string.kit_problem_busy, R.string.kit_problem_busy_next, "ui-clock", { httpCode(it) in BUSY_CODES }),

    /** Nothing at that address on the server: 404, 410. */
    NOTHING_THERE(R.string.kit_problem_nothing_there, R.string.kit_problem_nothing_there_next, "ui-search", { httpCode(it) in GONE_CODES }),

    /** A file the phone should hold and does not. */
    NOT_ON_PHONE(R.string.kit_problem_not_on_phone, R.string.kit_problem_not_on_phone_next, "ui-smartphone", { it is NoSuchFileException || it is FileNotFoundException && !refused(it) }),

    /** Whatever is none of these: its raw text behind the details line. */
    OTHER(R.string.kit_problem_other, R.string.kit_problem_other_next, "ui-alert-triangle", { true });

    /** What went wrong, in the language of [res]. */
    fun words(res: Resources): String = res.getString(wordsRes)

    /** What the person can do next, in the language of [res]. */
    fun next(res: Resources): String = if (nextArg == 0) res.getString(nextRes) else res.getString(nextRes, res.getString(nextArg))

    companion object {
        val BUSY_CODES = setOf(429, 502, 503, 504)
        val GONE_CODES = setOf(404, 410)

        /**
         * The kind of [t]: the first kind, in the list's order, that knows [t] or one of its causes. A coroutine's
         * cancellation is no failure and must be rethrown before it gets here.
         */
        fun of(t: Throwable): Problem {
            val chain = generateSequence(t) { c -> c.cause?.takeIf { it !== c } }.take(MAX_CAUSES).toList()
            return entries.first { kind -> chain.any(kind.knows) }
        }

        /** The HTTP status [t] carries in a field, or null. */
        fun httpCode(t: Throwable): Int? = when (t) {
            is HttpException -> t.code
            is HttpStatusException -> t.code
            is OsmRefusedException -> t.code
            else -> null
        }

        /**
         * Whether a connection that failed ([t]) failed for want of a network, read by its cause as ENOSPC is: Android's
         * IoBridge puts an [ErrnoException] under it (and OkHttp its own ConnectException over that). ENETUNREACH,
         * EHOSTUNREACH and ENETDOWN are no network; any other errno is the server's side (ECONNREFUSED, ETIMEDOUT), a
         * [SocketException] that [NO_ANSWER] knows; with no errno to read, no network, as before.
         */
        private fun unreachable(t: ConnectException): Boolean {
            val errno = generateSequence(t.cause) { c -> c.cause?.takeIf { it !== c } }.take(MAX_CAUSES)
                .filterIsInstance<ErrnoException>().firstOrNull()?.errno ?: return true
            return errno == OsConstants.ENETUNREACH || errno == OsConstants.EHOSTUNREACH || errno == OsConstants.ENETDOWN
        }

        /** A file that is there but cannot be opened (Android says EACCES with a FileNotFoundException): not missing. */
        private fun refused(t: FileNotFoundException): Boolean =
            (t.cause as? ErrnoException)?.let { it.errno != OsConstants.ENOENT } ?: false

        private const val MAX_CAUSES = 8
    }
}

/**
 * A failure as a screen keeps it: its [kind] and the [cause] itself, whose raw text is for the log and the details line
 * only ([details]). A screen's state holds this, not a message.
 */
class Failure(val cause: Throwable) {
    val kind: Problem = Problem.of(cause)

    /** The raw text of the throwable and its causes, for the details line and the log. */
    val details: String
        get() = generateSequence(cause) { c -> c.cause?.takeIf { it !== c } }.take(8).joinToString(" ← ") { it.toString() }

    /** Writes the raw text to the log, once a screen shows the failure. */
    fun log(where: String) {
        Log.w("Atlas", "$where: ${kind.name}: $details")
    }

    override fun equals(other: Any?): Boolean = other is Failure && other.cause == cause
    override fun hashCode(): Int = cause.hashCode()
    override fun toString(): String = "Failure($kind, $details)"
}

/** The phone is offline: thrown where the app knows so itself, rather than an IOException whose only sign is its text. */
class OfflineException : IOException("offline")

/** There is not room for [neededBytes] where [freeBytes] are free: the check made before a download, and when one stops. */
class NoSpaceException(val neededBytes: Long, val freeBytes: Long) : IOException("needs $neededBytes bytes, $freeBytes free")
