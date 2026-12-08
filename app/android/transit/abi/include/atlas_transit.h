/* Atlas's public transport planner, as C sees it. The other side is ../src/lib.rs (Rust), built as a static library;
 * a test there holds every number below equal to its own.
 *
 * Nothing but numbers crosses: a query is an array of 32-bit numbers, an answer is one, and a name is the file's own
 * bytes of UTF-8 with their length. There is no structure whose layout the two sides could see differently.
 *
 * What a caller owes:
 * - an array is as long as its length says. An array of no numbers is the empty array, whatever its pointer (null
 *   too). A plan sent an array that has numbers and cannot be read (a null pointer with a length above 0, a pointer
 *   that is not aligned for a number, a length no memory holds) is refused, whichever array it is: JNI's
 *   GetIntArrayElements gives null when memory is short, and whoever hands that on with the array's length gets no
 *   answer, never the answer to a query without its wishes;
 * - the file's bytes stay where they are, unchanged, from atlas_transit_open until atlas_transit_close;
 * - atlas_transit_close comes last: after every other call on that timetable has returned, on every thread, and
 *   with none begun later. The library cannot hold to this for the caller (a call that meets a close reads memory
 *   that is gone): whoever closes holds the lock under which every plan and close of that timetable is made.
 *
 * Threads otherwise: a timetable's numbers and names (atlas_transit_number, _text, _meta) may be read from any
 * thread at any time while it is open, during a plan too. One plan at a time on a timetable: here the library holds
 * to it itself. While a plan is under way, a second atlas_transit_plan on that timetable is refused
 * (ATLAS_TRANSIT_BUSY), and so is atlas_transit_trim (the same: the memory is in use); neither touches anything.
 * A plan writes its answer to its caller's own array before it returns and leaves nothing of it with the
 * timetable: no thread is given the answer to another thread's question, and nothing a later plan does changes an
 * answer already given. Two timetables know nothing of each other.
 *
 * What it gets: a query that cannot be read is refused whole (atlas_transit_plan gives ATLAS_TRANSIT_UNREADABLE)
 * and never planned without the part that was not understood; a plan that gives no answer says why, each reason a
 * number of its own below zero, and none of them is "nothing found": an answer with no journeys is an answer, of
 * ATLAS_TRANSIT_A_HEAD numbers. A number out of range names nothing (ATLAS_TRANSIT_NONE, or no bytes); a null
 * timetable answers nothing. Memory comes from malloc; where the planner finds itself wrong, it says where in one
 * line ("atlas_transit: panic at <file>:<line>") and aborts: on the standard error, and on Android also as the
 * abort message of the crash's record: in logcat at once and in the tombstone, on every Android. What an app reads
 * of its own native crash afterwards has the line from Android 12 on (API 31: there
 * android.app.ApplicationExitInfo.getTraceInputStream gives the tombstone of a native crash; Android 11 gives the
 * reason without it, and Android 10 has no ApplicationExitInfo). check.sh runs the panic of a library built to
 * have one that can be called, and holds the line, the message and the abort; that bionic keeps the message is
 * Android's own.
 *
 * The library is built for 64-bit targets alone (arm64-v8a and x86_64 on Android): it takes malloc's memory as
 * aligned to 16 bytes, which a 32-bit C library does not give, and does not compile for one.
 *
 * Times are seconds of a service day as the file has them (../FORMAT.md, "Time"): a day is counted from the file's
 * first day, and a time may pass 86,400 or lie before 0. Places on the map are in 1e-7 degree. */
#ifndef ATLAS_TRANSIT_H
#define ATLAS_TRANSIT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The interface's version: atlas_transit_abi() gives the library's, and the two must be equal. */
#define ATLAS_TRANSIT_ABI 3
/* Nothing: no stop, no station, no colour, no such record. */
#define ATLAS_TRANSIT_NONE (-1)
/* No day: what ATLAS_TRANSIT_N_DAY_OF gives for a number that is no date. */
#define ATLAS_TRANSIT_NO_DAY (-2147483647 - 1)

/* An open timetable. */
typedef struct atlas_transit atlas_transit;

uint32_t atlas_transit_abi(void);

/* Why a file was not opened (atlas_transit_open's `why`). */
#define ATLAS_TRANSIT_OPENED 0
#define ATLAS_TRANSIT_NOT_A_TIMETABLE 1 /* not a timetable file, or cut short before its table */
#define ATLAS_TRANSIT_BAD_VERSION 2     /* a version this library does not read */
#define ATLAS_TRANSIT_BAD_SECTION 3     /* a section missing, there twice, outside the file, or of the wrong length */
#define ATLAS_TRANSIT_BAD_RECORD 4      /* a number that points outside what it names, or passes a bound */
#define ATLAS_TRANSIT_BAD_DAYS 5        /* the file does not say which days it covers */
#define ATLAS_TRANSIT_TOO_LARGE 6       /* a timetable, but what `memory_most` counts of it would pass that bound */

/* Opens the timetable in `len` bytes at `bytes` (a file read or mapped whole): its checks are made, and what the
 * planner needs of it is worked out once (a moment, and memory, for a country's file: not on the thread that
 * draws). That memory, the planner's index, takes 4 to 6 MB for a country.
 *
 * `memory_most` is the most bytes the timetable may take for what it counts (0 or less: the library's own bound,
 * 256 MB, which no timetable comes near). It counts:
 * - the index made at open;
 * - the lists a plan's search sizes by the file, which the first plan asks for at once (see "What they cost"
 *   below: 19.1 MB for the Netherlands);
 * - a plan's labels: at open the fewest a plan may be held to (ATLAS_TRANSIT_MIN_LABELS), and for each plan no
 *   more than the bound leaves beside the first two.
 * It does not count, and no number of a query bounds them either, but the steps where that is said:
 * - the lists of the days asked about lately;
 * - the lists that grow as a search goes, which keep their room from one plan to the next: what a search found
 *   among them, the trips it rides along a route, and what an arrival's rules have named;
 * - the moments a journey can begin at, listed before a window is searched or a later leaving looked for: as
 *   many as _Q_STEPS_K lets them be;
 * - what a plan holds beside its search and gives back as it returns: the query as it is read, the lists of
 *   its wishes, the stops its two places stand for, the journeys built from what was found, and the answer once
 *   more beside the caller's array.
 * "What they cost" says the most each can take, as read off the code, and how large they were found.
 *
 * How many bytes the index and the lists sized by the file take is known from the file before any is asked for.
 * Where they and the fewest labels would pass `memory_most`, the file is not opened (ATLAS_TRANSIT_TOO_LARGE), so
 * that a file that asks for more than the phone has cannot end the process, at open or at its first plan. And no
 * plan of the timetable holds more labels than `memory_most` leaves beside the index and those lists, whatever
 * its _Q_LABELS says: it is cut short there, and says _CUT_LABELS. (The library's own bound leaves the
 * Netherlands some 7.6 million.)
 *
 * Null where the bytes are no timetable this library reads, or over that bound; `why`, unless null, gets the
 * reason, or ATLAS_TRANSIT_OPENED. The checks hold a file to its own form, not to its maker: a fetched file is
 * held to its size and hash before it comes here. */
