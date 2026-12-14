package app.atlas.ui.mine.offline

import android.content.Context
import android.content.res.Resources
import androidx.work.Data
import androidx.work.NetworkType
import androidx.work.WorkInfo
import androidx.work.WorkManager
import app.atlas.R
import app.atlas.ui.kit.Failure
import app.atlas.ui.kit.Problem
import app.atlas.ui.kit.SizeWords
import app.atlas.ui.kit.TimeLeft
import app.atlas.ui.mine.SettingsModel
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.map
import java.time.Instant
import java.time.ZoneId

/**
 * WorkManager's own record of a region's work, as a card needs it (the loading states, batch 2, M1): read from
 * `getWorkInfosForUniqueWork("region-$id")` by [of], so the card says what is true after the process died and came back,
 * with no flag in memory and no field stored of the app's own.
 */
data class WorkFacts(
    val run: Run,
    /** The work waits for an unmetered network ("Wi-Fi only" when it was queued, and no "Download now" since). */
    val wifiOnly: Boolean,
    /** How many times it has run before; 0 for work that has not run yet. */
    val attempt: Int,
    /** When WorkManager means to run it next, on the wall clock (ms), or null where it does not say. */
    val nextRunAt: Long?,
    /** Why the system stopped its last run, if it did. */
    val stop: Stop,
    /** Sent on any network by the person's "Download now" (M5), whatever "Wi-Fi only" says. */
    val sentNow: Boolean = false,
    /** An update of the region's stale layers, not a download of what it lacks. */
    val update: Boolean = false,
    /** The kind of failure a failed run ended with, as the worker wrote it in its output ([failureOutput]). */
    val kind: Problem? = null,
) {
    enum class Run { QUEUED, RUNNING, SUCCEEDED, FAILED, CANCELLED }

    /** Why a run was stopped, as the card tells it apart: not at all, the network gone, the space low, the person, the system. */
    enum class Stop { NONE, CONNECTIVITY, STORAGE, USER, SYSTEM }

    companion object {
        /** Where a failed run's kind goes in its output. */
        const val KIND = "kind"

        /**
         * The facts of the region's unique work from its [infos] (WorkManager keeps finished ones a while): the one not
         * finished if there is one, else the newest; null with none.
         */
        fun of(infos: List<WorkInfo>): WorkFacts? {
            val info = infos.firstOrNull { !it.state.isFinished } ?: infos.lastOrNull() ?: return null
            return WorkFacts(
                run = when (info.state) {
                    WorkInfo.State.ENQUEUED, WorkInfo.State.BLOCKED -> Run.QUEUED
                    WorkInfo.State.RUNNING -> Run.RUNNING
                    WorkInfo.State.SUCCEEDED -> Run.SUCCEEDED
                    WorkInfo.State.FAILED -> Run.FAILED
                    WorkInfo.State.CANCELLED -> Run.CANCELLED
                },
                wifiOnly = info.constraints.requiredNetworkType == NetworkType.UNMETERED,
                attempt = info.runAttemptCount,
                nextRunAt = info.nextScheduleTimeMillis.takeIf { it in 1 until Long.MAX_VALUE },
                stop = when (info.stopReason) {
                    WorkInfo.STOP_REASON_NOT_STOPPED, WorkInfo.STOP_REASON_UNKNOWN -> Stop.NONE
                    WorkInfo.STOP_REASON_CONSTRAINT_CONNECTIVITY -> Stop.CONNECTIVITY
                    WorkInfo.STOP_REASON_CONSTRAINT_STORAGE_NOT_LOW -> Stop.STORAGE
                    WorkInfo.STOP_REASON_CANCELLED_BY_APP, WorkInfo.STOP_REASON_USER -> Stop.USER
                    else -> Stop.SYSTEM
                },
                sentNow = WorkRegionScheduler.NOW_TAG in info.tags,
                update = WorkRegionScheduler.UPDATE_TAG in info.tags,
                kind = info.outputData.getString(KIND)?.let { k -> Problem.entries.firstOrNull { it.name == k } },
            )
        }

        /** What a run that failed with [e] leaves in WorkManager's record: its kind, so a card can say it after the process died. */
        fun failureOutput(e: Throwable?): Data = Data.Builder().putString(KIND, (e?.let { Problem.of(it) } ?: Problem.OTHER).name).build()
    }
}

/** Where a card reads its region's work record from: WorkManager's own in the app ([WorkManagerRecords]), fixed ones in tests. */
fun interface WorkRecords {
    fun of(id: String): Flow<WorkFacts?>
}

