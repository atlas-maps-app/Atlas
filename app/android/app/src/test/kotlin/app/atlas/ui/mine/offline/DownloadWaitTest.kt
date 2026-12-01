package app.atlas.ui.mine.offline

import android.system.ErrnoException
import android.system.OsConstants
import androidx.work.Constraints
import androidx.work.Data
import androidx.work.NetworkType
import androidx.work.WorkInfo
import app.atlas.ui.kit.Problem
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import java.io.IOException
import java.net.UnknownHostException
import java.util.UUID

/**
 * M1: a region's card reads WorkManager's own record of its work, which is still there after the process died and came
 * back, with the kind of a failure the worker left in it.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34])
class DownloadWaitTest {
    private val now = 1_800_000_000_000L

    private fun info(
        state: WorkInfo.State,
        network: NetworkType,
        attempt: Int = 0,
        next: Long = Long.MAX_VALUE,
        stop: Int = WorkInfo.STOP_REASON_NOT_STOPPED,
        tags: Set<String> = setOf(WorkRegionScheduler.TAG),
        output: Data = Data.EMPTY,
    ) = WorkInfo(UUID.randomUUID(), state, tags, output, Data.EMPTY, attempt, 0, Constraints.Builder().setRequiredNetworkType(network).build(), 0L, null, next, stop)

    @Test
    fun theRecordReadFromWorkManagersOwn() {
        assertNull(WorkFacts.of(emptyList()))
        val f = WorkFacts.of(listOf(info(WorkInfo.State.SUCCEEDED, NetworkType.CONNECTED), info(WorkInfo.State.ENQUEUED, NetworkType.UNMETERED, attempt = 2, next = now + 5, stop = WorkInfo.STOP_REASON_CONSTRAINT_CONNECTIVITY, tags = setOf(WorkRegionScheduler.TAG, WorkRegionScheduler.UPDATE_TAG))))
        assertEquals(WorkFacts(WorkFacts.Run.QUEUED, wifiOnly = true, attempt = 2, nextRunAt = now + 5, stop = WorkFacts.Stop.CONNECTIVITY, update = true), f)
        assertEquals(true, WorkFacts.of(listOf(info(WorkInfo.State.RUNNING, NetworkType.CONNECTED, tags = setOf(WorkRegionScheduler.TAG, WorkRegionScheduler.NOW_TAG))))?.sentNow)
        assertEquals(WorkFacts.Stop.SYSTEM, WorkFacts.of(listOf(info(WorkInfo.State.ENQUEUED, NetworkType.CONNECTED, stop = WorkInfo.STOP_REASON_FOREGROUND_SERVICE_TIMEOUT)))?.stop)
        assertEquals(WorkFacts.Stop.STORAGE, WorkFacts.of(listOf(info(WorkInfo.State.ENQUEUED, NetworkType.CONNECTED, stop = WorkInfo.STOP_REASON_CONSTRAINT_STORAGE_NOT_LOW)))?.stop)
        assertEquals(WorkFacts.Stop.USER, WorkFacts.of(listOf(info(WorkInfo.State.ENQUEUED, NetworkType.CONNECTED, stop = WorkInfo.STOP_REASON_USER)))?.stop)
        assertEquals(null, WorkFacts.of(listOf(info(WorkInfo.State.ENQUEUED, NetworkType.CONNECTED)))?.nextRunAt)
        assertEquals("the newest finished", WorkFacts.Run.FAILED, WorkFacts.of(listOf(info(WorkInfo.State.SUCCEEDED, NetworkType.CONNECTED), info(WorkInfo.State.FAILED, NetworkType.CONNECTED)))?.run)
    }

    @Test
    fun aFailedRunLeavesItsKindInTheRecord() {
        fun kindAfter(e: Throwable?) = WorkFacts.of(listOf(info(WorkInfo.State.FAILED, NetworkType.CONNECTED, output = WorkFacts.failureOutput(e))))?.kind
        assertEquals(Problem.OFFLINE, kindAfter(IOException("could not fetch", UnknownHostException("packs.example"))))
        assertEquals(Problem.NO_SPACE, kindAfter(IOException("write failed", ErrnoException("write", OsConstants.ENOSPC))))
        assertEquals(Problem.OTHER, kindAfter(null))
        assertNull("a kind this Atlas does not know", WorkFacts.of(listOf(info(WorkInfo.State.FAILED, NetworkType.CONNECTED, output = Data.Builder().putString(WorkFacts.KIND, "GONE_NOW").build())))?.kind)
    }
}