atlas_transit *atlas_transit_open(const uint8_t *bytes, size_t len, int32_t memory_most, int32_t *why);

/* Closes it; the bytes are the caller's again. Null closes nothing. After every other call on it has returned (see
 * the head of this file): never during a plan or a name being read. */
void atlas_transit_close(atlas_transit *t);

/* A number of the timetable: `what` says which; `id` is the stop, line, route or trip; `at` the place along a route
 * (0 for its first stop), where one is asked for. ATLAS_TRANSIT_NONE where there is none: no such stop, line, route
 * or trip, no such place along it, no such `what`, no timetable. Three numbers have -1 as a value of their own:
 * ATLAS_TRANSIT_N_DAY_OF gives ATLAS_TRANSIT_NO_DAY for nothing (for no timetable too); and for a stop -1 is a
 * latitude and a longitude like any other (1e-7 degree south of the equator, west of Greenwich), so whether there is
 * such a stop is told by its number (below ATLAS_TRANSIT_N_STOPS) or by ATLAS_TRANSIT_N_STOP_PLACE, never by these
 * two. */
int32_t atlas_transit_number(const atlas_transit *t, uint32_t what, uint32_t id, uint32_t at);

#define ATLAS_TRANSIT_N_FIRST_DAY 0      /* the file's first day, as YYYYMMDD: day 0 */
#define ATLAS_TRANSIT_N_DAYS 1           /* how many days it covers */
#define ATLAS_TRANSIT_N_STOPS 2          /* how many stops, lines, operators, routes, trips: each is named by a */
#define ATLAS_TRANSIT_N_LINES 3          /* number below its count */
#define ATLAS_TRANSIT_N_OPERATORS 4
#define ATLAS_TRANSIT_N_ROUTES 5
#define ATLAS_TRANSIT_N_TRIPS 6
#define ATLAS_TRANSIT_N_CHANGE_SECONDS 7 /* what a change at one stop takes where the stop has no time of its own */
#define ATLAS_TRANSIT_N_DAY_OF 8         /* id: a date as YYYYMMDD; the day it is, which may lie outside the file's
                                            days, or ATLAS_TRANSIT_NO_DAY */
#define ATLAS_TRANSIT_N_DATE_OF 9        /* id: a day; its date as YYYYMMDD */
#define ATLAS_TRANSIT_N_STOP_LAT 16
#define ATLAS_TRANSIT_N_STOP_LON 17
#define ATLAS_TRANSIT_N_STOP_STATION 18    /* the station it is part of */
#define ATLAS_TRANSIT_N_STOP_KIND 19       /* GTFS location_type: 0 a stop or platform, 1 a station, 2 an entrance,
                                              3 a generic node, 4 a boarding area */
#define ATLAS_TRANSIT_N_STOP_WHEELCHAIR 20 /* GTFS wheelchair_boarding: 0 not said, 1 possible, 2 not possible */
#define ATLAS_TRANSIT_N_STOP_PLACE 21      /* whose place the latitude and longitude are: 0 its own, 1 its station's,
                                              2 nobody's (0, 0: the stop is nowhere) */
#define ATLAS_TRANSIT_N_LINE_OPERATOR 32
#define ATLAS_TRANSIT_N_LINE_TYPE 33        /* GTFS route_type */
#define ATLAS_TRANSIT_N_LINE_COLOUR 34      /* 0xRRGGBB, where the feed gives one */
#define ATLAS_TRANSIT_N_LINE_TEXT_COLOUR 35
#define ATLAS_TRANSIT_N_ROUTE_LINE 48
#define ATLAS_TRANSIT_N_ROUTE_STOPS 49     /* how many stops the route calls at */
#define ATLAS_TRANSIT_N_ROUTE_STOP 50      /* the stop at place `at` along it */
#define ATLAS_TRANSIT_N_ROUTE_DIRECTION 51 /* GTFS direction_id: 0 or 1 */
#define ATLAS_TRANSIT_N_TRIP_ROUTE 64
#define ATLAS_TRANSIT_N_TRIP_WHEELCHAIR 65 /* GTFS wheelchair_accessible: 0 not said, 1 yes, 2 no */
#define ATLAS_TRANSIT_N_TRIP_BICYCLES 66   /* GTFS bikes_allowed: the same */
#define ATLAS_TRANSIT_N_TRIP_ARRIVES 67    /* when it arrives at place `at` along its route, and when it leaves */
#define ATLAS_TRANSIT_N_TRIP_LEAVES 68     /* there: seconds of the trip's own service day */

/* A name of the timetable: `what` says which, `id` whose, `at` (for a headsign) from which place along the route
 * on. The file's own bytes of UTF-8, not ended by a zero: `*len`, unless `len` is null, gets how many. They stay
 * until the timetable is closed. Never null; no name is no bytes. */
const uint8_t *atlas_transit_text(const atlas_transit *t, uint32_t what, uint32_t id, uint32_t at, size_t *len);

