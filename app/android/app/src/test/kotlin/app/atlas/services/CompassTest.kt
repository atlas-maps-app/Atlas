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
import kotlin.math.atan2
import kotlin.math.cos
import kotlin.math.sin
import kotlin.math.sqrt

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

    /**
     * A phone held upright, its back camera towards [deg] from magnetic north, turned [roll] degrees in the screen's plane
     * (its top edge leaning to the right of the way it faces).
     */
    private fun upright(deg: Double, roll: Double): FloatArray {
        val a = Math.toRadians(deg)
        val p = Math.toRadians(roll)
        val ahead = doubleArrayOf(sin(a), cos(a), 0.0)
        val up = doubleArrayOf(0.0, 0.0, 1.0)
        val right = doubleArrayOf(cos(a), -sin(a), 0.0)
        val x = DoubleArray(3) { cos(p) * right[it] + sin(p) * up[it] }
        val y = DoubleArray(3) { -sin(p) * right[it] + cos(p) * up[it] }
        val z = DoubleArray(3) { -ahead[it] }
        return FloatArray(9) { i -> listOf(x, y, z)[i % 3][i / 3].toFloat() }
    }

    /** A phone with its top edge towards magnetic east, rolled about that edge until its screen's normal has [up] upwards. */
    private fun rolled(up: Double): FloatArray {
        val s = sqrt(1 - up * up)
        return floatArrayOf(0f, 1f, 0f, (-up).toFloat(), 0f, (-s).toFloat(), (-s).toFloat(), 0f, up.toFloat())
    }

    /** The rotation vector (x, y, z, w, and no accuracy) of rotation matrix [r], as the sensor would send it. */
    private fun rotationVectorOf(r: FloatArray): FloatArray {
        val m = DoubleArray(9) { r[it].toDouble() }
        val t = m[0] + m[4] + m[8]
        val (x, y, z, w) = when {
            t > 0 -> (sqrt(t + 1.0) * 2).let { s -> listOf((m[7] - m[5]) / s, (m[2] - m[6]) / s, (m[3] - m[1]) / s, 0.25 * s) }
            m[0] > m[4] && m[0] > m[8] -> (sqrt(1.0 + m[0] - m[4] - m[8]) * 2).let { s -> listOf(0.25 * s, (m[1] + m[3]) / s, (m[2] + m[6]) / s, (m[7] - m[5]) / s) }
            m[4] > m[8] -> (sqrt(1.0 + m[4] - m[0] - m[8]) * 2).let { s -> listOf((m[1] + m[3]) / s, 0.25 * s, (m[5] + m[7]) / s, (m[2] - m[6]) / s) }
            else -> (sqrt(1.0 + m[8] - m[0] - m[4]) * 2).let { s -> listOf((m[2] + m[6]) / s, (m[5] + m[7]) / s, 0.25 * s, (m[3] - m[1]) / s) }
        }
        val sign = if (w < 0) -1.0 else 1.0
        return floatArrayOf((sign * x).toFloat(), (sign * y).toFloat(), (sign * z).toFloat(), (sign * w).toFloat(), 0f)
    }

    @Test
    fun theTestsRotationVectorsGiveTheirMatrices() {
        for (r in listOf(flat(30.0), flat(200.0), upright(90.0, 30.0), upright(250.0, -20.0), rolled(0.65), uprightEast)) {
            val back = FloatArray(9)
            SensorManager.getRotationMatrixFromVector(back, rotationVectorOf(r))
            for (i in 0 until 9) assertEquals("entry $i", r[i], back[i], 1e-5f)
        }
    }

    @Test
    fun aTiltedPhoneIsFlatAboveTheSwitchAndUprightBelowIt() {
        // Rolled about its top edge, which points east: taken as flat it faces east by that edge; taken as upright, its
        // back camera looks north. The switch lies at 0.7 of the screen's normal upwards.
        assertEquals(90.0, HeadingFilter.fromRotation(rolled(0.75)), 1e-4)
        assertEquals(0.0, HeadingFilter.fromRotation(rolled(0.65)), 1e-4)
    }

    @Test
    fun aPhoneLyingFaceDownReadsAsFlat() {
        // Its top edge towards magnetic east, the screen to the table.
        val faceDown = floatArrayOf(0f, 1f, 0f, 1f, 0f, 0f, 0f, 0f, -1f)
        assertEquals(90.0, HeadingFilter.fromRotation(faceDown), 1e-4)
    }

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
    fun theLongitudeAloneMovingADegreeAsksAgain() {
        val asked = mutableListOf<LatLon>()
        val d = Declination(clock) { at, _ -> asked += at; 0.0 }
        d.at(LatLon(52.37, 4.88))
        d.at(LatLon(52.37, 6.2))
        assertEquals(2, asked.size)
    }

    @Test
    fun theLatitudeAloneMovingADegreeAsksAgain() {
        val asked = mutableListOf<LatLon>()
        val d = Declination(clock) { at, _ -> asked += at; 0.0 }
        d.at(LatLon(52.37, 4.88))
        d.at(LatLon(53.6, 4.88))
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
        // A reading of 10.0 from true north, then five of 10.4: smoothed, the heading creeps to about 10.25, within 0.75
        // of the 10 shown.
        val ten = 10.0 - model(amsterdam)
        send(rotation, ten)
        runCurrent()
        assertEquals(listOf<Double?>(10.0), out)
        repeat(5) { send(rotation, ten + 0.4) }
        runCurrent()
        assertEquals(listOf<Double?>(10.0), out)
        // A real turn is followed to where it ends, in whole degrees, each emitted once: each reading takes 0.18 of the
        // turn still to go, so the first steps are some 3 or 4 degrees.
        repeat(60) { send(rotation, ten + 20.0) }
        runCurrent()
        assertEquals(30.0, out.last()!!, 0.0)
        assertTrue(out.all { it == Math.rint(it!!) })
        assertEquals(out.size, out.zipWithNext().count { (a, b) -> a != b } + 1)
    }

    @Test
    fun anUprightPhoneTurnsTheFlowByItsBackCamera() = runTest {
        // Upright, the back camera towards magnetic east, turned 30 degrees in the screen's plane: its top edge leans
        // north, so a heading taken from the top edge (getOrientation's azimuth) would say north.
        val rotation = add(Sensor.TYPE_ROTATION_VECTOR)
        val out = mutableListOf<Double?>()
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { compass().toList(out) }
        runCurrent()
        sendValues(rotation, rotationVectorOf(upright(90.0, 30.0)))
        runCurrent()
        assertEquals(listOf(Compass.whole(90.0 + model(amsterdam))), out)
    }

    @Test
    fun theFlowSmoothsWithItsGain() = runTest {
        // A reading at 10 and then one at 30 from true north: the smoothing, at its gain of 0.18, has gone 0.18 of the
        // way on the unit circle, to 13.56.
        val rotation = add(Sensor.TYPE_ROTATION_VECTOR)
        val out = mutableListOf<Double?>()
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { compass().toList(out) }
        runCurrent()
        val d = model(amsterdam)
        send(rotation, 10.0 - d)
        send(rotation, 30.0 - d)
        runCurrent()
        val x = cos(Math.toRadians(10.0)) + 0.18 * (cos(Math.toRadians(30.0)) - cos(Math.toRadians(10.0)))
        val y = sin(Math.toRadians(10.0)) + 0.18 * (sin(Math.toRadians(30.0)) - sin(Math.toRadians(10.0)))
        assertEquals(14.0, Compass.whole(Math.toDegrees(atan2(y, x)))!!, 0.0)
        assertEquals(listOf<Double?>(10.0, 14.0), out)
    }

    @Test
    fun theDeclinationFollowsThePlaceDuringAReading() = runTest {
        // The same magnetic heading, 10 from true north in Amsterdam: once the place is Seattle (about 15 east), it is 22.
        var at = amsterdam
        val rotation = add(Sensor.TYPE_ROTATION_VECTOR)
        val out = mutableListOf<Double?>()
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { Compass.flow(RuntimeEnvironment.getApplication(), { at }, clock).toList(out) }
        runCurrent()
        val magnetic = 10.0 - model(amsterdam)
        send(rotation, magnetic)
        runCurrent()
        assertEquals(listOf<Double?>(10.0), out)
        at = seattle
        repeat(60) { send(rotation, magnetic) }
        runCurrent()
        assertEquals(22.0, Compass.whole(magnetic + model(seattle))!!, 0.0)
        assertEquals(22.0, out.last()!!, 0.0)
    }

    /** The degrees a [ShownDegree] shows for [headings], in turn. */
    private fun shown(vararg headings: Double): List<Double> {
        val shown = ShownDegree()
        return headings.toList().mapNotNull { shown.next(it) }
    }

    @Test
    fun aHeadingRestingNearTheHalfShowsOneDegree() {
        assertEquals(listOf(11.0), shown(10.5, 10.4, 10.6, 10.45, 10.58, 10.42, 10.5))
        assertEquals(listOf(10.0), shown(10.4, 10.6, 10.45, 10.58, 10.42, 10.5))
    }

    @Test
    fun pastThreeQuartersOfADegreeTheNextOneShowsAndBackIsQuiet() {
        // 10.74 is not yet past; 10.76 is, and shows 11; back at 10.6, and even at 10.26, 11 stands.
        assertEquals(listOf(10.0, 11.0), shown(10.0, 10.74, 10.76, 10.6, 10.26))
        assertEquals(listOf(10.0, 11.0, 10.0), shown(10.0, 10.76, 10.24))
    }

    @Test
    fun aSteadyTurnShowsEachDegreeOnceAndInOrder() {
        val up = DoubleArray(101) { 10.0 + it * 0.1 }
        assertEquals((10..20).map { it.toDouble() }, shown(*up))
        val down = DoubleArray(101) { 20.0 - it * 0.1 }
        assertEquals((20 downTo 10).map { it.toDouble() }, shown(*down))
    }

    @Test
    fun aQuickTurnMaySkipDegrees() {
        assertEquals(listOf(10.0, 13.0, 17.0), shown(10.0, 13.0, 17.0))
    }

    @Test
    fun from359To0IsOneStep() {
        assertEquals(listOf(359.0, 0.0), shown(359.0, 359.8))
        assertEquals(listOf(359.0, 0.0, 359.0), shown(359.0, 359.8, 0.3, 359.2))
        assertEquals(listOf(0.0, 359.0), shown(0.2, 359.2))
    }

    @Test
    fun aPhoneRestingNearTheHalfDegreeShowsOneDegree() = runTest {
        // Readings of 10.4 and 10.6 in turn: smoothed, the heading settles on 10.5, a hundredth of a degree either side.
        val rotation = add(Sensor.TYPE_ROTATION_VECTOR)
        val out = mutableListOf<Double?>()
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { compass().toList(out) }
        runCurrent()
        val d = model(amsterdam)
        repeat(30) {
            send(rotation, 10.4 - d)
            send(rotation, 10.6 - d)
        }
        runCurrent()
        assertEquals(listOf<Double?>(10.0), out)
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
        // Only Compass.kt reads a compass: no second sensor with its own north (CompassHeadings read the azimuth from
        // getOrientation, with no declination, and swung with the phone upright), and no second declination.
        // ROTATION_VECTOR takes the game and the geomagnetic rotation vectors with it.
        val names = listOf("ROTATION_VECTOR", "TYPE_MAGNETIC_FIELD", "TYPE_ORIENTATION", "getOrientation(", "getRotationMatrix(", "GeomagneticField")
        val main = File(System.getProperty("atlas.repo") ?: "../..", "app/android/app/src/main/kotlin/app/atlas")
        val compass = File(main, "services/Compass.kt")
        assertTrue("services/Compass.kt reads the rotation vector", "ROTATION_VECTOR" in compass.readText())
        val elsewhere = main.walk().filter { it.isFile && it.extension == "kt" && it != compass }.flatMap { f ->
            f.readLines().withIndex().flatMap { (i, line) -> names.filter { it in line }.map { "${f.relativeTo(main).path}:${i + 1}: $it" } }
        }.sorted().toList()
        assertEquals("a compass read outside services/Compass.kt", emptyList<String>(), elsewhere)
    }
}
