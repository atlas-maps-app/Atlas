package app.atlas.mapview

import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.runtime.Composable
import androidx.compose.runtime.staticCompositionLocalOf
import app.atlas.render.data.OverpassEnd

/**
 * What the map waits for at the camera's place, as facts with no words in them (loadfacts, 1 December 2026: the engine
 * gives the facts, App the words and the chip). [MapState.wait] holds it for the camera's place; null where the map waits
 * for nothing. It sits beside [MapStatus], whose four kinds stay as they are.
 *
 * Every time here is on one clock, the windows' ([app.atlas.mapview.vk.Windows]): milliseconds since the epoch
 * (System.currentTimeMillis), named `…Ms`; -1 where there is none.
 */
data class MapWait(
    /** What the map does meanwhile. */
    val phase: Phase,
    /** Where the place's data comes from, where it waits for a window's; null otherwise. */
    val source: WaitSource? = null,
    /** Why it waits ([Phase.WAITING], [Phase.OFFLINE], a world offline); null while it gets or builds the place. */
    val cause: WaitCause? = null,
    /** When the wait for this place's window began: no step moves it. */
    val sinceMs: Long = -1L,
    /** When the step under way began. */
    val stepSinceMs: Long = -1L,
    /**
     * The bytes come so far: of a window's answer, those written on the phone (not the bytes on the wire); of a pack
     * downloading, those downloaded. -1 where none are counted. Not progress that only grows: 0 before the first write,
     * 0 again when a server breaks off mid-answer and the next is asked or an older answer is set aside, -1 between the
     * fetch and the build.
     */
    val bytes: Long = -1L,
    /** A pack's whole size where one downloads; -1 where it is not known. */
    val totalBytes: Long = -1L,
    /** The server asked last ([phase] WAITING), null where none was. */
    val host: String? = null,
    /** [host]'s turn among the servers of its round, 1 the first; 0 where none was asked. */
    val turn: Int = 0,
    /** The other servers' ends in that round, in their turn ([HostEnd], no words); the cause is the last one's. */
    val others: List<HostEnd> = emptyList(),
    /** The HTTP code of the last end, where one came. */
    val code: Int? = null,
    /**
     * The tries of the place's window's data that failed in a row: while it is fetched or built ([Phase.GETTING],
     * [Phase.BUILDING]) or in line ([Phase.IN_LINE]), those before this try; while it waits ([Phase.WAITING]), the last
     * among them.
     */
    val failures: Int = 0,
    /** When the next try comes ([Phase.WAITING]). */
    val nextTryMs: Long = -1L,
) {
    /**
     * How one server of a round ended, as facts with no words in them (decision 4): its name, why ([end]) and the HTTP
     * code where one came. What the server said stays in the log.
     */
    data class HostEnd(val host: String, val end: WaitCause, val code: Int? = null) {
        companion object {
            /** A round's end as the wait's: [app.atlas.render.data.HostEnd]'s message stays in the log. */
            fun of(e: app.atlas.render.data.HostEnd): HostEnd = HostEnd(e.host, WaitCause.of(e.end), e.code)
        }
    }

    /** What the map does while the place is not drawn whole. */
    enum class Phase {
        /** The core draws what it has and makes the rest of the picture (the start, a place's tiles on their way). */
        PICTURE,

        /**
         * The place's window is in line: the windows work on or wait for other windows first. Its own [sinceMs] and
         * [failures] alone.
         */
        IN_LINE,

        /** A window's data or pack is being fetched ([source]). */
        GETTING,

        /** A window is being built on the phone. */
        BUILDING,

        /** A window's data did not come: the next try at [nextTryMs], [cause] why. */
        WAITING,

        /** The pack that holds the place downloads ([bytes] of [totalBytes]). */
        PACK,

        /** The world's map is on its way, or comes with the first connection ([cause] OFFLINE). */
        WORLD,

        /** No connection, and the place is not on the phone ([cause] OFFLINE). */
        OFFLINE,
    }
}

/** Where a window's data comes from: its country's tiles, Atlas's own packs of OpenStreetMap's data, or Overpass. */
enum class WaitSource { TILES, PACKS, OVERPASS }

/**
 * Why the map waits, or why a window's data did not come: every end typed, none a catch-all called busy (loadfacts,
 * decision 8). The names follow App's kit where they mean the same (offline, no answer, busy); the kit files a lost
 * connection under no answer, the fact keeps them apart.
 */
enum class WaitCause {
    /** OpenStreetMap's servers are busy: HTTP 429, 502, 503 or 504. */
    BUSY,

    /** No answer: a timeout connecting or reading, or no connection made to the server. */
    NO_ANSWER,

    /** The connection broke while the answer came. */
    LOST,

    /** The server gave up: it ran out of time or memory (its remark). */
    GAVE_UP,

    /** An answer that is not Overpass's data (no data date: a sign-in page reads so). */
    NOT_AN_ANSWER,

    /** Every answer was older than the data the phone has. */
    STALE,

    /** Every server failed lately: none is asked before the next try. */
    RESTING,

    /** The core refused the data. */
    CORE_REFUSED,

    /** No connection, and the place is not on the phone. */
    OFFLINE,

    /** Overpass is switched off in Settings, and no pack held the place's data (the pill's own case). */
    SWITCHED_OFF,

    /** Any other HTTP code ([MapWait.code]), or a failure none of the others is. */
    OTHER,
    ;

    companion object {
        /** A window's round end ([OverpassEnd]) as the map's cause. */
        fun of(end: OverpassEnd): WaitCause = when (end) {
            OverpassEnd.BUSY -> BUSY
            OverpassEnd.NO_ANSWER -> NO_ANSWER
            OverpassEnd.LOST -> LOST
            OverpassEnd.GAVE_UP -> GAVE_UP
            OverpassEnd.NOT_AN_ANSWER -> NOT_AN_ANSWER
            OverpassEnd.STALE -> STALE
            OverpassEnd.RESTING -> RESTING
            OverpassEnd.OTHER -> OTHER
        }
    }
}

/**
 * Which state that is no wait the map's [MapStatus.NoData] says (its text stays for the map's pill and for the app's own
 * line until App's chip replaces them).
 */
enum class NoDataWhy {
    /** No map core runs in this process (the JVM's tests). */
    NO_CORE,

    /** No windows come here: no map data. */
    NO_DATA,

    /** Beyond the windows' reach: a nearer view shows the map. */
    ZOOM_IN,

    /** The world's map comes with the first connection. */
    WORLD_OFFLINE,

    /** Offline, and the place is not on the phone. */
    OFFLINE,
}

/**
 * What draws the map's wait (App's chip), over the whole map: [AtlasMap] calls it in its box with the camera's place's
 * wait ([MapState.wait], null where the map waits for nothing) and the map's padding. Whoever provides it says where it
 * sits; the default draws nothing.
 */
val LocalMapWait = staticCompositionLocalOf<@Composable BoxScope.(wait: MapWait?, padding: PaddingValues) -> Unit> { { _, _ -> } }