#define ATLAS_TRANSIT_T_STOP_ID 0
#define ATLAS_TRANSIT_T_STOP_CODE 1
#define ATLAS_TRANSIT_T_STOP_NAME 2
#define ATLAS_TRANSIT_T_STOP_PLATFORM 3
#define ATLAS_TRANSIT_T_STOP_ZONE 4
#define ATLAS_TRANSIT_T_STOP_TIMEZONE 5
#define ATLAS_TRANSIT_T_STOP_DESCRIPTION 6
#define ATLAS_TRANSIT_T_STOP_IFOPT 7
#define ATLAS_TRANSIT_T_LINE_ID 16
#define ATLAS_TRANSIT_T_LINE_SHORT 17 /* "12", "IC" */
#define ATLAS_TRANSIT_T_LINE_LONG 18
#define ATLAS_TRANSIT_T_LINE_DESCRIPTION 19
#define ATLAS_TRANSIT_T_LINE_URL 20
#define ATLAS_TRANSIT_T_OPERATOR_ID 32
#define ATLAS_TRANSIT_T_OPERATOR_NAME 33
#define ATLAS_TRANSIT_T_OPERATOR_URL 34
#define ATLAS_TRANSIT_T_OPERATOR_TIMEZONE 35
#define ATLAS_TRANSIT_T_OPERATOR_PHONE 36
#define ATLAS_TRANSIT_T_OPERATOR_LANGUAGE 37
#define ATLAS_TRANSIT_T_TRIP_ID 48
#define ATLAS_TRANSIT_T_TRIP_REALTIME 49   /* the id live data names the trip by */
#define ATLAS_TRANSIT_T_TRIP_NUMBER 50     /* a train's number */
#define ATLAS_TRANSIT_T_TRIP_KIND 51       /* "Intercity" */
#define ATLAS_TRANSIT_T_TRIP_BLOCK 52
#define ATLAS_TRANSIT_T_ROUTE_HEADSIGN 64  /* id: a route; what its vehicles show from place `at` on */

/* A line of the file's description of itself (../FORMAT.md, META), by its key: "feed_version",
 * "feed_publisher_name". As atlas_transit_text gives a name; no bytes where the file has no such line, where the
 * key is not UTF-8, or where it is longer than 4,096 bytes. */
const uint8_t *atlas_transit_meta(const atlas_transit *t, const uint8_t *key, size_t key_len, size_t *len);

/* Why a plan gave no answer (atlas_transit_plan, below zero), and why no memory was given back (atlas_transit_trim).
 * In each case nothing was planned and nothing written. */
#define ATLAS_TRANSIT_BUSY (-1)         /* a plan on this timetable is under way (or its memory is being given back) */
#define ATLAS_TRANSIT_UNREADABLE (-2)   /* the query cannot be read */
#define ATLAS_TRANSIT_NO_ROOM (-3)      /* `cap` is below atlas_transit_answer_most for this query, or `out` cannot
                                           be written (null, or not aligned for a number) */
#define ATLAS_TRANSIT_NO_TIMETABLE (-4) /* the timetable is null */

/* The most numbers an answer to this query has: the room atlas_transit_plan asks for. Worked out from the query's
 * own numbers (_Q_OPTIONS and _Q_MAX_RIDES, as the planner holds them): ATLAS_TRANSIT_A_HEAD, and for each journey
 * it may give ATLAS_TRANSIT_J_HEAD and a leg for each ride it may have, for a walk between two rides, and for a
 * walk at either end. 11,272 numbers with both left out, 344,072 at ATLAS_TRANSIT_MAX_OPTIONS and
 * ATLAS_TRANSIT_MAX_RIDES. 0 for an array that has numbers and cannot be read, which no plan takes. */
size_t atlas_transit_answer_most(const int32_t *query, size_t query_len);

