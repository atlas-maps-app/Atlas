package app.atlas.mapview.vk

import app.atlas.mapcore.AtTarget
import app.atlas.mapview.MapController
import app.atlas.mapview.MapEngine
import app.atlas.mapview.MapStatus
import app.atlas.mapview.MapWait
import app.atlas.mapview.NoDataWhy
import app.atlas.mapview.WaitCause

/** What the core said of its last frame's picture ([CoreMap], from each frame it presented). */
internal interface CorePicture {
    /** Final: every tile the view wants drawn by itself and every fade done (the frame's blend too). */
    val complete: Boolean

    /** Every tile the view wants drawn by itself, whatever still fades: the picture as it will stay. */
    val whole: Boolean
}

/** What the map says of its picture: the rules the map (`MapController`) applies, apart from it (EdgeTest reads them). */
internal object MapStatusRule {
    /**
     * Where the core draws the camera's place: ready once its picture is whole and shows (the start's paper fading from
     * it, [StartCover.showing]), however its tiles still fade in (loadfacts, 1 December 2026: nothing waits for a fade);
     * loading until then.
     */
    fun drawn(picture: CorePicture, cover: StartCover): MapStatus =
        if (picture.whole && cover.showing) MapStatus.Ready else MapStatus.Loading(null)

    /**
     * Whether the picture is final (MapController.settled, which HiddenScript and the scripts' "final" read), the map's
     * own animations aside: where the core draws the camera's place, and wherever the status says ready (the windows'
     * place while they rest takes the picture's), its picture complete and the start's paper begun
     * ([CorePicture.complete], [StartCover.started]), as before loadfacts part 2 made ready mean whole (decision 2:
     * `settled` does not move); elsewhere once nothing is loading, so a place with no data settles as it did.
     */
    fun settled(place: MapPlace, status: MapStatus, loading: Boolean, picture: CorePicture, cover: StartCover): Boolean =
        if (place == MapPlace.DRAWN || status == MapStatus.Ready) picture.complete && cover.started else !loading

    /** What the map waits for where the core draws the camera's place ([drawn] said [status]): its picture, until ready. */
    fun drawnWait(status: MapStatus): MapWait? = if (status == MapStatus.Ready) null else MapWait(MapWait.Phase.PICTURE)

    /**
     * What the map is where the core has no tiles at the camera's place ([place]): within the windows' reach what they
     * do ([windows]), or no map data where none will come ([windowsOn] false: no windows in this process); beyond it the
     * way to the map; beyond the levels' reach the world on its way ([online]), or to come with the first connection.
     * Null where the core draws the place. Each of them asked only where the place needs it, as the map did.
     */
    fun place(place: MapPlace, online: () -> Boolean, windowsOn: () -> Boolean, windows: () -> MapStatus?): MapStatus? =
        when (place) {
            MapPlace.DRAWN -> null
            MapPlace.WINDOWS -> windows() ?: if (!windowsOn()) MapStatus.NoData(MapController.NO_DATA, NoDataWhy.NO_DATA) else null
            MapPlace.NEAR -> MapStatus.NoData(MapController.ZOOM_IN, NoDataWhy.ZOOM_IN)
            MapPlace.WORLD -> if (online()) {
                MapStatus.Downloading(MapController.WORLD, -1, -1)
            } else {
                MapStatus.NoData(MapController.WORLD_OFFLINE, NoDataWhy.WORLD_OFFLINE)
            }
        }

    /**
     * What the map waits for where the core has no tiles at the camera's place ([place], as [MapStatusRule.place] says
     * it): within the windows' reach what they wait for ([windows]); beyond the levels' reach the world's map, on its way
     * or with the first connection ([online]). Null where the core draws the place (then [drawnWait]) and where nothing
     * comes: no map data, or a nearer view to take.
     */
    fun placeWait(place: MapPlace, online: () -> Boolean, windows: () -> MapWait?): MapWait? = when (place) {
        MapPlace.DRAWN, MapPlace.NEAR -> null
        MapPlace.WINDOWS -> windows()
        MapPlace.WORLD -> MapWait(MapWait.Phase.WORLD, cause = if (online()) null else WaitCause.OFFLINE)
    }