/** WorkManager's record of region [id]'s unique work, as [WorkRegionScheduler] names it. */
class WorkManagerRecords(private val context: Context) : WorkRecords {
    override fun of(id: String): Flow<WorkFacts?> =
        WorkManager.getInstance(context).getWorkInfosForUniqueWorkFlow(WorkRegionScheduler.work(id)).map { WorkFacts.of(it) }
}

/** Everything a region's card reads its state from: the work's record, the phone's network and space, the engine's run. */
data class DownloadFacts(
    /** The work's record; null where there is none (never asked, or long finished). */
    val work: WorkFacts?,
    val online: Boolean,
    val metered: Boolean,
    /** The region's layers are all on the phone. */
    val complete: Boolean,
    /** The engine's progress while a run is at work here, in this process. */
    val progress: RegionProgress? = null,
    /** The run builds the region's map on the phone (no pack): no parts can be promised. */
    val building: Boolean = false,
    /** The last run's failure, as the engine kept it in this process. */
    val failure: Failure? = null,
    /** What the region still has to fetch, in bytes, and whether that is a guess; null where unknown. */
    val bytesLeft: Long? = null,
    val guess: Boolean = false,
    /** The bytes free where the region is written; null where unknown. */
    val freeBytes: Long? = null,
    /** The size of the volume the region is written to, for the room Android keeps ([DownloadWait.reserve]); null where unknown. */
    val volumeBytes: Long? = null,
)

/**
 * What a region's card says of its download (M2): one state, from [DownloadFacts] alone, so that each is tested on
 * facts. There is no "another download first": each region is its own work, and they run side by side.
 */
sealed interface DownloadWait {
    /** Nothing to wait for: the region is all on the phone, and no work of it is queued, running or failed. */
    data object None : DownloadWait

    /** At work: the bar and its figure. */
    data class Running(val progress: RegionProgress) : DownloadWait

    /** Building the map on the phone (M8): the time gone by, no bar. */
    data object Building : DownloadWait

    /** "Wi-Fi only" holds it on mobile data: with "Download now" for this one (M5), its size on the button. */
    data class WaitingForWifi(val bytes: Long?, val guess: Boolean) : DownloadWait

    /** No network at all. */
    data object WaitingForConnection : DownloadWait

    /**
     * The region does not fit in the free space with the room Android keeps ([reserve]), [neededBytes] more than there
     * is where known: still [queued] (Android holds it, and it goes on once there is room), or ended for it (the person
     * tries again once there is).
     */
    data class NoSpace(val neededBytes: Long?, val queued: Boolean) : DownloadWait

    /** WorkManager runs it again by itself at [atMs] (wall clock): the card says when, and "Try now" starts it now (M3). */
    data class RetryAt(val atMs: Long) : DownloadWait

    /** The system stopped it (its time used, the phone's state): it goes on by itself. */
    data object StoppedBySystem : DownloadWait

    /** Queued with nothing holding it: Android starts it when it will. */
    data object Queued : DownloadWait

    /**
     * Ended for good, the tries spent: its [kind] in plain words, the raw text behind a details line where this process
     * still has it ([failure]), and "Try again", here and only here.
     */
    data class Failed(val kind: Problem, val failure: Failure?) : DownloadWait

    /**
     * Not all on the phone, with no work queued or running and no failure known: stopped by the person (cancelled), or
     * a record Android has since pruned. "Download the rest" takes it on from where it stopped.
     */
    data object Stopped : DownloadWait