/* Plans, and writes the answer's numbers to `out`, which has room for `cap` numbers. Gives how many numbers the
 * answer has: ATLAS_TRANSIT_A_HEAD at least, and no more than atlas_transit_answer_most says for the query. Or,
 * below zero, why there is no answer, the first of these that holds: ATLAS_TRANSIT_NO_TIMETABLE, _UNREADABLE,
 * _NO_ROOM, _BUSY. What a call's own arguments say comes before what another call is doing, so the same call is
 * refused the same way whatever else runs; a caller that gets _BUSY asks again when the other plan has returned
 * (or tells it to stop first). The answer is the caller's own when this returns. The timetable is a call's from
 * its first line until it returns, while its arrays are read too: for those moments it is busy for another call
 * even where this one is then refused for its own arguments.
 *
 * `query` holds the query's numbers, each at its place, ATLAS_TRANSIT_Q_NEEDED of them at least and
 * ATLAS_TRANSIT_Q_LEN at most (a longer query is refused: its sender reads another header than the library's):
 *   ATLAS_TRANSIT_Q_FROM, _Q_TO   three numbers each: what the place is, and two numbers of its own:
 *                                   ATLAS_TRANSIT_P_STOP     a stop, and the stops a walk away from it; then 0
 *                                   ATLAS_TRANSIT_P_STATION  a station: any of its stops; then 0
 *                                   ATLAS_TRANSIT_P_POINT    latitude, longitude: the stops within reach of it
 *                                   ATLAS_TRANSIT_P_WALKS    0, 0: the stops in `from_walks` (or `to_walks`)
 *   ATLAS_TRANSIT_Q_DAY           the service day
 *   ATLAS_TRANSIT_Q_TIME          seconds of that day: the earliest departure, or the latest arrival (below 0, or
 *                                 above ATLAS_TRANSIT_MAX_QUERY_TIME, the query is refused)
 * and, each of which may be left out (a shorter array) or be negative, and is then the planner's own, which its
 * brackets say:
 *   ATLAS_TRANSIT_Q_WINDOW        how far the moment may move, in seconds; 0 asks for the one moment (0); above
 *                                 ATLAS_TRANSIT_MAX_WINDOW the query is refused
 *   ATLAS_TRANSIT_Q_ARRIVE_BY     1: the time is the latest arrival
 *   ATLAS_TRANSIT_Q_MAX_RIDES     the most rides a journey may have (8)
 *   ATLAS_TRANSIT_Q_REACH_M       how far from a point a stop may be, in metres by the straight line (1000)
 *   ATLAS_TRANSIT_Q_WALK_MM_S     walking speed in mm/s (1250), over the straight line taken 30 % longer
 *   ATLAS_TRANSIT_Q_CHANGE_S      what a change at one stop takes, in seconds (the file's, a stop's own)
 *   ATLAS_TRANSIT_Q_RULES         0: the feed's rules between trips do not hold
 *   ATLAS_TRANSIT_Q_WEIGH         0: every option that no other beats in departure, arrival, rides and cost each;
 *                                 else a wish's seconds are what following it is worth
 *   ATLAS_TRANSIT_Q_OPTIONS       journeys returned (64)
 *   ATLAS_TRANSIT_Q_DEPARTURES    moments searched (2048)
 *   ATLAS_TRANSIT_Q_HORIZON       how long after the asked moment a journey may be under way, in seconds (86400)
 *   ATLAS_TRANSIT_Q_WHOLE         1: the search goes as far as the horizon at once (it gives the same, later)
 *   ATLAS_TRANSIT_Q_BAG           where wishes cost: the ways kept apart to one stop with one count of rides (8);
 *                                 without wishes that cost it is one, whatever this says
 *   ATLAS_TRANSIT_Q_LABELS        the labels a plan may hold at once (2000000): its memory
 *   ATLAS_TRANSIT_Q_STEPS_K       the steps a plan may take, in thousands (100000): its time
 * An answer that met _Q_OPTIONS, _Q_DEPARTURES, _Q_BAG, _Q_LABELS or _Q_STEPS_K says that it was cut short, and by
 * which. The moment and its window are what is asked about: a query whose _Q_TIME or _Q_WINDOW passes its bound is
 * refused (ATLAS_TRANSIT_UNREADABLE), since taken as the nearest inside it would be answered for another moment
 * than was asked. For no other number of `query` is a query refused as too large or too small: each is held to a
 * least and a most, and one outside is taken as the nearest inside; but that one of those that may be left out is,
 * below 0, the planner's own as said above, and not its least. ATLAS_TRANSIT_MAX_DAY and what follows it below are
 * those bounds, with what the largest cost. (Of the walks and the wishes some numbers below 0 are refused: "What
 * is refused" below has every case.)
 *
 * `from_walks`, `to_walks`: for a place of kind ATLAS_TRANSIT_P_WALKS, pairs of a stop and the seconds on foot to
 * it (or from it), from whoever knows the streets. A pair of ATLAS_TRANSIT_MAX_WALK_S seconds or more, or of no
 * stop of the file, is left out.
 *
 * `wishes`: one after another, each ATLAS_TRANSIT_W_HEAD numbers (what, how, seconds, how many numbers follow) and
 * then those that follow. How: ATLAS_TRANSIT_H_NEVER (not at all; seconds 0), _H_AVOID (each use costs so many
 * seconds), _H_PREFER (each use of anything else does); the seconds count for ATLAS_TRANSIT_MAX_PENALTY at most.
 * What, and what follows:
 *   ATLAS_TRANSIT_W_STOP      a stop; 1 where riding past it counts too, else 0
 *   ATLAS_TRANSIT_W_STATION   a station; the same
 *   ATLAS_TRANSIT_W_LINE      a line
 *   ATLAS_TRANSIT_W_OPERATOR  an operator: every line of it
 *   ATLAS_TRANSIT_W_MODE      a GTFS route_type: every line of that kind of vehicle (3 a bus, 2 rail, 0 a tram)
 *   ATLAS_TRANSIT_W_TRIP      a trip
 *   ATLAS_TRANSIT_W_NO_WHEELCHAIR, _W_WHEELCHAIR_UNKNOWN, _W_NO_BICYCLES, _W_BICYCLES_UNKNOWN   nothing
 *   ATLAS_TRANSIT_W_CIRCLE    1 or 0 as for a stop; latitude, longitude, radius in metres
 *   ATLAS_TRANSIT_W_BOX       1 or 0; south, west, north, east
 *   ATLAS_TRANSIT_W_OUTLINE   1 or 0; then latitude and longitude of each corner
 *   ATLAS_TRANSIT_W_KIND      the bytes of a kind's name in UTF-8, a number each ("Intercity")
 * ATLAS_TRANSIT_MAX_WISHES at most.
 *
 * What is refused. A query is refused whole (ATLAS_TRANSIT_UNREADABLE), with nothing planned, for each of these
 * and for nothing else; no plan is made without a part of its question that was not understood:
 *   any of the four arrays that has numbers and cannot be read (no pointer, or one that is no number's place);
 *   `query`: fewer numbers than ATLAS_TRANSIT_Q_NEEDED or more than ATLAS_TRANSIT_Q_LEN; a place of no known
 *            kind; _Q_TIME below 0 or above ATLAS_TRANSIT_MAX_QUERY_TIME; _Q_WINDOW above ATLAS_TRANSIT_MAX_WINDOW;
 *   `from_walks`, `to_walks`, for a place of kind ATLAS_TRANSIT_P_WALKS: an odd count of numbers; a pair's
 *            seconds below 0;
 *   `wishes`: more than ATLAS_TRANSIT_MAX_WISHES of them; a wish cut off (fewer numbers left than its head has,
 *            or than its head says follow); seconds below 0; a count of numbers that follow below 0; a how or a
 *            what of no known kind; a what followed by another count of numbers than its kind has (an outline:
 *            none, or an odd count after its first); a "1 or 0" that is neither; a circle's radius below 0; of a
 *            kind's name a number that is no byte, or bytes that are no UTF-8.
 * So three numbers below 0 are refused: a walk's seconds, a wish's seconds, a circle's radius. A caller that
 * wants them taken as 0 writes 0. Every other number outside its bounds is taken as the nearest inside, but for
 * two. A number of `query` that may be left out: below 0 that one is the planner's own (a horizon of -1 is a day,
 * not the least a horizon may be). And a pair of `from_walks` or `to_walks`: one of ATLAS_TRANSIT_MAX_WALK_S
 * seconds or more, or of no stop of the file, is left out as said above, and not taken as the longest walk or as
 * another stop.
 *
 * An answer: ATLAS_TRANSIT_A_HEAD numbers, then each journey, by departure. Of the head:
 *   ATLAS_TRANSIT_A_JOURNEYS    how many journeys follow
 *   ATLAS_TRANSIT_A_CUT_SHORT   0: the answer is whole. Else its bits say what it lacks, and they are of three
 *                               kinds, to be told apart: a cap was met (any bit of ATLAS_TRANSIT_CUT_CAPS), the
 *                               plan was stopped (_CUT_STOPPED), the asked days pass the file's (_CUT_OUTSIDE).
 *                               An answer whose one bit is _CUT_OUTSIDE met no cap, and is all the file has.
 *                               Where a cap was met an option may be missing (or one leaves sooner than it
 *                               need), and a bit says which cap, for whoever sets them:
 *                               ATLAS_TRANSIT_CUT_STEPS, _CUT_LABELS, _CUT_MOMENTS (more moments to search from
 *                               than _Q_DEPARTURES), _CUT_BAG (a bag was full: a stop's, of _Q_BAG ways, where
 *                               wishes cost; or a route's, of the 64 boardings kept beside the first where the
 *                               feed's rules keep riders apart, with wishes or without), _CUT_OPTIONS, _CUT_PLACE
 *                               (a place stood for more than ATLAS_TRANSIT_MAX_ENDS stops), _CUT_DAYS (more service
 *                               days could matter than a search reads), _CUT_CHEAPER (with _CUT_STEPS: they ran out
 *                               while a boarding read on for a cheaper trip, of its service day or of the next
 *                               where one of that day's is at that stop within the search's limit, the last
 *                               moment it follows anything to: open to the rider or not, since a day is read
 *                               for its times and a wish is asked trip by trip; said too where the one vehicle
 *                               that waits for an arrival was boarded at a cost and the trip after it was not
 *                               read, which could be cheaper only if it left in that very second). An app says
 *                               "cut short" for any of them, `cut & ATLAS_TRANSIT_CUT_CAPS`, and for no other
 *                               bit. The two that are no cap. _CUT_STOPPED: atlas_transit_stop ended the plan, and
 *                               nobody is shown its answer. _CUT_OUTSIDE: the asked day is not one of the
 *                               file's days, or the seconds asked about (the moment with its window and its
 *                               horizon) reach a day the file does not have, before its first or after its last,
 *                               at a time of day at which the file's trips are under way. The bit is about the
 *                               question's reach, not about journeys known to be missing: it says that the
 *                               asked seconds reach a service day this file does not have, and whether anything
 *                               would have run then the file cannot say. What runs then is not in the answer,
 *                               which is never whole and empty for a day the file does not have: an app says
 *                               that the timetable ends (or begins) there, and a newer file knows more. The
 *                               journeys given are good, and with no other bit they are all the file has. It
 *                               goes by the query and the file alone: with the planner's own horizon of a day,
 *                               every question on a file's last day carries it from the morning on, and every
 *                               one arriving by a time of its first day.
 *   ATLAS_TRANSIT_A_HORIZON     how long past the asked moment journeys were followed, in seconds
 *   ATLAS_TRANSIT_A_SEARCHES, _A_LABELS, _A_STEPS_K, _A_LATER   what the search did, for a timing overlay
 *   ATLAS_TRANSIT_A_SPARE       0; nothing yet
 * A journey: ATLAS_TRANSIT_J_HEAD numbers, then its legs:
 *   ATLAS_TRANSIT_J_DEPART, _J_ARRIVE   seconds from the start of the asked service day
 *   ATLAS_TRANSIT_J_RIDES
 *   ATLAS_TRANSIT_J_PENALTY     what it costs in wishes, in seconds; 0 when it follows them all
 *   ATLAS_TRANSIT_J_WALKING     seconds on foot
 *   ATLAS_TRANSIT_J_LEGS        how many legs follow
 * A leg: ATLAS_TRANSIT_L_LEN numbers:
 *   ATLAS_TRANSIT_L_KIND        ATLAS_TRANSIT_L_WALK or ATLAS_TRANSIT_L_RIDE
 *   ATLAS_TRANSIT_L_FROM, _L_TO a stop; a walk's may be ATLAS_TRANSIT_ORIGIN or ATLAS_TRANSIT_DESTINATION
 *   ATLAS_TRANSIT_L_DEPART, _L_ARRIVE
 * and for a ride (a walk has ATLAS_TRANSIT_NONE, and 0 for the day):
 *   ATLAS_TRANSIT_L_TRIP, _L_ROUTE
 *   ATLAS_TRANSIT_L_DAY         the trip's own service day (the day before the asked one for a trip that left
 *                               before midnight)
 *   ATLAS_TRANSIT_L_BOARD, _L_ALIGHT   the places along the route where the rider gets on and off */
