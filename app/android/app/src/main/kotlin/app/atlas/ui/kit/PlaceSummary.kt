package app.atlas.ui.kit

import androidx.compose.runtime.Composable
import androidx.compose.runtime.Immutable
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.res.stringResource
import app.atlas.R
import app.atlas.geo.Geo
import app.atlas.geo.LatLon
import app.atlas.model.Place
import app.atlas.places.Brand
import app.atlas.places.Brands
import app.atlas.places.ChangeKind
import app.atlas.places.KindColours
import app.atlas.places.Localise
import app.atlas.places.OpenStatus
import app.atlas.places.OpeningHours
import app.atlas.places.OpeningHoursContext
import app.atlas.places.Presets
import app.atlas.places.Symbols
import java.time.Duration
import java.time.LocalDateTime
import java.time.format.DateTimeFormatter
import java.util.concurrent.ConcurrentHashMap
import java.util.Locale

/**
 * What a list row says about a place: its name, its kind in the reader's language, its mark and colour ([markOf]),
 * whether it is open at [now] (from `opening_hours`, null when not mapped) and how far it is from where you are.
 */
@Immutable
data class PlaceSummary(
    val place: Place,
    val name: String,
    val kind: String?,
    val symbol: String,
    val colour: Int,
    val open: OpenStatus?,
    val alwaysOpen: Boolean,
    val distanceM: Double?,
) {
    /** Walking time as the boards show it ("4′"), from the straight-line distance with a detour factor. */
    val walk: String? get() = distanceM?.let { walkMinutes(WalkTime.seconds(it)) }

    companion object {
        /**
         * [place] seen from [from], its hours read at [now] in [hours]: the holidays and the sun where it is, which every
         * caller passes (the reviewer, 17 November, finding 7: `HereContext.hours`, never a default).
         */
        fun of(place: Place, from: LatLon?, lang: String?, now: LocalDateTime, hours: OpeningHoursContext): PlaceSummary {
            val h = OpeningHours.parseOrNull(place.tags["opening_hours"])
            return of(place, from, lang, h?.status(now, hours), h, hours.country)
        }

        /**
         * [place] seen from [from], how it stands for opening [open] as its caller read it (a search's hit, a page's
         * status); its mark the brand's of [country], the country of the map at it ([markOf]).
         */
        fun withOpen(place: Place, from: LatLon?, lang: String?, open: OpenStatus?, country: String?): PlaceSummary =
            of(place, from, lang, open, OpeningHours.parseOrNull(place.tags["opening_hours"]), country)

        private fun of(place: Place, from: LatLon?, lang: String?, open: OpenStatus?, hours: OpeningHours?, country: String?): PlaceSummary {
            val tags = place.tags
            val preset = Presets.match(tags)
            val kind = preset?.name(lang)
            val own = Localise.name(tags, lang)
            // A place with no name of its own is titled by what it is ("Gift Shop"), and no kind line repeats it ("Gifts")
            val name = own ?: preset?.fullName(lang) ?: place.id?.toString() ?: ""
            val (symbol, colour) = markOf(place, country)
            return PlaceSummary(
                place = place,
                name = name,
                kind = kind?.takeIf { own != null && it != name },
                symbol = symbol,
                colour = colour,
                open = open,
                alwaysOpen = hours?.isAlwaysOpen == true,
                distanceM = from?.let { Geo.distance(it, place.location) },
            )
        }
    }
}

/**
 * How [place] is marked wherever Atlas draws it, as a pin, a row's disc, a card's badge or its page's tile: its brand's
 * logo where the brand has one, else its kind's symbol (kinds.tsv), on its family's colour ([Symbols.markFor],
 * [Symbols.colourFor]) or its kind's own, its thing's ([KindColours]: a bakery's bread brown); the same mark on every
 * screen, so a place seen once is known again, but on the search's pins and rows, the place's page's pin and head, the
 * Map home's opened place and branch pins, What's here's spot and its "Nearest" rows, the kit's nearby rows
 * (Groceries), and Eat's map, where a chain with a colour of its own is on its sign, its logo or its letter ([signOf]).
 * Its brand is the one of [country], the country of the map at it, unless it names its own ([Brands.forTags]). Kept by
 * the place's key, for the maps and lists that ask on every frame.
 */
fun markOf(place: Place, country: String?): Pair<String, Int> {
    marks[place.key]?.let { m -> if (m.tags == place.tags && m.country == country) return m.mark }
    val mark = Symbols.markFor(place.tags, country) to (KindColours.of(place.tags) ?: Symbols.colourFor(place.tags))
    if (marks.size >= MARKS) marks.clear()
    marks[place.key] = Mark(place.tags, country, mark)
    return mark
}

private class Mark(val tags: Map<String, String>, val country: String?, val mark: Pair<String, Int>)

private val marks = ConcurrentHashMap<String, Mark>()

