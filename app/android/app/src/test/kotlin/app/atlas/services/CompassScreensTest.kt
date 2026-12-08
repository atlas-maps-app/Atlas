package app.atlas.services

import android.hardware.Sensor
import android.hardware.SensorManager
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleOwner
import androidx.lifecycle.LifecycleRegistry
import androidx.lifecycle.compose.LocalLifecycleOwner
import app.atlas.R
import app.atlas.Services
import app.atlas.nav.BackStackNavigator
import app.atlas.nav.Dest
import app.atlas.nav.ProvideServices
import app.atlas.testing.testServices
import app.atlas.ui.local.LookScreen
import app.atlas.ui.local.PeaksScreen
import app.atlas.ui.search.HereContext
import app.atlas.ui.shop.NeedsScreen
import app.atlas.ui.shop.ShopFixtures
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
 * The screens that take the app's one compass, besides the shop's arrows (`HeadingTest`) and Ears (`EarsCompassTest`):
 * Look and Peaks let the sensor go while another app is in front, and Needs' "Guide me by voice" hands Ears the compass.
 */
@RunWith(RobolectricTestRunner::class)
class CompassScreensTest {
    @get:Rule
    val compose = createComposeRule()

    private val sm: SensorManager = RuntimeEnvironment.getApplication().getSystemService(SensorManager::class.java)

    private fun rotationSensor(): Sensor =
        SensorBuilder.newBuilder().setType(Sensor.TYPE_ROTATION_VECTOR).build().also { shadowOf(sm).addSensor(it) }

    private fun listeners(sensor: Sensor): Int = shadowOf(sm).listeners.count { shadowOf(sm).hasListener(it, sensor) }

    private class Screen : LifecycleOwner {
        val registry = LifecycleRegistry(this).apply { currentState = Lifecycle.State.RESUMED }
        override val lifecycle: Lifecycle get() = registry
    }

    /**
     * Shows [screen] with [services], sends it behind another app and brings it back: how many listen to the rotation
     * sensor on show, behind and back.
     */
    private fun listenersOnShowBehindAndBack(services: Services, screen: @Composable () -> Unit): List<Int> {
        val rotation = rotationSensor()
        val owner = Screen()
        compose.setContent { CompositionLocalProvider(LocalLifecycleOwner provides owner) { ProvideServices(services) { screen() } } }
        compose.waitForIdle()
        val onShow = listeners(rotation)
        // Another app in front: the screen stops (CREATED is where an activity goes when it is no longer seen).
        compose.runOnIdle { owner.registry.currentState = Lifecycle.State.CREATED }
        compose.waitForIdle()
        val behind = listeners(rotation)
        compose.runOnIdle { owner.registry.currentState = Lifecycle.State.RESUMED }
        compose.waitForIdle()
        return listOf(onShow, behind, listeners(rotation))
    }

    @Test
    fun lookLetsTheSensorGoBehindAnotherApp() {
        val services = testServices(demo = false)
        val look = Dest.Look(52.37495, 4.88356)
        val counts = listenersOnShowBehindAndBack(services) { LookScreen(look, BackStackNavigator(listOf(Dest.Home(), look))) }
        assertEquals("Look's listeners on show, behind another app, back", listOf(1, 0, 1), counts)
    }

    @Test
    fun peaksLetsTheSensorGoBehindAnotherApp() {
        val services = testServices(demo = false)
        val peaks = Dest.Peaks(52.37495, 4.88356)
        val counts = listenersOnShowBehindAndBack(services) { PeaksScreen(peaks, BackStackNavigator(listOf(Dest.Home(), peaks))) }
        assertEquals("Peaks' listeners on show, behind another app, back", listOf(1, 0, 1), counts)
    }

    @Test
    fun needsGuideMeByVoiceHandsEarsTheCompass() {
        // The shop's store has the toilets round the Westerkerk, so Needs has one to guide to.
        val services = ShopFixtures.services()
        val rotation = rotationSensor()
        val needs = Dest.Needs("toilet")
        val guide = RuntimeEnvironment.getApplication().getString(R.string.shop_need_guide)
        compose.setContent { ProvideServices(services) { NeedsScreen(needs, BackStackNavigator(listOf(Dest.Home(), needs))) } }
        compose.waitUntil(30_000) { compose.onAllNodesWithText(guide).fetchSemanticsNodes().isNotEmpty() }
        compose.onNodeWithText(guide).performClick()
        try {
            // Needs' own arrow listens already; Ears' compass is a second listener, on Ears' own threads.
            runCatching { compose.waitUntil(10_000) { listeners(rotation) == 2 } }
            shadowOf(sm).sendSensorEventToListeners(
                SensorEventBuilder.newBuilder(rotation, floatArrayOf(0f, 0f, 0f, 1f, 0f)).setTimestamp(1L).build(),
            )
            val expected = Compass.whole(Compass.declination(HereContext.phoneAt(services), services.clock.millis()))
            runCatching { compose.waitUntil(10_000) { services.go.ears.value?.view?.value?.heading == expected } }
            assertEquals("Ears, started from Needs, faces", expected, services.go.ears.value?.view?.value?.heading)
        } finally {
            services.go.stopEars()
        }
    }
}
