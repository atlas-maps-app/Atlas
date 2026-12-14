package app.atlas.mapview

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.calculateEndPadding
import androidx.compose.foundation.layout.calculateStartPadding
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.drawscope.drawIntoCanvas
import androidx.compose.ui.graphics.nativeCanvas
import androidx.compose.ui.input.pointer.PointerEvent
import androidx.compose.ui.input.pointer.PointerInputScope
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalLayoutDirection
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import androidx.lifecycle.compose.LocalLifecycleOwner
import app.atlas.geo.LatLon
import app.atlas.geo.UnitSystem
import app.atlas.mapview.vk.HonestMap
import app.atlas.mapview.vk.LocalChromeShapes
import app.atlas.mapview.vk.VkHost
import app.atlas.mapview.vk.VkSurface
import app.atlas.mapview.vk.chromeSurface
import app.atlas.model.Place
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import java.util.Locale

/**
 * The map: the core ([MapEngine.core], plan-vector K11) draws it with Vulkan into its own window under all of this (a
 * SurfaceView, or the TextureView the debug switch asks for), every place, from the packs on the phone [MapEngine] is
 * wired to; with gestures (pan, pinch, rotate, two- and three-finger tilt with its readout, double tap, long press,
 * two-finger measure) and the overlays the core does not draw on top, projected with the core's camera in the drawn
 * pack's own frame. The light is the live moment (the clock and the forecast) unless [style] fixes one. [debug] shows
 * the core's line over the map; [units] are the measuring tape's.
 *
 * Until the core's first picture is complete the paper covers it; where it has no tiles at a place the map says why.
 * Where the phone cannot run the core, T2's honest state stands in the map's place. Until 5 November today's map (the
 * renderer's port, rasterised on the canvas) drew the places the core had no tiles for (ENGINE.md step 3).
 */