/**
 * The brand whose own sign [place] wears on the search's pins and rows, the place's page's pin and head, the Map home's
 * opened place and branch pins, What's here's spot and its "Nearest" rows, the kit's nearby rows (Groceries), and Eat's
 * map, as on the brand's page: one with a colour of its own, the Albert Heijn blue everyone knows from the street (the
 * owner, 6 November, of a green Albert Heijn among the groceries: "Why doesnt albert heijn get its color on this
 * image?"), its logo on it, else the first letter of its name ([BrandSign]): a Kruidvat's red, not a chemist's symbol
 * (the owner, 17 November: "There are brands with only a colour and name, these can show their colour in search results
 * views too, instead of the generic or cuisine art"). Null for a brand whose colour is not known, and for a place of no
 * brand, which wear [markOf]: never a colour made up for it. The brand of [country], as [markOf]'s.
 */
fun signOf(place: Place, country: String?): Brand? = Brands.forTags(place.tags, country)?.takeIf { it.colour != null }

/** The most marks kept: a city's places in view and in the lists, a few times over. */
private const val MARKS = 4096

/** Walking times on foot in a city: 4.8 km/h along streets about 1.3 times longer than the straight line. */
object WalkTime {
    private const val SPEED = 4.8 / 3.6
    private const val DETOUR = 1.3

    fun seconds(straightMetres: Double): Double = straightMetres * DETOUR / SPEED
}

private val HH_MM: DateTimeFormatter = DateTimeFormatter.ofPattern("H:mm")

/** What the open line says about a place, before it is put into words ([openLine] does that). */
sealed interface OpenWords {
    /** "open 24/7": always open, or open with no change within a year. */
    data object Always : OpenWords

    /** "closes in 25 min": closing within [SOON_MINUTES]. */
    data class ClosesIn(val minutes: Int) : OpenWords

    /** "open until 23:00". */
    data class OpenUntil(val at: LocalDateTime) : OpenWords

    /** "open": open now, but the hours do not say until when (an open end, or what follows is unknown). */
    data object Open : OpenWords

    /** "closed · opens 9:00", naming the day when it is not today. */
    data class Opens(val at: LocalDateTime, val sameDay: Boolean) : OpenWords

    /** "closed", with no opening the hours name. */
    data object Closed : OpenWords

    companion object {
        /** Closing within this many minutes is said as "closes in". */
        const val SOON_MINUTES = 45L

        /** The words for [s] at [now]; null when its hours are not mapped or say nothing for now. */
        fun of(s: PlaceSummary, now: LocalDateTime): OpenWords? {
            if (s.alwaysOpen) return Always
            val st = s.open ?: return null
            if (st.unknown) return null
            val at = st.changesAt
            if (st.isOpen) {
                // no change within the year: open day and night, unless it runs on only through guessed tails
                // (`Mo-Su 02:00-24:00+`; the app maintainer, 18 November 2026, batch 4 B9): open, and no end named
                if (at == null) return if (st.openEnd) Open else Always
                // Only a stated closing time is said; an open end's is a guess, and a change to "unknown" is no closing.
                if (st.nextChangeKind != ChangeKind.CLOSES || st.openEnd) return Open
                val left = Duration.between(now, at).toMinutes()
                return if (left in 0..SOON_MINUTES) ClosesIn(left.toInt()) else OpenUntil(at)
            }
            return if (at != null && st.nextChangeKind == ChangeKind.OPENS) Opens(at, at.toLocalDate() == now.toLocalDate()) else Closed
        }
    }
}

/**
 * The open-status words and their colour, as the boards write them: "open until 20:00" in green, "closes in 25 min"
 * in amber, "closed · opens 7:00" (or "opens Mon 9:00" on another day) in grey, "open 24/7"; null when the hours are
 * not mapped or not readable.
 */
@Composable
fun openLine(s: PlaceSummary, now: LocalDateTime = LocalDateTime.now()): Pair<String, Color>? {
    return when (val w = OpenWords.of(s, now) ?: return null) {
        OpenWords.Always -> stringResource(R.string.kit_open_24_7) to OPEN_GREEN
        is OpenWords.ClosesIn -> stringResource(R.string.kit_closes_in, w.minutes) to CLOSING_AMBER
        is OpenWords.OpenUntil -> stringResource(R.string.kit_open_until, w.at.format(HH_MM)) to OPEN_GREEN
        OpenWords.Open -> stringResource(R.string.kit_open) to OPEN_GREEN
        is OpenWords.Opens -> {
            val time = if (w.sameDay) w.at.format(HH_MM) else w.at.format(DateTimeFormatter.ofPattern("EEE H:mm", Locale.getDefault()))
            stringResource(R.string.kit_closed_opens, time) to CLOSED_GREY
        }
        OpenWords.Closed -> stringResource(R.string.kit_closed) to CLOSED_GREY
    }
}

/** The boards' colours for open (#12663A), closing soon (#8A5A00) and closed (#5A5F6C). */
private val OPEN_GREEN = Color(0xFF12663A)
private val CLOSING_AMBER = Color(0xFF8A5A00)
private val CLOSED_GREY = Color(0xFF5A5F6C)