int32_t atlas_transit_plan(atlas_transit *t, const int32_t *query, size_t query_len, const int32_t *from_walks,
                           size_t from_walks_len, const int32_t *to_walks, size_t to_walks_len, const int32_t *wishes,
                           size_t wishes_len, int32_t *out, size_t cap);

/* Tells the plan under way on this timetable to stop: from any thread, at any time while the timetable is open.
 * The plan ends soon (it looks once as it begins, and then every 1,024 steps: within some milliseconds on a
 * country's file, wherever it is; but for a wish with an outline of very many corners, see "Steps are time" below),
 * and its answer
 * is what it had by then, with ATLAS_TRANSIT_CUT_STOPPED at ATLAS_TRANSIT_A_CUT_SHORT: for whoever no longer waits
 * for the answer (a new destination was typed, the screen was left, the pack is being swapped). The word is for
 * the plan whose call is under way when it is said: from that call's first line, so also while its query is still
 * read (the plan then ends as it begins: at its first look, before it reads a wish, with no journey and not a step
 * taken, however few steps the whole plan would have been). With no call to plan under way it does nothing,
 * and the plan that begins afterwards runs whole. One thread cannot see whether another's call has reached its
 * first line: whoever must be sure that a plan it has asked for is stopped says so again until that call has
 * returned, and begins no call it no longer wants. And no other call to plan begins on that timetable until that
 * saying again has ended: a stop names no call, so one said after the unwanted plan has returned, and before
 * whoever says it has seen so, would end the next plan, which is wanted. */
