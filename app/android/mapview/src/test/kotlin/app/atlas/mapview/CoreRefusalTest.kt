package app.atlas.mapview

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * MapController's refusal of the core's map ([CoreRefusal]): the core's map off for the session, of losses alone or not,
 * or this map refused at its bind, until the core's map is on again at a window (FrameSource.on), which binds again a map
 * whose bind was refused. MapController's own core cannot run on the JVM, so its steps are held here, where it takes them
 * from.
 */
class CoreRefusalTest {
    private val off = "device lost 3 times, each within 5 minutes of the one before: the map is off for this session"

    @Test
    fun anOffOfLossesAloneStandsWithItsOwnLineUntilTheMapIsOnAgain() {
        val r = CoreRefusal()
        r.off(off, losses = true)
        assertEquals("the core turned the map off: $off", r.reason)
        assertTrue(r.losses)
        // Told again (a later change of the map's frames): the first words stay.
        r.off("the map's frame could not be made: no memory", losses = false)
        assertEquals("the core turned the map off: $off", r.reason)
        assertTrue(r.losses)
        // On again (its new try at the next attach): gone, and this map, bound before the off, is not bound again.
        assertFalse(r.on())
        assertNull(r.reason)
        assertFalse(r.losses)
    }

    @Test
    fun aMapRefusedAtItsBindIsBoundAgainOnceTheCoresMapIsOn() {
        val r = CoreRefusal()
        r.refusedAtBind(off, losses = true)
        assertEquals("the core could not draw the map: $off", r.reason)
        assertTrue(r.losses)
        assertTrue("bound again", r.on())
        assertNull(r.reason)
        assertFalse("once", r.on())
    }

    @Test
    fun anOffForAnythingButLossesHasTheDriversLine() {
        val r = CoreRefusal()
        r.off("the swapchain could not be made again after the device's loss: no surface", losses = false)
        assertEquals("the core turned the map off: the swapchain could not be made again after the device's loss: no surface", r.reason)
        assertFalse(r.losses)
    }
}
