package app.atlas.ui.shop

import android.hardware.Sensor
import android.hardware.SensorManager
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleOwner
import androidx.lifecycle.LifecycleRegistry
import androidx.lifecycle.compose.LocalLifecycleOwner
import app.atlas.nav.ProvideServices
import app.atlas.services.Compass
import app.atlas.testing.testServices
import app.atlas.ui.search.HereContext
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.Shadows.shadowOf
import org.robolectric.shadows.SensorBuilder
import org.robolectric.shadows.SensorEventBuilder
import kotlin.math.cos
import kotlin.math.sin

/**
 * The shop's arrows (Bins, Needs, Refill) take the app's one compass through `rememberHeading()`: true north, the sensor
 * of a phone without a gyroscope, and listening only while the screen is on show.
 */
@RunWith(RobolectricTestRunner::class)
class HeadingTest {
    @get:Rule
    val compose = createComposeRule()

    private val sm: SensorManager = RuntimeEnvironment.getApplication().getSystemService(SensorManager::class.java)

    private fun add(type: Int): Sensor = SensorBuilder.newBuilder().setType(type).build().also { shadowOf(sm).addSensor(it) }

    /** A rotation-vector reading of a phone lying flat towards [deg] from magnetic north. */
    private fun send(sensor: Sensor, deg: Double) {
        val half = Math.toRadians(-deg) / 2
        val values = floatArrayOf(0f, 0f, sin(half).toFloat(), cos(half).toFloat(), 0f)
        shadowOf(sm).sendSensorEventToListeners(SensorEventBuilder.newBuilder(sensor, values).setTimestamp(1L).build())
    }

    private class Screen : LifecycleOwner {
        val registry = LifecycleRegistry(this).apply { currentState = Lifecycle.State.RESUMED }
        override val lifecycle: Lifecycle get() = registry
    }

    @Test
    fun aPhoneWithoutAGyroscopeGivesTheArrowsATrueHeading() {
        val services = testServices(demo = false)
        val geomagnetic = add(Sensor.TYPE_GEOMAGNETIC_ROTATION_VECTOR)
        var heading: Float? = null
        compose.setContent { ProvideServices(services) { heading = rememberHeading().value } }
        compose.waitForIdle()
        send(geomagnetic, 0.0)
        compose.waitForIdle()
        val declination = Compass.declination(HereContext.phoneAt(services), services.clock.millis())
        assertNotNull("the geomagnetic rotation vector is a compass", heading)
        assertEquals(Compass.whole(declination)!!.toFloat(), heading!!, 0f)
    }

    @Test
    fun theArrowsListenOnlyWhileTheScreenIsOnShow() {
        val services = testServices(demo = false)
        val rotation = add(Sensor.TYPE_ROTATION_VECTOR)
        val screen = Screen()
        compose.setContent {
            CompositionLocalProvider(LocalLifecycleOwner provides screen) { ProvideServices(services) { rememberHeading().value } }
        }
        compose.waitForIdle()
        assertTrue(shadowOf(sm).listeners.any { shadowOf(sm).hasListener(it, rotation) })
        // The phone put in a pocket: the screen stops, and so does the sensor.
        compose.runOnIdle { screen.registry.currentState = Lifecycle.State.CREATED }
        compose.waitForIdle()
        assertFalse(shadowOf(sm).listeners.any { shadowOf(sm).hasListener(it, rotation) })
        compose.runOnIdle { screen.registry.currentState = Lifecycle.State.RESUMED }
        compose.waitForIdle()
        assertTrue(shadowOf(sm).listeners.any { shadowOf(sm).hasListener(it, rotation) })
    }
}
