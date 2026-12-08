package app.atlas.transit

/**
 * The numbers of the planner's C interface, each as `abi/include/atlas_transit.h` has it under the same name
 * without its `ATLAS_TRANSIT_`: the header says what each means, and WireTest holds this file to it, name by name
 * and number by number, so that neither side has one the other lacks. Whoever asks through [Query], [Wish] and
 * [Answer] needs few of them: which number or name of a timetable ([Timetable.number], [Timetable.text]), and the
 * bits of [Answer.cutBy].
 */
object Wire {
    // The interface's version: the library's must be this one (Native.load holds it).
    const val ABI = 3

    // Nothing: no stop, no station, no colour, no such record.
    const val NONE = -1

    // No day: what [N_DAY_OF] gives for a number that is no date.
    const val NO_DAY = Int.MIN_VALUE

    // Why a file was not opened (the library's reasons; Why has them by name, with the glue's own).
    const val OPENED = 0
    const val NOT_A_TIMETABLE = 1
    const val BAD_VERSION = 2
    const val BAD_SECTION = 3
    const val BAD_RECORD = 4
    const val BAD_DAYS = 5
    const val TOO_LARGE = 6

    // Why a plan gave no answer, and why no memory was given back (NoAnswer has them by name, with the glue's own).
    const val BUSY = -1
    const val UNREADABLE = -2
    const val NO_ROOM = -3
    const val NO_TIMETABLE = -4

    // Timetable.number: which number.
    const val N_FIRST_DAY = 0
    const val N_DAYS = 1
    const val N_STOPS = 2
    const val N_LINES = 3
    const val N_OPERATORS = 4
    const val N_ROUTES = 5
    const val N_TRIPS = 6
    const val N_CHANGE_SECONDS = 7
    const val N_DAY_OF = 8
    const val N_DATE_OF = 9
    const val N_STOP_LAT = 16
    const val N_STOP_LON = 17
    const val N_STOP_STATION = 18
    const val N_STOP_KIND = 19
    const val N_STOP_WHEELCHAIR = 20
    const val N_STOP_PLACE = 21
    const val N_LINE_OPERATOR = 32
    const val N_LINE_TYPE = 33
    const val N_LINE_COLOUR = 34
    const val N_LINE_TEXT_COLOUR = 35
    const val N_ROUTE_LINE = 48
    const val N_ROUTE_STOPS = 49
    const val N_ROUTE_STOP = 50
    const val N_ROUTE_DIRECTION = 51
    const val N_TRIP_ROUTE = 64
    const val N_TRIP_WHEELCHAIR = 65
    const val N_TRIP_BICYCLES = 66
    const val N_TRIP_ARRIVES = 67
    const val N_TRIP_LEAVES = 68

    // Timetable.text: which name.
    const val T_STOP_ID = 0
    const val T_STOP_CODE = 1
    const val T_STOP_NAME = 2
    const val T_STOP_PLATFORM = 3
    const val T_STOP_ZONE = 4
    const val T_STOP_TIMEZONE = 5
    const val T_STOP_DESCRIPTION = 6
    const val T_STOP_IFOPT = 7
    const val T_LINE_ID = 16
    const val T_LINE_SHORT = 17
    const val T_LINE_LONG = 18
    const val T_LINE_DESCRIPTION = 19
    const val T_LINE_URL = 20
    const val T_OPERATOR_ID = 32
    const val T_OPERATOR_NAME = 33
    const val T_OPERATOR_URL = 34
    const val T_OPERATOR_TIMEZONE = 35
    const val T_OPERATOR_PHONE = 36
    const val T_OPERATOR_LANGUAGE = 37
    const val T_TRIP_ID = 48
    const val T_TRIP_REALTIME = 49
    const val T_TRIP_NUMBER = 50
    const val T_TRIP_KIND = 51
    const val T_TRIP_BLOCK = 52
    const val T_ROUTE_HEADSIGN = 64

