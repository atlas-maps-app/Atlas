package app.atlas.services

import android.content.Context
import android.hardware.GeomagneticField
import android.hardware.Sensor
import android.hardware.SensorEvent
import android.hardware.SensorEventListener
import android.hardware.SensorManager
import app.atlas.geo.Geo
import app.atlas.geo.LatLon
import java.time.Clock
import kotlin.math.abs
import kotlin.math.atan2
import kotlin.math.cos
import kotlin.math.roundToInt
import kotlin.math.sin
import kotlinx.coroutines.channels.awaitClose
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.callbackFlow
import kotlinx.coroutines.flow.conflate
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.flowOf

/**
 * The app's one compass: the way the phone faces, in whole degrees clockwise from true north, each within 0.75° of the
 * heading ([ShownDegree]). Ears (in the navigation service), Peaks, Look and the shop's arrows all read it. A phone held
 * flat points along its top edge; held upright (the way people hold it to look for something) it points along the back
 * camera ([HeadingFilter.fromRotation]). The sensor points to magnetic north and the map lies by true north, so the
 * declination at the place handed in is added.
 */
object Compass {
    /**
     * The heading while collected, as a whole degree from true north that lies within 0.75° of it: a new degree only
     * once the heading lies more than that from the one emitted last ([ShownDegree]), so a radar redraws only when it
     * turns and an arrow resting near x.5 stays still. A single null where the phone has no compass. [place] is the
     * caller's best known place, asked at each reading: the declination is worked out again only when it rounds to
     * another whole degree of latitude or longitude ([Declination]). [clock] dates the magnetic model. The sensor runs
     * only while the flow is collected.
     */
    fun flow(context: Context, place: () -> LatLon, clock: Clock): Flow<Double?> {
        val sm = context.getSystemService(SensorManager::class.java) ?: return flowOf(null)
        val sensor = sensorOf(sm) ?: return flowOf(null)
        return callbackFlow {
            val reading = CompassReading(place, Declination(clock))
            val shown = ShownDegree()
            val matrix = FloatArray(9)
            val listener = object : SensorEventListener {
                override fun onSensorChanged(e: SensorEvent) {
                    if (!usable(e.values)) return
                    SensorManager.getRotationMatrixFromVector(matrix, e.values)
                    // A reading that comes out as no heading is skipped: it must not end the compass.
                    reading.add(matrix)?.let(shown::next)?.let { trySend(it) }
                }

                override fun onAccuracyChanged(sensor: Sensor?, accuracy: Int) = Unit
            }
            sm.registerListener(listener, sensor, SensorManager.SENSOR_DELAY_UI)
            awaitClose { sm.unregisterListener(listener) }
        }.conflate().distinctUntilChanged()
    }

    /**
     * The rotation vector (gyroscope, accelerometer and magnetometer), else, on a phone without a gyroscope, the
     * geomagnetic rotation vector (accelerometer and magnetometer: shakier, but a compass); null with neither.
     */
    internal fun sensorOf(sm: SensorManager): Sensor? =
        sm.getDefaultSensor(Sensor.TYPE_ROTATION_VECTOR) ?: sm.getDefaultSensor(Sensor.TYPE_GEOMAGNETIC_ROTATION_VECTOR)

    /**
     * Whether a rotation vector's [values] can be read: three or more, and the quaternion's (the first four) all
     * numbers. One that is not a number, or infinite, is skipped, so that one bad reading leaves the smoothing as it was.
     */
    internal fun usable(values: FloatArray): Boolean = values.size >= 3 && (0 until minOf(values.size, 4)).all { values[it].isFinite() }

    /** The way a phone with rotation matrix [rotation] faces from true north, where the magnetic north lies [declination] degrees east of it (west negative). */
    internal fun trueHeading(rotation: FloatArray, declination: Double): Double = Geo.normalize(HeadingFilter.fromRotation(rotation) + declination)

    /** [deg] in whole degrees, 0 to 359. */
    internal fun whole(deg: Double?): Double? = deg?.let { Geo.normalize(Math.round(it).toDouble()) }

    /** The magnetic declination at [at] on [millis] by Android's World Magnetic Model, east positive; 0 where the model fails. */
    internal fun declination(at: LatLon, millis: Long): Double =
        runCatching { GeomagneticField(at.lat.toFloat(), at.lon.toFloat(), 0f, millis).declination.toDouble() }.getOrDefault(0.0)
}

/** The declination by place, worked out again only when the place moves to another whole degree of latitude or longitude. */
internal class Declination(private val clock: Clock, private val model: (LatLon, Long) -> Double = Compass::declination) {
    private var key: Pair<Int, Int>? = null
    private var value = 0.0

    fun at(place: LatLon): Double {
        val k = place.lat.roundToInt() to place.lon.roundToInt()
        if (k != key) {
            value = model(place, clock.millis())
            key = k
        }
        return value
    }
}

/**
 * The degree a compass shows: a new whole degree only once the heading lies more than [STEP] from the one shown last.
 * A heading that rests near x.5 shows one degree, not both in turn; a steady turn still shows each degree once and in
 * order, a quick one may skip some, and 359 to 0 is one step. The degree shown is always within [STEP] of the heading.
 */
internal class ShownDegree {
    private var shown: Double? = null

    /** The whole degree to show for [heading], or null while the one shown stands. */
    fun next(heading: Double): Double? {
        val last = shown
        if (last != null && abs(Geo.turnAngle(last, heading)) <= STEP) return null
        return Compass.whole(heading)!!.also { shown = it }
    }

    companion object {
        /** How far, in degrees, the heading may lie from the degree shown before the next one is shown. */
        const val STEP = 0.75
    }
}

/** One compass's readings: each rotation matrix to the smoothed heading from true north. */
internal class CompassReading(private val place: () -> LatLon, private val declination: Declination, private val filter: HeadingFilter = HeadingFilter()) {
    /** The smoothed heading after [rotation]; null, with the smoothing untouched, where its heading is not a finite number. */
    fun add(rotation: FloatArray): Double? {
        val heading = Compass.trueHeading(rotation, declination.at(place()))
        return if (heading.isFinite()) filter.add(heading) else null
    }
}

/**
 * Which way the phone faces, in degrees clockwise from north, smoothed. A phone held flat points along its top edge; held
 * upright (the way people hold it to look for something) it points along the back camera: [fromRotation] picks by the tilt.
 */
internal class HeadingFilter(private val gain: Double = 0.18) {
    private var x = 0.0
    private var y = 0.0
    private var has = false

    /** Feeds one reading (degrees); returns the smoothed heading. */
    fun add(deg: Double): Double {
        val r = Math.toRadians(deg)
        if (!has) {
            x = cos(r); y = sin(r); has = true
        } else {
            x += gain * (cos(r) - x)
            y += gain * (sin(r) - y)
        }
        return Geo.normalize(Math.toDegrees(atan2(y, x)))
    }

    companion object {
        /** The heading from a 3×3 rotation matrix `r` (device to world: east, north, up), row-major as Android gives it. */
        fun fromRotation(r: FloatArray): Double {
            val flat = abs(r[8]) > 0.7f
            val east = if (flat) r[1] else -r[2]
            val north = if (flat) r[4] else -r[5]
            return Geo.normalize(Math.toDegrees(atan2(east.toDouble(), north.toDouble())))
        }
    }
}
