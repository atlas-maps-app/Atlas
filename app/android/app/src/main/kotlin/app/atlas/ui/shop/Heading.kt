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
 * The phone's heading in whole degrees from true north, from the app's one compass ([Compass]), or, where the phone has no
 * compass, the direction the last fix was moving in; null while neither is known. It listens only while the screen is on
 * show: a phone put in a pocket must not keep the sensor running.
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