@Composable
fun AtlasMap(
    state: MapState,
    modifier: Modifier = Modifier,
    style: MapStyle = MapStyle(),
    overlays: MapOverlays = MapOverlays(),
    contentPadding: PaddingValues = PaddingValues(),
    onTap: (MapHit) -> Unit = {},
    onLongPress: (LatLon) -> Unit = {},
    /** A long press on a building the core draws: the building under the finger (in place of [onLongPress]). */
    onLongPressBuilding: ((MapPick) -> Unit)? = null,
    /** A tap on a building the core draws: the building under the finger and where it was (px), in place of [onTap]. */
    onTapBuilding: ((MapPick, Offset) -> Unit)? = null,
    /** A tap on the ground the core draws: what it shows there and where the finger was (px), in place of [onTap]. */
    onTapGround: ((GroundPick, Offset) -> Unit)? = null,
    /**
     * The place a tap on a building the core draws opens ([MapHit.OnFeature]): the building itself or a point of
     * interest in it, or null where it holds none (the tap is then [MapHit.Empty]). Null: a tap on a building is a tap
     * on the map, as before.
     */
    featureOf: (suspend (MapPick) -> Place?)? = null,
    onCameraMove: (camera: CameraPosition, byUser: Boolean) -> Unit = { _, _ -> },
    debug: Boolean = false,
    units: UnitSystem = UnitSystem.forLocale(Locale.getDefault()),
    /** The face of [MapOverlays.labels]: the boards' Instrument Serif italic. */
    labelTypeface: android.graphics.Typeface? = null,
) {
    val density = LocalDensity.current
    val assets = LocalContext.current.assets
    val direction = LocalLayoutDirection.current
    val view = LocalView.current
    val scope = rememberCoroutineScope()
    // One controller for the map's life: a new state (a screen's own camera) is handed to it ([MapController.take]), so
    // the core's map, its surface and tiles stay.
    val controller = remember { MapController(state, scope) }
    val tap by rememberUpdatedState(onTap)
    val longPress by rememberUpdatedState(onLongPress)
    val longPressBuilding by rememberUpdatedState(onLongPressBuilding)
    val tapBuilding by rememberUpdatedState(onTapBuilding)
    val tapGround by rememberUpdatedState(onTapGround)
    val feature by rememberUpdatedState(featureOf)
    val cameraMove by rememberUpdatedState(onCameraMove)

    val insets = with(density) {
        Insets(
            contentPadding.calculateStartPadding(direction).toPx(), contentPadding.calculateTopPadding().toPx(),
            contentPadding.calculateEndPadding(direction).toPx(), contentPadding.calculateBottomPadding().toPx(),
        )
    }
    SideEffect {
        controller.density = density.density
        controller.fontScale = density.fontScale
        controller.style = style
        controller.labelTypeface = labelTypeface
        controller.overlays = overlays
        if (controller.gestures.config.measureEnabled != overlays.measure || controller.gestures.config.touchSlop != 8f * density.density) {
            controller.gestures.config = GestureConfig.forDensity(density.density, overlays.measure)
        }
        controller.debug = debug
        controller.units = units
        controller.insets = insets
        controller.onTap = { tap(it) }
        controller.onLongPress = { longPress(it) }
        controller.onLongPressBuilding = if (longPressBuilding != null) { p -> longPressBuilding?.invoke(p) } else null
        controller.onTapBuilding = if (tapBuilding != null) { p, at -> tapBuilding?.invoke(p, at) } else null
        controller.onTapGround = if (tapGround != null) { p, at -> tapGround?.invoke(p, at) } else null
        controller.featureOf = if (feature != null) { p -> feature?.invoke(p) } else null
        controller.onCameraMove = { c, u -> cameraMove(c, u) }
        // the tilt's soft tick at its stops, on the view under the fingers (Android's touch feedback setting applies)
        controller.haptic = { view.performHapticFeedback(it) }
        if (controller.fonts == null) controller.fonts = MapEngine.fonts(assets)
        controller.take(state)
    }
    DisposableEffect(controller) {
        controller.attach()
        onDispose { controller.detach() }
    }
    // The app's window hidden (ON_STOP) and shown again (ON_START): no frame while hidden (ENGINE.md's audit, B1).
    val lifecycle = LocalLifecycleOwner.current.lifecycle
    DisposableEffect(controller, lifecycle) {
        val observer = LifecycleEventObserver { _, event ->
            when (event) {
                Lifecycle.Event.ON_STOP -> controller.hidden = true
                Lifecycle.Event.ON_START -> controller.hidden = false
                else -> Unit
            }
        }
        lifecycle.addObserver(observer)
        onDispose { lifecycle.removeObserver(observer) }
    }
    // CI's hidden pass with the window kept (HiddenScript; MainActivity's atlas.vk.script, debug and bench builds)
    LaunchedEffect(controller) {
        if (MapEngine.script == HiddenScript.NAME) {
            MapEngine.script = null
            HiddenScript.run(controller, state)
        }
    }
    // The core (K11): what MapEngine.core says draws, the chrome's shapes over the map (K11b) told whether the core
    // frosts under them (it does on its SurfaceView, where its picture is the one seen).
    val coreState = MapEngine.core
    val chrome = LocalChromeShapes.current
    val host = MapEngine.host
    val ready = coreState as? CoreState.Ready
    LaunchedEffect(controller, ready, host) {
        controller.useCore(ready?.core, ready?.let { MapEngine.packs() }, host == VkHost.TEXTURE)
    }
    val off = (coreState as? CoreState.Off)?.reason
    SideEffect {
        controller.honest = off
        controller.coreExpected = coreState is CoreState.Starting || coreState is CoreState.Ready
    }
    // T2's honest state: the phone cannot run the core, or the core could not make this map's frame.
    val honest = off ?: controller.coreRefused
    val coreMap = controller.core
    DisposableEffect(chrome, controller) {
        controller.chrome = chrome
        chrome?.onChange = { controller.chromeMoved() }
        onDispose {
            chrome?.onChange = null
            if (controller.chrome === chrome) controller.chrome = null
        }
    }
    LaunchedEffect(controller, state) {
        // Anything that changes the picture asks for a frame; the frame loop conflates the requests.
        launch { snapshotFlow { controller.overlays.markers }.collect { controller.warm(it) } }
        launch {
            snapshotFlow {
                Inputs(
                    state.camera, state.time, controller.style, controller.size, controller.insets, controller.lookAhead,
                    controller.overlays.location, controller.frame, controller.overlays.onGround,
                )
            }.collect { controller.update() }
        }
        // The live moment moves on with the clock; hidden, the return brings it up to date (MapController.hidden).
        launch {
            while (true) {
                delay(60_000)
                if (state.time == null && !controller.hidden) controller.update()
            }
        }
        snapshotFlow { state.follow to controller.overlays.location }.collect { controller.followUpdate() }
    }
    Box(
        modifier
            .clipToBounds()
            .semantics {
                contentDescription = "Map"
                // what the picture is: tests and accessibility services can tell a drawn map from one still on its way
                stateDescription = when (val st = state.status) {
                    is MapStatus.Ready -> "ready"
                    is MapStatus.Loading -> "loading"
                    is MapStatus.Downloading -> "downloading"
                    is MapStatus.NoData -> "no map data: ${st.reason}"
                }
            }
            .onSizeChanged { controller.size = it.width to it.height },
    ) {
        if (coreMap != null) {
            // Its own window binding per core map: the camera source and buffer the core reads are this map's.
            key(coreMap) {
                VkSurface(
                    coreMap.core, if (coreMap.texture) VkHost.TEXTURE else VkHost.SURFACE, coreMap.source, coreMap.camera,
                    Modifier.fillMaxSize().chromeSurface(chrome),
                )
            }
        }
        // The canvas's layer over the core's window (its view lets the core's picture show through): the start's paper,
        // the line, the location and the markers; in the honest state nothing. It takes the map's gestures, so a touch
        // reaches them wherever nothing over it (the honest state's button, the wait's slot) takes it first.
        Box(
            Modifier
                .fillMaxSize()
                .pointerInput(controller) { pointers(controller) }
                .drawBehind {
                    if (honest != null) return@drawBehind
                    // Where the canvas draws nothing over the core's picture (ENGINE.md gain 12) it hands the core what
                    // changed and leaves the window as it is: it reads neither the frames' tick nor the camera, so the
                    // window over the map is not drawn again at each frame. Its own state's tick draws it again.
                    controller.canvasTick.intValue
                    if (controller.canvasIdle()) {
                        controller.handOver()
                        return@drawBehind
                    }
                    // Reading the tick subscribes this draw (and only the draw) to new frames.
                    controller.frameTick.intValue
                    drawIntoCanvas { controller.draw(it.nativeCanvas) }
                },
        )
        if (honest != null) HonestMap(honest)
        MapWaitSlot(controller, state, contentPadding)
    }
}

