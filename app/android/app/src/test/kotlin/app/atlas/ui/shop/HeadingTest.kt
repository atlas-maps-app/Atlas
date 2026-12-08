package app.atlas.ui.shop

import android.hardware.Sensor
import android.hardware.SensorManager
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleOwner
import androidx.lifecycle.LifecycleRegistry
import androidx.lifecycle.compose.LocalLifecycleOwner
import app.atlas.Services
import app.atlas.geo.LatLon
import app.atlas.model.Fix
import app.atlas.nav.ProvideServices
import app.atlas.services.Compass
import app.atlas.services.GnssInfo
import app.atlas.services.LocationQuality
import app.atlas.services.LocationSource
import app.atlas.testing.testServices
import app.atlas.ui.search.HereContext
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.emptyFlow
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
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
 * The shop's arrows (Bins, Needs, Refill) take the app's one compass through `rememberHeading()`: true north where the
 * phone is, the sensor of a phone without a gyroscope, and listening only while the screen is on show; without a
 * compass reading, the way the phone is moving.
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

    private fun listening(sensor: Sensor): Boolean = shadowOf(sm).listeners.any { shadowOf(sm).hasListener(it, sensor) }

    private class Screen : LifecycleOwner {
        val registry = LifecycleRegistry(this).apply { currentState = Lifecycle.State.RESUMED }
        override val lifecycle: Lifecycle get() = registry
    }

    /** A phone whose fixes the test gives it, one by one. */
    private class Phone : LocationSource {
        override val last = MutableStateFlow<Fix?>(null)
        override val gnss = MutableStateFlow<GnssInfo?>(null)
        override val permitted = MutableStateFlow(true)
        override fun refreshPermission() = Unit
        override fun fixes(quality: LocationQuality): Flow<Fix> = emptyFlow()
    }

    /** Gives [phone] the fix [fix], and waits until the app's location has it (it follows on another thread). */
    private fun Services.arrive(phone: Phone, fix: Fix) {
        phone.last.value = fix
        compose.waitUntil(5_000) { location.last.value == fix }
    }

    /** A fix at the Westerkerk moving at [speed] m/s towards [bearing]. */
    private fun Services.moving(speed: Double, bearing: Double, second: Long = 0) =
        Fix(Services.WESTERKERK, clock.instant().plusSeconds(second), speed = speed, bearing = bearing)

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

    @Test
    fun withoutACompassTheArrowsTakeTheWayThePhoneIsMoving() {
        val services = testServices(demo = false)
        val phone = Phone().also { services.location.use(it) }
        var heading: Float? = null
        compose.setContent { ProvideServices(services) { heading = rememberHeading().value } }
        services.arrive(phone, services.moving(speed = 1.0, bearing = 135.0))
        runCatching { compose.waitUntil(5_000) { heading == 135f } }
        assertEquals("walking at 1 m/s on a phone with no compass", 135f, heading)
    }

    @Test
    fun aPhoneAlmostStandingStillGivesTheArrowsNoWay() {
        val services = testServices(demo = false)
        val phone = Phone().also { services.location.use(it) }
        var heading: Float? = null
        compose.setContent { ProvideServices(services) { heading = rememberHeading().value } }
        services.arrive(phone, services.moving(speed = 1.0, bearing = 135.0))
        runCatching { compose.waitUntil(5_000) { heading == 135f } }
        assertEquals("walking at 1 m/s", 135f, heading)
        // Slowed to 0.5 m/s, the fix's bearing is mostly noise: the arrows give no way rather than a wrong one.
        services.arrive(phone, services.moving(speed = 0.5, bearing = 200.0, second = 1))
        runCatching { compose.waitUntil(5_000) { heading == null } }
        assertNull("at 0.5 m/s the fix gives no way", heading)
    }

    @Test
    fun aCompassWinsOverTheWayThePhoneIsMoving() {
        val services = testServices(demo = false)
        val rotation = add(Sensor.TYPE_ROTATION_VECTOR)
        val phone = Phone().also { services.location.use(it) }
        var heading: Float? = null
        compose.setContent { ProvideServices(services) { heading = rememberHeading().value } }
        services.arrive(phone, services.moving(speed = 1.0, bearing = 135.0))
        // Before the compass's first reading, the way the phone is moving stands in.
        runCatching { compose.waitUntil(5_000) { heading == 135f } }
        assertEquals("before the compass's first reading", 135f, heading)
        compose.waitUntil(5_000) { listening(rotation) }
        send(rotation, 0.0)
        val expected = Compass.whole(Compass.declination(HereContext.phoneAt(services), services.clock.millis()))!!.toFloat()
        runCatching { compose.waitUntil(5_000) { heading == expected } }
        assertEquals("the compass wins over the fix", expected, heading)
    }

    @Test
    fun theArrowsTakeTheDeclinationOfWhereThePhoneIsNow() {
        val services = testServices(demo = false)
        val rotation = add(Sensor.TYPE_ROTATION_VECTOR)
        val phone = Phone().also { services.location.use(it) }
        var heading: Float? = null
        compose.setContent { ProvideServices(services) { heading = rememberHeading().value } }
        compose.waitUntil(5_000) { listening(rotation) }
        send(rotation, 0.0)
        compose.waitForIdle()
        // Carried to Helsinki with the screen on show, standing still there: its declination is some 8 degrees more.
        val helsinki = LatLon(60.17, 24.94)
        services.arrive(phone, Fix(helsinki, services.clock.instant()))
        val declination = Compass.declination(helsinki, services.clock.millis())
        repeat(60) { send(rotation, 20.0 - declination) }
        runCatching { compose.waitUntil(5_000) { heading == 20f } }
        assertEquals("facing 20 degrees from true north in Helsinki", 20f, heading)
    }
}
