package app.atlas.search

import app.atlas.geo.LatLon
import app.atlas.model.OsmId
import app.atlas.model.OsmType
import app.atlas.model.Place
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import kotlin.concurrent.thread
import kotlin.concurrent.withLock

/**
 * What a writer writes on the store's own connection waits for the store's lock (the app maintainer, 19 November, S1):
 * the parks' mark is written through the attached store, beside the readers and the hand's close.
 */
class StoreLockTest {
    @get:Rule
    val tmp = TemporaryFolder()

    @Test
    fun aMetaWriteWaitsForTheStoresLock() {
        PlaceStore.inMemory().use { s ->
            s.writer().use { w ->
                val held = CountDownLatch(1)
                val release = CountDownLatch(1)
                val holder = thread { s.lock.withLock { held.countDown(); release.await(30, TimeUnit.SECONDS) } }
                val done = CountDownLatch(1)
                var writer: Thread? = null
                try {
                    assertTrue(held.await(5, TimeUnit.SECONDS))
                    val putting = thread { w.putMeta("x", "y"); done.countDown() }
                    writer = putting
                    // the writer either queues on the lock (right) or finishes without it (wrong): wait for one of the two
                    val until = System.nanoTime() + TimeUnit.SECONDS.toNanos(10)
                    while (!s.lock.hasQueuedThread(putting) && done.count > 0 && System.nanoTime() < until) Thread.sleep(1)
                    assertEquals("the meta was written while another thread held the store's lock", 1L, done.count)
                    assertTrue("the writer waits for the lock", s.lock.hasQueuedThread(putting))
                } finally {
                    // let go whatever the asserts said, so a failure is a failure and not a hung test
                    release.countDown()
                    holder.join(10_000)
                    writer?.join(10_000)
                }
                assertTrue(done.await(10, TimeUnit.SECONDS))
                w.commit()
            }
            assertEquals("y", s.meta("x"))
        }
    }

    /**
     * The store's close waits for a writer inside its batch (S5: B2's "nothing written after the close" rests on it),
     * and what the batch had not committed is not in the file.
     */
    @Test
    fun aCloseWaitsForAWriterInsideItsBatchAndNothingIsWrittenAfterIt() {
        val f = tmp.newFile("s.db").apply { delete() }
        fun cafe(id: Long) = Place(OsmId(OsmType.NODE, id), LatLon(52.37 + id * 1e-5, 4.88), mapOf("amenity" to "cafe", "name" to "C$id"))
        PlaceStore.open(f).use { it.importPlaces((1L..3L).map(::cafe), regionName = "R") }
        val s = PlaceStore.open(f, refile = false)
        val w = s.writer()
        w.add(cafe(9))
        val entered = CountDownLatch(1)
        val release = CountDownLatch(1)
        // a step of the batch, as each of the writer's steps runs: under the store's lock
        val step = thread { s.locked { entered.countDown(); release.await(30, TimeUnit.SECONDS) } }
        var closer: Thread? = null
        try {
            assertTrue(entered.await(5, TimeUnit.SECONDS))
            val closing = thread { s.close() }
            closer = closing
            val until = System.nanoTime() + TimeUnit.SECONDS.toNanos(10)
            while (!s.lock.hasQueuedThread(closing) && closing.isAlive && System.nanoTime() < until) Thread.sleep(1)
            assertTrue("the close waits for the batch's step", s.lock.hasQueuedThread(closing))
            assertFalse(s.closed)
        } finally {
            release.countDown()
            step.join(10_000)
            closer?.join(10_000)
        }
        assertTrue(s.closed)
        assertThrows(StoreClosedException::class.java) { w.commit() }
        runCatching { w.close() }
        PlaceStore.open(f, refile = false).use { r ->
            assertEquals(3, r.size)
            assertNull(r.get(OsmId(OsmType.NODE, 9)))
        }
    }
}