    companion object {
        /** Android's reserve at most, and its share of the volume ([reserve]). */
        const val RESERVE_MAX = 500L * 1024 * 1024
        const val RESERVE_PERCENT = 5

        /**
         * The room Android keeps before it calls the storage low and holds work that needs storage not low, as the
         * region's does (`RegionWorker`'s constraints): the smaller of [RESERVE_PERCENT] % of the volume and
         * [RESERVE_MAX], or that most where the volume's size is not known. Estimate: AOSP's default
         * (`StorageManager.getStorageLowBytes`, from `sys_storage_threshold_percentage` and
         * `sys_storage_threshold_max_bytes`), which a maker may set otherwise.
         */
        fun reserve(volumeBytes: Long?): Long = volumeBytes?.let { minOf(it * RESERVE_PERCENT / 100, RESERVE_MAX) } ?: RESERVE_MAX

        /** The card's state at [nowMs] (wall clock) from [f]. */
        fun of(f: DownloadFacts, nowMs: Long): DownloadWait {
            val reserve = reserve(f.volumeBytes)
            // what is missing of the room the work needs: its bytes left, and the room Android keeps once they are written
            val short = f.bytesLeft?.takeIf { it > 0 }?.let { left -> f.freeBytes?.let { free -> (left + reserve - free).takeIf { it > 0 } } }
            // Android holds the work while the storage is low, whatever its size: of a size not known, no figure
            val held = short != null || (f.bytesLeft == null && f.freeBytes != null && f.freeBytes <= reserve)
            val w = f.work ?: return ended(f, null, held, short)
            return when (w.run) {
                WorkFacts.Run.SUCCEEDED, WorkFacts.Run.CANCELLED -> ended(f, null, held, short)
                WorkFacts.Run.FAILED -> ended(f, w.kind ?: Problem.OTHER, held, short)
                WorkFacts.Run.RUNNING -> when {
                    f.building -> Building
                    // the engine's own flag of a region asked for and not begun says nothing once the record says it runs
                    f.progress != null && !f.progress.waiting -> Running(f.progress)
                    else -> Running(RegionProgress(null, 0f))
                }
                WorkFacts.Run.QUEUED -> when {
                    held || w.stop == WorkFacts.Stop.STORAGE -> NoSpace(short, queued = true)
                    !f.online -> WaitingForConnection
                    w.wifiOnly && f.metered -> WaitingForWifi(f.bytesLeft, f.guess)
                    w.attempt > 0 && w.stop == WorkFacts.Stop.NONE && w.nextRunAt != null && w.nextRunAt > nowMs -> RetryAt(w.nextRunAt)
                    w.stop == WorkFacts.Stop.SYSTEM -> StoppedBySystem
                    else -> Queued
                }
            }
        }

        /**
         * A region with no work queued or running: on the phone, ended for lack of room ([held], [short] more needed where
         * known), failed ([recorded] is the kind its record kept, null where the run did not fail), or else stopped.
         */
        private fun ended(f: DownloadFacts, recorded: Problem?, held: Boolean, short: Long?): DownloadWait {
            val kind = f.failure?.kind ?: recorded
            return when {
                f.complete && kind == null -> None
                held || kind == Problem.NO_SPACE -> NoSpace(short, queued = false)
                kind != null -> Failed(kind, f.failure)
                else -> Stopped
            }
        }
    }
}

/** What a card offers for its download's state: each named for what it does (M3). */
enum class DownloadAction {
    /** Stops the download and drops it from the queue. */
    CANCEL,

    /** Sends this one download on mobile data now, the setting left as it is (M5); its button carries the size. */
    DOWNLOAD_NOW,

    /** Starts now a download WorkManager would run again by itself later. */
    TRY_NOW,

    /** Starts again a download that ended unfinished, with nothing queued to run it. */
    TRY_AGAIN,

    /** Takes on a download the person stopped, from where it stopped. */
    DOWNLOAD_REST,
}

/** The words and actions of a card's download state, apart from the screen so that each is tested. */
object DownloadWords {
    /**
     * The state on the card's chip, in the card's own lowercase voice ("waiting for Wi-Fi", "trying again at 14:05"),
     * or null where the card shows its bar or its check. A time of day as the setting says ([twelve]), in [zone].
     */
    fun chip(res: Resources, w: DownloadWait, twelve: Boolean, zone: ZoneId): String? = when (w) {
        DownloadWait.None, is DownloadWait.Running -> null
        DownloadWait.Building -> res.getString(R.string.mine_wait_building)
        is DownloadWait.WaitingForWifi -> res.getString(R.string.mine_offline_waiting_wifi)
        DownloadWait.WaitingForConnection -> res.getString(R.string.mine_offline_waiting_net)
        is DownloadWait.NoSpace -> w.neededBytes?.let { res.getString(R.string.mine_wait_space, SizeWords.of(res, it)) } ?: res.getString(R.string.mine_wait_space_bare)
        is DownloadWait.RetryAt -> Instant.ofEpochMilli(w.atMs).atZone(zone).let { res.getString(R.string.mine_wait_retry_at, SettingsModel.clock(it.hour, it.minute, twelve)) }
        DownloadWait.StoppedBySystem -> res.getString(R.string.mine_wait_system)
        DownloadWait.Queued -> res.getString(R.string.mine_wait_queued)
        is DownloadWait.Failed, DownloadWait.Stopped -> res.getString(R.string.mine_offline_stopped)
    }

