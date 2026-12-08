package app.atlas.transit

/**
 * What a plan found: the journeys, by departure, and what the search did. Times are seconds from the start of the
 * asked service day (a journey that ends after midnight has more than 86,400).
 */
class Answer internal constructor(
    val journeys: List<Journey>,
    /**
     * 0: no cap was met. Else one was, so an option may be missing or one leaves sooner than it need, and a bit
     * says which ([Wire.CUT_STEPS] and its neighbours, the bits of [Wire.CUT_CAPS]): an app says "cut short" for
     * any of them ([cutShort]), and whoever sets the caps reads which. Nothing else is in it. An answer says three
     * things apart: a cap was met (this), the plan was stopped ([stopped]), the asked days pass the file's
     * ([outside]).
     */
    val cutBy: Int,
    /**
     * [Timetable.stop] ended the plan, or kept it from beginning: the answer is what the plan had by then (of one
     * that never began, nothing), and nobody is shown it. No cap: [cutShort] does not say it.
     */
    val stopped: Boolean,
    /**
     * The days asked about pass the file's: the asked day is none of its days, or trips of a day it does not have
     * would be under way in the seconds the question reaches (its moment, its window, how far it was followed). So
     * the answer may lack journeys that a newer file has, and an answer with none is not "no service": the pack
     * wants refreshing. It is about the question's reach, not about journeys known to be missing: whether
     * anything would have run on a day the file does not have, the file cannot say. It is no cap and nothing the
     * search did: every journey given is good. With a day's horizon every question on the file's last day says it
     * from the morning on.
     */
    val outside: Boolean,
    /** How long past the asked moment journeys were followed, in seconds. */
    val horizon: Int,
    /** What the search did, for a timing overlay: searches made, labels held, steps taken in thousands, later departures left out. */
    val searches: Int,
    val labels: Int,
    val stepsK: Int,
    val later: Int,
) {
    /** A cap was met. Not said of a plan that was stopped, nor of one whose days pass the file's. */
    val cutShort: Boolean get() = cutBy != 0

    internal companion object {
        /** The numbers of the answer of a plan that was stopped before it began: no journey, nothing done. */
        fun stoppedUnbegun(): IntArray = IntArray(Wire.A_HEAD).also { it[Wire.A_CUT_SHORT] = Wire.CUT_STOPPED }

        /**
         * An answer from its numbers; null where they are not an answer whole and to the end, which the library and
         * this side, built together, never give: said rather than read past.
         */
        fun of(a: IntArray): Answer? {
            if (a.size < Wire.A_HEAD || a[Wire.A_JOURNEYS] < 0) return null
            // (a count that these numbers could not hold is no answer, said before a list is made for that many)
            if ((a.size - Wire.A_HEAD) / Wire.J_HEAD < a[Wire.A_JOURNEYS]) return null
            val journeys = ArrayList<Journey>(a[Wire.A_JOURNEYS])
            var at = Wire.A_HEAD
            repeat(a[Wire.A_JOURNEYS]) {
                if (a.size - at < Wire.J_HEAD) return null
                val count = a[at + Wire.J_LEGS]
                if (count < 0 || (a.size - at - Wire.J_HEAD) / Wire.L_LEN < count) return null
                val legs = ArrayList<Leg>(count)
                var l = at + Wire.J_HEAD
                repeat(count) {
                    val (from, to) = a[l + Wire.L_FROM] to a[l + Wire.L_TO]
                    val (depart, arrive) = a[l + Wire.L_DEPART] to a[l + Wire.L_ARRIVE]
                    legs += when (a[l + Wire.L_KIND]) {
                        Wire.L_WALK -> Leg.Walk(from, to, depart, arrive)
                        Wire.L_RIDE -> Leg.Ride(
                            from, to, depart, arrive, trip = a[l + Wire.L_TRIP], route = a[l + Wire.L_ROUTE], day = a[l + Wire.L_DAY],
                            board = a[l + Wire.L_BOARD], alight = a[l + Wire.L_ALIGHT],
                        )
                        else -> return null
                    }
                    l += Wire.L_LEN
                }
                journeys += Journey(
                    depart = a[at + Wire.J_DEPART], arrive = a[at + Wire.J_ARRIVE], rides = a[at + Wire.J_RIDES],
                    penalty = a[at + Wire.J_PENALTY], walking = a[at + Wire.J_WALKING], legs = legs,
                )
                at = l
            }
            if (at != a.size) return null
            // the three kinds, each by the header's own number; a bit that is none of them is of another build
            val cut = a[Wire.A_CUT_SHORT]
            if (cut and (Wire.CUT_CAPS or Wire.CUT_STOPPED or Wire.CUT_OUTSIDE).inv() != 0) return null
            return Answer(
                journeys, cutBy = cut and Wire.CUT_CAPS, stopped = cut and Wire.CUT_STOPPED != 0, outside = cut and Wire.CUT_OUTSIDE != 0,
                horizon = a[Wire.A_HORIZON], searches = a[Wire.A_SEARCHES],
                labels = a[Wire.A_LABELS], stepsK = a[Wire.A_STEPS_K], later = a[Wire.A_LATER],
            )
        }
    }
}

/** One way there. [penalty] is what it costs in wishes, in seconds: 0 when it follows them all. [walking] is seconds on foot. */
data class Journey(val depart: Int, val arrive: Int, val rides: Int, val penalty: Int, val walking: Int, val legs: List<Leg>)

/** A part of a journey: on foot or by one vehicle. */
sealed interface Leg {
    /** A stop; a walk's may be [Wire.ORIGIN] or [Wire.DESTINATION], the place asked from or to. */
    val from: Int
    val to: Int
    val depart: Int
    val arrive: Int

    data class Walk(override val from: Int, override val to: Int, override val depart: Int, override val arrive: Int) : Leg

    /**
     * A ride on [trip] of [route], got on at place [board] along the route and off at [alight]. [day] is the trip's
     * own service day: the day before the asked one for a trip that left before midnight.
     */
    data class Ride(
        override val from: Int,
        override val to: Int,
        override val depart: Int,
        override val arrive: Int,
        val trip: Int,
        val route: Int,
        val day: Int,
        val board: Int,
        val alight: Int,
    ) : Leg
}