    // A query's numbers, each at its place.
    const val Q_FROM = 0
    const val Q_TO = 3
    const val Q_DAY = 6
    const val Q_TIME = 7
    const val Q_NEEDED = 8
    const val Q_WINDOW = 8
    const val Q_ARRIVE_BY = 9
    const val Q_MAX_RIDES = 10
    const val Q_REACH_M = 11
    const val Q_WALK_MM_S = 12
    const val Q_CHANGE_S = 13
    const val Q_RULES = 14
    const val Q_WEIGH = 15
    const val Q_OPTIONS = 16
    const val Q_DEPARTURES = 17
    const val Q_HORIZON = 18
    const val Q_WHOLE = 19
    const val Q_BAG = 20
    const val Q_LABELS = 21
    const val Q_STEPS_K = 22
    const val Q_LEN = 23

    // What the planner holds a query's numbers to: one outside is taken as the nearest inside.
    const val MAX_DAY = 100_000
    const val MAX_QUERY_TIME = 259_200
    const val MAX_WINDOW = 86_400
    const val MAX_RIDES = 16
    const val MAX_REACH_M = 50_000
    const val MIN_WALK_MM_S = 100
    const val MAX_WALK_MM_S = 100_000
    const val MAX_CHANGE_S = 1_048_575
    const val MAX_WALK_S = 1_048_576
    const val MAX_PENALTY = 86_400
    const val MAX_OPTIONS = 1024
    const val MAX_DEPARTURES = 100_000
    const val MIN_HORIZON = 3600
    const val MAX_HORIZON = 172_800
    const val MAX_BAG = 16
    const val MIN_LABELS = 1024
    const val MAX_LABELS = 16_000_000
    const val MIN_STEPS_K = 10
    const val MAX_STEPS_K = 10_000_000
    const val MAX_ENDS = 4096

    // What a label and a stop's cell take in memory (the header says what the caps cost).
    const val LABEL_BYTES = 32
    const val CELL_BYTES = 16

    // A place's kinds.
    const val P_STOP = 0
    const val P_STATION = 1
    const val P_POINT = 2
    const val P_WALKS = 3

    // A wish: its head's length, what it is about, how.
    const val W_HEAD = 4
    const val W_STOP = 0
    const val W_STATION = 1
    const val W_LINE = 2
    const val W_OPERATOR = 3
    const val W_MODE = 4
    const val W_TRIP = 5
    const val W_NO_WHEELCHAIR = 6
    const val W_WHEELCHAIR_UNKNOWN = 7
    const val W_NO_BICYCLES = 8
    const val W_BICYCLES_UNKNOWN = 9
    const val W_CIRCLE = 10
    const val W_BOX = 11
    const val W_OUTLINE = 12
    const val W_KIND = 13
    const val H_NEVER = 0
    const val H_AVOID = 1
    const val H_PREFER = 2
    const val MAX_WISHES = 64

    // An answer: its head, the bits of what cut it short, a journey's head, a leg.
    const val A_HEAD = 8
    const val A_JOURNEYS = 0
    const val A_CUT_SHORT = 1
    const val A_HORIZON = 2
    const val A_SEARCHES = 3
    const val A_LABELS = 4
    const val A_STEPS_K = 5
    const val A_LATER = 6
    const val A_SPARE = 7
    const val CUT_STEPS = 1
    const val CUT_LABELS = 2
    const val CUT_MOMENTS = 4
    const val CUT_BAG = 8
    const val CUT_OPTIONS = 16
    const val CUT_PLACE = 32
    const val CUT_DAYS = 64
    const val CUT_CHEAPER = 128

    /** The caps' bits together and no other: what [Answer.cutBy] is read by. */
    const val CUT_CAPS = 255
    const val CUT_STOPPED = 256
    const val CUT_OUTSIDE = 512
    const val J_HEAD = 6
    const val J_DEPART = 0
    const val J_ARRIVE = 1
    const val J_RIDES = 2
    const val J_PENALTY = 3
    const val J_WALKING = 4
    const val J_LEGS = 5
    const val L_LEN = 10
    const val L_KIND = 0
    const val L_FROM = 1
    const val L_TO = 2
    const val L_DEPART = 3
    const val L_ARRIVE = 4
    const val L_TRIP = 5
    const val L_ROUTE = 6
    const val L_DAY = 7
    const val L_BOARD = 8
    const val L_ALIGHT = 9
    const val L_WALK = 0
    const val L_RIDE = 1
    const val ORIGIN = -1
    const val DESTINATION = -2
}