    /**
     * What happens next, as the open card says it under the chip: a failure's cause and next step in the kit's words
     * (K2), or how a paused or queued download goes on; null where the chip and the actions say it all.
     */
    fun detail(res: Resources, w: DownloadWait): String? = when (w) {
        DownloadWait.StoppedBySystem -> res.getString(R.string.mine_wait_system_next)
        DownloadWait.Queued -> res.getString(R.string.mine_wait_queued_next)
        is DownloadWait.NoSpace -> if (w.queued) res.getString(R.string.mine_wait_space_next) else Problem.NO_SPACE.next(res)
        // with no raw text at hand (the process died since), "the details say what happened" would point at nothing
        is DownloadWait.Failed -> if (w.failure == null && w.kind == Problem.OTHER) w.kind.words(res) else "${w.kind.words(res)} · ${w.kind.next(res)}"
        DownloadWait.None, is DownloadWait.Running, DownloadWait.Building, is DownloadWait.WaitingForWifi,
        DownloadWait.WaitingForConnection, is DownloadWait.RetryAt, DownloadWait.Stopped -> null
    }

    /**
     * What the card offers in state [w]. "Try again" only where the download ended unfinished and nothing is queued to
     * run it (M2), never beside a retry WorkManager will make by itself (M3).
     */
    fun actions(w: DownloadWait): List<DownloadAction> = when (w) {
        DownloadWait.None -> emptyList()
        is DownloadWait.Running, DownloadWait.Building, DownloadWait.WaitingForConnection, DownloadWait.StoppedBySystem,
        DownloadWait.Queued -> listOf(DownloadAction.CANCEL)
        is DownloadWait.WaitingForWifi -> listOf(DownloadAction.DOWNLOAD_NOW, DownloadAction.CANCEL)
        is DownloadWait.NoSpace -> listOf(if (w.queued) DownloadAction.CANCEL else DownloadAction.TRY_AGAIN)
        is DownloadWait.RetryAt -> listOf(DownloadAction.TRY_NOW, DownloadAction.CANCEL)
        is DownloadWait.Failed -> listOf(DownloadAction.TRY_AGAIN)
        DownloadWait.Stopped -> listOf(DownloadAction.DOWNLOAD_REST)
    }

    /** "Download now · 640 MB", "Download now · at least 12 MB": the size on the button (M5), none where unknown. */
    fun downloadNow(res: Resources, w: DownloadWait.WaitingForWifi): String =
        w.bytes?.let { res.getString(R.string.mine_wait_download_now, SizeWords.of(res, it, w.guess)) } ?: res.getString(R.string.mine_wait_download_now_bare)

    /**
     * The one figure under the bar while it runs (M6), on the card and in the notification, which says the card's line:
     * the size left ("120 MB left") until the time left can be trusted ([secondsLeft], from the kit's [TimeLeft] fed with
     * the bytes done), then the time left ("about 2 min left"). Where the size is a guess, only the size, as the bound it
     * is ("at least 12 MB left"): a time from a lower bound would be no estimate. No percentage. Null where nothing is
     * left to count.
     */
    fun figure(res: Resources, secondsLeft: Long?, bytesLeft: Long?, guess: Boolean = false): String? = when {
        secondsLeft != null && !guess -> TimeLeft.words(res, secondsLeft)
        bytesLeft != null && bytesLeft > 0 -> res.getString(R.string.mine_wait_left, SizeWords.of(res, bytesLeft, guess))
        else -> null
    }
}

/**
 * What "Wi-Fi only" asks of a region's work (M4), read whenever the setting, the record or the network changes: null to
 * leave the work as it is, else the network rule to queue it again with (true: Wi-Fi only).
 * - Switched off: a download that waits for Wi-Fi goes on now, on any network. One that runs on Wi-Fi is left to run.
 * - Switched on: a download queued on any network waits for Wi-Fi, and one running on mobile data stops to wait for it,
 *   but for one the person sent with "Download now" (M5), which keeps its network.
 */
fun wifiOnlyFor(work: WorkFacts?, setting: Boolean, metered: Boolean): Boolean? {
    if (work == null || (work.run != WorkFacts.Run.QUEUED && work.run != WorkFacts.Run.RUNNING)) return null
    return when {
        !setting && work.wifiOnly && work.run == WorkFacts.Run.QUEUED -> false
        setting && !work.wifiOnly && !work.sentNow && (work.run == WorkFacts.Run.QUEUED || metered) -> true
        else -> null
    }
}