    /**
     * What the map is where the core draws a place whose window has not come yet: not on the phone, offline; its place's
     * pack on its way, where the app fetches one that holds it ([coming]: how far); on its way while the windows
     * ([status]) take it from its country's tiles ([country]: the place's, where it is a country's), fetch its data, build
     * it, or wait to try again after it did not come (never Ready: loadfacts); null while they rest.
     */
    fun windows(online: Boolean, coming: () -> MapEngine.PackComing?, country: () -> String?, status: () -> Windows.Status?): MapStatus? {
        if (!online) return MapStatus.NoData(OFFLINE, NoDataWhy.OFFLINE)
        coming()?.let { return MapStatus.Downloading(it.name, it.done, it.bytes) }
        val where = country() ?: "this area"
        return when (val s = status()) {
            is Windows.Status.Fetching -> MapStatus.Downloading(where, -1, -1, building = !s.tiles)
            is Windows.Status.Building -> MapStatus.Downloading(where, -1, -1, building = true)
            // its data did not come: on its way still, the next try to come (loadfacts: a waiting place is never Ready)
            is Windows.Status.Waiting -> MapStatus.Loading(where)
            Windows.Status.Idle, null -> null
        }
    }

    /**
     * What the map waits for where the core draws a place whose window has not come yet, the facts beside
     * [MapStatusRule.windows]: offline, the connection; the place's pack coming, its bytes; else what the windows do
     * ([status]): the source fetched, the bytes of its answer, building, or the wait after a failure, why and until when;
     * a failure that is not the core's refusal while Overpass is switched off ([overpassOff]) is that, as the pill says.
     * Every time on the windows' clock. Null where the windows rest.
     */
    fun windowsWait(
        online: Boolean,
        coming: () -> MapEngine.PackComing?,
        status: () -> Windows.Status?,
        overpassOff: () -> Boolean = { false },
    ): MapWait? {
        if (!online) return MapWait(MapWait.Phase.OFFLINE, cause = WaitCause.OFFLINE)
        coming()?.let { return MapWait(MapWait.Phase.PACK, bytes = it.done, totalBytes = it.bytes) }
        return when (val s = status()) {
            is Windows.Status.Fetching -> MapWait(
                MapWait.Phase.GETTING, source = s.source, sinceMs = s.waitSince, stepSinceMs = s.since, bytes = s.bytes,
                failures = s.failures,
            )
            is Windows.Status.Building -> MapWait(
                MapWait.Phase.BUILDING, sinceMs = s.waitSince, stepSinceMs = s.since, failures = s.failures,
            )
            is Windows.Status.Waiting -> MapWait(
                MapWait.Phase.WAITING, cause = if (!s.refused && overpassOff()) WaitCause.SWITCHED_OFF else s.cause, sinceMs = s.waitSince, host = s.host, turn = s.turn, others = s.others,
                code = s.code, failures = s.failures, nextTryMs = s.until,
            )
            Windows.Status.Idle, null -> null
        }
    }

    /**
     * What shows at the place while a window or a level's tile is on its way there ([MapPlace.WINDOWS]), as the core's
     * fact [at] says: the world, the country's levels (a level's tile, its own or one standing in), or nothing. Null where
     * the place's own tile is drawn (a window never is where one is wanted) or no frame said anything yet.
     */
    fun under(at: AtTarget): MapWait.Under? = when {
        !at.known -> null
        else -> when (at.drawn) {
            AtTarget.Drawn.WORLD -> MapWait.Under.WORLD
            AtTarget.Drawn.LEVEL -> MapWait.Under.LEVELS
            AtTarget.Drawn.NOTHING -> MapWait.Under.NOTHING
            AtTarget.Drawn.WINDOW -> null
        }
    }

    /** The map's words where it is offline and the place is not on the phone (the pill's are [Windows.line]'s). */
    const val OFFLINE = "offline, and this area is not on the phone yet"
}