void atlas_transit_stop(const atlas_transit *t);

/* Gives a timetable's working memory back to the C library: the search's lists and the lists of the days asked
 * about, which the next plan makes again (it takes that much longer, once). The index made at open stays. For when
 * nobody waits for a plan: the screen was left, the system asks for memory. 1: given back. With nothing done:
 * ATLAS_TRANSIT_NO_TIMETABLE; or ATLAS_TRANSIT_BUSY while a plan on it is under way (ask again once that has
 * returned, or stop the plan first). */
int32_t atlas_transit_trim(atlas_transit *t);

#define ATLAS_TRANSIT_Q_FROM 0
#define ATLAS_TRANSIT_Q_TO 3
#define ATLAS_TRANSIT_Q_DAY 6
#define ATLAS_TRANSIT_Q_TIME 7
#define ATLAS_TRANSIT_Q_NEEDED 8 /* a query has at least so many numbers */
#define ATLAS_TRANSIT_Q_WINDOW 8
#define ATLAS_TRANSIT_Q_ARRIVE_BY 9
#define ATLAS_TRANSIT_Q_MAX_RIDES 10
#define ATLAS_TRANSIT_Q_REACH_M 11
#define ATLAS_TRANSIT_Q_WALK_MM_S 12
#define ATLAS_TRANSIT_Q_CHANGE_S 13
#define ATLAS_TRANSIT_Q_RULES 14
#define ATLAS_TRANSIT_Q_WEIGH 15
#define ATLAS_TRANSIT_Q_OPTIONS 16
#define ATLAS_TRANSIT_Q_DEPARTURES 17
#define ATLAS_TRANSIT_Q_HORIZON 18
#define ATLAS_TRANSIT_Q_WHOLE 19
#define ATLAS_TRANSIT_Q_BAG 20
#define ATLAS_TRANSIT_Q_LABELS 21
#define ATLAS_TRANSIT_Q_STEPS_K 22
#define ATLAS_TRANSIT_Q_LEN 23 /* and so many at most */

/* What the planner holds a query's numbers to: one outside is taken as the nearest inside, and nothing says so;
 * but for _Q_TIME and _Q_WINDOW, where a query past the bound is refused. */
#define ATLAS_TRANSIT_MAX_DAY 100000        /* _Q_DAY, and as far below 0; a day outside the file has no service,
                                               and the answer says _CUT_OUTSIDE */
#define ATLAS_TRANSIT_MAX_QUERY_TIME 259200 /* _Q_TIME: three days; past it the query is refused */
#define ATLAS_TRANSIT_MAX_WINDOW 86400      /* _Q_WINDOW: a day; past it the query is refused */
#define ATLAS_TRANSIT_MAX_RIDES 16          /* _Q_MAX_RIDES, from 1 */
#define ATLAS_TRANSIT_MAX_REACH_M 50000     /* _Q_REACH_M */
#define ATLAS_TRANSIT_MIN_WALK_MM_S 100     /* _Q_WALK_MM_S, from this */
#define ATLAS_TRANSIT_MAX_WALK_MM_S 100000  /* to this */
#define ATLAS_TRANSIT_MAX_CHANGE_S 1048575  /* _Q_CHANGE_S */
#define ATLAS_TRANSIT_MAX_WALK_S 1048576    /* a walk of `from_walks` or `to_walks` takes fewer seconds than this:
                                               one of this many or more is left out, not taken as the nearest */
#define ATLAS_TRANSIT_MAX_ENDS 4096         /* the stops a place may stand for: of more the nearest, with _CUT_PLACE */
#define ATLAS_TRANSIT_MAX_PENALTY 86400     /* a wish's seconds: a day */
#define ATLAS_TRANSIT_MAX_OPTIONS 1024      /* _Q_OPTIONS, from 1 */
#define ATLAS_TRANSIT_MAX_DEPARTURES 100000 /* _Q_DEPARTURES, from 1 (a window has no more moments than seconds) */
#define ATLAS_TRANSIT_MIN_HORIZON 3600      /* _Q_HORIZON, from an hour */
#define ATLAS_TRANSIT_MAX_HORIZON 172800    /* to two days */
#define ATLAS_TRANSIT_MAX_BAG 16            /* _Q_BAG, from 1 */
#define ATLAS_TRANSIT_MIN_LABELS 1024       /* _Q_LABELS, from this */
#define ATLAS_TRANSIT_MAX_LABELS 16000000   /* to this */
#define ATLAS_TRANSIT_MIN_STEPS_K 10        /* _Q_STEPS_K, from this */
#define ATLAS_TRANSIT_MAX_STEPS_K 10000000  /* to this */

