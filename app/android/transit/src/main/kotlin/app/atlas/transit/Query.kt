package app.atlas.transit

/** Where a journey begins or ends. Places on the map are in 1e-7 degree, as the timetable has its stops'. */
sealed interface Place {
    /** A stop, and the stops a walk away from it. */
    data class Stop(val stop: Int) : Place

    /** A station: any of its stops. */
    data class Station(val station: Int) : Place

    /** A point on the map: the stops within reach of it ([Query.reachM]) by the straight line. */
    data class Point(val lat: Int, val lon: Int) : Place

    /** The stops whoever knows the streets found, each with the seconds on foot to it (or from it). */
    data class Walks(val walks: List<Walk>) : Place
}

/**
 * A stop and the seconds on foot between it and a place; seconds below 0 are taken as 0. A walk of
 * [Wire.MAX_WALK_S] seconds or more, or to a stop the timetable does not have, is left out.
 */
data class Walk(val stop: Int, val seconds: Int)

/** How a wish counts. */
enum class How(internal val code: Int) {
    /** Not at all. */
    NEVER(Wire.H_NEVER),

    /** Each use costs the wish's seconds. */
    AVOID(Wire.H_AVOID),

    /** Each use of anything else does. */
    PREFER(Wire.H_PREFER),
}

/** What a wish is about. `passing`: riding past it counts too, not only getting on, off or changing there. */
sealed interface What {
    data class Stop(val stop: Int, val passing: Boolean = false) : What
    data class Station(val station: Int, val passing: Boolean = false) : What
    data class Line(val line: Int) : What

    /** Every line of an operator. */
    data class Operator(val operator: Int) : What

    /** Every line of a kind of vehicle, by GTFS's route_type (3 a bus, 2 rail, 0 a tram). */
    data class Mode(val routeType: Int) : What
    data class Trip(val trip: Int) : What

    /** A vehicle or stop that is not accessible by wheelchair; one of which the feed does not say. */
    data object NoWheelchair : What
    data object WheelchairUnknown : What
    data object NoBicycles : What
    data object BicyclesUnknown : What

    /** Within [radiusM] metres of a point; a radius below 0 is taken as 0, the point itself. */
    data class Circle(val lat: Int, val lon: Int, val radiusM: Int, val passing: Boolean = false) : What
    data class Box(val south: Int, val west: Int, val north: Int, val east: Int, val passing: Boolean = false) : What

    /**
     * Inside an outline: the latitude and longitude of each corner, [MOST_CORNERS] at the most. A query with a
     * longer outline is not planned ([NoAnswer.UNREADABLE]): an outline is tried corner by corner for each stop
     * looked at, and a plan looks whether it was stopped between two stops, not within one, so a long outline keeps
     * a plan from that look (the header says how long: two seconds and more at the most corners the library takes).
     */
    data class Outline(val corners: List<Pair<Int, Int>>, val passing: Boolean = false) : What {
        companion object {
            /** The most corners this side hands the planner: a first number, until the areas of brief 3.2 have theirs. */
            const val MOST_CORNERS = 4096
        }
    }

    /** A kind of train or bus as the feed names it ("Intercity"). */
    data class Kind(val name: String) : What
}

/**
 * A wish: [what] is never used, or each use of it (or, preferred, of anything else) costs [seconds]. Seconds below 0
 * are taken as 0, and they count for [Wire.MAX_PENALTY] at the most. A query has [Wire.MAX_WISHES] wishes at the
 * most: one with more is not planned ([NoAnswer.UNREADABLE]), since planned without some of them it would be
 * answered for another question.
 */
data class Wish(val what: What, val how: How, val seconds: Int = 0)

/**
 * A question. [day] is the service day, counted from the timetable's first ([Timetable.dayOf]); [time] is seconds of
 * that day: the earliest departure, or with [arriveBy] the latest arrival. Everything after them may be left as it
 * is, and is then the planner's own: `abi/include/atlas_transit.h` says each one's meaning, its own value and the
 * bounds it is held to, under `ATLAS_TRANSIT_Q_` and its name. [labels] and [stepsK] left out are the timetable's
 * [Bounds], which a phone's memory and patience set.
 */
