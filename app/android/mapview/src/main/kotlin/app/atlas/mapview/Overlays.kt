package app.atlas.mapview

import androidx.compose.runtime.Immutable
import app.atlas.geo.LatLon
import app.atlas.model.Place

/**
 * The engine's looks. AUTO follows the real daylight at the camera's place; CHART is the boats' guidance (the live light
 * with the sea marks), not a look the map offers.
 */
enum class Theme { AUTO, DAY, NIGHT, CHART }

/** Optional layers on the one look. */
enum class MapLayer { HILLSHADE, CONTOURS, TRANSIT, CYCLE_NETWORK, HIKING, SEAMARKS, TREES, POIS, LABELS, BUILDINGS_3D, SHADOWS }

@Immutable
data class MapStyle(
    val theme: Theme = Theme.AUTO,
    val layers: Set<MapLayer> = setOf(MapLayer.POIS, MapLayer.LABELS, MapLayer.BUILDINGS_3D, MapLayer.SHADOWS, MapLayer.TREES),
    /** Preferred language for names (name:xx), null for local names. */
    val language: String? = null,
    /** Colours a little more subtle (calm) except close up, as the boards' Main shows. */
    val calm: Boolean = false,
)

/** How a marker is drawn. */
enum class MarkerStyle {
    /** A round pin with a symbol, pointing at its place. */
    PIN,
    /** A small dot with a symbol, for many places at once. */
    DOT,
    /** A brand's logo as the pin. */
    BRAND,
    /** A count of places close together. */
    CLUSTER,
    /** A chip with a symbol and a short value, e.g. "⚡ 150" or "★ 4.8". */
    CHIP,
}

/**
 * A thing on the map. [symbol] is an icon id from `:places` (Maki/Temaki/Atlas names, e.g. "restaurant", "cafe",
 * "charging_station"); [logo] a brand id from `:places` brands. [ring] draws a progress ring 0..1 around the pin
 * (how long a place is still open, a charger's free share); [badge] a small corner badge (a symbol id).
 */
@Immutable
data class Marker(
    val id: String,
    val at: LatLon,
    val symbol: String,
    val colour: Long = 0xFF14161B,
    val style: MarkerStyle = MarkerStyle.PIN,
    val label: String? = null,
    val value: String? = null,
    val logo: String? = null,
    val badge: String? = null,
    val ring: Float? = null,
    val count: Int? = null,
    val selected: Boolean = false,
    /** Higher wins when markers collide; losers fold into clusters or hide. */
    val priority: Int = 0,
    val place: Place? = null,
    /** A place closed, or closed by the time one gets there: drawn sunk into the map ([MarkerPainter.night]). */
    val faded: Boolean = false,
    /** Of a kind people come to its category for most (a supermarket among the groceries): a ring round it. */
    val outlined: Boolean = false,
    /**
     * The [PlaceShape] that stands for it ([MapOverlays.shapes], by its id; null: none): while the core draws that shape
     * large enough on the screen, this pin is left out, and a tap on the shape is a tap on this marker.
     */
    val shape: String? = null,
)

/** What a [MapLabel] names, which sets its look: the Main board's two map labels. */
enum class LabelKind {
    /**
     * A water ("IJ"): italic serif 21 board px in #2F5A84 on a 10 px white glow at 85 %. The world's waters and rivers,
     * which the core picks and places (ENGINE.md step 5, "Names"), are named in it too: the board has this one water
     * label, for a sea as for a lake.
     */
    WATER,

    /** A quarter ("Jordaan"): italic serif 17 board px in #3A3F4B on white halos of 6 and 2 px. */
    AREA,

    /**
     * The world's names (ENGINE.md step 5, "Names"), which the core picks and places: a city (and a country) in the
     * Main board's place style, a quarter's; a town the same at 15 px; a village (and a suburb) at 13 px.
     */
    CITY,
    TOWN,
    VILLAGE,

    /** A name on the globe, beyond 6,000 km: the Globe board's Geist 700 at 12 px, white on a soft night glow. */
    GLOBE,
}

/**
 * A place's name over the map, centred on the first of its [points] that stands on screen clear of the map's chrome,
 * the markers and the other labels (centred on it, else above it or beside it): a quarter's one point, a large water's
 * points along it, the likeliest first. The board sets these over the engine's own small-capital canal names, which
 * they never repeat: only quarters and large waters are named here. Higher [priority] goes first.
 */
@Immutable
data class MapLabel(val id: String, val text: String, val kind: LabelKind, val points: List<LatLon>, val priority: Int = 0)