/* What they cost, for whoever sets them for a phone. A timetable keeps its working memory from one plan to the
 * next, as large as the largest plan so far made it, until atlas_transit_trim or atlas_transit_close:
 * - the labels, ATLAS_TRANSIT_LABEL_BYTES each, and never room for more of them than _Q_LABELS, nor than
 *   atlas_transit_open's `memory_most` leaves: 64 MB at the planner's own 2,000,000, 512 MB at
 *   ATLAS_TRANSIT_MAX_LABELS (which a timetable opened within the library's own 256 MB is never given). Their list
 *   grows by doubling, as far as the cap and not past it, and each time the C library may hold the old list beside
 *   the new while it copies: for that moment up to twice as much. A plan takes what it needs, not what it may: the
 *   cap is what the worst question can cost;
 * - the lists a plan's search sizes by the file. ATLAS_TRANSIT_CELL_BYTES a stop for each ride a journey may have,
 *   and for one more: for the 65,221 stops of the Netherlands 9.4 MB at the planner's own 8 rides and 17.7 MB at
 *   ATLAS_TRANSIT_MAX_RIDES. Beside them 18 bytes a stop, 8 a route and 4 a pattern: 1.4 MB for its 17,099 routes
 *   and 15,501 patterns. Together, at the most rides, 19.1 MB: what `memory_most` counts for them, whatever a
 *   query's rides (the lists for one count of rides are given back before those for another are asked for);
 * - the lists of the days' trips, which no number of a query bounds and `memory_most` does not count. A plan
 *   holds one for every day of the file its search touches, as many as that is: five for the Netherlands as it
 *   is published (its latest first departure is at 30:55 and its longest trip takes 16.8 hours; six in a file
 *   with a night the clock changes), and 28 at the most, in a file whose first departures and trips are the
 *   longest the format has, twelve days each. From one plan to the next sixteen days' lists are kept at the
 *   most (of a plan that held more, the earliest are given up as it ends, and made again by the next plan that
 *   reads their days: see "Steps are time"), until atlas_transit_trim or
 *   atlas_transit_close: 25 to 27 MB for the Netherlands once questions have gone over three weeks, 1.6 to
 *   1.7 MB a day, so that 28 days of that size were 44 to 47 MB while the one plan ran;
 * - the lists that grow as a search goes, which `memory_most` does not count, so that a label can cost more than
 *   its ATLAS_TRANSIT_LABEL_BYTES. What a search holds apart under the feed's rules (24 bytes each, a label
 *   beside) and its two lists of what it held already (16 bytes each) take 65,536 entries a round at the most
 *   each: 62 MB at ATLAS_TRANSIT_MAX_RIDES if every round filled all three, 3.7 MB a round. The numbers of the
 *   labels a round made, in three lists, are 4 bytes a label at the most in each. The stops a search touched,
 *   each round's marks and the routes to walk are 4 bytes a stop, a stop a round and a route. The stops still
 *   open while the least time from a journey's end is counted are 8 bytes each, one for every time a stop is
 *   found nearer the end: at the most once for each stop along a route, for each walk, for each pair of stops
 *   between which a vehicle waits and for each stop the end stands for (4.3 MB for the Netherlands' 274,474
 *   stops along routes and 263,264 walks, were every one found so in one count). What a search found, before
 *   the best are chosen, is 20 bytes a journey's end: 4,096 at the most (82 KB; a search that finds more is
 *   cut short, ATLAS_TRANSIT_CUT_OPTIONS), and beside them those that no other beats, as many as there are.
 *   The trips ridden along the route being walked are 36 bytes each, one more than _Q_BAG at the most (3 where
 *   that is 1, as it is without wishes that cost), with 64 beside them that ride no further; what the rules of
 *   one arrival have named is 16 bytes each, 1,024 at the most. All of these keep their room from one plan to
 *   the next, as the labels do. A list that grows may have room for twice what is in it. These are bounds read
 *   off the code and held by no test; what was measured counts every byte, these lists among them, and they
 *   were small beside the others: on the tests' two days of Utrecht a question over an hour at the most rides
 *   kept 0.69 MB in all, 0.21 MB of it the lists by the file, 0.26 MB the labels' list, and 0.22 MB the days'
 *   lists and these together (the planner's tests/memory.rs prints them);
 * - the moments a journey can begin at, which `memory_most` does not count. Before a window is searched
 *   (_Q_WINDOW above 0), and before a plan for one moment looks whether its journeys could leave later, every
 *   boarding inside that time at every stop the place the search begins at stands for is listed: 8 bytes
 *   each, and 4 more for each where a later leaving is looked for, held until those searches have ended.
 *   _Q_DEPARTURES cuts what is searched, once the list is whole. Each boarding listed is a step, so that
 *   _Q_STEPS_K bounds the list and nothing else does: 8 bytes a step, and room for twice that as it grows. As
 *   they were found: on the tests' two days of Utrecht a window of a day listed 7,805 boardings at the 8 stops
 *   within 500 m of its busiest stop, 20,308 at the 95 within 2 km and 55,186 at 489 (0.4 MB); at that rate
 *   the 4,096 stops a place may stand for list some 460,000 for a day, 3.7 MB (measured once, held by no
 *   test);
 * - what a plan holds beside its search, which `memory_most` does not count and the plan gives back as it
 *   returns. The query as it is read: what the caller's arrays take, and 40 bytes a wish beside. The lists of its
 *   wishes, each sized by the file and made where a wish needs it: 4 bytes a trip for wishes that cost by the
 *   trip (a trip, a kind, a wheelchair, a bicycle) and 4 a route beside them, 4 bytes a stop for those that
 *   cost at a stop and 4 more for those that cost through one, 4 bytes a line, and for what is closed a bit a
 *   stop twice, a bit a line and a bit a trip: 3.1 MB for the Netherlands were all of them made, 2.4 MB of it
 *   for its 591,858 trips. The stops its two places stand for: 8 bytes for each stop in reach of a point while
 *   they are found (0.5 MB a place had it every stop of the Netherlands in reach; twice that where the list
 *   has room for twice), of which the nearest 4,096 stay; a station's stops, or a caller's own list, are no
 *   more than the file or the query holds. The journeys built from what a search found, before the best are
 *   chosen: 48 bytes a journey and 40 a leg. A search holds 4,096 found at the most (0.9 MB were they of four
 *   legs each), and a plan gathers those of its few passes: the search with nothing weighed, the one that
 *   weighs, the one for fewer rides. And while the
 *   answer is written, the answer once more beside the caller's own array: 4 bytes a number at the room
 *   atlas_transit_answer_most says, asked for once (1.4 MB at the most).
 * Memory that malloc refuses ends the process, and a phone's system ends the app long before: _Q_LABELS is the
 * number to set by the memory there is.
 *
 * Steps are time. Where they were measured (one core of a desktop computer; a phone is slower) a second is some
 * 30 million steps, and the slowest of sixty questions across the Netherlands at 17:30 took 12 million. So the
 * planner's own 100,000,000 is seconds and ATLAS_TRANSIT_MAX_STEPS_K is minutes: atlas_transit_stop is how a plan
 * that nobody waits for is ended. Reading a query's wishes is steps too, taken before the search: sixteen stops,
 * lines or trips looked at are a step (a wish looks at all of the kind it names), and so are sixteen corners of an
 * outline tried for a stop. So an outline as long as its caller made it is held by _Q_STEPS_K and ended by
 * atlas_transit_stop as a search is; a plan ended there gives no journey (with some of its wishes it would answer
 * another question) and says _CUT_STEPS or _CUT_STOPPED. The plan looks between two stops tried and not inside
 * one: a stop is tried against every corner of one outline before the next look, a sixteenth of its corners in
 * steps. For an outline of a million corners that is 62,500 steps, some milliseconds; for the longest a wish's
 * numbers can make it, 1,073,741,823 corners, it is 67 million steps, two seconds and more by the measure
 * above, for each stop tried before a stop is heard or the cap is seen. What is not steps is reading the arrays
 * themselves, once through each, and putting the walks of the two places in order: as long as what the caller
 * passed. And the lists of the days' trips are not steps. A plan makes one for each day its search reads and the
 * timetable holds none of: a pass over every trip of the file for each, after the plan's first look and before
 * its search, which no cap ends and no atlas_transit_stop (a plan told to stop as it begins makes none). A file
 * like the Netherlands' pays that once for a day, five or six lists at the first plan about it. A file whose
 * search reads more days than the sixteen a timetable keeps pays it at every plan: the lists given up as one
 * plan ends are made again by the next that reads their days, twelve of them where a search reads 28.
 *
 * Of these figures, the labels' megabytes and those of the lists by stop, route and pattern are arithmetic on the
 * numbers below and on the Netherlands' counts, and the interface's test works them out. The days' lists, the
 * index's megabytes (and with them the labels a bound leaves), the steps a second and the slowest question's steps
 * were measured once (November 2026, on the Netherlands' timetable of 16 November, 28 days) and no test holds them:
 * they say how large, not how much exactly. */
