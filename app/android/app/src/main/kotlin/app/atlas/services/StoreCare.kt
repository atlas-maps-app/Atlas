package app.atlas.services

import android.util.Log
import app.atlas.geo.LatLon
import app.atlas.search.NationalParks
import app.atlas.search.PlaceStore
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineDispatcher
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch
import java.util.IdentityHashMap

/**
 * What Atlas does for a region's place store once it is attached, through that store alone, the one connection on its
 * file (the app maintainer, 19 November): files it anew where it was filed under other category rules, then, once the
 * phone is online, keeps its country's national parks in it where it has none. One job a store, one writer at a time,
 * and [changed] after each, so what was built from the store is built again.
 *
 * [stop] ends a store's job before the store is closed: a job never writes through a closed store, and nothing in it
 * reaches the scope's handler. Each step's failure is caught by itself and written to the log with the store's file
 * (the app maintainer, 23 November, round 1d's point 2: a refile that throws leaves the parks their turn); a step that
 * failed is not tried again for that store.
 * [keepParks] says how many parks it wrote, and is null where Atlas asks nothing online; [changed] follows it only
 * where it wrote one.
 */
class StoreCare(
    private val scope: CoroutineScope,
    private val online: Flow<Boolean>,
    private val keepParks: (suspend (LatLon, PlaceStore) -> Int)?,
    private val changed: () -> Unit,
    private val io: CoroutineDispatcher = Dispatchers.IO,
) {
    private val jobs = IdentityHashMap<PlaceStore, Job>()

    /** Starts [store]'s job where there is something to do. */
    fun start(store: PlaceStore) {
        val (refile, parks) = try {
            store.needsRefile to (keepParks != null && store.meta(NationalParks.KEPT) == null)
        } catch (_: Throwable) {
            return
        }
        if (!refile && !parks) return
        val job = scope.launch(io) {
            if (refile) step(store, "filing anew") {
                store.refile()
                changed()
            }
            if (parks && keepParks != null) step(store, "national parks") {
                online.first { it }
                val at = store.bounds?.center ?: return@step
                if (keepParks.invoke(at, store) > 0) changed()
            }
        }
        synchronized(jobs) { jobs[store] = job }
        job.invokeOnCompletion { synchronized(jobs) { if (jobs[store] === job) jobs.remove(store) } }
    }

    /**
     * Runs one step of [store]'s job: everything but a cancellation ends the step, is written to the log and reaches
     * no handler (S3: an Error of a keep included). A step whose job was stopped while it ran failed by the stop (the
     * refile cannot be cancelled, and runs on into the store [stop] let close): that is no failure of the step, and the
     * job ends without a word (round 1e's C7).
     */
    private suspend fun step(store: PlaceStore, what: String, block: suspend () -> Unit) {
        try {
            block()
        } catch (e: CancellationException) {
            throw e
        } catch (e: Throwable) {
            currentCoroutineContext().ensureActive()
            Log.w(TAG, "$what of ${store.file}: ${e.javaClass.name}: ${e.message}")
        }
    }

    /** Whether [store] has a job that has not ended (tests). */
    internal fun has(store: PlaceStore): Boolean = synchronized(jobs) { jobs[store]?.isActive == true }

    /** Ends [store]'s job, if it has one; called before the store is closed. The job, cancelled, to wait for (tests). */
    fun stop(store: PlaceStore): Job? = synchronized(jobs) { jobs.remove(store) }?.also { it.cancel() }

    private companion object {
        const val TAG = "StoreCare"
    }
}
