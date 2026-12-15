package app.atlas.search

import app.atlas.model.Place

/**
 * A place's rating, read in one place (Search's G4): the "rating" a provider wrote into its extras, on the scale the
 * app's ratings write it (0 to 5, `AreaRatings`), trimmed, and only a finite number from 0 to 5. A value that is no
 * rating ("NaN", "Infinity", "1e20", "-1", "37") is none: no row says it, no order puts it first, no filter takes it.
 */
object PlaceRating {
    /** The top of the scale. */
    const val MAX = 5.0

    /** [place]'s rating 0..5; null where it has none, or one that is no rating. */
    fun of(place: Place): Double? = of(place.extra)

    /** The rating in a place's [extra] (what providers added), 0..5; null where there is none, or one that is no rating. */
    fun of(extra: Map<String, String>): Double? =
        extra["rating"]?.trim()?.toDoubleOrNull()?.takeIf { it.isFinite() && it >= 0.0 && it <= MAX }
}