/** A route drawn on the map, with a white casing as on the boards. */
@Immutable
data class RouteLine(
    val id: String,
    val points: List<LatLon>,
    val colour: Long = 0xFF2E5BFF,
    val widthDp: Float = 6f,
    val casing: Long = 0xFFFFFFFF,
    val dashed: Boolean = false,
    /** An alternative: drawn quieter and under the main route. */
    val alternative: Boolean = false,
    /** Distance along the route already travelled, drawn faded. */
    val travelled: Double = 0.0,
    /** A chip on the line, e.g. "6′". */
    val label: String? = null,
)

/**
 * The blue dot: where the phone is, how sure, and which way it faces; its [look] [Look.OLD] for a last known position
 * (no fix now), drawn grey wherever a live one is blue.
 */
@Immutable
data class UserLocation(
    val at: LatLon,
    val accuracyM: Double,
    val heading: Double? = null,
    val speed: Double? = null,
    val look: Look = Look.LIVE,
) {
    /** How the puck is drawn: [LIVE] blue (#2E5BFF), [OLD] grey (#6C717B) wherever the blue is. */
    enum class Look { LIVE, OLD }
}

/**
 * A place shown by its own shape instead of its pin (the user's notes of 2 and 6 December 2026: a building's outline
 * highlighted, a park's area, a street's run). A marker names it by [id] ([Marker.shape]): while the core draws it and
 * it spans at least a pin's size on the screen, the marker's pin is left out; where it is not drawn (zoomed far out,
 * its tile not loaded, past the bounds) or smaller, the pin is. A tap on it is a tap on its marker. Drawn by the core
 * alone (`MapCore.chosen`); the canvas draws the pins.
 */
sealed interface PlaceShape {
    val id: String
}

/**
 * A building by its OpenStreetMap [building] id (a way or a relation), drawn with its own walls, roof and detail, a rim
 * along its outline and its walls and roof toward [colour] (0xAARRGGBB, its alpha ignored; as a pin has its family's
 * colour); [listed]: one of the results, drawn lighter, else the place open.
 */
@Immutable
data class BuildingShape(
    override val id: String,
    val building: app.atlas.model.OsmId,
    val colour: Long = 0xFF2E5BFF,
    val listed: Boolean = false,
) : PlaceShape

/**
 * A shape on the ground: a polygon ([rings]' first the outer, the others its holes; each closed or not) filled with
 * [fill] and stroked with [stroke] [widthDp] wide (0xAARRGGBB; a stroke of alpha 0, none), or a [line] (each ring a run
 * of it) in [stroke] on a white casing. Over the land and the roads, under the buildings, the trees, the labels and the
 * markers.
 */
@Immutable
data class GroundShape(
    override val id: String,
    val rings: List<List<LatLon>>,
    val line: Boolean = false,
    val fill: Long = 0x332E5BFF,
    val stroke: Long = 0xFF2E5BFF,
    val widthDp: Float = 2f,
) : PlaceShape

/**
 * A shaded circle, e.g. "within 200 m of a bike dock" in the query builder. It stays beside [GroundShape]: an exact
 * circle by its radius, which a polygon would only approach, drawn by the routes' pass with no points against the bounds
 * on shapes.
 */
@Immutable
data class AreaOverlay(val id: String, val centre: LatLon, val radiusM: Double, val fill: Long = 0x332E5BFF, val stroke: Long = 0xFF2E5BFF)

/**
 * The building the app asks about (FillIn's question, the board's look), the way or relation [id]: drawn plain (no
 * windows, no facade detail), its walls in one flat colour [wall] (0xRRGGBB: the board's grey before an answer, the
 * answer's colour as the board draws it after; [OWN_WALL] where their colour is not asked about), and [hatched] while
 * the question is open. Where its roof's shape is asked about, [roof] is the roof the board's house stands under in
 * its place: [ROOF_FLAT], the plain box, until the answer, then the answer's ([ROOF_GABLED], [ROOF_HIPPED]);
 * [ROOF_OWN]: the building's own, as the map has it. The core draws it so (MapCore.ask).
 */
@Immutable
data class AskedBuilding(val id: app.atlas.model.OsmId, val wall: Int, val hatched: Boolean, val roof: Int = ROOF_OWN) {
    companion object {
        /** [wall] where the walls' colour is not asked about: they keep the colour the map gives them. */
        const val OWN_WALL = -1
        const val ROOF_OWN = 0
        const val ROOF_FLAT = 1
        const val ROOF_GABLED = 2
        const val ROOF_HIPPED = 3

        /** The code of OpenStreetMap's roof:shape [shape] among those the house is drawn in; [ROOF_FLAT] for another. */
        fun roofOf(shape: String): Int = when (shape) {
            "gabled" -> ROOF_GABLED
            "hipped" -> ROOF_HIPPED
            else -> ROOF_FLAT
        }
    }
}

