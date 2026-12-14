package app.atlas.mapview.vk

import android.util.Log
import app.atlas.geo.LatLon
import app.atlas.geo.Mercator
import app.atlas.mapcore.MapCore
import app.atlas.mapcore.UserEdit
import app.atlas.mapview.MapEngine
import app.atlas.mapview.WaitCause
import app.atlas.mapview.WaitSource
import app.atlas.render.data.HostEnd
import app.atlas.render.data.OverpassFailure
import java.io.File
import java.nio.ByteBuffer
import java.time.Instant
import java.util.Locale
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.ConcurrentLinkedQueue
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicLong
import java.util.concurrent.atomic.AtomicReference
import java.util.zip.GZIPInputStream
import java.util.zip.GZIPOutputStream

/**
 * The windows the phone builds (ENGINE.md step 3: the core asks, the app fetches): one L14 tile of the map each, built
 * by the core from OpenStreetMap's data of its box. The core says which it wants, nearest first
 * ([MapCore.wantedWindows]); [step] takes the nearest one not under way and not failed lately, fetches its data with
 * [fetch] (the app's Overpass servers, one query at a time) into a file beside it, has the core build it from that
 * file, which it maps (a dense window's data is tens of MB, which never pass through the app's heap), into [dir] as
 * `14-<x>-<y>.atlas`, keeps the data beside it (`14-<x>-<y>.json.gz`), and says so, so the map hands its packs again
 * ([PackList] lists the file; the core takes it into its frame cell's pack). One window at a time, on the caller's
 * background thread; and while that one's data comes (from Overpass, minutes where its servers are busy), a step called
 * meanwhile takes the nearest other window the phone has none of from its country's tiles, the tiles' lane, so the
 * windows the tiles hold come in their seconds, not after the data (the user, 30 October: "are all sources reliable and
 * respond fast?"; on that day two of Overpass's servers were at capacity and the third took connections and sent
 * nothing). The two lanes never take the same window.
 *
 * A window built again after a week: where the core wants none, [step] takes the nearest window drawn in view
 * ([MapCore.windowsInView]) whose data was fetched or checked more than [REFRESH_MS] ago, asks Overpass with [fetchDiff]
 * only for what changed since the kept data's date (less [MARGIN_MS], for edits Overpass took in after that date), and
 * has the core merge the changes into the kept data and build the window from it: the window a fresh answer of that
 * date builds. Nothing changed: the data is only marked checked. The window is fetched whole instead where it keeps no
 * data, where its data was last fetched whole more than [WHOLE_MS] ago (so a change a diff could miss lives a month at
 * most), and where no server gives the changes or the core cannot merge them exactly. An answer older than the kept
 * data is never built: the window stays as it is until a server catches up.
 *
 * A window that failed waits before it is tried again, so the public servers are never asked for the same data over
 * and over: one whose data did not come (no server answered, or only with older data) [RETRY_MS], then twice as long
 * after each failure in a row, [RETRY_CAP_MS] at most; one whose data the core refused, [REFUSED_MS] (the same data and
 * the same core refuse it again; the app's next start, perhaps with a newer core, tries it at once).
 *
 * Nor is a window built lately fetched again where the core still wants its place: one that holds nothing to draw (the
 * open sea far from a coast, the middle of a field: [PackList] does not list it, so the core holds no tile there), one
 * the core did not take into its frame cell, or one built while the map has not handed the core its packs again. It is
 * fetched whole again once its data is [REFRESH_MS] old, and never built from data older than what it keeps. Until 22
 * October such a window was fetched again every half second while its place was in view.
 *
 * A window of another version than a window built now (another stage P or style: an earlier APK built it) is not
 * drawn: [PackList] does not list it, so a frame cell's windows are of one version (the core refuses a window of another
 * version than its cell's). A new version of Atlas is installed fresh, without such windows.
 *
 * A window the core wants that has none on the phone comes from its country's tiles first ([tiles]: every window of a
 * country as the phone's own core builds it from the windows' data of a date, published on GitHub; ENGINE.md step 3,
 * one pack per country): its pack, read by an HTTP range, is written in its place, with what it was built from beside
 * it (`14-<x>-<y>.tiles`: the data's date, the file's time when it came); a window the tiles hold with nothing to draw
 * is marked by that file alone, and like a built window that holds nothing it is not listed and not asked for again
 * until it is due. A window taken from the tiles keeps no data. Once it is due, or the user's edits reach it, the
 * windows' data of its release (the data its pack was built from, [packs]) becomes its data, without a build, and it
 * goes on as a window built from data: Overpass's changes since that date, then the edits. Where no pack gives that
 * release's data, its data comes as any window's, never older than its tiles'. Only where no country's tiles hold a
 * window (another core built them, or none reaches its place) or its bytes did not come is it built from data at once.
 * Where its bytes did not come, the tiles are asked again on their own short wait ([tilesWait]: [TILES_RETRY_MS],
 * twice as long after each miss in a row), whatever its data's wait: a range GitHub failed once (a weak signal) costs
 * the window half a minute, not the five minutes or more its data waits where Overpass failed too.
 *
 * A window's data comes from Atlas's own packs first ([packs]: built on GitHub from Geofabrik's extracts, the answer
 * Overpass gives the window's query as of the extract's date, gzipped), where one holds the window, and from Overpass
 * only where none does or its data did not come (ENGINE.md: the sources for many users; on 27 October 2026 every public
 * Overpass server failed, and the map had nothing to draw beyond the bundled packs). A window fetched whole again takes
 * a pack's data only when it is newer than the data it keeps. Data from a pack counts as fetched when it came, so the
 * window is asked for Overpass's changes since the pack's date a week later, as any other.
 *
 * A window the phone has nothing of, where neither gives its data, comes from the element packs on the phone before
 * Overpass, and offline too ([local]: an offline region's map, a place's published pack; until 5 November today's map
 * drew them itself): built at once from what they hold of its box. Where a pack holds its whole box, its data is whole
 * as of the pack's date and counts as checked when it was built, as a window from the tiles does: it is asked for
 * Overpass's changes a week later, and whole again only once that date is [WHOLE_MS] old, so a kept region's windows
 * ask Overpass nothing at the first connection. Where the packs hold part of its box alone, its data says it was never
 * fetched whole and is kept as due, so online the window's own whole answer comes next and the packs' picture stands
 * until it has. Where the core refuses their data, the window goes on as if they held none of it.
 *
 * A frame cell's levels' tiles (ENGINE.md one pack per country, step 7: the L12 and L13 tiles the core derives from a
 * cell's windows and draws beyond their reach) come from the country's tiles alone, as the core asks for them
 * ([MapCore.wantedLevels]: the L12 tiles in view first, so a far view is whole soon, then the L13 tiles nearer): before
 * any window, in either lane (the tiles' lane too, so a far view fills while a window's data comes from Overpass), each
 * a range of its own bytes, written as `<z>-<x>-<y>.atlas` with its mark beside it, and listed as a window. One that no
 * country's tiles hold, or whose bytes did not come, is asked again on the tiles' own wait ([tilesWait]), without a
 * word on the map's status once it is over (no server's data is asked); the phone never builds one. A level's tile is
 * kept as it came: a new core (a new install) takes its country's tiles anew. The budget evicts levels' tiles as it
 * evicts windows, never one the core draws ([MapCore.levelsInView]) or wants.
 *
 * The user's own edits to OpenStreetMap waiting on the phone ([edits]: FillIn's, until the map's data carries them;
 * ENGINE.md step 6) are drawn as mapped: every window is built from its data with them ([Core.edit]), and the data kept
 * is the data as it came, so a window's next diff is asked from its own date. Where the user edits what stands at a
 * place ([edited]), the windows whose data reaches it are built again from their kept data with the edits, before
 * anything else and with no server asked.
 *
 * The folder is held to a budget ([budget]: the smallest of 2 GiB, a tenth of the volume and half of what the windows
 * and the space left free make up), as the app's files are never cleared by Android: after a window's work, where the
 * folder holds more, windows are evicted, those taken from a country's tiles the phone keeps whole first (they come back
 * from the phone at once), then the least recently drawn or taken; never one the core wants or has in view, nor a
 * level's tile it draws.
 */
