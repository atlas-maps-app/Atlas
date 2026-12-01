package app.atlas.services

import android.hardware.Sensor
import android.hardware.SensorManager
import androidx.compose.ui.test.junit4.v2.createComposeRule
import app.atlas.nav.BackStackNavigator
import app.atlas.nav.Dest
import app.atlas.nav.ProvideServices
import app.atlas.testing.testServices
import app.atlas.ui.go.EarsScreen
import app.atlas.ui.search.HereContext
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.Shadows.shadowOf
import org.robolectric.shadows.SensorBuilder
import org.robolectric.shadows.SensorEventBuilder

/**
 * Ears (the navigation maintainer's screen) hears the app's one compass: its radar and beacon turn by true north. It ran
 * on `CompassHeadings` before, which had no declination.
 */
@RunWith(RobolectricTestRunner::class)
class EarsCompassTest {
    @get:Rule
    val compose = createComposeRule()

    private val sm: SensorManager = RuntimeEnvironment.getApplication().getSystemService(SensorManager::class.java)

    @Test
    fun earsTurnsByTrueNorth() {
        val services = testServices(demo = false)
        val rotation = SensorBuilder.newBuilder().setType(Sensor.TYPE_ROTATION_VECTOR).build().also { shadowOf(sm).addSensor(it) }
        compose.setContent { ProvideServices(services) { EarsScreen(Dest.Ears, BackStackNavigator(listOf(Dest.Home(), Dest.Ears))) } }
        // Ears runs in the services' scope, on its own threads: wait for it to listen.
        compose.waitUntil(10_000) { shadowOf(sm).listeners.any { shadowOf(sm).hasListener(it, rotation) } }
        // A phone flat towards magnetic north faces the declination from true north.
        val values = floatArrayOf(0f, 0f, 0f, 1f, 0f)
        shadowOf(sm).sendSensorEventToListeners(SensorEventBuilder.newBuilder(rotation, values).setTimestamp(1L).build())
        val expected = Compass.whole(Compass.declination(HereContext.phoneAt(services), services.clock.millis()))
        try {
            runCatching { compose.waitUntil(10_000) { services.go.ears.value?.view?.value?.heading == expected } }
            assertEquals(expected, services.go.ears.value?.view?.value?.heading)
        } finally {
            services.go.stopEars()
        }
    }
}