@Immutable
data class MapOverlays(
    val markers: List<Marker> = emptyList(),
    /** Names over the map, as the Main board sets "IJ" and "Jordaan" over the engine's frame. */
    val labels: List<MapLabel> = emptyList(),
    /** Where the screen's own chrome stands (boxes in dp from the map's top left): no label goes under it. */
    val labelKeepOut: List<androidx.compose.ui.geometry.Rect> = emptyList(),
    val routes: List<RouteLine> = emptyList(),
    val location: UserLocation? = null,
    val areas: List<AreaOverlay> = emptyList(),
    /** Shows a two-finger measuring tape when two fingers rest on the map. */
    val measure: Boolean = true,
    /** The building the app asks about, drawn as asked where the core draws the map. */
    val asked: AskedBuilding? = null,
    /**
     * The places shown by their own shapes, where the core draws the map: at most [ShapeBounds.BUILDINGS] buildings (the
     * one not listed first) and [ShapeBounds.POINTS] points of ground shapes; the rest keep their pins
     * ([MapController.shapesLeftToPins] says how many).
     */
    val shapes: List<PlaceShape> = emptyList(),
) {
    /** Whether something lies on the ground under the symbols (a route, an area), which the canvas draws over the map. */
    val onGround: Boolean get() = routes.isNotEmpty() || areas.isNotEmpty()
}

/**
 * The building under a point of the map as the core drew it ([id]: the building, an outline or the one a part stands
 * in; [part] the part met, 0 for the outline itself), where the finger's ray met it ([at]), and the face it met as the
 * building's geometry draws it: its roof ([roof]), else a wall (a gable among them); that face's slot word ([slot]: the
 * tiles' roof_slot or wall_slot, which palette.PaletteFace reads) and its base colour ([rgb], 0xRRGGBB before light).
 */
@Immutable
data class MapPick(
    val id: app.atlas.model.OsmId,
    val part: Long,
    val at: LatLon,
    val roof: Boolean = false,
    val slot: Int = 0,
    val rgb: Int = 0,
) {
    companion object {
        /** The core's line of a pick (`MapCore.pick`: "way 123 0 52.3745 4.8838 roof 80 11425599"), or null for none. */
        fun parse(line: String): MapPick? {
            val parts = line.split(' ')
            if (parts.size != 8) return null
            val id = app.atlas.model.OsmId.parse(parts[0] + " " + parts[1]) ?: return null
            val lat = parts[3].toDoubleOrNull() ?: return null
            val lon = parts[4].toDoubleOrNull() ?: return null
            val roof = when (parts[5]) {
                "roof" -> true
                "wall" -> false
                else -> return null
            }
            val slot = parts[6].toIntOrNull() ?: return null
            val rgb = parts[7].toIntOrNull() ?: return null
            return MapPick(id, parts[2].toLongOrNull() ?: 0L, LatLon(lat, lon), roof, slot, rgb)
        }
    }
}

/**
 * What a point of the map shows of the ground as the core drew it (`MapCore.pickGround`): what the finger's ray met
 * ([what]), the slot of the user's palette that paints it ([slot]: palette.Slot's code, 0 where none does: sand, rock,
 * a cycleway's red) and where ([at]).
 */
@Immutable
data class GroundPick(val what: What, val slot: Int, val at: LatLon) {
    /** The bare ground under everything, a fill of the ground (a land's, an area's, a road's), the water, a quay's wall. */
    enum class What { PLATE, FILL, WATER, QUAY }

    companion object {
        /** The core's line of a ground pick (`MapCore.pickGround`: "water 16 52.3745 4.8838"), or null for none. */
        fun parse(line: String): GroundPick? {
            val parts = line.split(' ')
            if (parts.size != 4) return null
            val what = when (parts[0]) {
                "plate" -> What.PLATE
                "fill" -> What.FILL
                "water" -> What.WATER
                "quay" -> What.QUAY
                else -> return null
            }
            val slot = parts[1].toIntOrNull() ?: return null
            val lat = parts[2].toDoubleOrNull() ?: return null
            val lon = parts[3].toDoubleOrNull() ?: return null
            return GroundPick(what, slot, LatLon(lat, lon))
        }
    }
}

/** What a tap found. */
sealed interface MapHit {
    val at: LatLon
    data class OnMarker(val marker: Marker, override val at: LatLon) : MapHit
    /** A place drawn by the engine itself (a point of interest, a building). */
    data class OnFeature(val place: Place, override val at: LatLon) : MapHit
    data class Empty(override val at: LatLon) : MapHit
}

/**
 * What a tap on the building [picked] is: the [place] it opens, where it holds one, at the point the tap met it; else
 * an empty tap on the street under the finger ([street]; where the finger's ray meets no ground, where it met the
 * building), so a screen that closes its selection on an empty tap closes it on a house too.
 */
internal fun featureHit(place: Place?, picked: MapPick, street: LatLon?): MapHit =
    if (place != null) MapHit.OnFeature(place, picked.at) else MapHit.Empty(street ?: picked.at)
