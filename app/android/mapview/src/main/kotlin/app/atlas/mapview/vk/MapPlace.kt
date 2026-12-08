package app.atlas.mapview.vk

import app.atlas.mapcore.AtTarget
import app.atlas.mapview.MapEngine

/**
 * What the core has at a camera's place (ENGINE.md step 3: the core draws every place), as its last frame said it
 * ([AtTarget], loadfacts part 4): something drawn there and nothing wanted ([DRAWN]: its tiles, a level's, or the
 * world's); a window or a level's tile wanted there, on its way ([WINDOWS]); nothing drawn or wanted, the place within
 * the cover's reach but beyond the windows', the map nearer ([NEAR]); nothing drawn beyond the cover's reach, the world
 * not on the phone ([WORLD]). Where it has none it draws its own cover (the windows it has around the place, the plate),
 * and the map says why (MapController's line). Until 5 November the transitional rule (Transition.pathOf) handed such a
 * place outside the countries, and beyond their reach, to today's map; until loadfacts part 4 Kotlin guessed the reaches
 * (9 km for the windows, 18 km for the levels) from the camera's distance.
 */
internal enum class MapPlace {
    DRAWN, WINDOWS, NEAR, WORLD;

    companion object {
        /**
         * The place the core's fact at the camera's target [at] says: [DRAWN] before any frame said one (the picture's
         * status then, as at the start). Nothing drawn and nothing wanted within the windows' reach should not come (the
         * core wants a window wherever no pack has the place), but does inside a pack's box where its data has nothing
         * (the open water of a region's pack) and for a frame that came before the windows wanted were looked at
         * again: it reads [WINDOWS], so the windows' status says what comes (no map data without windows in this
         * process; else the picture's while they rest). A level's tile wanted is on its way only where [levels]: the
         * core wants a frame cell's level wherever no pack on the phone holds the place (World::want_levels), Lille's
         * and Antwerp's too, but only a country's tiles hold one; elsewhere none comes, and the place is what is drawn
         * there, else the map nearer or the world's. A window wanted comes anywhere (the phone builds it).
         */
        fun of(at: AtTarget, levels: Boolean): MapPlace = when {
            !at.known -> DRAWN
            at.wants == AtTarget.Wants.WINDOW || (at.wants == AtTarget.Wants.LEVEL && levels) -> WINDOWS
            at.drawn != AtTarget.Drawn.NOTHING -> DRAWN
            else -> when (at.reach) {
                AtTarget.Reach.WINDOWS -> WINDOWS
                AtTarget.Reach.LEVELS -> NEAR
                AtTarget.Reach.WORLD -> WORLD
            }
        }

        /**
         * The place [at] says at the camera's target [lat], [lon], its levels on their way where a country's tiles hold
         * its frame cells' levels ([MapEngine.levelsAt]; none before the published list is read).
         */
        fun at(at: AtTarget, lat: Double, lon: Double): MapPlace = of(at, levels = MapEngine.levelsAt(lat, lon) != null)
    }
}