data class Query(
    val from: Place,
    val to: Place,
    val day: Int,
    val time: Int,
    val arriveBy: Boolean = false,
    /** How far the moment may move, in seconds; 0 asks for the one moment. */
    val window: Int? = null,
    val maxRides: Int? = null,
    val reachM: Int? = null,
    val walkMmS: Int? = null,
    val changeS: Int? = null,
    /** false: the feed's rules between trips do not hold. */
    val rules: Boolean? = null,
    /** false: every option that no other beats in departure, arrival, rides and cost each. */
    val weigh: Boolean? = null,
    val options: Int? = null,
    val departures: Int? = null,
    val horizon: Int? = null,
    val whole: Boolean? = null,
    val bag: Int? = null,
    val labels: Int? = null,
    val stepsK: Int? = null,
    val wishes: List<Wish> = emptyList(),
) {
    /** The four arrays that cross: the query's numbers, each place's walks where it has its own, the wishes. */
    internal class Numbers(val query: IntArray, val fromWalks: IntArray?, val toWalks: IntArray?, val wishes: IntArray?)

    internal fun numbers(bounds: Bounds): Numbers {
        val q = IntArray(Wire.Q_LEN) { -1 } // the planner's own, where nothing else is said
        val fromWalks = place(q, Wire.Q_FROM, from)
        val toWalks = place(q, Wire.Q_TO, to)
        q[Wire.Q_DAY] = day
        q[Wire.Q_TIME] = time
        q[Wire.Q_ARRIVE_BY] = if (arriveBy) 1 else 0
        fun number(at: Int, value: Int?) { if (value != null) q[at] = value }
        fun flag(at: Int, value: Boolean?) { if (value != null) q[at] = if (value) 1 else 0 }
        number(Wire.Q_WINDOW, window)
        number(Wire.Q_MAX_RIDES, maxRides)
        number(Wire.Q_REACH_M, reachM)
        number(Wire.Q_WALK_MM_S, walkMmS)
        number(Wire.Q_CHANGE_S, changeS)
        flag(Wire.Q_RULES, rules)
        flag(Wire.Q_WEIGH, weigh)
        number(Wire.Q_OPTIONS, options)
        number(Wire.Q_DEPARTURES, departures)
        number(Wire.Q_HORIZON, horizon)
        flag(Wire.Q_WHOLE, whole)
        number(Wire.Q_BAG, bag)
        q[Wire.Q_LABELS] = labels ?: bounds.labels
        q[Wire.Q_STEPS_K] = stepsK ?: bounds.stepsK
        return Numbers(q, fromWalks, toWalks, if (wishes.isEmpty()) null else wishes(wishes))
    }

    private fun place(q: IntArray, at: Int, place: Place): IntArray? {
        q[at + 1] = 0
        q[at + 2] = 0
        when (place) {
            is Place.Stop -> { q[at] = Wire.P_STOP; q[at + 1] = place.stop }
            is Place.Station -> { q[at] = Wire.P_STATION; q[at + 1] = place.station }
            is Place.Point -> { q[at] = Wire.P_POINT; q[at + 1] = place.lat; q[at + 2] = place.lon }
            is Place.Walks -> {
                q[at] = Wire.P_WALKS
                val pairs = IntArray(place.walks.size * 2)
                // (seconds below 0, which the library refuses a query for, are the nearest inside: 0)
                place.walks.forEachIndexed { i, w -> pairs[2 * i] = w.stop; pairs[2 * i + 1] = w.seconds.coerceAtLeast(0) }
                return pairs
            }
        }
        return null
    }

    private fun wishes(wishes: List<Wish>): IntArray {
        val out = ArrayList<Int>()
        fun bit(passing: Boolean) = if (passing) 1 else 0
        for (wish in wishes) {
            val (kind, follows) = when (val w = wish.what) {
                is What.Stop -> Wire.W_STOP to listOf(w.stop, bit(w.passing))
                is What.Station -> Wire.W_STATION to listOf(w.station, bit(w.passing))
                is What.Line -> Wire.W_LINE to listOf(w.line)
                is What.Operator -> Wire.W_OPERATOR to listOf(w.operator)
                is What.Mode -> Wire.W_MODE to listOf(w.routeType)
                is What.Trip -> Wire.W_TRIP to listOf(w.trip)
                What.NoWheelchair -> Wire.W_NO_WHEELCHAIR to emptyList<Int>()
                What.WheelchairUnknown -> Wire.W_WHEELCHAIR_UNKNOWN to emptyList<Int>()
                What.NoBicycles -> Wire.W_NO_BICYCLES to emptyList<Int>()
                What.BicyclesUnknown -> Wire.W_BICYCLES_UNKNOWN to emptyList<Int>()
                is What.Circle -> Wire.W_CIRCLE to listOf(bit(w.passing), w.lat, w.lon, w.radiusM.coerceAtLeast(0))
                is What.Box -> Wire.W_BOX to listOf(bit(w.passing), w.south, w.west, w.north, w.east)
                is What.Outline -> Wire.W_OUTLINE to (listOf(bit(w.passing)) + w.corners.flatMap { listOf(it.first, it.second) })
                // the bytes of the name in UTF-8, a number each
                is What.Kind -> Wire.W_KIND to w.name.toByteArray(Charsets.UTF_8).map { it.toInt() and 0xff }
            }
            out += kind
            out += wish.how.code
            // (as a walk's seconds and a circle's radius: below 0 the library refuses the query, and here it is 0)
            out += wish.seconds.coerceAtLeast(0)
            out += follows.size
            out += follows
        }
        return out.toIntArray()
    }
}