/**
 * What the map waits for, drawn by whoever provides [LocalMapWait] (App's chip; nothing by default): the map box's
 * outermost layer, over the canvas's line, the location and the markers, so that no marker covers its words, and only
 * its content takes touches (the slot gives the box no pointer input of its own: a touch beside the content reaches the
 * map's gestures). Nothing while the start's paper shows ([MapController.paperUp]), which says no "Loading"
 * (StartCover): the content composes from the core's first picture under it on, so a PICTURE wait it is given is never
 * the start's. It reads [MapState.wait] and the paper in its own scope, so a wait that changes (its bytes, at each of
 * the windows' ticks) recomposes the slot alone, never the map's box.
 */
@Composable
private fun BoxScope.MapWaitSlot(controller: MapController, state: MapState, padding: PaddingValues) {
    if (controller.paperUp(MapEngine.core)) return
    LocalMapWait.current(this, state.wait, padding)
}

/** What a frame depends on, for change detection. */
private data class Inputs(
    val camera: CameraPosition,
    val time: java.time.Instant?,
    val style: MapStyle,
    val size: Pair<Int, Int>,
    val insets: Insets,
    val lookAhead: Float,
    /** A new fix: the moment moved on, so the light may have. */
    val location: UserLocation?,
    /** The pack drawn changed: its frame is the gestures' and the overlays'. */
    val frame: app.atlas.render.live.RegionFrame?,
    /** Routes or areas came or went: the core draws the location only where the canvas draws nothing over the map. */
    val ground: Boolean,
)

/**
 * Feeds the pointer events of the view to the controller's gesture machine, with its timeouts. A cancel (the system
 * took the touches: an OEM's three-finger screenshot, the shade pulled over the map) reaches Compose's pointer input
 * as every finger lifting at once, each lift already consumed; the machine hears it as a cancel, not as lifts.
 */
private suspend fun PointerInputScope.pointers(controller: MapController) {
    val g = controller.gestures
    try {
        awaitPointerEventScope {
            var last = 0L
            while (true) {
                val deadline = g.deadline
                val event = if (deadline != null) {
                    withTimeoutOrNull(maxOf(1L, deadline - last)) { awaitPointerEvent() }
                } else {
                    awaitPointerEvent()
                }
                if (event == null) {
                    last = deadline!!
                    g.timeout(deadline)
                    continue
                }
                if (isCancel(event)) {
                    g.cancel()
                    continue
                }
                var time = last
                for (c in event.changes) {
                    time = maxOf(time, c.uptimeMillis)
                    val id = c.id.value
                    when {
                        c.pressed && !c.previousPressed -> g.down(id, c.position.x, c.position.y, c.uptimeMillis)
                        !c.pressed && c.previousPressed -> g.up(id, c.position.x, c.position.y, c.uptimeMillis)
                        c.pressed && c.position != c.previousPosition -> g.move(id, c.position.x, c.position.y, c.uptimeMillis)
                    }
                }
                last = time
                g.frame(time)
                for (c in event.changes) if (c.pressed || c.previousPressed) c.consume()
            }
        }
    } finally {
        g.cancel()
    }
}

/**
 * Whether [event] is Compose's cancel: every pointer that was down lifted in this one event, its lift consumed before
 * anyone saw it (real lifts come one pointer an event, unconsumed).
 */
internal fun isCancel(event: PointerEvent): Boolean =
    event.changes.any { it.previousPressed } && event.changes.all { !it.pressed && (!it.previousPressed || it.isConsumed) }