class Windows(
    private val dir: File,
    /**
     * Overpass's JSON for a box (south, west, north, east), the window's query ([MapCore.Window.box]), streamed into the
     * file given; throws when no server answers.
     */
    private val fetch: (DoubleArray, File) -> Unit,
    /**
     * Overpass's changes to a box's data since a date (its XML; the dates as Overpass writes them), from a server whose
     * data is not older than the second date; throws when none answers. Null: windows are fetched whole again.
     */
    private val fetchDiff: ((DoubleArray, String, String) -> ByteArray)? = null,
    private val clock: () -> Long = System::currentTimeMillis,
    /** The user's edits to draw, those OpenStreetMap accepted, oldest first; the app's EditQueue's mapped edits. */
    private val edits: () -> List<UserEdit> = { emptyList() },
    /**
     * A window's data from Atlas's own packs, newer than the date given where one is ([Packed]); null where no pack
     * holds it (or none newer); throws where a pack holds it but its data did not come whole. Null: Overpass alone.
     */
    private val packs: ((MapCore.Window, Instant?) -> Packed?)? = null,
    /**
     * A window's pack from its country's tiles, as the phone's own core builds it ([Tiled]); null where no country's
     * tiles hold it (or another core built them); throws where they hold it but its bytes did not come whole. Null: none.
     */
    private val tiles: ((MapCore.Window) -> Tiled?)? = null,
    /**
     * A window's data from the element packs on the phone ([Packed]: Overpass's answer for its box as they hold it,
     * gzipped), for a window the phone has nothing of; null where none holds any of it. Asked offline too. Null: none.
     */
    private val local: ((MapCore.Window) -> Packed?)? = null,
    /**
     * Whether the phone may use the network now. Offline, a window comes only from a country's tiles the phone keeps
     * whole (an offline region's map) or from the element packs on the phone ([local]): no data is fetched, and no
     * window refreshed.
     */
    private val online: () -> Boolean = { true },
    /**
     * How much the folder may hold ([WindowsBudget]): looked at whole at the first step and after each window's work,
     * windows evicted where it holds more (never one the core wants or has in view). Null: no budget.
     */
    private val budget: WindowsBudget? = null,
    /**
     * Whether the user switched Overpass off now (MapEngine.overpassOff, the app's Settings · Data): a window whose
     * data did not come while it was off failed for that ([WaitCause.SWITCHED_OFF]), and is tried at the next step once
     * it is on again, with no wait.
     */
    private val overpassOff: () -> Boolean = { false },
) {
    /**
     * What the windows' folder holds ([kept]): places taken from a country's tiles, places built here, and their bytes with
     * the frame cells' levels' tiles'.
     */
    data class Kept(val tiled: Int, val built: Int, val bytes: Long) {
        val places: Int get() = tiled + built
    }

    /** A window's data from one of Atlas's packs: Overpass's answer for its box as of [date], gzipped, from pack [from]. */
    class Packed(val gz: ByteArray, val date: Instant, val from: String)

    /**
     * A window's pack from its country's tiles: the [pack]'s bytes, none where the window holds nothing to draw, built
     * from the windows' data of [date], from the tiles of pack [from].
     */
    class Tiled(val pack: ByteArray, val date: Instant, val from: String)

    /** What [step] asks of the core: [MapCore]'s, or a test's. */
    interface Core {
        fun wanted(): List<MapCore.Window>
        fun inView(): List<MapCore.Window>

        /** The frame cells' levels' tiles the core wants, in its order ([MapCore.wantedLevels]). */
        fun levels(): List<MapCore.Window> = emptyList()

        /** The frame cells' levels' tiles the core draws now ([MapCore.levelsInView]): the budget keeps them. */
        fun levelsInView(): List<MapCore.Window> = emptyList()
        fun box(w: MapCore.Window): DoubleArray
        /** Builds window [w] from the JSON in [json] into the pack [file]: "" or why not. */
        fun build(w: MapCore.Window, json: File, file: File): String
        /**
         * The kept data [kept] merged with [diff] into [out]: true; false where nothing changed (nothing written); throws
         * IllegalStateException where it cannot merge exactly.
         */
        fun merge(w: MapCore.Window, kept: File, diff: ByteBuffer, out: File): Boolean

        /**
         * The data [kept] with the user's [edits] ([UserEdit.json]) into [out]: true; false where none applies to it
         * (nothing written); throws IllegalStateException where they do not read.
         */
        fun edit(w: MapCore.Window, kept: File, edits: ByteBuffer, out: File): Boolean = false
    }

    private class Of(private val core: MapCore) : Core {
        override fun wanted() = core.wantedWindows()
        override fun inView() = core.windowsInView()
        override fun levels() = core.wantedLevels()
        override fun levelsInView() = core.levelsInView()
        override fun box(w: MapCore.Window) = w.box()
        override fun build(w: MapCore.Window, json: File, file: File) = w.build(json, file)
        override fun merge(w: MapCore.Window, kept: File, diff: ByteBuffer, out: File) = w.merge(kept, diff, out)
        override fun edit(w: MapCore.Window, kept: File, edits: ByteBuffer, out: File) = w.edit(kept, edits, out)
    }

    /**
     * A window that failed lately: when it last did, whether the core refused its data, how often in a row, and how its
     * last try ended: [cause], the server asked last and its [turn] in that round, the HTTP [code], the others' ends.
     */
    private class Failure(
        val at: Long,
        val refused: Boolean,
        val times: Int,
        val cause: WaitCause = if (refused) WaitCause.CORE_REFUSED else WaitCause.OTHER,
        val host: String? = null,
        val turn: Int = 0,
        val code: Int? = null,
        val others: List<HostEnd> = emptyList(),
        /** Every server rested: how long until the first is asked again. */
        val restsMs: Long = 0L,
    )

    /**
     * What the windows do now, for the map's status where the core has nothing to draw yet: fetching a window's pack
     * from its country's tiles or its data from Atlas's packs or OpenStreetMap's servers, building it, or waiting after
     * its data did not come ([Waiting.until], the next try) or the core refused it.
     *
     * Every time here is on the windows' clock ([clock]: milliseconds since the epoch, System.currentTimeMillis, unless a
     * test gives its own). `waitSince` is when the window under way began to be waited for: no step moves it, and it
     * goes once the window is built; -1 where it is not known.
     */
    sealed interface Status {
        data object Idle : Status

        /**
         * Fetching since [since] (this step's start): a window's pack from its country's tiles ([tiles]), else its data,
         * from [source]; [bytes] of the answer written on the phone so far (the answer's bytes, not those on the wire),
         * -1 where none is being written; [failures]: the tries that failed in a row before this one.
         */
        data class Fetching(
            val since: Long,
            val tiles: Boolean = false,
            val source: WaitSource = if (tiles) WaitSource.TILES else WaitSource.OVERPASS,
            val waitSince: Long = since,
            val bytes: Long = -1L,
            val failures: Int = 0,
        ) : Status

        /** Building since [since], [waitSince] and [failures] as [Fetching]'s. */
        data class Building(val since: Long, val waitSince: Long = since, val failures: Int = 0) : Status

        /**
         * In line ([statusOf] alone): no lane works on the window and it has no wait of its own, while the lanes work
         * on or wait for others. Its own facts alone: when its wait began ([waitSince], -1 where none began yet) and
         * the tries of its data that failed in a row ([failures]); nothing of another window's.
         */
        data class InLine(val waitSince: Long = -1L, val failures: Int = 0) : Status

        /**
         * Waiting until [until] (the next try) after the data did not come, or the core [refused] it: why ([cause]); the
         * server asked last ([host], null where none was) and its [turn] among that round's servers (1 the first), the
         * others' ends beside it ([others]), the HTTP [code] where one came; [failures] in a row, this one among them.
         */
        data class Waiting(
            val until: Long,
            val refused: Boolean,
            val cause: WaitCause = if (refused) WaitCause.CORE_REFUSED else WaitCause.OTHER,
            val waitSince: Long = -1L,
            val failures: Int = 1,
            val host: String? = null,
            val turn: Int = 0,
            val code: Int? = null,
            val others: List<HostEnd> = emptyList(),
        ) : Status
    }

    /**
     * What the windows do now ([Status]): the tiles' lane's fetch while one is under way, else what the window the steps
     * take one at a time does, the bytes of an answer under way read as they are written; written on the windows'
     * threads, read by the map's status. One read of both lanes ([Lanes]): one moment.
     */
    val status: Status
        get() {
            val l = lanes.get()
            return if (l.tiles is Status.Fetching) l.tiles else withBytes(l.data, l.answer)
        }

    /**
     * What the windows do for window [w] (the camera's place's: [windowAt]), with that window's own facts alone: the
     * lane that works on it (one read of both lanes); else its wait after its data did not come, until its next try;
     * else, while the lanes work on or wait for other windows, [Status.InLine] with its own wait's start and failures
     * (none of another's source, step, server or next try); else idle. Its failure, its wait's start and the clock are
     * read after the lanes, not in their one reference: holding them there would copy both maps at every change a step
     * makes.
     */
    fun statusOf(w: MapCore.Window): Status {
        val l = lanes.get()
        if (l.dataOf == w) return withBytes(l.data, l.answer)
        if (l.tilesOf == w && l.tiles is Status.Fetching) return l.tiles
        failed[w]?.let { f -> if (!ready(w, clock())) return waiting(w, f) }
        val since = waitSince[w] ?: -1L
        return when (val s = if (l.tiles is Status.Fetching) l.tiles else l.data) {
            is Status.Fetching -> s.copy(waitSince = since, bytes = -1L, failures = failuresOf(w))
            is Status.Building -> s.copy(waitSince = since, failures = failuresOf(w))
            is Status.Waiting -> s.copy(waitSince = since, failures = failuresOf(w))
            is Status.InLine -> s
            Status.Idle -> Status.Idle
        }
    }

    /** [s] with the bytes written so far of the answer coming into [answer], where it fetches from Overpass. */
    private fun withBytes(s: Status, answer: File?): Status =
        if (s is Status.Fetching && s.source == WaitSource.OVERPASS && answer != null) s.copy(bytes = answer.length()) else s

    /**
     * What the two lanes do, published together through one reference: the window the steps take one at a time, what
     * it does and the file its answer is written into while one comes (its length is the status's bytes); the tiles'
     * lane's window and what it does. Each status stands beside the window it is of.
     */
    private data class Lanes(
        val data: Status = Status.Idle,
        val dataOf: MapCore.Window? = null,
        val answer: File? = null,
        val tiles: Status = Status.Idle,
        val tilesOf: MapCore.Window? = null,
    )

    private val lanes = AtomicReference(Lanes())

    /** The steps' lane does [s] for window [w] now, its answer coming into [answer] where one is. */
    private fun dataNow(w: MapCore.Window?, s: Status, answer: File? = null) {
        lanes.updateAndGet { it.copy(data = s, dataOf = w, answer = answer) }
    }

    /** The tiles' lane does [s] for window [w] now. */
    private fun tilesNow(w: MapCore.Window?, s: Status) {
        lanes.updateAndGet { it.copy(tiles = s, tilesOf = w) }
    }

    /**
     * When the map began to wait for each window: at the first step that works on it, or that finds it wanted while it
     * waits after a failure; no step moves it. It ends once the window is built or taken, and where the core no longer
     * wants it (a wait come back to later begins afresh), so it never holds more than the windows wanted.
     */
    private val waitSince = ConcurrentHashMap<MapCore.Window, Long>()

    /** How many waits the map holds ([waitSince]): no more than the windows wanted. */
    internal val waits: Int get() = waitSince.size

    /** When the wait for window [w] began, [now] where it begins now. */
    private fun waitOf(w: MapCore.Window, now: Long): Long = waitSince.getOrPut(w) { now }

    /** The tries of window [w]'s data that failed in a row. */
    private fun failuresOf(w: MapCore.Window): Int = failed[w]?.times ?: 0

    /** Window [w] waits after [f]: until its next try, and why. */
    private fun waiting(w: MapCore.Window, f: Failure): Status.Waiting = Status.Waiting(
        until = maxOf(f.at + waitAfter(f.refused, f.times), f.at + f.restsMs),
        refused = f.refused,
        cause = f.cause,
        waitSince = waitSince[w] ?: -1L,
        failures = f.times,
        host = f.host,
        turn = f.turn,
        code = f.code,
        others = f.others,
    )

    /** Milliseconds until [s]'s next try, 0 when it is due. */
    fun remaining(s: Status.Waiting): Long = (s.until - clock()).coerceAtLeast(0L)

    /**
     * Why the last window asked of its country's tiles did not come from them (their list, index or bytes did not
     * come), so it was built from its data; null once one came. The Maps board says it.
     */
    @Volatile
    var tilesProblem: String? = null
        private set

    private val failed = ConcurrentHashMap<MapCore.Window, Failure>()
    private val busy = AtomicBoolean(false)

    /** The tiles' lane ([step]): a step taken while [busy]'s window's data comes. */
    private val tilesBusy = AtomicBoolean(false)

    /** The windows a step works on now: the other lane leaves them alone. */
    private val claimed: MutableSet<MapCore.Window> = ConcurrentHashMap.newKeySet()

    /**
     * How many windows and levels' tiles the steps have worked on, each counted as its work is over (taken, built,
     * refreshed, or tried and missed): a step that moved it did something, though it may have written no pack (a tile
     * with nothing to draw, a miss), and the next may find more to do. The map asks for that one once the half second is
     * over (MapController), as at rest no camera asks again.
     */
    val worked: Long get() = workedCount.get()
    private val workedCount = AtomicLong()

    /**
     * The windows whose country's tiles gave no pack lately, and when: [Failure.refused] where none holds them (or no
     * list of packs was to be had), else their bytes did not come. They are asked again after [tilesWait].
     */
    private val tilesMissed = ConcurrentHashMap<MapCore.Window, Failure>()

    /** The windows no tiles kept on the phone gave while it was offline: not asked again until the network is back. */
    private val missedOffline: MutableSet<MapCore.Window> = ConcurrentHashMap.newKeySet()

    /** The places the user edited lately ([edited]): latitude and longitude, their windows not yet looked up. */
    private val touched = ConcurrentLinkedQueue<DoubleArray>()

    /** The windows to build again with the user's edits, before anything else; found on a step from [touched]. */
    private val toEdit = ArrayDeque<MapCore.Window>()

    /**
     * The user edited what stands at ([lat], [lon]), or took an edit back: the windows built here whose data reaches that
     * place are built again from their kept data with [edits] on the next steps, one a step, before anything else.
     */
    fun edited(lat: Double, lon: Double) {
        touched.add(doubleArrayOf(lat, lon))
    }

    /**
     * Whether window [w] may be tried at [now]: it has not failed lately, or it has waited long enough since (and, where
     * every server rested, until the first is asked again: a try before would ask none), or it failed because Overpass
     * was switched off and it is on again.
     */
    private fun ready(w: MapCore.Window, now: Long): Boolean {
        val f = failed[w] ?: return true
        // a failure of the switch alone is over once Overpass is on again: tried at once
        return now - f.at > maxOf(waitAfter(f.refused, f.times), f.restsMs)
    }

    /**
     * The frame cells' levels' tiles the core wants, before any window: from the tiles alone, a few a step in the core's
     * order (one on the phone that the core still wants was not taken into its cell yet, or the map has not handed the
     * packs again), each claimed while it comes; one whose bytes did not come, or that no country's tiles hold, is asked
     * again on the tiles' own wait ([tilesReady]); offline, from a country's tiles the phone keeps alone, each asked once
     * until the network is back. [tilesLane]: taken by the tiles' lane ([tilesStep]), which says what it does in its own
     * status. Whether a tile was written, or null where the core wants none that may be asked now.
     */
    private fun takeLevels(core: Core, now: Long, net: Boolean, tilesLane: Boolean): Boolean? {
        if (tiles == null) return null
        val levels = core.levels().filter { w ->
            w !in claimed && tilesReady(w, now) && !builtLately(w, now) && (net || w !in missedOffline)
        }
        if (levels.isEmpty()) return null
        val held = lanes.get()
        val report: (MapCore.Window, Status) -> Unit = if (tilesLane) ::tilesNow else { w, s -> dataNow(w, s) }
        val t0 = clock()
        var written = false
        try {
            for (w in levels.take(LEVELS_PER_STEP)) {
                if (!claimed.add(w)) continue
                val got = try {
                    tiled(w, now) { s -> report(w, s) }
                } finally {
                    release(w)
                }
                if (got == null && !net) missedOffline += w
                written = written || got == true
                if (clock() - t0 >= LEVELS_STEP_MS) break
            }
        } finally {
            // a level's tile asks no server for data: the lane's status is what it was, not waiting on the tile
            if (tilesLane) tilesNow(held.tilesOf, held.tiles) else dataNow(held.dataOf, held.data, held.answer)
        }
        return written
    }

    /**
     * Window [w] failed at [now], why ([cause]: [WaitCause.CORE_REFUSED], the core refused its data; else its data did
     * not come): [e], what the fetch threw, says how each server asked ended where it is Overpass's round.
     */
    private fun fail(w: MapCore.Window, now: Long, cause: WaitCause, e: Exception? = null) {
        val times = (failed[w]?.times ?: 0) + 1
        val round = e as? OverpassFailure
        val last = round?.ends?.lastOrNull()
        val refused = cause == WaitCause.CORE_REFUSED
        val f = Failure(
            at = now,
            refused = refused,
            times = times,
            // the switch, where Overpass was off as it failed: why its data did not come, whatever the last server said
            cause = round?.let { WaitCause.of(it.end) } ?: cause,
            host = last?.host,
            turn = round?.ends?.size ?: 0,
            code = last?.code,
            others = round?.ends?.dropLast(1) ?: emptyList(),
            restsMs = round?.restsMs ?: 0L,
        )
        failed[w] = f
        dataNow(w, waiting(w, f))
    }

    /** Whether window [w]'s country's tiles may be asked for it at [now]: never asked, or their wait after a miss is over. */
    private fun tilesReady(w: MapCore.Window, now: Long): Boolean {
        val m = tilesMissed[w] ?: return true
        return now - m.at > tilesWait(m.refused, m.times)
    }

    /**
     * Whether the bytes window [w]'s country's tiles hold, which did not come lately, are due again at [now] (whatever its
     * data's wait): its tiles are asked again, not its data.
     */
    private fun tilesDue(w: MapCore.Window, now: Long): Boolean =
        tilesMissed[w]?.let { !it.refused && now - it.at > tilesWait(false, it.times) } == true

    /** Whether the phone holds nothing of window [w]: no pack, and no mark that its tiles hold nothing to draw. */
    private fun none(w: MapCore.Window): Boolean = !fileOf(w).exists() && !tiledOf(w).exists()

    /**
     * Takes the frame cells' levels' tiles the core wants ([takeLevels]), else takes or builds the nearest window [core]
     * wants, else refreshes the nearest aged one in view; true when one was written (the packs are to be handed again).
     * Called while another step works (a window's data can take minutes from Overpass), it takes those levels' tiles, else
     * the nearest other window the phone has none of, from its country's tiles instead ([tilesStep]).
     */
    fun step(core: MapCore): Boolean = step(Of(core))

    fun step(core: Core): Boolean {
        val wrote = if (!busy.compareAndSet(false, true)) tilesStep(core) else inBackground {
            try {
                val now = clock()
                nextEdited(core)?.let { e ->
                    if (!claimed.add(e)) {
                        toEdit.addFirst(e)
                        return@inBackground false
                    }
                    try {
                        return@inBackground rebuild(core, e, now)
                    } finally {
                        release(e)
                    }
                }
                val wanted = core.wanted()
                // the waits are the wanted windows': one no longer wanted ends, so a wait come back to later begins
                // afresh; a wanted window waiting after a failure waits from the first step that finds it wanted
                waitSince.keys.retainAll(wanted.toHashSet())
                for (w in wanted) if (failed.containsKey(w)) waitOf(w, now)
                val net = online()
                if (net) missedOffline.clear()
                takeLevels(core, now, net, tilesLane = false)?.let { return@inBackground it }
                val next = wanted.firstOrNull { w ->
                    w !in claimed && !builtLately(w, now) && (ready(w, now) || tilesDue(w, now) && none(w)) &&
                        (net || w !in missedOffline && none(w))
                }
                if (next != null) {
                    if (!claimed.add(next)) return@inBackground false
                    try {
                        return@inBackground nextOf(core, next, now, net)
                    } finally {
                        release(next)
                    }
                }
                // nothing to fetch now: the windows wait on a failure where the core still wants one, else rest
                if (wanted.none { !builtLately(it, now) }) dataNow(null, Status.Idle)
                if (!net) return@inBackground false
                val aged = core.inView().firstOrNull { it !in claimed && ready(it, now) && aged(it, now) } ?: return@inBackground false
                if (!claimed.add(aged)) return@inBackground false
                try {
                    refresh(core, aged, now)
                } finally {
                    release(aged)
                }
            } finally {
                busy.set(false)
            }
        }
        return trimmed(core) || wrote
    }

    /** Window [w]'s work is over: the other lane and the budget may take it, and the budget looks at its files again. */
    private fun release(w: MapCore.Window) {
        claimed.remove(w)
        budget?.wrote(w)
        workedCount.incrementAndGet()
    }

    /**
     * Holds the folder to its [budget] after a step: the windows in view noted as drawn, and where the folder holds more
     * (and at the first step, where it is looked at whole) windows evicted, never one the core wants or has in view, nor
     * one a step works on. True when one was (the packs are to be handed again).
     */
    private fun trimmed(core: Core): Boolean {
        val b = budget ?: return false
        val view = runCatching { core.inView() + core.levelsInView() }.getOrDefault(emptyList())
        b.seen(view)
        if (!b.over()) return false
        return inBackground {
            val keep = HashSet(view).apply {
                addAll(runCatching { core.wanted() }.getOrDefault(emptyList()))
                addAll(runCatching { core.levels() }.getOrDefault(emptyList()))
            }
            val gone = b.trim(keep, claim = { claimed.add(it) }, release = { claimed.remove(it) })
            if (gone.isNotEmpty()) {
                Log.i(MapEngine.TAG, "vk windows: ${gone.size} evicted, least lately drawn first; the folder holds ${b.bytes shr 20} MB")
            }
            gone.isNotEmpty()
        }
    }

    /** Takes or builds window [w], the nearest the core wants ([step]); [net]: the phone may use the network. */
    private fun nextOf(core: Core, w: MapCore.Window, now: Long, net: Boolean): Boolean {
        // none on the phone: its country's pack, before any data
        if (none(w)) tiled(w, now) { dataNow(w, it) }?.let { return it }
        // its data waits after a failure: only its tiles were due again, and did not come
        failed[w]?.takeIf { !ready(w, now) }?.let { f ->
            dataNow(w, waiting(w, f))
            return false
        }
        // offline: no data to fetch; the element packs on the phone, else the window waits for the network, not asked of
        // the kept tiles again
        if (!net) {
            if (none(w)) fromLocal(core, w, now, keptBase(w))?.let { return it }
            missedOffline += w
            dataNow(w, Status.Idle)
            return false
        }
        return whole(core, w, now, keptBase(w))
    }

    /**
     * The tiles' lane: while the step under way fetches or builds a window's data, the frame cells' levels' tiles the
     * core wants ([takeLevels]), else the nearest other window the core wants that the phone has none of, taken from its
     * country's tiles; its data, where they give none, is left to the steps one at a time. True when a pack was written.
     */
    private fun tilesStep(core: Core): Boolean {
        if (tiles == null || !tilesBusy.compareAndSet(false, true)) return false
        return inBackground {
            try {
                val now = clock()
                val net = online()
                takeLevels(core, now, net, tilesLane = true)?.let { return@inBackground it }
                val w = core.wanted().firstOrNull { w -> w !in claimed && none(w) && tilesReady(w, now) && (net || w !in missedOffline) }
                    ?: return@inBackground false
                if (!claimed.add(w)) return@inBackground false
                try {
                    val got = tiled(w, now) { tilesNow(w, it) }
                    if (got == null && !net) missedOffline += w
                    got == true
                } finally {
                    tilesNow(null, Status.Idle)
                    release(w)
                }
            } finally {
                tilesBusy.set(false)
            }
        }
    }

    /**
     * Runs [work] at background priority (a shared I/O thread: its own given back after): a window is built behind the
     * screen, so its seconds of work never take a core from the frames.
     */
    private inline fun inBackground(work: () -> Boolean): Boolean {
        val priority = runCatching { android.os.Process.getThreadPriority(android.os.Process.myTid()) }.getOrNull()
        runCatching { android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_BACKGROUND) }
        try {
            return work()
        } finally {
            priority?.let { p -> runCatching { android.os.Process.setThreadPriority(p) } }
        }
    }

    /** The file of window [w]. */
    fun fileOf(w: MapCore.Window): File = File(dir, "${w.z}-${w.x}-${w.y}.atlas")

    /** The data window [w] was last built from: Overpass's JSON of its query, as fetched or merged, gzipped. */
    fun dataOf(w: MapCore.Window): File = File(dir, "${w.z}-${w.x}-${w.y}.json.gz")

    /**
     * What window [w] keeps while its pack is its country's tiles' and it keeps no data: the date of the data the pack
     * was built from and the pack it came from; the file's time is when it came. Without a pack beside it, the window
     * holds nothing to draw.
     */
    fun tiledOf(w: MapCore.Window): File = File(dir, "${w.z}-${w.x}-${w.y}.tiles")

    /**
     * Whether window [w] was built or taken from the tiles, or its data checked, within [REFRESH_MS]: its pack (or the
     * mark that it holds nothing) is there though the core may still want its place (it holds nothing to draw, the core
     * did not take it, or the map has not handed it over yet).
     */
    private fun builtLately(w: MapCore.Window, now: Long): Boolean = (fileOf(w).exists() || tiledOf(w).exists()) && !aged(w, now)

    /**
     * The date of what window [w] holds: of the data it keeps, else of its pack from the tiles; null where neither
     * reads.
     */
    private fun keptBase(w: MapCore.Window): Instant? =
        dataOf(w).takeIf { it.exists() }?.let { runCatching { headOf(it, true) }.getOrNull()?.base } ?: tiledBase(w)

    /** The date of the data window [w]'s pack from the tiles was built from; null where it keeps none from the tiles. */
    private fun tiledBase(w: MapCore.Window): Instant? = tiledOf(w).takeIf { it.exists() }?.let { f ->
        runCatching { Instant.parse(f.readText().trim().substringBefore(' ')) }.getOrNull()
    }

    /**
     * Whether window [w]'s data was fetched or checked more than [REFRESH_MS] ago (where it keeps none, when its pack came
     * from the tiles, else its pack's age).
     */
    private fun aged(w: MapCore.Window, now: Long): Boolean {
        val data = dataOf(w)
        val tiled = tiledOf(w)
        val at = when {
            data.exists() -> data.lastModified()
            tiled.exists() -> tiled.lastModified()
            else -> fileOf(w).lastModified()
        }
        return at > 0 && now - at > REFRESH_MS
    }

    /** Window [w]'s working files beside its pack: its answer as it comes, its kept data unzipped, a merge's result. */
    private fun workOf(w: MapCore.Window, what: String): File = File(dir, "${w.z}-${w.x}-${w.y}.$what.json")

    /**
     * The next window built here, or taken from the tiles, whose data reaches a place the user edited ([edited]), by its
     * name; null when none is left. Each place's windows are looked up once, by the boxes [core] gives them.
     */
    private fun nextEdited(core: Core): MapCore.Window? {
        while (true) {
            val at = touched.poll() ?: break
            for (f in dir.listFiles().orEmpty().sortedBy { it.name }) {
                // a window, not a frame cell's level's tile: those come from the country's tiles alone, never built here
                val w = windowOf(f)?.takeIf { it.z == WINDOW_LEVEL } ?: continue
                if (w in toEdit || (!dataOf(w).exists() && !tiledOf(w).exists())) continue
                val b = runCatching { core.box(w) }.getOrNull() ?: continue
                if (at[0] >= b[0] && at[0] <= b[2] && at[1] >= b[1] && at[1] <= b[3]) toEdit.addLast(w)
            }
        }
        return toEdit.removeFirstOrNull()
    }

    /**
     * Builds window [w] again from the data it keeps, on the phone, with the user's edits: no server is asked, and its
     * data keeps its date; one that does not build keeps the pack it has. A window taken from the tiles keeps no data:
     * the windows' data of its release becomes its data first, else data no older comes as for any window, and it is
     * built from that with the edits. True when it was built (the packs are to be handed again).
     */
    private fun rebuild(core: Core, w: MapCore.Window, now: Long): Boolean {
        if (!dataOf(w).exists()) {
            val date = tiledBase(w) ?: return false
            val got = ask(w, null)
            if (got == null || !adopt(w, got, date)) return whole(core, w, now, date, asked = true, got = got)
        }
        val kept = workOf(w, "kept")
        val edited = workOf(w, "edited")
        try {
            val data = dataOf(w)
            val read = data.exists() && runCatching { unzip(data, kept) }.isSuccess
            val t0 = clock()
            val why = if (read) core.build(w, withEdits(core, w, kept, edited), fileOf(w)) else "it keeps no data that reads"
            if (why.isEmpty()) {
                Log.i(MapEngine.TAG, "vk window ${w.id}: for the user's edits, built again from its kept data in ${clock() - t0} ms")
                return true
            }
            Log.w(MapEngine.TAG, "vk window ${w.id}: for the user's edits, not built again ($why)")
            return false
        } finally {
            kept.delete()
            edited.delete()
        }
    }

    /**
     * What window [w] is built from: the data in [json] with the user's [edits] where any applies to it, written to
     * [edited], else [json] itself. Edits that do not read leave the window as its data has it.
     */
    private fun withEdits(core: Core, w: MapCore.Window, json: File, edited: File): File {
        val list = runCatching { edits() }.getOrDefault(emptyList())
        if (list.isEmpty()) return json
        return try {
            if (core.edit(w, json, UserEdit.json(list), edited)) edited else json
        } catch (e: IllegalStateException) {
            Log.w(MapEngine.TAG, "vk window ${w.id}: the user's edits are left out: ${e.message}")
            json
        }
    }

    /**
     * Window [w]'s pack from its country's tiles, written in its place with what it was built from beside it: true;
     * false where the window holds nothing to draw (marked so: it is not asked for again until it is due); null where
     * no country's tiles give it, or its bytes did not come whole, so its data is fetched as where none holds it (each
     * noted in [tilesMissed], so they are asked again after [tilesWait]). [report] takes what the step does meanwhile.
     */
    private fun tiled(w: MapCore.Window, now: Long, report: (Status) -> Unit): Boolean? {
        val source = tiles ?: return null
        val t0 = clock()
        report(Status.Fetching(t0, tiles = true, waitSince = waitOf(w, t0), failures = failuresOf(w)))
        val got = try {
            source(w)
        } catch (e: Exception) {
            Log.w(MapEngine.TAG, "vk window ${w.id}: no pack from the tiles: ${e.message}; fetching its data")
            tilesProblem = e.message ?: e.toString()
            missedTiles(w, now, none = false)
            return null
        }
        if (got == null) {
            missedTiles(w, now, none = true)
            return null
        }
        try {
            dir.mkdirs()
            // the pack first: a mark without a pack beside it says the window holds nothing to draw
            if (got.pack.isNotEmpty()) write(fileOf(w), got.pack)
            write(tiledOf(w), "${got.date} ${got.from}\n".toByteArray())
            tiledOf(w).setLastModified(now)
        } catch (e: java.io.IOException) {
            Log.w(MapEngine.TAG, "vk window ${w.id}: the pack from the tiles of ${got.from} was not written: ${e.message}")
            missedTiles(w, now, none = false)
            return null
        }
        failed.remove(w)
        tilesMissed.remove(w)
        waitSince.remove(w)
        report(Status.Idle)
        tilesProblem = null
        val what = if (got.pack.isNotEmpty()) "${got.pack.size} bytes" else "nothing to draw"
        Log.i(MapEngine.TAG, "vk window ${w.id}: $what from the tiles of ${got.from} (their data of ${got.date}) in ${clock() - t0} ms")
        return got.pack.isNotEmpty()
    }

    /** Window [w]'s country's tiles gave no pack at [now]: [none], none holds it; else its bytes did not come. */
    private fun missedTiles(w: MapCore.Window, now: Long, none: Boolean) {
        val times = (tilesMissed[w]?.takeIf { it.refused == none }?.times ?: 0) + 1
        tilesMissed[w] = Failure(now, none, times)
    }

    /**
     * Window [w]'s data from the packs, newer than [after] where one is given; null where no pack gives it, or its data
     * did not come whole.
     */
    private fun ask(w: MapCore.Window, after: Instant?): Packed? {
        val source = packs ?: return null
        val t = clock()
        dataNow(w, Status.Fetching(t, source = WaitSource.PACKS, waitSince = waitOf(w, t), failures = failuresOf(w)))
        return try {
            source(w, after)
        } catch (e: Exception) {
            Log.w(MapEngine.TAG, "vk window ${w.id}: no data from the packs: ${e.message}")
            null
        }
    }

    /**
     * Keeps [got], the windows' data of window [w]'s release where its [date] is that of its pack from the tiles, as its
     * data, without building it: its pack is what that data builds. True when kept. The data counts as fetched when
     * the pack came, so a window due stays due until its changes since are asked for.
     */
    private fun adopt(w: MapCore.Window, got: Packed, date: Instant): Boolean {
        if (got.date != date) return false
        val data = dataOf(w)
        val came = tiledOf(w).lastModified()
        try {
            write(data, got.gz)
            if (headOf(data)?.base != date) throw java.io.IOException("it says another date than its pack's")
        } catch (e: java.io.IOException) {
            data.delete()
            Log.w(MapEngine.TAG, "vk window ${w.id}: the data of pack ${got.from} does not read: ${e.message}")
            return false
        }
        data.setLastModified(came)
        tiledOf(w).delete()
        Log.i(MapEngine.TAG, "vk window ${w.id}: the data its pack from the tiles was built from kept (${got.gz.size} bytes of the pack ${got.from})")
        return true
    }

    /**
     * Fetches window [w]'s data whole, from a pack where one holds it, else from Overpass, and builds it; with [kept] (the
     * date of what it holds), never from older data. [asked]: the packs were asked already, and gave [got].
     */
    private fun whole(core: Core, w: MapCore.Window, now: Long, kept: Instant?, asked: Boolean = false, got: Packed? = null): Boolean {
        dir.mkdirs()
        val answer = workOf(w, "answer")
        try {
            val t0 = clock()
            // Atlas's packs first, where they are asked (or a pack's answer came): Overpass's otherwise
            val first = if (packs == null || (asked && got == null)) WaitSource.OVERPASS else WaitSource.PACKS
            dataNow(w, Status.Fetching(t0, source = first, waitSince = waitOf(w, t0), failures = failuresOf(w)))
            packed(w, kept, answer, if (asked) got else ask(w, if (dataOf(w).exists()) kept else null), t0)?.let { how ->
                return build(core, w, answer, now, how)
            }
            // nothing of it on the phone: the element packs on the phone first, at once; its own whole answer comes next
            if (none(w)) fromLocal(core, w, now, kept)?.let { return it }
            val t1 = clock()
            dataNow(w, Status.Fetching(t1, source = WaitSource.OVERPASS, waitSince = waitOf(w, t1), failures = failuresOf(w)), answer)
            try {
                fetch(core.box(w), answer)
            } catch (e: Exception) {
                fail(w, now, WaitCause.OTHER, e)
                Log.w(MapEngine.TAG, "vk window ${w.id}: no data: ${e.message}")
                return false
            } finally {
                lanes.updateAndGet { if (it.answer === answer) it.copy(answer = null) else it }
            }
            val date = runCatching { headOf(answer, false) }.getOrNull()?.base
            if (kept != null && (date == null || date.isBefore(kept))) {
                fail(w, now, WaitCause.STALE)
                Log.w(MapEngine.TAG, "vk window ${w.id}: the data that came is from $date, older than the window's $kept")
                return false
            }
            return build(core, w, answer, now, "${answer.length()} bytes fetched in ${clock() - t0} ms")
        } finally {
            answer.delete()
        }
    }

    /**
     * Builds window [w], which the phone has nothing of, from the element packs on the phone ([local]): true when built,
     * null where they hold none of it, none no older than [kept], or the core refused their data (the window goes on as
     * if they held none: its refusal holds back no network answer). Data that is whole (a pack holds the window's whole
     * box: [Head.never] is false) counts as checked now, as a pack from the tiles does ([tiled]), so the window stays
     * on it for [REFRESH_MS] and then takes Overpass's changes since its date. Data that says it was never fetched
     * whole (the window reaches beyond its packs) is kept as due at once, so online the window's own whole answer
     * comes next ([aged]).
     */
    private fun fromLocal(core: Core, w: MapCore.Window, now: Long, kept: Instant?): Boolean? {
        val source = local ?: return null
        dir.mkdirs()
        val answer = workOf(w, "local")
        try {
            val t0 = clock()
            val got = try {
                source(w)
            } catch (e: Exception) {
                Log.w(MapEngine.TAG, "vk window ${w.id}: no data from the packs on the phone: ${e.message}")
                null
            } ?: return null
            val how = packed(w, kept, answer, got, t0) ?: return null
            // data without a date is not whole either: nothing since could be asked for
            val never = runCatching { headOf(answer, false) }.getOrNull()?.never ?: true
            if (!build(core, w, answer, now, "$how, on the phone")) {
                failed.remove(w)
                return null
            }
            if (never) dataOf(w).setLastModified(now - REFRESH_MS - 1)
            return true
        } finally {
            answer.delete()
        }
    }

    /**
     * Window [w]'s data from a pack ([data], what the packs gave since [t0]) into [answer]: how it came; null where they
     * gave none to build from (Overpass is asked then). A window that keeps data takes only data newer than its own
     * ([kept]); one taken from the tiles keeps none, and takes data no older than its tiles', its release's among them
     * (its pack is what that data builds, and the window is built from data from then on).
     */
    private fun packed(w: MapCore.Window, kept: Instant?, answer: File, data: Packed?, t0: Long): String? {
        if (data == null) return null
        if (kept != null && (if (dataOf(w).exists()) !data.date.isAfter(kept) else data.date.isBefore(kept))) return null
        try {
            GZIPInputStream(data.gz.inputStream(), 1 shl 16).use { input ->
                answer.outputStream().buffered(1 shl 16).use { input.copyTo(it, 1 shl 16) }
            }
        } catch (e: java.io.IOException) {
            Log.w(MapEngine.TAG, "vk window ${w.id}: the data of pack ${data.from} does not read: ${e.message}; asking Overpass")
            return null
        }
        return "${data.gz.size} bytes of the pack ${data.from} (its data of ${data.date}) in ${clock() - t0} ms"
    }

    /** Builds window [w] from the JSON in [json], with the user's edits, and keeps the data beside it, without them. */
    private fun build(core: Core, w: MapCore.Window, json: File, now: Long, how: String): Boolean {
        val t1 = clock()
        dataNow(w, Status.Building(t1, waitSince = waitOf(w, t1), failures = failuresOf(w)))
        val edited = workOf(w, "edited")
        val why = try {
            core.build(w, withEdits(core, w, json, edited), fileOf(w))
        } finally {
            edited.delete()
        }
        if (why.isNotEmpty()) {
            fail(w, now, WaitCause.CORE_REFUSED)
            Log.w(MapEngine.TAG, "vk window ${w.id}: $why; tried again in a day")
            return false
        }
        val built = clock() - t1
        val kept = runCatching {
            keep(json, dataOf(w))
            dataOf(w).setLastModified(now)
        }
        // built from data: no longer the tiles' pack
        tiledOf(w).delete()
        failed.remove(w)
        waitSince.remove(w)
        dataNow(w, Status.Idle)
        Log.i(
            MapEngine.TAG,
            "vk window ${w.id}: $how, built in $built ms" +
                (kept.exceptionOrNull()?.let { ", its data not kept: ${it.message}" } ?: ", its data kept"),
        )
        return true
    }

    /**
     * Builds window [w] again from its kept data and Overpass's changes since, else whole. A window taken from the tiles
     * keeps no data: the windows' data of its release becomes its data first, and the changes since its date are asked
     * for; where no pack gives that data, it is fetched whole, never from data older than its tiles'.
     */
    private fun refresh(core: Core, w: MapCore.Window, now: Long): Boolean {
        val diffs = fetchDiff
        val data = dataOf(w)
        if (!data.exists()) {
            tiledBase(w)?.let { date ->
                // without the changes to ask for, it is fetched whole, as any window then
                if (diffs == null) return whole(core, w, now, date)
                val got = ask(w, null)
                if (got == null || !adopt(w, got, date)) return whole(core, w, now, date, asked = true, got = got)
            }
        }
        val head = if (data.exists()) runCatching { headOf(data, true) }.getOrNull() else null
        if (diffs == null || head == null) return whole(core, w, now, head?.base)
        if (now - head.whole.toEpochMilli() > WHOLE_MS) {
            Log.i(MapEngine.TAG, "vk window ${w.id}: its data was fetched whole on ${head.whole}: fetched whole again")
            return whole(core, w, now, head.base)
        }
        val since = head.base.minusMillis(MARGIN_MS).toString()
        val t0 = clock()
        val diff = try {
            diffs(core.box(w), since, head.base.toString())
        } catch (e: Exception) {
            Log.w(MapEngine.TAG, "vk window ${w.id}: no changes since $since: ${e.message}; fetched whole")
            return whole(core, w, now, head.base)
        }
        val fetched = clock() - t0
        val kept = workOf(w, "kept")
        val merged = workOf(w, "merged")
        try {
            runCatching { unzip(data, kept) }.onFailure {
                Log.w(MapEngine.TAG, "vk window ${w.id}: its data does not read: ${it.message}; fetched whole")
                return whole(core, w, now, head.base)
            }
            val changed = try {
                core.merge(w, kept, direct(diff), merged)
            } catch (e: IllegalStateException) {
                Log.w(MapEngine.TAG, "vk window ${w.id}: ${e.message}; fetched whole")
                return whole(core, w, now, head.base)
            }
            if (!changed) {
                data.setLastModified(now)
                failed.remove(w)
                Log.i(MapEngine.TAG, "vk window ${w.id}: nothing changed since $since (${diff.size} bytes in $fetched ms)")
                return false
            }
            return build(core, w, merged, now, "the changes since $since fetched (${diff.size} bytes) in $fetched ms, merged")
        } finally {
            kept.delete()
            merged.delete()
        }
    }

    /** What a window's data says of itself: its date, and when it was last fetched whole (the core's merges say). */
    data class Head(val base: Instant, val whole: Instant) {
        /** The data was never fetched whole (what the element packs on the phone hold of part of a window's box). */
        val never: Boolean get() = whole == Instant.EPOCH

        companion object {
            private val BASE = Regex(""""timestamp_osm_base"\s*:\s*"(\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ)"""")
            private val WHOLE = Regex(""""whole"\s*:\s*"(\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ)"""")

            /** The head of Overpass's JSON (or a merge's); null where it says no date. */
            fun of(json: ByteArray): Head? = of(String(json, 0, minOf(json.size, HEAD_BYTES), Charsets.UTF_8))

            private fun of(text: String): Head? {
                val base = BASE.find(text)?.let { runCatching { Instant.parse(it.groupValues[1]) }.getOrNull() } ?: return null
                val whole = WHOLE.find(text)?.let { runCatching { Instant.parse(it.groupValues[1]) }.getOrNull() } ?: base
                return Head(base, whole)
            }

            private const val HEAD_BYTES = 2048
        }
    }

    companion object {
        /** How long a window whose data did not come waits before it is asked for again, after its first failure. */
        const val RETRY_MS = 5 * 60 * 1000L

        /** The longest a window whose data did not come waits, however often it failed in a row: two hours. */
        const val RETRY_CAP_MS = 2 * 3600 * 1000L

        /** How long a window whose data the core refused waits before it is fetched and built again: a day. */
        const val REFUSED_MS = 24 * 3600 * 1000L

        /**
         * How long a window waits after its [times]th failure in a row: [REFUSED_MS] where the core [refused] its data,
         * else [RETRY_MS], twice as long after each failure in a row, [RETRY_CAP_MS] at most.
         */
        fun waitAfter(refused: Boolean, times: Int): Long =
            if (refused) REFUSED_MS else minOf(RETRY_MS shl (times - 1).coerceIn(0, 10), RETRY_CAP_MS)

        /**
         * How long a window whose bytes its country's tiles hold did not come waits before they are asked again, after
         * the first miss: half a minute (a range GitHub failed once, on a weak signal, answers again in seconds).
         */
        const val TILES_RETRY_MS = 30 * 1000L

        /** The longest the tiles' bytes that did not come wait, however often they missed in a row: ten minutes. */
        const val TILES_RETRY_CAP_MS = 10 * 60 * 1000L

        /**
         * How long a window no country's tiles hold waits before the tiles' lane asks them again: a minute (a list of
         * packs not to be had yet is asked again after half a minute, and a country may be kept meanwhile); the steps one
         * at a time ask them each time they take the window.
         */
        const val TILES_NONE_MS = 60 * 1000L

        /**
         * How long a window's tiles wait after their [times]th miss in a row: [TILES_NONE_MS] where [none] holds it, else
         * [TILES_RETRY_MS], twice as long after each miss in a row, [TILES_RETRY_CAP_MS] at most.
         */
        fun tilesWait(none: Boolean, times: Int): Long =
            if (none) TILES_NONE_MS else minOf(TILES_RETRY_MS shl (times - 1).coerceIn(0, 10), TILES_RETRY_CAP_MS)

        /**
         * What the map says where the core has no window of the place yet ([status]: what the windows do now; null when
         * there are none): offline, that the place is not on the phone; taking its pack from [country]'s tiles (its name,
         * where the place is a country's whose tiles the core draws), or its data from OpenStreetMap's servers (or
         * Atlas's own packs of them); building it; or waiting [remainingMs] for the servers (or, where the sources switch
         * Overpass off, [overpassOff], that no pack holds the place), or after the core refused its data. Null where the
         * windows rest.
         */
        fun line(online: Boolean, status: Status?, remainingMs: Long, country: String?, overpassOff: Boolean = false): String? {
            if (!online) return "Offline · this area is not on the phone yet"
            return when (status) {
                null, Status.Idle -> null
                is Status.Fetching -> when {
                    !status.tiles -> "Getting this area from OpenStreetMap…"
                    country != null -> "Getting this area from the $country map…"
                    else -> "Getting this area's map…"
                }
                is Status.Building -> "Building the map here…"
                // in line behind other windows: the pill's words of a map on its way (App's chip reads the wait's step)
                is Status.InLine -> "Getting this area's map…"
                is Status.Waiting -> when {
                    status.refused -> "This area's data could not be built"
                    overpassOff -> "No pack holds this area, and Overpass is switched off"
                    else -> "OpenStreetMap's servers are busy · trying again in %d min".format(Locale.getDefault(), ((remainingMs + 59_999L) / 60_000L).coerceAtLeast(1L))
                }
            }
        }

        /**
         * What the map says while the app fetches the pack of the place it shows ([name]; [done] of [bytes], either
         * not known where it is not positive): which map is on its way and how far, where the windows' own line said
         * only that the area was being fetched (13 November; until then the windows' step fetched the pack itself).
         */
        fun packLine(name: String, done: Long, bytes: Long): String =
            if (bytes > 0 && done >= 0) "Downloading the map of %s… %d %%".format(Locale.getDefault(), name, (done * 100 / bytes).coerceIn(0, 100)) else "Downloading the map of $name…"

        /** How old a window's data may grow before it is built again: a week. */
        const val REFRESH_MS = 7 * 24 * 3600 * 1000L

        /**
         * The most levels' tiles a step takes ([step]: twice a second), and how long it goes on taking them, ms: a far
         * view's few dozen come in a few seconds, each a range of its own, and the windows wait at most that long.
         */
        const val LEVELS_PER_STEP = 8
        const val LEVELS_STEP_MS = 1_500L

        /** The level of the places' windows (load::window_level); a frame cell's levels' tiles are coarser. */
        const val WINDOW_LEVEL = 14

        /**
         * The window that holds the place at [p], as the core finds its camera target's (scene::World::want_windows:
         * tiles::tile_of at [WINDOW_LEVEL] of the target rounded to the grid, tiles::grid_round): the tile whose grid
         * box holds the grid point, west edge ≤ lon < east edge and south edge ≤ lat < north edge, each edge the grid
         * integer nearest the tile's (rendertiles' Grid, whose edges mapcorecheck's L0DecodeTest holds to the core's).
         * Mercator's tile of the point itself parts from it within half a grid step (5 mm) of an edge, where the
         * place's window would be one the core does not want.
         */
        fun windowAt(p: LatLon): MapCore.Window {
            if (p.lat.isFinite()) return Mercator.tileAt(p, WINDOW_LEVEL).let { MapCore.Window(it.z, it.x, it.y) }
            val z = WINDOW_LEVEL
            val n = 1 shl z
            val lat = Math.round(p.lat * GRID)
            val lon = Math.round(p.lon * GRID)
            val near = Mercator.tileAt(LatLon(lat / GRID, lon / GRID), z)
            var x = near.x
            while (x > 0 && lon < colEdge(z, x)) x--
            while (x < n - 1 && lon >= colEdge(z, x + 1)) x++
            var y = near.y
            while (y > 0 && lat >= rowEdge(z, y)) y--
            while (y < n - 1 && lat < rowEdge(z, y + 1)) y++
            return MapCore.Window(z, x, y)
        }

        /** The grid's integers a degree (tiles::grid_round's). */
        private const val GRID = 1e7

        /** Column [x]'s west edge at zoom [z] on the grid (the core's tiles::column_edge, Grid.colEdge). */
        private fun colEdge(z: Int, x: Int): Long = Math.round((x.toDouble() / (1 shl z) * 360.0 - 180.0) * GRID)

        /** Row [y]'s north edge at zoom [z] on the grid (the core's tiles::row_edge, Grid.rowEdge). */
        private fun rowEdge(z: Int, y: Int): Long =
            Math.round(Math.toDegrees(StrictMath.atan(StrictMath.sinh(Math.PI - 2.0 * Math.PI * y / (1 shl z)))) * GRID)

        /** How long ago a window's data may have been fetched whole before it is fetched whole again: four weeks. */
        const val WHOLE_MS = 28 * 24 * 3600 * 1000L

        /**
         * How far before the kept data's date the changes are asked from: an edit whose time lies before that date can
         * reach a server's data after it (an upload committed after the minute it began), and is then among the changes.
         */
        const val MARGIN_MS = 30 * 60 * 1000L

        private val NAME = Regex("""(\d+)-(\d+)-(\d+)\.atlas""")

        /**
         * What the windows' folder [dir] holds of the places whose middle lies in [box] (south, west, north, east; all
         * where null): the places taken from a country's tiles, those built here from their data, and the bytes they take
         * with the data kept beside them. For the Maps board, which shows what the map took as it was looked at.
         */
        fun kept(dir: File?, box: DoubleArray? = null): Kept {
            var tiled = 0
            var built = 0
            var bytes = 0L
            for (f in dir?.listFiles().orEmpty()) {
                val w = windowOf(f) ?: continue
                if (box != null) {
                    val n = (1 shl w.z).toDouble()
                    val lon = (w.x + 0.5) / n * 360.0 - 180.0
                    val lat = Math.toDegrees(Math.atan(Math.sinh(Math.PI * (1.0 - 2.0 * (w.y + 0.5) / n))))
                    if (lat < box[0] || lon < box[1] || lat > box[2] || lon > box[3]) continue
                }
                val base = "${w.z}-${w.x}-${w.y}"
                bytes += f.length() + File(dir, "$base.json.gz").length()
                // a frame cell's level's tile: its bytes, not a place
                if (w.z != WINDOW_LEVEL) continue
                if (File(dir, "$base.tiles").exists()) tiled++ else built++
            }
            return Kept(tiled, built, bytes)
        }

        /** The window a file of the windows' folder holds, by its name; null for another file. */
        fun windowOf(file: File): MapCore.Window? {
            val m = NAME.matchEntire(file.name) ?: return null
            val (z, x, y) = m.destructured
            return MapCore.Window(z.toInt(), x.toInt(), y.toInt())
        }

        private fun direct(bytes: ByteArray): ByteBuffer = ByteBuffer.allocateDirect(bytes.size).put(bytes).flip() as ByteBuffer

        /** Writes [bytes] into [file], by a file beside it renamed once whole. */
        internal fun write(file: File, bytes: ByteArray) {
            val part = File(file.path + ".part")
            part.writeBytes(bytes)
            if (!part.renameTo(file)) {
                part.delete()
                throw java.io.IOException("$part could not be renamed")
            }
        }

        /** Gzips the data in [json] into [file], by a file beside it renamed once whole. */
        internal fun keep(json: File, file: File) {
            val part = File(file.path + ".part")
            json.inputStream().buffered(1 shl 16).use { input ->
                GZIPOutputStream(part.outputStream().buffered(1 shl 16), 1 shl 16).use { input.copyTo(it, 1 shl 16) }
            }
            if (!part.renameTo(file)) {
                part.delete()
                throw java.io.IOException("$part could not be renamed")
            }
        }

        /** What a window's data file says of itself, from its first bytes ([zipped]: a kept one, gzipped). */
        internal fun headOf(file: File, zipped: Boolean = true): Head? =
            (if (zipped) GZIPInputStream(file.inputStream(), 1 shl 12) else file.inputStream()).use { input ->
                val head = ByteArray(2048)
                var n = 0
                while (n < head.size) {
                    val r = input.read(head, n, head.size - n)
                    if (r < 0) break
                    n += r
                }
                Head.of(head.copyOf(n))
            }

        /** A kept data file unzipped into [into], for the core to map. */
        internal fun unzip(file: File, into: File) {
            GZIPInputStream(file.inputStream().buffered(1 shl 16), 1 shl 16).use { input ->
                into.outputStream().buffered(1 shl 16).use { input.copyTo(it, 1 shl 16) }
            }
        }
    }
}
