package app.atlas.ui.mine.offline

import android.content.Context
import androidx.work.Data
import androidx.work.NetworkType
import androidx.work.WorkInfo
import androidx.work.WorkManager
import app.atlas.ui.kit.Problem
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.map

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
