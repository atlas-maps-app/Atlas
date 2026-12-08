package app.atlas.mapview

import app.atlas.mapcore.state.CameraWriter
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotEquals
import org.junit.Test

/**
 * A fix that turns old where it stands reaches the core alone, with nothing else changed: the view's inputs (AtlasMap's
 * snapshotFlow, which runs MapController.update) and publishCamera's gate both compare the [UserLocation] whole, so a look
 * change alone is a change for both, and the camera published again carries the old look (MapController.coreLocation),
 * which the source writes for the core (MapCameraSourceTest) and the core draws grey (location_vk_test). The same fix made
 * anew is no change: nothing is published again at rest. (The controller itself cannot publish on the JVM: no core runs
 * here.)
 */
class LookRepublishTest {
    private val live = UserLocation(Fixtures.westermarkt, 8.0, heading = 90.0, speed = 1.2, look = UserLocation.Look.LIVE)
    private val old = live.copy(look = UserLocation.Look.OLD)

    @Test
    fun aFixTurnedOldWhereItStandsIsAChangeAndTheSameFixAgainIsNone() {
        assertNotEquals("the fix turned old where it stands: the gate and the view's inputs would see no change", live, old)
        assertEquals("the same fix made anew: it would be published again at rest", live, live.copy())
    }

    @Test
    fun theCameraPublishedAgainCarriesTheOldLook() {
        val was = MapController.coreLocation(live)
        val now = MapController.coreLocation(old)
        assertEquals("a live fix's look", CameraWriter.LOOK_LIVE, was.look)
        assertEquals("an old fix's look", CameraWriter.LOOK_OLD, now.look)
        // and nothing else of it moved
        assertEquals(was.lat, now.lat, 0.0)
        assertEquals(was.lon, now.lon, 0.0)
        assertEquals(was.accuracyM, now.accuracyM, 0f)
        assertEquals(was.heading, now.heading)
    }
}
