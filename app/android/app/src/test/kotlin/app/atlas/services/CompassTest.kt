package app.atlas.services

import android.hardware.GeomagneticField
import android.hardware.Sensor
import android.hardware.SensorManager
import app.atlas.geo.Geo
import app.atlas.geo.LatLon
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.toList
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.Shadows.shadowOf
import org.robolectric.shadows.SensorBuilder
import org.robolectric.shadows.SensorEventBuilder
import java.io.File
import java.time.Clock
import java.time.Instant
import java.time.ZoneOffset
import kotlin.math.cos
import kotlin.math.sin

/**
 * The app's one compass (`Compass`): true north by the declination, flat and upright, the sensor for a phone without a
 * gyroscope, whole degrees. The arithmetic is pure; the sensor's choice runs on Robolectric's sensor manager. The
 * declinations are Android's own World Magnetic Model's, read here from `GeomagneticField`.
 */
@RunWith(RobolectricTestRunner::class)
@OptIn(ExperimentalCoroutinesApi::class)
class CompassTest {
    private val clock = Clock.fixed(Instant.parse("2026-12-01T09:00:00Z"), ZoneOffset.UTC)
    private val amsterdam = LatLon(52.37452, 4.88377)
    private val seattle = LatLon(47.6062, -122.3321)
    private val helsinki = LatLon(60.1699, 24.9384)
    private val newYork = LatLon(40.7128, -74.0060)

    /** A phone lying flat with its top edge towards [deg] from magnetic north. */
    private fun flat(deg: Double): FloatArray {
        val r = Math.toRadians(deg)
        val c = cos(r).toFloat()
        val s = sin(r).toFloat()
        return floatArrayOf(c, s, 0f, -s, c, 0f, 0f, 0f, 1f)
    }

    /** Upright, the back camera towards magnetic east, and towards magnetic west. */
    private val uprightEast = floatArrayOf(0f, 0f, -1f, 1f, 0f, 0f, 0f, -1f, 0f)
    private val uprightWest = floatArrayOf(0f, 0f, 1f, 1f, 0f, 0f, 0f, 1f, 0f)

    private fun model(at: LatLon) = GeomagneticField(at.lat.toFloat(), at.lon.toFloat(), 0f, clock.millis()).declination.toDouble()

    @Test
    fun theHeadingFollowsTheBackOfAPhoneHeldUpright() {
        assertEquals(90.0, HeadingFilter.fromRotation(uprightEast), 1e-6)
        assertEquals(270.0, HeadingFilter.fromRotation(uprightWest), 1e-6)
        assertEquals(0.0, HeadingFilter.fromRotation(flat(0.0)), 1e-6)
    }

    @Test
    fun theFilterTurnsTheShortWayThroughNorth() {
        val f = HeadingFilter(gain = 0.5)
        f.add(350.0)
        val h = f.add(10.0)
        assertTrue(h > 350.0 || h < 10.0)
        assertEquals(0.0, Geo.turnAngle(0.0, h), 1e-6)
    }

    @Test
    fun theDeclinationTurnsMagneticIntoTrueNorthFlatAndUpright() {
        // Flat, east declination, across 360; flat, west declination, across 0.
        assertEquals(5.0, Compass.trueHeading(flat(355.0), 10.0), 1e-4)
        assertEquals(358.0, Compass.trueHeading(flat(10.0), -12.0), 1e-4)
        // Upright, east and west.
        assertEquals(92.5, Compass.trueHeading(uprightEast, 2.5), 1e-4)
        assertEquals(255.0, Compass.trueHeading(uprightWest, -15.0), 1e-4)
        assertEquals(42.0, Compass.trueHeading(flat(42.0), 0.0), 1e-4)
    }

    @Test
    fun theDeclinationIsTheMagneticModelsAndItsSignHoldsOnKnownPlaces() {
        for (at in listOf(amsterdam, seattle, helsinki, newYork)) {
            val d = Compass.declination(at, clock.millis())
            println("declination at $at on ${clock.instant()}: $d")
            assertEquals(model(at), d, 1e-9)
            // A phone flat towards magnetic north faces the declination from true north.
            assertEquals(Geo.normalize(d), Compass.trueHeading(flat(0.0), d), 1e-4)
        }
        assertTrue("Amsterdam lies a few degrees east", Compass.declination(amsterdam, clock.millis()) in 0.0..6.0)
        assertTrue("Seattle lies about 15 east", Compass.declination(seattle, clock.millis()) in 12.0..18.0)
        assertTrue("Helsinki lies about 10 east", Compass.declination(helsinki, clock.millis()) in 7.0..14.0)
        assertTrue("New York lies west", Compass.declination(newYork, clock.millis()) < -8.0)
    }

