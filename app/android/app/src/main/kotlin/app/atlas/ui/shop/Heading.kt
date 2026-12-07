package app.atlas.ui.shop

import androidx.compose.runtime.Composable
import androidx.compose.runtime.State
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.platform.LocalContext
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import app.atlas.Services
import app.atlas.geo.LatLon
import app.atlas.nav.LocalServices
import app.atlas.services.Compass
import app.atlas.ui.search.HereContext

/**
 * The way the phone faces, in degrees from true north, or null while it is not known. It is the app's one compass
 * ([Compass]): a whole degree within 0.75° of the heading. Where the compass gives nothing (a phone with no compass, but
 * also before a compass's first reading, or while its sensor sends nothing), it is the bearing of the last fix, as the
 * fix gives it, if that fix moves faster than 0.7 m/s: slower, its bearing is mostly noise. It listens only while the
 * screen is on show: a phone put in a pocket must not keep the sensor running.
 */
@Composable
internal fun rememberHeading(): State<Float?> {
    val context = LocalContext.current
    val services = LocalServices.current
    val fix by services.location.last.collectAsStateWithLifecycle()
    val compass = remember(context, services) { Compass.flow(context.applicationContext, { HereContext.phoneAt(services) }, services.clock) }
    val sensed by compass.collectAsStateWithLifecycle(initialValue = null)
    return remember { derivedStateOf { sensed?.toFloat() ?: fix?.takeIf { (it.speed ?: 0.0) > 0.7 }?.bearing?.toFloat() } }
}

/** Where the person is, kept up to date as fixes arrive (rounded to about 5 m so lists do not reload for nothing). */
@Composable
internal fun rememberLiveHere(): LatLon {
    val services = LocalServices.current
    val fix by services.location.last.collectAsStateWithLifecycle()
    val start = remember(services) { services.startCameraNow()?.target ?: Services.WESTERKERK }
    val at = fix?.location ?: start
    return remember(Math.round(at.lat * 20000), Math.round(at.lon * 20000)) { at }
}