/**
 * What a timetable's plans may take of the phone, where a [Query] does not say: the labels a plan may hold at once
 * (its memory, 32 bytes each), the steps it may take, in thousands (its time), and [memoryMost], the most bytes
 * the timetable may take for what that counts. Counted: the index made at open, the lists a plan sizes by the
 * file, and a plan's labels. Not counted: the lists of the days asked about, and those that grow with a search (the
 * header says how large they were found). A plan that meets the labels or the steps says so ([Answer.cutBy]).
 * A plan's labels are the fewer of [labels] and what [memoryMost] leaves beside the index and the lists; a timetable
 * that would pass [memoryMost] with the fewest labels a plan may have is not opened ([Why.TOO_LARGE]).
 */
data class Bounds(val labels: Int, val stepsK: Int, val memoryMost: Int) {
    companion object {
        /** The planner's own: 2,000,000 labels (64 MB), 100,000,000 steps, 256 MB for index, lists and labels. */
        val PLANNERS_OWN = Bounds(labels = -1, stepsK = -1, memoryMost = 0)

        /**
         * A first guess at a phone's, **until a phone's first times say better**: 500,000 labels (16 MB), the planner's own steps
         * (seconds on a desktop computer and several times that on a phone: [Timetable.stop] is how a plan nobody
         * waits for ends), and 64 MB for index, lists and labels, where the Netherlands' index takes 4.2 MB and
         * its lists 19.1: the 500,000 labels fit beside them.
         *
         * **What it refuses.** The lists are counted at the most rides, whatever a query's: 290 bytes a stop (16
         * for each of 17 cells and 18 beside), with 8 a route and 4 a pattern, and the index grows with the file
         * too. The Netherlands' 65,221 stops take 23.3 MB of the 64. So a file of **about 200,000 stops**, three
         * times the Netherlands, is not opened with these ([Why.TOO_LARGE]: its lists alone are 58 MB, and an
         * index beside them), on any phone and whatever its memory; and from about 150,000 stops on a file opens
         * and its plans are held to fewer than the 500,000 labels, to what the 64 MB leave. A country of that
         * size needs a larger [memoryMost], and a phone that has it: no number is chosen for one yet.
         *
         * **The packer holds what it writes to this [memoryMost]** (`pack/ttpack.py`, `PHONE_MEMORY_MOST`), so that no
         * file is published that these refuse: its test reads the line below and fails where the two numbers differ.
         * Change them together.
         */
        val PHONE = Bounds(labels = 500_000, stepsK = -1, memoryMost = 64 shl 20)
    }
}