    @Test
    fun theDeclinationIsWorkedOutAgainOnlyWhenThePlaceMovesByADegree() {
        val asked = mutableListOf<Pair<LatLon, Long>>()
        val d = Declination(clock) { at, millis -> asked += at to millis; at.lon }
        assertEquals(amsterdam.lon, d.at(amsterdam), 0.0)
        // Haarlem: the same whole degrees (52, 5), so the first answer stands.
        assertEquals(amsterdam.lon, d.at(LatLon(52.3874, 4.6462)), 0.0)
        assertEquals(1, asked.size)
        assertEquals(clock.millis(), asked[0].second)
        // Groningen: a degree north.
        assertEquals(6.5665, d.at(LatLon(53.2194, 6.5665)), 0.0)
        assertEquals(2, asked.size)
    }

    @Test
    fun wholeDegreesWrapAt360() {
        assertEquals(0.0, Compass.whole(359.6)!!, 0.0)
        assertEquals(359.0, Compass.whole(359.4)!!, 0.0)
        assertEquals(12.0, Compass.whole(11.5)!!, 0.0)
        assertNull(Compass.whole(null))
    }

    // The sensor, on Robolectric's sensor manager.

    private val sm: SensorManager = RuntimeEnvironment.getApplication().getSystemService(SensorManager::class.java)

    private fun add(type: Int): Sensor = SensorBuilder.newBuilder().setType(type).build().also { shadowOf(sm).addSensor(it) }

    /** A rotation-vector reading of a phone lying flat towards [deg] from magnetic north (a turn about the up axis). */
    private fun send(sensor: Sensor, deg: Double) {
        val half = Math.toRadians(-deg) / 2
        val values = floatArrayOf(0f, 0f, sin(half).toFloat(), cos(half).toFloat(), 0f)
        shadowOf(sm).sendSensorEventToListeners(SensorEventBuilder.newBuilder(sensor, values).setTimestamp(1L).build())
    }

    /** A reading of the raw rotation-vector [values]. */
    private fun sendValues(sensor: Sensor, values: FloatArray) =
        shadowOf(sm).sendSensorEventToListeners(SensorEventBuilder.newBuilder(sensor, values).setTimestamp(1L).build())

    private fun compass() = Compass.flow(RuntimeEnvironment.getApplication(), { amsterdam }, clock)

    @Test
    fun aPhoneWithTheRotationVectorUsesIt() = runTest {
        val rotation = add(Sensor.TYPE_ROTATION_VECTOR)
        val geomagnetic = add(Sensor.TYPE_GEOMAGNETIC_ROTATION_VECTOR)
        val out = mutableListOf<Double?>()
        val job = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { compass().toList(out) }
        runCurrent()
        val listener = shadowOf(sm).listeners.single()
        assertTrue(shadowOf(sm).hasListener(listener, rotation))
        assertFalse(shadowOf(sm).hasListener(listener, geomagnetic))
        send(rotation, 0.0)
        runCurrent()
        assertEquals(listOf(Compass.whole(model(amsterdam))), out)
        // Not collected, not listening: a phone put away does not keep the sensor running.
        job.cancel()
        runCurrent()
        assertTrue(shadowOf(sm).listeners.isEmpty())
    }

    @Test
    fun aPhoneWithoutAGyroscopeUsesTheGeomagneticRotationVector() = runTest {
        val geomagnetic = add(Sensor.TYPE_GEOMAGNETIC_ROTATION_VECTOR)
        val out = mutableListOf<Double?>()
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { compass().toList(out) }
        runCurrent()
        assertTrue(shadowOf(sm).hasListener(shadowOf(sm).listeners.single(), geomagnetic))
        send(geomagnetic, 90.0)
        runCurrent()
        assertEquals(listOf(Compass.whole(90.0 + model(amsterdam))), out)
    }

    @Test
    fun aPhoneWithNeitherHasNoCompass() = runTest {
        assertNull(compass().first())
        assertTrue(shadowOf(sm).listeners.isEmpty())
    }

