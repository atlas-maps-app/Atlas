package app.atlas.search

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import kotlin.concurrent.thread
import kotlin.concurrent.withLock

/**
 * What a writer writes on the store's own connection waits for the store's lock (the app maintainer, 19 November, S1):
 * the parks' mark is written through the attached store, beside the readers and the hand's close.
 */
class StoreLockTest {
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
}
