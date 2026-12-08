package app.atlas.ui.mine.offline

import android.content.Context
import androidx.test.core.app.ApplicationProvider
import androidx.work.Data
import androidx.work.ForegroundUpdater
import androidx.work.ListenableWorker
import androidx.work.ProgressUpdater
import androidx.work.WorkerFactory
import androidx.work.WorkerParameters
import androidx.work.impl.utils.taskexecutor.SerialExecutor
import androidx.work.impl.utils.taskexecutor.TaskExecutor
import app.atlas.services
import app.atlas.services.RegionLayer
import app.atlas.testing.tilesClient
import app.atlas.tiles.PackDownloader
import app.atlas.ui.kit.Problem
import app.atlas.ui.mine.MineFixtures
import com.google.common.util.concurrent.ListenableFuture
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import java.net.UnknownHostException
import java.time.Instant
import java.util.UUID
import java.util.concurrent.Executor
import java.util.concurrent.TimeUnit

/**
 * The worker itself, run as WorkManager would run it (built here, as `work-testing` is not in the build): a run that
 * fails for good leaves its kind in its record, so the card says the cause after the process died (M1). No network is
 * touched: the region's places come from an import that cannot look up its server's name.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34])
class RegionWorkerTest {
    private val context: Context = ApplicationProvider.getApplicationContext()
    private val now = Instant.parse("2026-12-07T12:00:00Z")

    /** A future already done: the worker's notification and progress go nowhere here. */
    private object Done : ListenableFuture<Void> {
        override fun addListener(listener: Runnable, executor: Executor) = executor.execute(listener)
        override fun cancel(mayInterruptIfRunning: Boolean) = false
        override fun isCancelled() = false
        override fun isDone() = true
        override fun get(): Void? = null
        override fun get(timeout: Long, unit: TimeUnit): Void? = null
    }

    /** The worker for region [id] on its run number [attempt] (WorkManager counts the runs before this one). */
    private fun worker(id: String, attempt: Int): RegionWorker {
        val direct = Executor { it.run() }
        val tasks = object : TaskExecutor {
            override fun getMainThreadExecutor(): Executor = direct
            override fun getSerialTaskExecutor(): SerialExecutor = object : SerialExecutor {
                override fun hasPendingTasks() = false
                override fun execute(command: Runnable) = command.run()
            }
            override fun getCoroutineScope(): CoroutineScope = CoroutineScope(Dispatchers.Unconfined)
        }
        val factory = object : WorkerFactory() {
            override fun createWorker(appContext: Context, workerClassName: String, workerParameters: WorkerParameters): ListenableWorker? = null
        }
        val params = WorkerParameters(
            UUID.randomUUID(), Data.Builder().putString(RegionWorker.ID, id).build(), listOf(WorkRegionScheduler.TAG),
            WorkerParameters.RuntimeExtras(), attempt, 0, direct, Dispatchers.Unconfined, tasks, factory,
            ProgressUpdater { _, _, _ -> Done }, ForegroundUpdater { _, _, _ -> Done },
        )
        return RegionWorker(context, params)
    }

    /** A region that wants its places only, with no pack for them: the engine imports them, and the import is offline. */
    private fun offlineRegion(): String {
        val s = context.services
        s.mine.useDeps(
            RegionDeps(
                packs = { emptyList() },
                packDownloader = PackDownloader(client = tilesClient),
                importPlaces = { _, _, _, _ -> throw UnknownHostException("overpass-api.de") },
                segments = s.segments,
                clock = { now.toEpochMilli() },
            ),
        )
        val id = RegionEngine.idFor("Haarlem")
        s.mine.files.save(RegionMeta(id, "Haarlem", MineFixtures.HAARLEM, now.toEpochMilli(), now.toEpochMilli(), wanted = setOf(RegionLayer.PLACES)))
        return id
    }

    @Test
    fun aRunThatFailsForGoodLeavesItsKindInTheRecord() = runBlocking {
        val id = offlineRegion()
        // the fifth run is the last: it fails rather than asking to be run again
        val result = worker(id, attempt = 5).doWork()
        assertTrue("$result", result is ListenableWorker.Result.Failure)
        assertEquals(Problem.OFFLINE.name, result.outputData.getString(WorkFacts.KIND))
    }

    @Test
    fun aRunWithTriesLeftAsksToBeRunAgain() = runBlocking {
        val id = offlineRegion()
        val result = worker(id, attempt = 1).doWork()
        assertTrue("$result", result is ListenableWorker.Result.Retry)
    }
}
