package app.atlas.mapview.vk

import app.atlas.mapview.EngineTestKit
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

/**
 * Today's reader of a window's head (PackList.readHead, which lists the windows the app draws) on a window the released
 * writer made: `tests/tiles/data/window-14-8413-5382.atlas`, the canal ring's, written by the stage P of the release
 * packs-20261119 (its tag's commit 6d158cf0); its .md beside it says how. The core's container_test and payload_test
 * read the same file.
 */
class ReleasedWindowHeadTest {
    private val file = File(EngineTestKit.repo, "app/android/mapcore/cpp/tests/tiles/data/window-14-8413-5382.atlas")

    @Test
    fun theReleasedWindowsHeadReadsAsItWasWritten() {
        assertTrue("$file is not there", file.isFile)
        val head = file.inputStream().use { PackList.readHead(it) }
        assertEquals(4.855957, head.box.west, 1e-6)
        assertEquals(52.389011, head.box.south, 1e-6)
        assertEquals(4.877930, head.box.east, 1e-6)
        assertEquals(52.402419, head.box.north, 1e-6)
        assertEquals(52.3755, head.origin.lat, 1e-9)
        assertEquals(4.7461, head.origin.lon, 1e-9)
        assertEquals("Europe/Amsterdam", head.zone)
        assertEquals("region", head.profile)
        assertTrue(head.views.isEmpty())
        assertEquals(1, head.chunks)
        assertEquals("core-p14 s1.1-79eb7108ed00e1ec", head.version)
    }
}