#define ATLAS_TRANSIT_LABEL_BYTES 32
#define ATLAS_TRANSIT_CELL_BYTES 16

#define ATLAS_TRANSIT_P_STOP 0
#define ATLAS_TRANSIT_P_STATION 1
#define ATLAS_TRANSIT_P_POINT 2
#define ATLAS_TRANSIT_P_WALKS 3

#define ATLAS_TRANSIT_W_HEAD 4
#define ATLAS_TRANSIT_W_STOP 0
#define ATLAS_TRANSIT_W_STATION 1
#define ATLAS_TRANSIT_W_LINE 2
#define ATLAS_TRANSIT_W_OPERATOR 3
#define ATLAS_TRANSIT_W_MODE 4
#define ATLAS_TRANSIT_W_TRIP 5
#define ATLAS_TRANSIT_W_NO_WHEELCHAIR 6
#define ATLAS_TRANSIT_W_WHEELCHAIR_UNKNOWN 7
#define ATLAS_TRANSIT_W_NO_BICYCLES 8
#define ATLAS_TRANSIT_W_BICYCLES_UNKNOWN 9
#define ATLAS_TRANSIT_W_CIRCLE 10
#define ATLAS_TRANSIT_W_BOX 11
#define ATLAS_TRANSIT_W_OUTLINE 12
#define ATLAS_TRANSIT_W_KIND 13
#define ATLAS_TRANSIT_H_NEVER 0
#define ATLAS_TRANSIT_H_AVOID 1
#define ATLAS_TRANSIT_H_PREFER 2
#define ATLAS_TRANSIT_MAX_WISHES 64

#define ATLAS_TRANSIT_A_HEAD 8
#define ATLAS_TRANSIT_A_JOURNEYS 0
#define ATLAS_TRANSIT_A_CUT_SHORT 1
#define ATLAS_TRANSIT_A_HORIZON 2
#define ATLAS_TRANSIT_A_SEARCHES 3
#define ATLAS_TRANSIT_A_LABELS 4
#define ATLAS_TRANSIT_A_STEPS_K 5
#define ATLAS_TRANSIT_A_LATER 6
#define ATLAS_TRANSIT_A_SPARE 7
#define ATLAS_TRANSIT_CUT_STEPS 1
#define ATLAS_TRANSIT_CUT_LABELS 2
#define ATLAS_TRANSIT_CUT_MOMENTS 4
#define ATLAS_TRANSIT_CUT_BAG 8
#define ATLAS_TRANSIT_CUT_OPTIONS 16
#define ATLAS_TRANSIT_CUT_PLACE 32
#define ATLAS_TRANSIT_CUT_DAYS 64
#define ATLAS_TRANSIT_CUT_CHEAPER 128
#define ATLAS_TRANSIT_CUT_CAPS 255 /* the eight caps' bits together, and no other */
#define ATLAS_TRANSIT_CUT_STOPPED 256
#define ATLAS_TRANSIT_CUT_OUTSIDE 512
#define ATLAS_TRANSIT_J_HEAD 6
#define ATLAS_TRANSIT_J_DEPART 0
#define ATLAS_TRANSIT_J_ARRIVE 1
#define ATLAS_TRANSIT_J_RIDES 2
#define ATLAS_TRANSIT_J_PENALTY 3
#define ATLAS_TRANSIT_J_WALKING 4
#define ATLAS_TRANSIT_J_LEGS 5
#define ATLAS_TRANSIT_L_LEN 10
#define ATLAS_TRANSIT_L_KIND 0
#define ATLAS_TRANSIT_L_FROM 1
#define ATLAS_TRANSIT_L_TO 2
#define ATLAS_TRANSIT_L_DEPART 3
#define ATLAS_TRANSIT_L_ARRIVE 4
#define ATLAS_TRANSIT_L_TRIP 5
#define ATLAS_TRANSIT_L_ROUTE 6
#define ATLAS_TRANSIT_L_DAY 7
#define ATLAS_TRANSIT_L_BOARD 8
#define ATLAS_TRANSIT_L_ALIGHT 9
#define ATLAS_TRANSIT_L_WALK 0
#define ATLAS_TRANSIT_L_RIDE 1
#define ATLAS_TRANSIT_ORIGIN (-1)
#define ATLAS_TRANSIT_DESTINATION (-2)

#ifdef __cplusplus
}
#endif

#endif