    @Test
    fun aTurnWithinTheDegreeEmitsNothing() = runTest {
        val rotation = add(Sensor.TYPE_ROTATION_VECTOR)
        val out = mutableListOf<Double?>()
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { compass().toList(out) }
        runCurrent()
        // Magnetic headings that come out at 10.0 and 10.4 from true north.
        val ten = 10.0 - model(amsterdam)
        send(rotation, ten)
        runCurrent()
        assertEquals(listOf<Double?>(10.0), out)
        repeat(5) { send(rotation, ten + 0.4) }
        runCurrent()
        assertEquals(listOf<Double?>(10.0), out)
        // A real turn is followed, a whole degree at a time, to where it ends.
        repeat(60) { send(rotation, ten + 20.0) }
        runCurrent()
        assertEquals(30.0, out.last()!!, 0.0)
        assertTrue(out.all { it == Math.rint(it!!) })
        assertEquals(out.size, out.zipWithNext().count { (a, b) -> a != b } + 1)
    }

    @Test
    fun aReadingThatIsNotANumberIsSkipped() = runTest {
        val rotation = add(Sensor.TYPE_ROTATION_VECTOR)
        val out = mutableListOf<Double?>()
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { compass().toList(out) }
        runCurrent()
        val d = model(amsterdam)
        send(rotation, 10.0 - d)
        sendValues(rotation, floatArrayOf(Float.NaN, 0f, 0f, 1f, 0f))
        runCurrent()
        assertEquals("nothing is emitted for a reading that is not a number", listOf<Double?>(10.0), out)
        // The next good readings give their heading: the smoothing was left as it was.
        repeat(60) { send(rotation, 40.0 - d) }
        runCurrent()
        assertEquals(40.0, out.last()!!, 0.0)
    }

    @Test
    fun anInfiniteReadingIsSkipped() = runTest {
        // Infinite values give a rotation matrix of infinities, whose heading can still come out as a number (135°).
        val rotation = add(Sensor.TYPE_ROTATION_VECTOR)
        val out = mutableListOf<Double?>()
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { compass().toList(out) }
        runCurrent()
        val d = model(amsterdam)
        send(rotation, 10.0 - d)
        sendValues(rotation, floatArrayOf(Float.POSITIVE_INFINITY, Float.POSITIVE_INFINITY, 0f, 1f, 0f))
        runCurrent()
        assertEquals("nothing is emitted for an infinite reading", listOf<Double?>(10.0), out)
        repeat(60) { send(rotation, 40.0 - d) }
        runCurrent()
        assertEquals(40.0, out.last()!!, 0.0)
    }

    @Test
    fun aHeadingThatIsNotANumberLeavesTheSmoothingAsItWas() {
        val reading = CompassReading({ amsterdam }, Declination(clock) { _, _ -> 0.0 })
        assertEquals(20.0, reading.add(flat(20.0))!!, 1e-4)
        assertNull(reading.add(FloatArray(9) { Float.NaN }))
        // As if the NaN had never come: 0.18 of the way from 20 to 60, on the unit circle.
        val x = cos(Math.toRadians(20.0)) + 0.18 * (cos(Math.toRadians(60.0)) - cos(Math.toRadians(20.0)))
        val y = sin(Math.toRadians(20.0)) + 0.18 * (sin(Math.toRadians(60.0)) - sin(Math.toRadians(20.0)))
        assertEquals(Math.toDegrees(kotlin.math.atan2(y, x)), reading.add(flat(60.0))!!, 1e-4)
    }

    @Test
    fun theAppHasOneCompass() {
        // Only Compass.kt reads a compass sensor: no second one with its own north (CompassHeadings read the azimuth
        // from getOrientation, with no declination, and swung with the phone upright).
        val main = File(System.getProperty("atlas.repo") ?: "../..", "app/android/app/src/main/kotlin/app/atlas")
        val readers = main.walk().filter { it.isFile && it.extension == "kt" }.filter { f ->
            val text = f.readText()
            listOf("TYPE_ROTATION_VECTOR", "TYPE_GEOMAGNETIC_ROTATION_VECTOR", "TYPE_MAGNETIC_FIELD", "getOrientation(").any { it in text }
        }.map { it.relativeTo(main).path }.sorted().toList()
        assertEquals(listOf("services/Compass.kt"), readers)
    }
}
