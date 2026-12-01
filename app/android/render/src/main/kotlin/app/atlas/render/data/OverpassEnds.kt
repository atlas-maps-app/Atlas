package app.atlas.render.data

import java.io.IOException
import java.net.ConnectException
import java.net.NoRouteToHostException
import java.net.SocketTimeoutException
import java.net.UnknownHostException

/**
 * An HTTP answer other than 200, as an [HttpPost] throws it ([HttpUrlPost] does): its [code] kept, so the end of a
 * window's request is told apart by it ([OverpassEnd]) and not read out of a message.
 */
class HttpCodeException(val url: String, val code: Int, message: String) : IOException(message)

/**
 * How one host's try of a window's data ended, or the window's round where no host was asked (loadfacts, 1 December
 * 2026): every end typed, none a catch-all called busy. The map's wait says which (App makes the words).
 */
enum class OverpassEnd {
    /** HTTP 429, 502, 503 or 504: the server is busy. */
    BUSY,

    /** No answer: a timeout connecting or reading, or no connection made to the server. */
    NO_ANSWER,

    /** The connection broke while the answer came. */
    LOST,

    /** The server's remark at the answer's end: it ran out of time or memory. */
    GAVE_UP,

    /** An answer without the data's date: not Overpass's JSON (a sign-in page reads so). */
    NOT_AN_ANSWER,

    /** Every answer that came is older than the data the phone has. */
    STALE,

    /** Every server failed lately: none is asked until the first one's rest is over ([OverpassFailure.restsMs]). */
    RESTING,

    /** Any other HTTP code ([HostEnd.code]), or a failure none of the others is (its message kept for the log). */
    OTHER,
}

/** One host's end in a window's round: which ([end]), the HTTP [code] where one came (else null), the log's [message]. */
data class HostEnd(val host: String, val end: OverpassEnd, val code: Int?, val message: String)

/**
 * A window's data that did not come ([OverpassClient.window]), typed: [ends] the hosts asked, in their turn (none where
 * every server rested), the cause the last one's ([end]), the others kept beside it; [restsMs] where every server
 * rested: how long until the first is asked again (a span, so the caller puts it on its own clock).
 */
class OverpassFailure(val ends: List<HostEnd>, val restsMs: Long?, message: String, cause: Throwable? = null) :
    IOException(message, cause) {
    /** The round's cause: the last host's end, or [OverpassEnd.RESTING] where none was asked. */
    val end: OverpassEnd get() = ends.lastOrNull()?.end ?: OverpassEnd.RESTING

    companion object {
        /** The HTTP codes of a busy server. */
        val BUSY_CODES = setOf(429, 502, 503, 504)

        /**
         * How [e] ended a host's try: [body], it came while the answer's bytes did (else from the post itself). An
         * IOException an [HttpPost] throws without the code ([HttpCodeException]) is [OverpassEnd.OTHER], its message kept.
         */
        fun endOf(e: IOException, body: Boolean): OverpassEnd = when {
            e is HttpCodeException -> if (e.code in BUSY_CODES) OverpassEnd.BUSY else OverpassEnd.OTHER
            e is SocketTimeoutException || e is ConnectException || e is NoRouteToHostException || e is UnknownHostException ->
                OverpassEnd.NO_ANSWER
            body -> OverpassEnd.LOST
            else -> OverpassEnd.OTHER
        }
    }
}
