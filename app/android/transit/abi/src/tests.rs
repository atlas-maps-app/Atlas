//! The interface held to the planner behind it, on the host: every call here is made as C makes it, through the
//! `extern "C"` functions with pointers and lengths. (tests/host.c makes them from C itself, against the header and
//! the static library: ../check.sh.)
//!
//! - The header and the library name the same numbers.
//! - A timetable says through the interface what the planner's own reader says of the file.
//! - An answer crosses whole: thousands of queries at the edge of every field (the planner's fuzzing driver makes
//!   them), written as numbers the way an app would, give through the interface what the planner gives directly,
//!   journey for journey and leg for leg.
//! - A query that cannot be read is refused, and never planned without the part that was not understood.
//! - Null pointers, short buffers, files that are no timetable and files a little wrong do no harm.

use super::*;
use atlas_transit::fuzz::{self, Rng};
use atlas_transit::plan::{riding_most, FOUND_BYTES, LEAVING_BYTES, MAX_COULD, MAX_FOUND, MOMENT_BYTES, NAMED_BYTES, REMEMBERED, RIDING_BYTES};
use atlas_transit::{Journey, Leg};
use std::mem::size_of;
use std::ptr::{null, null_mut};

fn bytes(name: &str) -> Vec<u8> {
    std::fs::read(format!("{}/../planner/tests/data/{name}", env!("CARGO_MANIFEST_DIR"))).unwrap()
}

/// A timetable opened through the interface, closed when it goes.
struct Open(*mut AtlasTransit);

impl Open {
    fn of(b: &[u8]) -> Open {
        Open::within(b, 0)
    }
    /// Opened within so many bytes for its index, a plan's lists and a plan's labels (0: the library's own bound).
    fn within(b: &[u8], memory_most: i32) -> Open {
        let mut why = -7;
        // SAFETY: the bytes outlive every Open made of them here, which the tests see to
        let t = unsafe { atlas_transit_open(b.as_ptr(), b.len(), memory_most, &mut why) };
        assert!(!t.is_null() && why == OPENED, "why {why}");
        Open(t)
    }
    fn number(&self, what: u32, id: u32, at: u32) -> i32 {
        // SAFETY: an open timetable
        unsafe { atlas_transit_number(self.0, what, id, at) }
    }
    fn text(&self, what: u32, id: u32, at: u32) -> &str {
        let mut len = usize::MAX;
        // SAFETY: an open timetable, and a number to write the length to
        let p = unsafe { atlas_transit_text(self.0, what, id, at, &mut len) };
        assert!(!p.is_null() && len != usize::MAX);
        // SAFETY: `len` bytes of the file, which stay while the timetable is open
        std::str::from_utf8(unsafe { std::slice::from_raw_parts(p, len) }).unwrap()
    }
    fn meta(&self, key: &str) -> &str {
        let mut len = usize::MAX;
        // SAFETY: an open timetable, the key's bytes, and a number to write the length to
        let p = unsafe { atlas_transit_meta(self.0, key.as_ptr(), key.len(), &mut len) };
        assert!(!p.is_null() && len != usize::MAX);
        // SAFETY: `len` bytes of the file
        std::str::from_utf8(unsafe { std::slice::from_raw_parts(p, len) }).unwrap()
    }
    /// A plan as an app makes one (`plan_on`), or why there is no answer.
    fn asked(&self, sent: &Sent) -> Result<Vec<i32>, i32> {
        plan_on(self.0, sent)
    }
    /// The same where an answer is due: the query is one that can be read, and no other call is at the timetable.
    fn plan(&self, sent: &Sent) -> Vec<i32> {
        self.asked(sent).unwrap_or_else(|why| panic!("the plan was refused: {why}"))
    }
    /// What this timetable's last plan was given: the labels it might hold and the steps it might take
    /// (`Planner::given`).
    fn given(&self) -> (usize, u64) {
        // SAFETY: an open timetable with no plan under way, as the one thread that uses it knows
        unsafe { (*self.0).planner.given() }
    }
}

impl Drop for Open {
    fn drop(&mut self) {
        // SAFETY: opened above, closed once
        unsafe { atlas_transit_close(self.0) }
    }
}

/// A plan as an app makes one: the room an answer to the query can take is asked for, memory of that room is made,
/// the numbers go in and the answer comes out into it. The answer's numbers; or, where the plan gave none, what it
/// gave instead. Every plan of these tests that is not after a refusal of its own comes through here, so each of
/// them holds that an answer has `A_HEAD` numbers at least and no more than the room that was asked for it.
fn plan_on(t: *mut AtlasTransit, sent: &Sent) -> Result<Vec<i32>, i32> {
    // SAFETY: the query's array with its length
    let room = unsafe { atlas_transit_answer_most(sent.query.as_ptr(), sent.query.len()) };
    let mut out: Vec<i32> = Vec::with_capacity(room);
    // SAFETY: an open timetable; four arrays with their lengths; memory for `room` numbers, this call's alone
    let n = unsafe { atlas_transit_plan(t, sent.query.as_ptr(), sent.query.len(), sent.from.as_ptr(), sent.from.len(), sent.to.as_ptr(), sent.to.len(), sent.wishes.as_ptr(), sent.wishes.len(), out.as_mut_ptr(), room) };
    if n < 0 {
        assert!([BUSY, UNREADABLE, NO_ROOM, NO_TIMETABLE].contains(&n), "a plan gave {n}");
        return Err(n);
    }
    assert!(n as usize >= A_HEAD && n as usize <= room, "an answer of {n} numbers, where {room} is the most");
    // SAFETY: the plan wrote that many numbers, by its own word
    unsafe { out.set_len(n as usize) };
    Ok(out)
}

/// A query as the numbers an app sends.
#[derive(Clone, Debug, Default)]
struct Sent {
    query: Vec<i32>,
    from: Vec<i32>,
    to: Vec<i32>,
    wishes: Vec<i32>,
}

/// What 32 bits with a sign hold of an amount: the planner clamps every one of them far below.
fn amount(v: u32) -> i32 {
    v.min(i32::MAX as u32) as i32
}

/// Writes a query as an app would. Nothing here is taken from src/lib.rs but the names of the numbers.
fn send(q: &Query) -> Sent {
    let mut s = Sent { query: vec![0; Q_LEN], ..Sent::default() };
    let place = |p: &Place, walks: &mut Vec<i32>| match p {
        Place::Stop(s) => [P_STOP, *s as i32, 0],
        Place::Station(s) => [P_STATION, *s as i32, 0],
        Place::Point { lat, lon } => [P_POINT, *lat, *lon],
        Place::Walks(v) => {
            walks.extend(v.iter().flat_map(|w| [w.0 as i32, amount(w.1)]));
            [P_WALKS, 0, 0]
        }
    };
    let from = place(&q.from, &mut s.from);
    let to = place(&q.to, &mut s.to);
    s.query[Q_FROM..Q_FROM + 3].copy_from_slice(&from);
    s.query[Q_TO..Q_TO + 3].copy_from_slice(&to);
    s.query[Q_DAY] = q.day;
    s.query[Q_TIME] = amount(q.time);
    s.query[Q_WINDOW] = amount(q.window);
    s.query[Q_ARRIVE_BY] = q.arrive_by as i32;
    s.query[Q_MAX_RIDES] = amount(q.max_rides);
    s.query[Q_REACH_M] = amount(q.reach_m);
    s.query[Q_WALK_MM_S] = amount(q.walk_mm_s);
    s.query[Q_CHANGE_S] = q.change_s.map_or(-1, amount);
    s.query[Q_RULES] = q.rules as i32;
    s.query[Q_WEIGH] = q.weigh as i32;
    s.query[Q_OPTIONS] = amount(q.limits.options);
    s.query[Q_DEPARTURES] = amount(q.limits.departures);
    s.query[Q_HORIZON] = amount(q.limits.horizon);
    s.query[Q_WHOLE] = !q.limits.patient as i32;
    s.query[Q_BAG] = amount(q.limits.bag);
    s.query[Q_LABELS] = amount(q.limits.labels);
    assert_eq!(q.limits.steps % 1000, 0);
    s.query[Q_STEPS_K] = (q.limits.steps / 1000) as i32;
    for w in q.wishes.iter() {
        let (how, seconds) = match w.how {
            How::Never => (H_NEVER, 0),
            How::Avoid(s) => (H_AVOID, amount(s)),
            How::Prefer(s) => (H_PREFER, amount(s)),
        };
        let (what, more): (i32, Vec<i32>) = match &w.what {
            What::Stop { stop, through } => (W_STOP, vec![*stop as i32, *through as i32]),
            What::Station { station, through } => (W_STATION, vec![*station as i32, *through as i32]),
            What::Line(l) => (W_LINE, vec![*l as i32]),
            What::Operator(o) => (W_OPERATOR, vec![*o as i32]),
            What::Mode(m) => (W_MODE, vec![route_type(*m)]),
            What::Trip(t) => (W_TRIP, vec![*t as i32]),
            What::NoWheelchair => (W_NO_WHEELCHAIR, vec![]),
            What::WheelchairUnknown => (W_WHEELCHAIR_UNKNOWN, vec![]),
            What::NoBicycles => (W_NO_BICYCLES, vec![]),
            What::BicyclesUnknown => (W_BICYCLES_UNKNOWN, vec![]),
            What::Area { area: Area::Circle { lat, lon, radius_m }, through } => (W_CIRCLE, vec![*through as i32, *lat, *lon, amount(*radius_m)]),
            What::Area { area: Area::Box { south, west, north, east }, through } => (W_BOX, vec![*through as i32, *south, *west, *north, *east]),
            What::Area { area: Area::Outline(corners), through } => (W_OUTLINE, [*through as i32].into_iter().chain(corners.iter().flat_map(|c| [c.0, c.1])).collect()),
            What::Kind(name) => (W_KIND, name.bytes().map(|b| b as i32).collect()),
        };
        s.wishes.extend([what, how, seconds, more.len() as i32]);
        s.wishes.extend(more);
    }
    s
}

/// A fuzzed query as the interface reads one. The generator draws moments and windows past their most: the planner
/// holds those to the bound, and the interface refuses them, since the answer would be to another question
/// (`a_query_that_cannot_be_read_is_refused`, `an_answer_crosses_whole`). Here they are folded to inside their
/// bounds, so that every other number stays as wild as it was drawn and the query is planned.
fn in_bounds(mut q: Query) -> Query {
    (q.time, q.window) = (q.time % (MAX_QUERY_TIME + 1), q.window % (MAX_WINDOW + 1));
    q
}

/// A GTFS route_type of each kind of vehicle.
fn route_type(m: Mode) -> i32 {
    let t = match m {
        Mode::Tram => 0,
        Mode::Metro => 1,
        Mode::Rail => 2,
        Mode::Bus => 3,
        Mode::Ferry => 4,
        Mode::CableTram => 5,
        Mode::Aerial => 6,
        Mode::Funicular => 7,
        Mode::Trolleybus => 11,
        Mode::Monorail => 12,
        Mode::Coach => 200,
        Mode::Air => 1100,
        Mode::Taxi => 1500,
        Mode::Other => 9999,
    };
    assert_eq!(Mode::of(t as u32), m);
    t
}

/// Reads an answer's numbers as an app would: the journeys, and the head's other numbers.
fn received(v: &[i32]) -> (Vec<Journey>, [i32; A_HEAD]) {
    let head: [i32; A_HEAD] = v[..A_HEAD].try_into().unwrap();
    let mut at = A_HEAD;
    let mut journeys = Vec::new();
    for _ in 0..head[A_JOURNEYS] {
        let j = &v[at..at + J_HEAD];
        at += J_HEAD;
        let mut legs = Vec::new();
        for _ in 0..j[J_LEGS] {
            let l = &v[at..at + L_LEN];
            at += L_LEN;
            let spot = |s: i32| match s {
                ORIGIN => Spot::Origin,
                DESTINATION => Spot::Destination,
                s => Spot::Stop(s as u32),
            };
            legs.push(match l[L_KIND] {
                L_WALK => {
                    assert_eq!([l[L_TRIP], l[L_ROUTE], l[L_DAY], l[L_BOARD], l[L_ALIGHT]], [NONE, NONE, 0, NONE, NONE]);
                    Leg::Walk { from: spot(l[L_FROM]), to: spot(l[L_TO]), depart: l[L_DEPART], arrive: l[L_ARRIVE] }
                }
                L_RIDE => Leg::Ride { trip: l[L_TRIP] as u32, route: l[L_ROUTE] as u32, day: l[L_DAY], board: l[L_BOARD] as u32, alight: l[L_ALIGHT] as u32, from: l[L_FROM] as u32, to: l[L_TO] as u32, depart: l[L_DEPART], arrive: l[L_ARRIVE] },
                k => panic!("a leg of kind {k}"),
            });
        }
        journeys.push(Journey { depart: j[J_DEPART], arrive: j[J_ARRIVE], rides: j[J_RIDES] as u32, penalty: j[J_PENALTY] as u32, walking: j[J_WALKING] as u32, legs });
    }
    assert_eq!(at, v.len(), "an answer is its head and its journeys, and no number more");
    (journeys, head)
}

fn hm(h: u32, m: u32) -> u32 {
    h * 3600 + m * 60
}

/// Every `#define ATLAS_TRANSIT_<name> <number>` of the header is a number of the library by that name, with that
/// value, and the library has none the header lacks.
#[test]
fn the_header_names_the_same_numbers() {
    let header = include_str!("../include/atlas_transit.h");
    let mut seen = Vec::new();
    for line in header.lines() {
        let Some(rest) = line.strip_prefix("#define ATLAS_TRANSIT_") else { continue };
        let mut words = rest.split_whitespace();
        let (Some(name), Some(first)) = (words.next(), words.next()) else { continue };
        if name == "H" {
            continue; // the include guard
        }
        // a number, in brackets where it is negative; the least of all as C must write it
        let value: i64 = if name == "NO_DAY" {
            assert!(rest.contains("(-2147483647 - 1)"), "{line}");
            i32::MIN as i64
        } else {
            first.trim_matches(|c| c == '(' || c == ')').parse().unwrap_or_else(|_| panic!("{line}"))
        };
        let Some(own) = NAMES.iter().find(|n| n.0 == name) else { panic!("the header has ATLAS_TRANSIT_{name}, the library has no such number") };
        assert_eq!(own.1, value, "ATLAS_TRANSIT_{name}");
        assert!(!seen.contains(&name), "ATLAS_TRANSIT_{name} twice");
        seen.push(name);
    }
    for (name, _) in NAMES {
        assert!(seen.contains(name), "the library has {name}, the header has no ATLAS_TRANSIT_{name}");
    }
    assert_eq!(atlas_transit_abi(), ABI);
    // what the header says in words, where the words were wrong or missing once: the kinds of stop a file has, how
    // "no such stop" is told where -1 is a place on the map, that the library is built for 64 bits alone, and
    // what holds between threads
    let said = header.split_whitespace().filter(|word| *word != "*").collect::<Vec<_>>().join(" ");
    for words in ["3 a generic node, 4 a boarding area", "-1 is a latitude and a longitude like any other", "built for 64-bit targets alone", "after every other call on that timetable has returned", "a second atlas_transit_plan on that timetable is refused (ATLAS_TRANSIT_BUSY), and so is atlas_transit_trim (the same: the memory is in use)", "no thread is given the answer to another thread's question", "none of them is \"nothing found\"", "the first of these that holds: ATLAS_TRANSIT_NO_TIMETABLE, _UNREADABLE, _NO_ROOM, _BUSY"] {
        assert!(said.contains(words), "the header no longer says: {words}");
    }
    // what the planner takes where a number is left out, and what the labels cost at their cap and at the most:
    // the header's own figures, worked out here from the planner's
    let own = Query::new(Place::Stop(0), Place::Stop(0), 0, 0);
    let mb = |labels: u32| labels as usize * LABEL_BYTES / 1_000_000;
    let thousands = |n: usize| if n < 1000 { n.to_string() } else { format!("{},{:03}", n / 1000, n % 1000) };
    let mut at_most = [0i32; Q_LEN];
    (at_most[Q_OPTIONS], at_most[Q_MAX_RIDES]) = (MAX_OPTIONS as i32, MAX_RIDES as i32);
    for words in [
        format!("0 asks for the one moment ({})", own.window),
        format!("the most rides a journey may have ({})", own.max_rides),
        format!("in metres by the straight line ({})", own.reach_m),
        format!("walking speed in mm/s ({})", own.walk_mm_s),
        format!("journeys returned ({})", own.limits.options),
        format!("moments searched ({})", own.limits.departures),
        format!("a journey may be under way, in seconds ({})", own.limits.horizon),
        format!("with one count of rides ({})", own.limits.bag),
        format!("the labels a plan may hold at once ({})", own.limits.labels),
        format!("in thousands ({})", own.limits.steps / 1000),
        format!("{} MB at the planner's own 2,000,000, {} MB at ATLAS_TRANSIT_MAX_LABELS", mb(own.limits.labels), mb(MAX_LABELS)),
        // (the stops' cells: 16 bytes a stop for each ride and one more, for the stops the header names)
        format!(
            "for the 65,221 stops of the Netherlands {:.1} MB at the planner's own {} rides and {:.1} MB at ATLAS_TRANSIT_MAX_RIDES",
            (65_221 * CELL_BYTES * (own.max_rides as usize + 1)) as f64 / 1e6,
            own.max_rides,
            (65_221 * CELL_BYTES * (MAX_RIDES as usize + 1)) as f64 / 1e6
        ),
        // (and the search's other lists: 18 bytes a stop, 8 a route, 4 a pattern, for the counts the header names)
        format!("Beside them 18 bytes a stop, 8 a route and 4 a pattern: {:.1} MB for its 17,099 routes and 15,501 patterns", (65_221 * 18 + 17_099 * 8 + 15_501 * 4) as f64 / 1e6),
        format!("Together, at the most rides, {:.1} MB", (65_221 * (CELL_BYTES * (MAX_RIDES as usize + 1) + 18) + 17_099 * 8 + 15_501 * 4) as f64 / 1e6),
        format!("(see \"What they cost\" below: {:.1} MB for the Netherlands)", (65_221 * (CELL_BYTES * (MAX_RIDES as usize + 1) + 18) + 17_099 * 8 + 15_501 * 4) as f64 / 1e6),
        "measured once (November 2026, on the Netherlands' timetable of 16 November, 28 days) and no test holds them".to_string(),
        // (the room an answer may take: with the query's options and rides left out, and at the most of both)
        format!("{} numbers with both left out, {} at ATLAS_TRANSIT_MAX_OPTIONS and ATLAS_TRANSIT_MAX_RIDES", thousands(most(&[])), thousands(most(&at_most))),
        format!("atlas_transit_answer_most says, asked for once ({:.1} MB at the most)", (most(&at_most) * 4) as f64 / 1e6),
        // (what a plan holds beside its search, for the counts the header names: the wishes' lists were every one
        // made, 4 bytes a trip, a route, a line and twice a stop, and a bit a trip, a line and twice a stop, each
        // bit list in words of 64; a point's stops; 4,096 journeys of four legs; a wish as it is read)
        format!(
            "{:.1} MB for the Netherlands were all of them made, {:.1} MB of it for its 591,858 trips",
            (4 * (591_858 + 17_099 + 2_507 + 2 * 65_221) + 8 * (591_858usize.div_ceil(64) + 2_507usize.div_ceil(64) + 2 * 65_221usize.div_ceil(64))) as f64 / 1e6,
            (4 * 591_858) as f64 / 1e6
        ),
        format!("({:.1} MB a place had it every stop of the Netherlands in reach", (65_221 * 8) as f64 / 1e6),
        format!(
            "{} bytes a journey and {} a leg. A search holds {} found at the most ({:.1} MB were they of four legs each)",
            size_of::<Journey>(),
            size_of::<Leg>(),
            thousands(MAX_FOUND),
            (MAX_FOUND * (size_of::<Journey>() + 4 * size_of::<Leg>())) as f64 / 1e6
        ),
        // (what a search found and keeps from plan to plan, the trips it rides along a route and what an arrival's
        // rules have named: each by the planner's own size and cap)
        format!("is {FOUND_BYTES} bytes a journey's end: {} at the most ({} KB; a search that finds more is cut short, ATLAS_TRANSIT_CUT_OPTIONS)", thousands(MAX_FOUND), (MAX_FOUND * FOUND_BYTES + 500) / 1000),
        format!(
            "are {RIDING_BYTES} bytes each, one more than _Q_BAG at the most ({} where that is 1, as it is without wishes that cost), with {MAX_COULD} beside them that ride no further",
            riding_most(1)
        ),
        format!("is {NAMED_BYTES} bytes each, {} at the most. All of these keep their room", thousands(REMEMBERED)),
        // (the moments a journey can begin at: a boarding listed, the moment beside it where a later leaving is
        // looked for, and the list at the most stops a place may stand for)
        format!("is listed: {LEAVING_BYTES} bytes each, and {MOMENT_BYTES} more for each where a later leaving is looked for"),
        format!("the {} stops a place may stand for list some 460,000 for a day, {:.1} MB", thousands(MAX_ENDS), (460_000 * LEAVING_BYTES) as f64 / 1e6),
        format!("_Q_STEPS_K bounds the list and nothing else does: {LEAVING_BYTES} bytes a step"),
        format!("and {} bytes a wish beside", size_of::<Wish>()),
        // (and the stops still open in the count from a journey's end, 8 bytes each)
        format!("({:.1} MB for the Netherlands' 274,474 stops along routes and 263,264 walks", ((274_474 + 263_264) * 8) as f64 / 1e6),
        "a place stood for more than ATLAS_TRANSIT_MAX_ENDS stops".to_string(),
        "the planner's own 100,000,000 is seconds".to_string(),
    ] {
        assert!(said.contains(&words), "the header no longer says: {words}");
    }
    assert_eq!((own.limits.labels, own.limits.steps), (2_000_000, 100_000_000));
    // ("one more than _Q_BAG" is so from a bag of two on, and the least bag, one, rides three)
    assert!((2..=MAX_BAG as usize).all(|bag| riding_most(bag) == bag + 1) && riding_most(1) == 3);
    // (those bytes a stop, a route and a pattern are what the planner counts for a file: on Utrecht's day)
    let b = bytes("utrecht-20261117.tt");
    let tt = Timetable::open(&b).unwrap();
    let (stops, routes, patterns) = (tt.stops() as u64, tt.routes() as u64, tt.patterns() as u64);
    assert_eq!(Planner::work_bytes(&tt), stops * (CELL_BYTES as u64 * (MAX_RIDES as u64 + 1) + 18) + routes * 8 + patterns * 4);
    // and each function the library gives is declared there
    for function in ["abi", "open", "close", "number", "text", "meta", "answer_most", "plan", "stop", "trim"] {
        assert!(header.contains(&format!("atlas_transit_{function}(")), "{function}");
    }
    // (and the one it gave before the third version of the interface is not: a plan's answer is read by no call)
    assert!(!header.contains("atlas_transit_answer("));
}

/// Through the interface a timetable says of every stop, line, operator, route and trip what the planner's own
/// reader says, and nothing of what it has not.
#[test]
fn a_timetable_says_what_is_in_it() {
    for name in ["edges.tt", "tiny.tt", "autumn.tt", "utrecht-20261117.tt"] {
        let b = bytes(name);
        let tt = Timetable::open(&b).unwrap();
        let t = Open::of(&b);
        let n = |v: u32| if v == atlas_transit::NONE { NONE } else { v as i32 };
        let counts = [N_FIRST_DAY, N_DAYS, N_STOPS, N_LINES, N_OPERATORS, N_ROUTES, N_TRIPS, N_CHANGE_SECONDS].map(|w| t.number(w, 0, 0));
        assert_eq!(counts, [tt.first_day(), tt.days(), tt.stops(), tt.lines(), tt.operators(), tt.routes(), tt.trips(), tt.change_seconds()].map(n), "{name}");
        // a date is its day and back; no date is no day
        for day in [-400, -1, 0, 1, tt.days() as i32, 500] {
            let date = t.number(N_DATE_OF, day as u32, 0);
            assert_eq!(date as u32, tt.date_of(day));
            assert_eq!(t.number(N_DAY_OF, date as u32, 0), day);
        }
        assert_eq!(t.number(N_DAY_OF, tt.first_day(), 0), 0);
        assert_eq!([20270230, 0, 99999999, u32::MAX].map(|d| t.number(N_DAY_OF, d, 0)), [NO_DAY; 4]);
        for s in 0..tt.stops() {
            let stop = tt.stop(s);
            let got = [N_STOP_LAT, N_STOP_LON, N_STOP_STATION, N_STOP_KIND, N_STOP_WHEELCHAIR, N_STOP_PLACE].map(|w| t.number(w, s, 0));
            assert_eq!(got, [stop.lat, stop.lon, n(stop.parent), stop.kind as i32, stop.wheelchair as i32, stop.place as i32]);
            for (what, which) in [(T_STOP_ID, StopText::Id), (T_STOP_CODE, StopText::Code), (T_STOP_NAME, StopText::Name), (T_STOP_PLATFORM, StopText::Platform), (T_STOP_ZONE, StopText::Zone), (T_STOP_TIMEZONE, StopText::Timezone), (T_STOP_DESCRIPTION, StopText::Description), (T_STOP_IFOPT, StopText::Ifopt)] {
                assert_eq!(t.text(what, s, 0), tt.stop_text(s, which));
            }
        }
        for l in 0..tt.lines() {
            let colours = tt.line_colours(l);
            let got = [N_LINE_OPERATOR, N_LINE_TYPE, N_LINE_COLOUR, N_LINE_TEXT_COLOUR].map(|w| t.number(w, l, 0));
            assert_eq!(got, [n(tt.line_operator(l)), n(tt.line_type(l)), colours.0.map_or(NONE, |c| c as i32), colours.1.map_or(NONE, |c| c as i32)]);
            for (what, which) in [(T_LINE_ID, LineText::Id), (T_LINE_SHORT, LineText::Short), (T_LINE_LONG, LineText::Long), (T_LINE_DESCRIPTION, LineText::Description), (T_LINE_URL, LineText::Url)] {
                assert_eq!(t.text(what, l, 0), tt.line_text(l, which));
            }
        }
        for o in 0..tt.operators() {
            for (what, which) in [(T_OPERATOR_ID, OperatorText::Id), (T_OPERATOR_NAME, OperatorText::Name), (T_OPERATOR_URL, OperatorText::Url), (T_OPERATOR_TIMEZONE, OperatorText::Timezone), (T_OPERATOR_PHONE, OperatorText::Phone), (T_OPERATOR_LANGUAGE, OperatorText::Language)] {
                assert_eq!(t.text(what, o, 0), tt.operator_text(o, which));
            }
        }
        let mut headsigns = 0;
        for r in 0..tt.routes() {
            let route = tt.route(r);
            assert_eq!([N_ROUTE_LINE, N_ROUTE_STOPS, N_ROUTE_DIRECTION].map(|w| t.number(w, r, 0)), [n(route.line), n(route.stops), n(tt.pattern_direction(route.pattern))]);
            for at in 0..route.stops {
                assert_eq!(t.number(N_ROUTE_STOP, r, at), tt.pattern_stop(route.first_stop + at).stop as i32);
                let from_there = tt.pattern_stop_headsign(route.first_stop + at);
                assert_eq!(t.text(T_ROUTE_HEADSIGN, r, at), if from_there.is_empty() { tt.pattern_headsign(route.pattern) } else { from_there });
                headsigns += !t.text(T_ROUTE_HEADSIGN, r, at).is_empty() as u32;
            }
            // past its last stop a route has no stop, and shows what it shows as a whole
            assert_eq!(t.number(N_ROUTE_STOP, r, route.stops), NONE);
            assert_eq!(t.text(T_ROUTE_HEADSIGN, r, route.stops), tt.pattern_headsign(route.pattern));
            for trip in route.first_trip..route.first_trip + route.trips {
                let own = tt.trip(trip);
                assert_eq!([N_TRIP_ROUTE, N_TRIP_WHEELCHAIR, N_TRIP_BICYCLES].map(|w| t.number(w, trip, 0)), [r as i32, own.wheelchair as i32, own.bicycles as i32]);
                for at in [0, route.stops / 2, route.stops - 1] {
                    let times = tt.time(tt.trip_times(trip), at);
                    assert_eq!((t.number(N_TRIP_ARRIVES, trip, at), t.number(N_TRIP_LEAVES, trip, at)), (times.0 as i32, times.1 as i32));
                }
                assert_eq!(t.number(N_TRIP_LEAVES, trip, route.stops), NONE);
                for (what, which) in [(T_TRIP_ID, TripText::Id), (T_TRIP_REALTIME, TripText::Realtime), (T_TRIP_NUMBER, TripText::Number), (T_TRIP_KIND, TripText::Kind), (T_TRIP_BLOCK, TripText::Block)] {
                    assert_eq!(t.text(what, trip, 0), tt.trip_text(trip, which));
                }
            }
        }
        assert!(headsigns > 0, "{name}");
        // the file's lines about itself
        for (key, value) in tt.meta_lines() {
            assert_eq!(t.meta(key), tt.meta(key).unwrap(), "{key}");
            assert!(!value.is_empty() || t.meta(key).is_empty());
        }
        assert_eq!(t.meta("first_day").parse::<u32>().unwrap(), tt.first_day());
        assert_eq!((t.meta("no such line"), t.meta("")), ("", ""));
        // one past the last of each names nothing, and so does a number that asks for nothing known
        for (count, numbers, texts) in [
            (tt.stops(), N_STOP_LAT..=N_STOP_PLACE, T_STOP_ID..=T_STOP_IFOPT),
            (tt.lines(), N_LINE_OPERATOR..=N_LINE_TEXT_COLOUR, T_LINE_ID..=T_LINE_URL),
            (tt.operators(), 1..=0, T_OPERATOR_ID..=T_OPERATOR_LANGUAGE),
            (tt.routes(), N_ROUTE_LINE..=N_ROUTE_DIRECTION, T_ROUTE_HEADSIGN..=T_ROUTE_HEADSIGN),
            (tt.trips(), N_TRIP_ROUTE..=N_TRIP_LEAVES, T_TRIP_ID..=T_TRIP_BLOCK),
        ] {
            for id in [count, count + 1, i32::MAX as u32, u32::MAX] {
                for what in numbers.clone() {
                    assert_eq!(t.number(what, id, 0), NONE, "{name}: number {what} of {id}");
                }
                for what in texts.clone() {
                    assert_eq!(t.text(what, id, 0), "", "{name}: text {what} of {id}");
                }
            }
        }
        for what in [10, 15, 22, 31, 36, 47, 52, 63, 69, 1000, u32::MAX] {
            assert_eq!(t.number(what, 0, 0), NONE, "number {what}");
        }
        for what in [8, 15, 21, 31, 38, 47, 53, 63, 65, 1000, u32::MAX] {
            assert_eq!(t.text(what, 0, 0), "", "text {what}");
        }
    }
}

/// The hand-written feed's answers, asked as an app asks and read as an app reads (../planner/tests/edges.rs has
/// the islands): Wacht's one way, 08:00 to 08:30 with the bus that waits; Lijn with the bus that waits avoided,
/// weighed and not; arriving by; a window; a list of walks; and the names of what is ridden.
#[test]
fn the_paper_answers_come_through() {
    let b = bytes("edges.tt");
    let tt = Timetable::open(&b).unwrap();
    let t = Open::of(&b);
    let stop = |id: &str| (0..tt.stops()).find(|s| tt.stop_text(*s, StopText::Id) == id).unwrap() as i32;
    let trip = |id: &str| (0..tt.trips()).find(|x| tt.trip_text(*x, TripText::Id) == id).unwrap() as i32;
    // a journey as its times, its cost, and the ids of its trips, each read through the interface
    let said = |v: &[i32]| -> Vec<(u32, u32, i32, String)> {
        let (journeys, _) = received(v);
        journeys.iter().map(|j| (j.depart as u32, j.arrive as u32, j.penalty as i32, j.legs.iter().filter_map(|l| if let Leg::Ride { trip, .. } = l { Some(t.text(T_TRIP_ID, *trip, 0)) } else { None }).collect::<Vec<_>>().join(" "))).collect()
    };
    // the eight numbers a query needs, and nothing else: everything more is the planner's own
    let least = |from: &str, to: &str, time: u32| Sent { query: vec![P_STOP, stop(from), 0, P_STOP, stop(to), 0, 0, time as i32], ..Sent::default() };
    let waits = (hm(8, 0), hm(8, 30), 0, "W1a W2a".to_string());
    let v = t.plan(&least("WA", "WZ", hm(7, 55)));
    assert_eq!(said(&v), [waits.clone()]);
    assert_eq!((v[A_JOURNEYS], v[A_CUT_SHORT]), (1, 0));
    // its legs: a ride to B, the walk that is none (the bus waits at another stop), a ride from C
    let (journeys, head) = received(&v);
    assert!(head[A_SEARCHES] >= 1 && head[A_STEPS_K] >= 1 && head[A_HORIZON] > 0 && head[A_SPARE] == 0 && A_SPARE == A_HEAD - 1, "{head:?}");
    let kinds: Vec<(i32, i32)> = journeys[0].legs.iter().map(|l| match l { Leg::Walk { .. } => (L_WALK, -1), Leg::Ride { from, .. } => (L_RIDE, *from as i32) }).collect();
    assert_eq!(kinds, [(L_RIDE, stop("WA")), (L_WALK, -1), (L_RIDE, stop("WC"))]);
    assert_eq!((journeys[0].rides, journeys[0].penalty), (2, 0));
    // the same with every number written out as the planner's own, negative: the same answer
    let mut whole = least("WA", "WZ", hm(7, 55));
    whole.query.resize(Q_LEN, -1);
    assert_eq!(said(&t.plan(&whole)), [waits.clone()]);
    // arriving by 08:30, and by a minute sooner
    let mut by = least("WA", "WZ", hm(8, 30));
    by.query.resize(Q_ARRIVE_BY + 1, -1);
    by.query[Q_ARRIVE_BY] = 1;
    assert_eq!(said(&t.plan(&by)), [waits.clone()]);
    by.query[Q_TIME] -= 60;
    assert_eq!(said(&t.plan(&by)), []);
    // Laat over a window of two hours: the two direct buses and the last way that evening
    let mut window = least("LA", "LZ", hm(22, 0));
    window.query.push(7200);
    assert_eq!(said(&t.plan(&window)), [(hm(22, 10), hm(22, 30), 0, "L1a".to_string()), (hm(22, 40), hm(23, 0), 0, "L1b".to_string()), (hm(23, 40), hm(25, 25), 0, "L2a L3a".to_string())]);
    // Lijn with the 08:11 that waits avoided by 40 minutes: weighed, both; by 20 minutes, the first alone; and
    // closed, the next
    let (first, next) = (|cost: i32| (hm(8, 0), hm(8, 25), cost, "N1a N2a".to_string()), (hm(8, 20), hm(8, 55), 0, "N1b N2b".to_string()));
    let mut wished = least("NA", "NZ", hm(7, 55));
    wished.wishes = vec![W_TRIP, H_AVOID, 2400, 1, trip("N2a")];
    assert_eq!(said(&t.plan(&wished)), [first(2400), next.clone()]);
    wished.wishes[2] = 1200;
    assert_eq!(said(&t.plan(&wished)), [first(1200)]);
    wished.query.resize(Q_WEIGH + 1, -1);
    wished.query[Q_WEIGH] = 0;
    assert_eq!(said(&t.plan(&wished)), [first(1200), next.clone()]);
    wished.wishes = vec![W_TRIP, H_NEVER, 0, 1, trip("N2a")];
    assert_eq!(said(&t.plan(&wished)), [next.clone()]);
    // and one option of the two, weighed: the one that is in first with its cost added, and the answer says it is
    // cut short
    wished.wishes = vec![W_TRIP, H_AVOID, 2400, 1, trip("N2a")];
    wished.query[Q_WEIGH] = 1;
    wished.query.resize(Q_OPTIONS + 1, -1);
    wished.query[Q_OPTIONS] = 1;
    let v = t.plan(&wished);
    assert_eq!((said(&v), v[A_CUT_SHORT]), (vec![next.clone()], CUT_OPTIONS));
    // from whoever knows the streets: ten minutes on foot to Wacht's A, five from its Z
    let walks = Sent { query: vec![P_WALKS, 0, 0, P_WALKS, 0, 0, 0, hm(7, 45) as i32], from: vec![stop("WA"), 600], to: vec![stop("WZ"), 300], ..Sent::default() };
    let v = t.plan(&walks);
    assert_eq!(said(&v), [(hm(7, 50), hm(8, 35), 0, "W1a W2a".to_string())]);
    let (journeys, _) = received(&v);
    // (on foot: those ten and five minutes, and the two between the stop the first bus is in at and the stop the
    // second waits at)
    assert_eq!(journeys[0].walking, 600 + 120 + 300);
    assert!(matches!(journeys[0].legs.first(), Some(Leg::Walk { from: Spot::Origin, .. })) && matches!(journeys[0].legs.last(), Some(Leg::Walk { to: Spot::Destination, .. })));
    // between two points near enough, the walk all the way is an option (Lopen: 26 minutes)
    let (a, z) = (tt.stop(stop("PA") as u32), tt.stop(stop("PZ") as u32));
    let points = Sent { query: vec![P_POINT, a.lat, a.lon, P_POINT, z.lat, z.lon, 0, hm(8, 0) as i32], ..Sent::default() };
    let (journeys, _) = received(&t.plan(&points));
    assert!(journeys.iter().any(|j| j.rides == 0 && j.arrive - j.depart == 26 * 60 && j.legs.len() == 1), "{journeys:?}");
    // what is shown of a ride: the line's name, the headsign, the stop's name
    let (journeys, _) = received(&t.plan(&least("WA", "WZ", hm(7, 55))));
    let Leg::Ride { trip, route, board, from, .. } = journeys[0].legs[0] else { panic!() };
    let line = t.number(N_ROUTE_LINE, route, 0) as u32;
    assert_eq!(t.number(N_TRIP_ROUTE, trip, 0), route as i32);
    assert_eq!(t.text(T_LINE_ID, line, 0), tt.line_text(tt.route(route).line, LineText::Id));
    assert_eq!(t.text(T_STOP_NAME, from, 0), "Wacht A");
    assert_eq!(t.number(N_TRIP_LEAVES, trip, board), hm(8, 0) as i32);
    assert_eq!(t.number(N_ROUTE_STOP, route, board), from as i32);
}

/// An answer crosses whole. Queries at the edge of every field, written as numbers and planned through the
/// interface, give what the planner gives when it is asked directly: every journey, every leg, whether it was cut
/// short, whether its days pass the file's, and what the search did. Both planners are asked the same questions in
/// the same order. And each answer has room in what was asked for it (`plan_on`), by what the room is worked out
/// from: no more journeys than the options the planner holds the query to, no journey of more rides than it may
/// have, and none of more legs than its rides, a walk between two of them and a walk at either end.
///
/// A moment or a window past its most is where the two part: the planner holds it to the bound, the interface
/// gives no answer and says the query cannot be read. Each such query is held to that, and then asked with the
/// two numbers folded to inside their bounds.
#[test]
fn an_answer_crosses_whole() {
    let mut seen = [0usize; 6];
    let (mut refused, mut days) = (0usize, [0usize; 2]);
    let mut full = [0usize; 3];
    let mut caps = [0usize; Answer::CAPS.len()];
    for (name, queries) in [("edges.tt", 60_000), ("tiny.tt", 30_000), ("autumn.tt", 30_000), ("utrecht-20261117.tt", 1500)] {
        let b = bytes(name);
        let tt = Timetable::open(&b).unwrap();
        let mut planner = Planner::new(tt).unwrap();
        let t = Open::of(&b);
        let mut rng = Rng(0x5EED_0000_0000_0001 ^ queries as u64);
        for i in 0..queries {
            let mut q = fuzz::query(&tt, &mut rng);
            if i % 2 == 1 {
                // every other one between two stops on the file's first day, in the daytime, so that many have
                // journeys (the hand-written feeds are islands, each with a letter its stops' ids begin with:
                // two stops of one island); its wishes, its limits and the rest stay as wild as they were
                let from = rng.below(tt.stops() as u64) as u32;
                let letter = |s: u32| tt.stop_text(s, StopText::Id).chars().next();
                let near: Vec<u32> = if name.starts_with("utrecht") { (0..tt.stops()).collect() } else { (0..tt.stops()).filter(|s| letter(*s) == letter(from)).collect() };
                let to = near[rng.below(near.len() as u64) as usize];
                (q.from, q.to, q.day, q.time) = (Place::Stop(from), Place::Stop(to), 0, 6 * 3600 + rng.below(16 * 3600) as u32);
                (q.max_rides, q.window) = (8, [0, 0, 1800][rng.below(3) as usize]);
            }
            if q.time > MAX_QUERY_TIME || q.window > MAX_WINDOW {
                assert_eq!(t.asked(&send(&q)).err(), Some(UNREADABLE), "{name}, query {i}: {q:?}");
                refused += 1;
                q = in_bounds(q);
            }
            let sent = send(&q);
            let own = planner.plan(&q);
            let v = t.plan(&sent);
            assert!(v.len() >= A_HEAD, "{name}, query {i}: refused: {q:?}");
            let (journeys, head) = received(&v);
            assert_eq!(journeys, own.journeys, "{name}, query {i}: {q:?}");
            assert_eq!(head, head_of(&own), "{name}, query {i}: {q:?}");
            let (most_journeys, most_legs) = Answer::most(q.limits.options, q.max_rides);
            assert!(own.journeys.len() <= most_journeys, "{name}, query {i}: {} journeys: {q:?}", own.journeys.len());
            for j in own.journeys.iter() {
                let rides = j.legs.iter().filter(|l| matches!(l, Leg::Ride { .. })).count();
                assert!(rides == j.rides as usize && j.legs.len() <= 2 * rides.max(1) + 1 && 2 * rides.max(1) + 1 <= most_legs, "{name}, query {i}: {j:?}: {q:?}");
                full[1] += (j.legs.len() == most_legs) as usize;
            }
            full[0] += (own.journeys.len() == most_journeys) as usize;
            full[2] += (v.len() == most(&sent.query)) as usize;
            // (what the queries were: enough of each kind for the check to mean something)
            seen[0] += !own.journeys.is_empty() as usize;
            seen[1] += own.cut_short as usize;
            assert_eq!(own.cut_short || own.outside, v[A_CUT_SHORT] != 0);
            // (the days are a bit of their own beside the caps', with journeys and without)
            assert_eq!((own.outside, own.cut_short), (v[A_CUT_SHORT] & CUT_OUTSIDE != 0, v[A_CUT_SHORT] & !CUT_OUTSIDE != 0));
            days[own.journeys.is_empty() as usize] += own.outside as usize;
            for (cap, n) in Answer::CAPS.iter().zip(caps.iter_mut()) {
                *n += (v[A_CUT_SHORT] & cap.0 as i32 != 0) as usize;
            }
            seen[2] += !q.wishes.is_empty() as usize;
            seen[3] += matches!(q.from, Place::Walks(_)) as usize + matches!(q.to, Place::Walks(_)) as usize;
            seen[4] += own.journeys.iter().map(|j| j.legs.len()).sum::<usize>();
            seen[5] += q.wishes.iter().filter(|w| matches!(w.what, What::Area { .. } | What::Kind(_))).count();
        }
    }
    println!("{seen:?}: answers with journeys, cut short, with wishes, places that are walks, legs, wishes for an area or a kind");
    println!("{full:?}: answers with as many journeys as the query's options, journeys with as many legs as its rides allow, answers that fill their room");
    // (so the room is no more than is needed: some answers have every journey they may, some journeys every leg,
    // and some answers both, to the last number)
    assert!(full[0] >= 100 && full[1] >= 10 && full[2] >= 1, "{full:?}");
    assert!(seen[0] > 3000 && seen[1] > 300 && seen[2] > 50_000 && seen[3] > 10_000 && seen[4] > 6000 && seen[5] > 30_000, "{seen:?}");
    println!("{refused} queries refused for a moment or a window past its most; {days:?}: answers whose days pass the file's, with journeys and with none");
    assert!(refused > 5000 && days[0] > 500 && days[1] > 10_000, "{refused} {days:?}");
    // which cap an answer met crosses too, a bit each: the caps these queries meet, by how many answers
    println!("{:?}", Answer::CAPS.iter().zip(caps.iter()).map(|(cap, n)| (cap.1, *n)).collect::<Vec<_>>());
    assert!(caps.iter().filter(|n| **n > 0).count() >= 4, "{caps:?}");
}

/// An answer's first numbers, as the header says them, from the planner's own answer.
fn head_of(own: &Answer) -> [i32; A_HEAD] {
    [own.journeys.len() as i32, own.cut_by as i32 | if own.outside { CUT_OUTSIDE } else { 0 }, own.horizon as i32, own.searches as i32, own.labels as i32, own.steps.div_ceil(1000) as i32, own.later as i32, 0]
}

/// The labels a plan may hold and the steps it may take cross over their whole range, every number a caller can
/// send: the fuzzed queries above all carry the same two (the generator fixes them, so that it stays fast). One
/// question on Utrecht's day that needs some thousands of each, so that a cap below its need cuts it short and
/// says how far it came, and each number sent is held to the planner's own answer under that cap: the labels as
/// they are, the steps as a thousand times the number, worked out here in 64 bits. From the question's need on
/// every answer is the whole one, whatever the cap, so there the answers hold nothing: for every number sent, what
/// the plan was given (`Planner::given`, read from the search itself) is held to the header's words, the number
/// taken as the nearest between the least and the most, and the planner's own for a number below zero. That is
/// what holds the two upper bounds, which no answer shows. The numbers: all the small ones, every power of two and
/// the numbers beside it, those just past which a thousand times the number passes 32 bits once, twice and on
/// (4,294,968 first), each bound and the numbers beside it, the question's own need and the numbers beside it, the
/// largest, some below zero, and some hundreds drawn over all lengths.
#[test]
fn the_labels_and_the_steps_cross_over_their_whole_range() {
    let b = bytes("utrecht-20261117.tt");
    let tt = Timetable::open(&b).unwrap();
    let mut planner = Planner::new(tt).unwrap();
    // (within the most a caller can allow, two gigabytes: room for the most labels a query may ask. The library's
    // own bound leaves fewer, which is held at the end.)
    let t = Open::within(&b, i32::MAX);
    let mut q = a_long_question(&tt);
    // (an hour's window: 182 thousand steps and 7,422 labels when this was written)
    q.window = 3600;
    let need = planner.plan(&q);
    let (steps_k, labels) = (need.steps.div_ceil(1000) as i64, need.labels as i64);
    assert!(!need.cut_short && !need.journeys.is_empty(), "{:?}", head_of(&need));
    // (more than the least a caller may set, several times over, so that there are caps below its need to try;
    // and little enough that the test is quick)
    assert!((4 * MIN_STEPS_K as i64..400).contains(&steps_k) && (4 * MIN_LABELS as i64..100_000).contains(&labels), "{steps_k} thousand steps, {labels} labels");
    let mut rng = Rng(0x1ABE15);
    let mut numbers: Vec<i64> = (-2..=48).collect();
    numbers.extend([i32::MIN as i64, i32::MAX as i64 - 1, i32::MAX as i64]);
    for bound in [MIN_LABELS as i64, MAX_LABELS as i64, MIN_STEPS_K as i64, MAX_STEPS_K as i64] {
        numbers.extend([bound - 1, bound, bound + 1]);
    }
    for bit in 6..31 {
        numbers.extend([(1i64 << bit) - 1, 1 << bit, (1 << bit) + 1]);
    }
    let mut past_32_bits = 0;
    for k in (1..=16).chain((0..24).map(|_| 17 + rng.below(483))) {
        // the first number whose thousandfold is k times 2^32 or more: it wraps to less than a thousand
        let first = ((k as u64) << 32).div_ceil(1000) as i64;
        numbers.extend([first - 1, first, first + 1]);
        past_32_bits += 3;
    }
    for _ in 0..300 {
        numbers.push((rng.next() >> (33 + rng.below(31))) as i64);
    }
    for (at, name, need, cap) in [(Q_STEPS_K, "steps, in thousands", steps_k, Answer::STEPS), (Q_LABELS, "labels", labels, Answer::LABELS)] {
        let (mut cut, mut whole, mut at_most, mut at_least) = (0, 0, 0, 0);
        // (what the header says of the two: the planner's own, and the least and the most each is held to)
        let (own_labels, own_steps) = (2_000_000i64, 100_000_000i64);
        let (least, most) = if at == Q_LABELS { (MIN_LABELS as i64, MAX_LABELS as i64) } else { (MIN_STEPS_K as i64 * 1000, MAX_STEPS_K as i64 * 1000) };
        for v in numbers.iter().copied().chain(need - 3..=need + 3).chain([need / 2, need * 2, need * 1000, need * 1024]) {
            let v = v as i32;
            let mut sent = send(&q);
            sent.query[at] = v;
            let mut own = q.clone();
            // (below zero is "the planner's own", as for every number of a query)
            if v >= 0 && at == Q_STEPS_K {
                own.limits.steps = v as u64 * 1000;
            } else if v >= 0 {
                own.limits.labels = v as u32;
            }
            let own = planner.plan(&own);
            let got = t.plan(&sent);
            assert!(got.len() >= A_HEAD, "{name}: {v} was refused");
            let (journeys, head) = received(&got);
            assert_eq!(head, head_of(&own), "{name}: {v}");
            assert_eq!(journeys, own.journeys, "{name}: {v}");
            // what the interface's plan was given: the number sent, taken as the header says
            let taken = if v < 0 { None } else { Some((v as i64 * if at == Q_LABELS { 1 } else { 1000 }).clamp(least, most)) };
            let given = if at == Q_LABELS { (taken.unwrap_or(own_labels), own_steps) } else { (own_labels, taken.unwrap_or(own_steps)) };
            assert_eq!(t.given(), (given.0 as usize, given.1 as u64), "{name}: {v} sent");
            at_most += (taken == Some(most)) as usize;
            at_least += (taken == Some(least)) as usize;
            // the planner itself, so that the comparison means something: cut short by this cap below the
            // question's need (and saying that it came as far as the cap), whole from its need on
            let short = own.cut_by & cap != 0;
            assert_eq!(short, (0..need).contains(&(v as i64)), "{name}: {v}, where the question needs {need}: {:?}", head_of(&own));
            cut += short as usize;
            whole += !short as usize;
        }
        println!("{name}: {cut} numbers cut the question short and {whole} left it whole; it needs {need}; {at_least} were taken as the least and {at_most} as the most");
        assert!(cut >= 40 && whole >= 300 && past_32_bits >= 100, "{name}: {cut}, {whole}, {past_32_bits}");
        assert!(at_least >= 20 && at_most >= 20, "{name}: {at_least} at the least, {at_most} at the most");
    }
    // Within a bound a plan's labels are held to what it leaves beside the index and a search's lists, whatever is
    // sent: the library's own 256 MB leave fewer than the most, and a bound with room for 3,000 labels gives 3,000.
    let fixed = Planner::index_bytes(&tt) + Planner::work_bytes(&tt);
    let own_room = ((256u64 << 20) - fixed) / LABEL_BYTES as u64;
    assert!(own_room > 2_000_000 && own_room < MAX_LABELS as u64, "{own_room}");
    for (memory_most, room) in [(0, own_room), ((fixed + 3000 * LABEL_BYTES as u64) as i32, 3000), ((fixed + 3001 * LABEL_BYTES as u64 - 1) as i32, 3000)] {
        let t = Open::within(&b, memory_most);
        for v in [-1, 0, 1, 2999, 3000, 3001, 2_000_000, MAX_LABELS as i32, i32::MAX] {
            let mut sent = send(&q);
            sent.query[Q_LABELS] = v;
            t.plan(&sent);
            let asked = if v < 0 { 2_000_000 } else { (v as u64).clamp(MIN_LABELS as u64, MAX_LABELS as u64) };
            assert_eq!(t.given().0 as u64, asked.min(room), "held to {memory_most} bytes, {v} labels sent");
        }
    }
}

/// A query that cannot be read is refused whole: `UNREADABLE`, which is no answer's length, with nothing planned
/// and nothing written where the answer would go. Each case here is a query that is planned as it should be, and
/// then the same with one thing wrong.
#[test]
fn a_query_that_cannot_be_read_is_refused() {
    let b = bytes("edges.tt");
    let tt = Timetable::open(&b).unwrap();
    let t = Open::of(&b);
    let stop = |id: &str| (0..tt.stops()).find(|s| tt.stop_text(*s, StopText::Id) == id).unwrap() as i32;
    let good = Sent { query: vec![P_STOP, stop("WA"), 0, P_STOP, stop("WZ"), 0, 0, hm(7, 55) as i32], ..Sent::default() };
    // (a plan before the first, with a cap of its own on the labels: what the timetable's last plan was given
    // stays that as long as nothing is planned)
    let mut marked = good.clone();
    marked.query.resize(Q_LEN, -1);
    marked.query[Q_LABELS] = 5000;
    let planned = |s: &Sent| {
        assert_eq!(t.plan(&marked).len(), A_HEAD + J_HEAD + 3 * L_LEN);
        assert_eq!(t.given().0, 5000);
        // room for the longest answer any query has, so that no room is not why; and nothing of it is written
        let mut out = vec![-9i32; A_HEAD + MAX_OPTIONS as usize * (J_HEAD + (2 * MAX_RIDES as usize + 1) * L_LEN)];
        // SAFETY: an open timetable, used by this thread alone; four arrays with their lengths; room for as many
        // numbers as said
        let n = unsafe { atlas_transit_plan(t.0, s.query.as_ptr(), s.query.len(), s.from.as_ptr(), s.from.len(), s.to.as_ptr(), s.to.len(), s.wishes.as_ptr(), s.wishes.len(), out.as_mut_ptr(), out.len()) };
        if n >= 0 {
            assert!(n as usize >= A_HEAD && out[n as usize..].iter().all(|v| *v == -9));
            assert_eq!(t.given().0, 2_000_000, "planned, with the planner's own labels");
            return true;
        }
        assert_eq!(n, UNREADABLE);
        assert!(out.iter().all(|v| *v == -9), "a refused plan wrote to its caller's array");
        assert_eq!(t.given().0, 5000, "a refused query was planned");
        // (and what it says through the tests' own way of planning is the same)
        assert_eq!(t.asked(s).err(), Some(UNREADABLE));
        false
    };
    assert!(planned(&good));
    let with = |change: &dyn Fn(&mut Sent)| {
        let mut s = good.clone();
        change(&mut s);
        planned(&s)
    };
    // the query's own numbers: too few; a place of no known kind; a time below zero
    assert!(!with(&|s| s.query.truncate(Q_NEEDED - 1)));
    assert!(!with(&|s| s.query.clear()));
    assert!(!with(&|s| s.query[Q_FROM] = 4));
    assert!(!with(&|s| s.query[Q_TO] = -1));
    assert!(!with(&|s| s.query[Q_TIME] = -1));
    // the moment and its window past their bounds: another question than the planner would answer (it takes each
    // as the nearest inside), so none is answered. At the bound, and with the window left out or below zero, it is.
    assert!(with(&|s| s.query[Q_TIME] = MAX_QUERY_TIME as i32));
    assert!(!with(&|s| s.query[Q_TIME] = MAX_QUERY_TIME as i32 + 1));
    assert!(!with(&|s| s.query[Q_TIME] = i32::MAX));
    for (window, read) in [(MAX_WINDOW as i32, true), (MAX_WINDOW as i32 + 1, false), (i32::MAX, false), (0, true), (-1, true), (i32::MIN, true)] {
        assert_eq!(with(&|s| {
            s.query.resize(Q_LEN, -1);
            s.query[Q_WINDOW] = window;
        }), read, "a window of {window}");
    }
    // (a stop that is none is a query like any other, with no journey)
    assert!(with(&|s| s.query[Q_FROM + 1] = NONE));
    assert!(with(&|s| s.query[Q_FROM + 1] = i32::MAX));
    // a query has Q_LEN numbers at most: one more, whatever it says, and the caller reads another header
    assert!(with(&|s| s.query.resize(Q_LEN, -1)));
    assert!(!with(&|s| s.query.resize(Q_LEN + 1, -1)));
    assert!(!with(&|s| s.query.resize(Q_LEN + 5, 77)));
    // walks: pairs, and no time below zero; they are not read where the place is not of that kind
    assert!(with(&|s| (s.query[Q_FROM], s.from) = (P_WALKS, vec![stop("WA"), 60])));
    assert!(!with(&|s| (s.query[Q_FROM], s.from) = (P_WALKS, vec![stop("WA"), 60, stop("WB")])));
    assert!(!with(&|s| (s.query[Q_FROM], s.from) = (P_WALKS, vec![stop("WA"), -60])));
    assert!(!with(&|s| (s.query[Q_TO], s.to) = (P_WALKS, vec![stop("WZ")])));
    assert!(with(&|s| s.from = vec![1, 2, 3]));
    // wishes, each as it should be
    let wishes: Vec<Vec<i32>> = vec![
        vec![W_STOP, H_NEVER, 0, 2, stop("VB"), 0],
        vec![W_STATION, H_AVOID, 60, 2, stop("VB"), 1],
        vec![W_LINE, H_PREFER, 60, 1, 0],
        vec![W_OPERATOR, H_AVOID, 0, 1, 0],
        vec![W_MODE, H_AVOID, 300, 1, 3],
        vec![W_TRIP, H_NEVER, 0, 1, 0],
        vec![W_NO_WHEELCHAIR, H_NEVER, 0, 0],
        vec![W_WHEELCHAIR_UNKNOWN, H_AVOID, 10, 0],
        vec![W_NO_BICYCLES, H_NEVER, 0, 0],
        vec![W_BICYCLES_UNKNOWN, H_AVOID, 10, 0],
        vec![W_CIRCLE, H_AVOID, 10, 4, 0, 520_000_000, 50_000_000, 500],
        vec![W_BOX, H_AVOID, 10, 5, 1, 1, 2, 3, 4],
        vec![W_OUTLINE, H_AVOID, 10, 7, 0, 1, 2, 3, 4, 5, 6],
        vec![W_OUTLINE, H_AVOID, 10, 1, 0],
        vec![W_KIND, H_PREFER, 120, 9, 73, 110, 116, 101, 114, 99, 105, 116, 121],
        vec![W_KIND, H_PREFER, 120, 0],
    ];
    for w in wishes.iter() {
        assert!(with(&|s| s.wishes = w.clone()), "{w:?}");
        // cut off anywhere, or one number more: refused
        for cut in 1..w.len() {
            assert!(!with(&|s| s.wishes = w[..cut].to_vec()), "{w:?} cut at {cut}");
        }
        assert!(!with(&|s| s.wishes = [w.as_slice(), &[0]].concat()), "{w:?} and a number");
        // more numbers of its own than its kind has, or fewer (a kind's name and an outline are as long as they
        // say, and an outline has pairs)
        for n in [w[3] + 1, w[3] - 1] {
            let mut other = w.clone();
            other[3] = n;
            other.resize(W_HEAD + n.max(0) as usize, 0);
            let fine = w[0] == W_KIND && n >= 0;
            assert_eq!(with(&|s| s.wishes = other.clone()), fine, "{w:?} with {n} numbers");
        }
        // seconds below zero, a how that is none
        for (at, bad) in [(2, -1), (1, 3), (1, -1)] {
            let mut other = w.clone();
            other[at] = bad;
            assert!(!with(&|s| s.wishes = other.clone()), "{w:?} with {bad} at {at}");
        }
    }
    // all of them at once
    assert!(with(&|s| s.wishes = wishes.concat()));
    // a what that is none; "through" that is neither yes nor no; a radius below zero; a name that is no UTF-8 or no
    // bytes
    for bad in [
        vec![14, H_NEVER, 0, 0],
        vec![-1, H_NEVER, 0, 0],
        vec![W_STOP, H_NEVER, 0, 2, stop("VB"), 2],
        vec![W_STATION, H_NEVER, 0, 2, stop("VB"), -1],
        vec![W_CIRCLE, H_NEVER, 0, 4, 2, 0, 0, 5],
        vec![W_CIRCLE, H_NEVER, 0, 4, 0, 0, 0, -5],
        vec![W_BOX, H_NEVER, 0, 5, 7, 1, 2, 3, 4],
        vec![W_OUTLINE, H_NEVER, 0, 3, 3, 1, 2],
        vec![W_KIND, H_NEVER, 0, 1, 0xFF],
        vec![W_KIND, H_NEVER, 0, 1, 256],
        vec![W_KIND, H_NEVER, 0, 1, -1],
        vec![W_KIND, H_NEVER, 0, 2, 0xC3, 0x28],
        vec![W_LINE, H_NEVER, 0, -1],
        vec![W_LINE, H_NEVER, 0, i32::MAX, 0],
    ] {
        assert!(!with(&|s| s.wishes = bad.clone()), "{bad:?}");
    }
    // as many wishes as the planner reads, and no more
    let one = [W_BICYCLES_UNKNOWN, H_AVOID, 1, 0];
    assert!(with(&|s| s.wishes = one.repeat(MAX_WISHES)));
    assert!(!with(&|s| s.wishes = one.repeat(MAX_WISHES + 1)));
    // and a refusal leaves the next query what it is
    assert!(planned(&good));
}

/// Null where a pointer is asked for, an array that is not there, room that is too little, a call that meets
/// another: no harm, what could be given is given, and what is not given says why, each reason with a value of
/// its own that is no answer's length. (The reviewer's finding 10 of 30 Nov: one 0 stood for busy, for a query
/// that could not be read, and for no room, and a caller could take it for "nothing found".)
#[test]
fn null_pointers_and_short_buffers_do_no_harm() {
    let b = bytes("edges.tt");
    let tt = Timetable::open(&b).unwrap();
    let t = Open::of(&b);
    let stop = |id: &str| (0..tt.stops()).find(|s| tt.stop_text(*s, StopText::Id) == id).unwrap() as i32;
    // SAFETY (every call of this test): null where the interface says null may stand, arrays with their lengths
    unsafe {
        // no timetable: nothing, and no harm
        let none: *mut AtlasTransit = null_mut();
        atlas_transit_close(none);
        assert_eq!(atlas_transit_number(none, N_STOPS, 0, 0), NONE);
        // (-1 is a day like any other, the day before the file's first: no timetable knows no day)
        assert_eq!(atlas_transit_number(none, N_DAY_OF, 20270326, 0), NO_DAY);
        assert_eq!(atlas_transit_number(t.0, N_DAY_OF, 20270325, 0), -1);
        assert_eq!(atlas_transit_number(t.0, N_DAY_OF, 20270230, 0), NO_DAY);
        let mut len = 7usize;
        assert!(!atlas_transit_text(none, T_STOP_NAME, 0, 0, &mut len).is_null() && len == 0);
        assert!(!atlas_transit_text(none, T_STOP_NAME, 0, 0, null_mut()).is_null());
        len = 7;
        assert!(!atlas_transit_meta(none, b"first_day".as_ptr(), 9, &mut len).is_null() && len == 0);
        let q = [P_STOP, stop("WA"), 0, P_STOP, stop("WZ"), 0, 0, hm(7, 55) as i32];
        // the room an answer to it may take: the planner's own 64 options of 8 rides, each with its walks
        let room = atlas_transit_answer_most(q.as_ptr(), q.len());
        assert_eq!(room, A_HEAD + 64 * (J_HEAD + 17 * L_LEN));
        let mut out = vec![-9i32; room + 3];
        let untouched = |out: &[i32]| out.iter().all(|v| *v == -9);
        assert_eq!(atlas_transit_plan(none, q.as_ptr(), q.len(), null(), 0, null(), 0, null(), 0, out.as_mut_ptr(), room), NO_TIMETABLE);
        assert_eq!(atlas_transit_trim(none), NO_TIMETABLE);
        assert!(untouched(&out));
        // a timetable, and names asked for without a place for their length; a key that is not there
        assert!(!atlas_transit_text(t.0, T_STOP_NAME, 0, 0, null_mut()).is_null());
        len = 7;
        assert!(!atlas_transit_meta(t.0, null(), 9, &mut len).is_null() && len == 0);
        len = 7;
        assert!(!atlas_transit_meta(t.0, [0xFFu8, 0xFE].as_ptr(), 2, &mut len).is_null() && len == 0);
        assert!(!atlas_transit_meta(t.0, b"first_day".as_ptr(), 9, null_mut()).is_null());
        // An array of no numbers is the empty array, wherever its pointer points. An array that has numbers and
        // cannot be read (no pointer, one that is not a number's place, more numbers than memory holds) refuses
        // the plan, whichever of the four it is: a plan without the wishes it was sent with would pass for the
        // answer to them.
        let whole = (A_HEAD + J_HEAD + 3 * L_LEN) as i32;
        let dangling = core::ptr::NonNull::<i32>::dangling().as_ptr() as *const i32;
        assert_eq!(atlas_transit_plan(t.0, q.as_ptr(), q.len(), null(), 0, null(), 0, null(), 0, out.as_mut_ptr(), room), whole);
        let first = out[..whole as usize].to_vec();
        assert_eq!(received(&first).0.len(), 1);
        assert!(untouched(&out[whole as usize..]));
        assert_eq!(atlas_transit_plan(t.0, q.as_ptr(), q.len(), dangling, 0, dangling, 0, dangling, 0, out.as_mut_ptr(), room), whole);
        assert_eq!(atlas_transit_plan(t.0, q.as_ptr(), q.len(), q.as_ptr().byte_add(1), 0, null(), 0, q.as_ptr().byte_add(3), 0, out.as_mut_ptr(), room), whole);
        assert_eq!(out[..whole as usize], first);
        let wish = [W_NO_WHEELCHAIR, H_NEVER, 0, 0];
        let walk = [stop("WA"), 60];
        let good: [&[i32]; 4] = [&q, &walk, &walk, &wish];
        let plan = |a: [(*const i32, usize); 4], out: *mut i32, cap: usize| atlas_transit_plan(t.0, a[0].0, a[0].1, a[1].0, a[1].1, a[2].0, a[2].1, a[3].0, a[3].1, out, cap);
        let sent = good.map(|a| (a.as_ptr(), a.len()));
        assert_eq!(plan(sent, out.as_mut_ptr(), room), whole);
        out.fill(-9);
        // (the same numbers one byte off a number's place, in memory of their own)
        let mut kept = Vec::new();
        let mut askew = |numbers: &[i32]| {
            let mut b = vec![0u8; numbers.len() * 4 + 8];
            let at = b.as_ptr().align_offset(4) + 1;
            for (k, n) in numbers.iter().enumerate() {
                b[at + k * 4..at + k * 4 + 4].copy_from_slice(&n.to_le_bytes());
            }
            let p = b[at..].as_ptr() as *const i32;
            kept.push(b);
            p
        };
        for (which, name) in ["the query", "the walks from", "the walks to", "the wishes"].into_iter().enumerate() {
            let a = good[which];
            for (unreadable, why) in [((null(), a.len()), "no pointer"), ((askew(a), a.len()), "askew"), ((a.as_ptr(), isize::MAX as usize / 4 + 1), "too long"), ((a.as_ptr(), usize::MAX), "longer still")] {
                let mut with = sent;
                with[which] = unreadable;
                assert_eq!(plan(with, out.as_mut_ptr(), room), UNREADABLE, "{name}: {why}");
                // (and nothing is written for it; nor is it asked how much room there is, where it is the query)
                assert!(untouched(&out), "{name}: {why}");
                // (with no room either, and with no timetable: the first reason that holds is the one given)
                assert_eq!(plan(with, null_mut(), 0), UNREADABLE, "{name}: {why}");
                assert_eq!(atlas_transit_plan(none, with[0].0, with[0].1, with[1].0, with[1].1, with[2].0, with[2].1, with[3].0, with[3].1, out.as_mut_ptr(), room), NO_TIMETABLE);
                if which == 0 {
                    assert_eq!(atlas_transit_answer_most(unreadable.0, unreadable.1), 0, "{why}");
                }
            }
        }
        // Where the answer goes: no array, one that is no number's place, one with less room than the query's
        // answer may take. `NO_ROOM` each time, before anything is planned (what the timetable's last plan was
        // given stays what the plan before it left) and with nothing written; a plan whose answer would have
        // fitted the room there is, too: the room is asked for before the answer is known.
        let mut marked = [-1i32; Q_LEN];
        marked[..q.len()].copy_from_slice(&q);
        marked[Q_LABELS] = 5000;
        assert_eq!(atlas_transit_answer_most(marked.as_ptr(), marked.len()), room);
        let plan_marked = |out: *mut i32, cap: usize| atlas_transit_plan(t.0, marked.as_ptr(), marked.len(), null(), 0, null(), 0, null(), 0, out, cap);
        let plan_q = |out: *mut i32, cap: usize| atlas_transit_plan(t.0, q.as_ptr(), q.len(), null(), 0, null(), 0, null(), 0, out, cap);
        assert_eq!(plan_marked(out.as_mut_ptr(), room), whole);
        assert_eq!((t.given().0, &out[..whole as usize]), (5000, &first[..]));
        out.fill(-9);
        let mut bytes = [0x55u8; 64];
        let odd = bytes.as_mut_ptr().add(bytes.as_ptr().align_offset(4) + 1) as *mut i32;
        for (place, cap, why) in [(null_mut(), room, "no array"), (null_mut(), usize::MAX, "no array of any length"), (odd, room, "askew"), (out.as_mut_ptr(), 0, "no room"), (out.as_mut_ptr(), whole as usize, "room for this answer, not for every answer"), (out.as_mut_ptr(), room - 1, "a number short")] {
            assert_eq!(plan_q(place, cap), NO_ROOM, "{why}");
            assert!(untouched(&out) && bytes == [0x55u8; 64], "{why}");
            assert_eq!(t.given().0, 5000, "{why}: planned all the same");
        }
        // room enough, to the number and past it: the answer, and nothing written past its end
        for cap in [room, room + 3, usize::MAX] {
            out.fill(-9);
            assert_eq!(plan_q(out.as_mut_ptr(), cap), whole, "{cap}");
            assert_eq!(out[..whole as usize], first);
            assert!(untouched(&out[whole as usize..]));
            assert_eq!(t.given().0, 2_000_000);
        }
        // The room a query's answer may take is worked out from its options and its rides as the planner holds
        // them: left out or below zero the planner's own, and each number held to its bounds.
        let most_of = |options: i32, rides: i32| {
            let mut numbers = [-1i32; Q_LEN];
            (numbers[Q_OPTIONS], numbers[Q_MAX_RIDES]) = (options, rides);
            atlas_transit_answer_most(numbers.as_ptr(), numbers.len())
        };
        let by = |journeys: usize, rides: usize| A_HEAD + journeys * (J_HEAD + (2 * rides + 1) * L_LEN);
        for (options, rides, journeys, held) in [(-1, -1, 64, 8), (i32::MIN, i32::MIN, 64, 8), (0, 0, 1, 1), (1, 1, 1, 1), (2, 2, 2, 2), (64, 8, 64, 8), (1023, 15, 1023, 15), (1024, 16, 1024, 16), (1025, 17, 1024, 16), (i32::MAX, i32::MAX, 1024, 16), (-1, 16, 64, 16), (1024, -1, 1024, 8)] {
            assert_eq!(most_of(options, rides), by(journeys, held), "{options} options, {rides} rides");
        }
        // (a query too short to say either has the planner's own; so has no query at all, and numbers that are no
        // query have a number all the same: the plan refuses them)
        for (len, journeys, rides) in [(0, 64, 8), (1, 64, 8), (Q_NEEDED, 64, 8), (Q_MAX_RIDES, 64, 8), (Q_MAX_RIDES + 1, 64, 9), (Q_OPTIONS, 64, 9), (Q_OPTIONS + 1, 9, 9), (Q_LEN, 9, 9)] {
            assert_eq!(atlas_transit_answer_most([9i32; Q_LEN].as_ptr(), len), by(journeys, rides), "{len} numbers");
        }
        assert_eq!(atlas_transit_answer_most(null(), 0), by(64, 8));
        assert_eq!(atlas_transit_answer_most([9i32; Q_LEN + 4].as_ptr(), Q_LEN + 4), by(9, 9));
        // An answer that fills its room to the last number: one option asked for, of two rides, from a walk to a
        // walk on the island where a walk lies between the two rides. Five legs, and the room is that of five.
        let (from, to) = ([stop("WA"), 60], [stop("WZ"), 90]);
        let mut full = [-1i32; Q_LEN];
        full[..Q_NEEDED].copy_from_slice(&[P_WALKS, 0, 0, P_WALKS, 0, 0, 0, hm(7, 55) as i32]);
        (full[Q_OPTIONS], full[Q_MAX_RIDES]) = (1, 2);
        let tight = atlas_transit_answer_most(full.as_ptr(), full.len());
        assert_eq!(tight, A_HEAD + J_HEAD + 5 * L_LEN);
        out.fill(-9);
        let plan_full = |out: *mut i32, cap: usize| atlas_transit_plan(t.0, full.as_ptr(), full.len(), from.as_ptr(), 2, to.as_ptr(), 2, null(), 0, out, cap);
        assert_eq!(plan_full(out.as_mut_ptr(), tight - 1), NO_ROOM);
        assert!(untouched(&out));
        assert_eq!(plan_full(out.as_mut_ptr(), tight), tight as i32);
        let (journeys, head) = received(&out[..tight]);
        assert_eq!((head[A_JOURNEYS], head[A_CUT_SHORT], journeys[0].rides, journeys[0].legs.len()), (1, 0, 2, 5), "{journeys:?}");
        assert!(untouched(&out[tight..]));
        // What a plan says while another call has the timetable, said here by the handle's own word for it (the
        // threads' tests meet it by chance): busy, for a plan and for the working memory; and what the call's own
        // arguments say is said first.
        for doing in [PLANNING, STOPPING, TRIMMING] {
            out.fill(-9);
            (*t.0).doing.store(doing, Ordering::Release);
            assert_eq!(plan_q(out.as_mut_ptr(), room), BUSY);
            assert_eq!(atlas_transit_trim(t.0), BUSY);
            assert_eq!(plan_q(out.as_mut_ptr(), room - 1), NO_ROOM);
            assert_eq!(plan(sent, null_mut(), room), NO_ROOM);
            let mut unreadable = sent;
            unreadable[3] = (null(), 4);
            assert_eq!(plan(unreadable, out.as_mut_ptr(), room), UNREADABLE);
            assert_eq!(atlas_transit_plan(t.0, q.as_ptr(), Q_NEEDED - 1, null(), 0, null(), 0, null(), 0, out.as_mut_ptr(), room), UNREADABLE);
            assert!(untouched(&out));
            // (none of them took what the other call has, or gave it back)
            assert_eq!((*t.0).doing.load(Ordering::Acquire), doing);
            (*t.0).doing.store(IDLE, Ordering::Release);
        }
        assert_eq!(plan_q(out.as_mut_ptr(), room), whole);
        assert_eq!(atlas_transit_trim(t.0), 1);
        // a place of walks with an empty array: no stop to begin at, so no journey, but a query all the same, and
        // an answer of its head alone, which is not "no answer"
        let walks = [P_WALKS, 0, 0, P_STOP, stop("WZ"), 0, 0, hm(7, 55) as i32];
        assert_eq!(atlas_transit_plan(t.0, walks.as_ptr(), walks.len(), null(), 0, null(), 0, null(), 0, out.as_mut_ptr(), room), A_HEAD as i32);
        assert_eq!((out[A_JOURNEYS], out[A_CUT_SHORT]), (0, 0));
    }
}

/// The file with one line more in its description of itself (its `META` put anew at the end).
fn with_meta(b: &[u8], line: &str) -> Vec<u8> {
    let word = |o: usize| u32::from_le_bytes(b[o..o + 4].try_into().unwrap());
    let at = (0..word(12) as usize).map(|i| 16 + i * 16).find(|o| &b[*o..*o + 4] == b"META").unwrap();
    let (off, len, n) = (word(at + 4) as usize, word(at + 8) as usize, word(at + 12));
    let mut out = b.to_vec();
    out.resize(out.len().div_ceil(8) * 8, 0);
    let to = out.len() as u32;
    out.extend_from_slice(&b[off..off + len]);
    out.extend_from_slice(line.as_bytes());
    out.push(b'\n');
    for (k, v) in [to, (len + line.len() + 1) as u32, n + 1].into_iter().enumerate() {
        out[at + 4 + k * 4..at + 8 + k * 4].copy_from_slice(&v.to_le_bytes());
    }
    out
}

/// A key of the file's description is read up to 4,096 bytes, as the header says: a longer one names no line,
/// though the file has it.
#[test]
fn a_key_longer_than_the_header_says_names_no_line() {
    let (at_most, longer) = ("k".repeat(4096), "k".repeat(4097));
    let b = with_meta(&with_meta(&bytes("edges.tt"), &format!("{at_most}=the longest")), &format!("{longer}=too long"));
    let tt = Timetable::open(&b).unwrap();
    assert_eq!((tt.meta(&at_most), tt.meta(&longer), tt.meta("days")), (Some("the longest"), Some("too long"), Some("4")));
    let t = Open::of(&b);
    assert_eq!((t.meta(&at_most), t.meta(&longer), t.meta("days")), ("the longest", "", "4"));
    assert!(include_str!("../include/atlas_transit.h").contains("longer than 4,096 bytes"));
}

/// Bytes that are no timetable are not opened, and the reason is said; where no reason is asked for, none is
/// written.
#[test]
fn a_file_that_is_no_timetable_says_why() {
    let b = bytes("edges.tt");
    let why = |bytes: &[u8]| {
        let mut why = -7;
        // SAFETY: the bytes with their length, and a number to write to
        let t = unsafe { atlas_transit_open(bytes.as_ptr(), bytes.len(), 0, &mut why) };
        // SAFETY: what open gave, closed once (null closes nothing)
        unsafe { atlas_transit_close(t) };
        assert_eq!(t.is_null(), why != OPENED);
        // the planner's own reader says the same of the same bytes
        let own = match Timetable::open(bytes) {
            Ok(_) => OPENED,
            Err(OpenError::NotATimetable) => NOT_A_TIMETABLE,
            Err(OpenError::Version(_)) => BAD_VERSION,
            Err(OpenError::Section(_)) => BAD_SECTION,
            Err(OpenError::Record(..)) => BAD_RECORD,
            Err(OpenError::Days) => BAD_DAYS,
        };
        assert_eq!(why, own);
        why
    };
    assert_eq!(why(&b), OPENED);
    assert_eq!(why(&[]), NOT_A_TIMETABLE);
    assert_eq!(why(b"not a timetable at all, but long enough to have a table of sections if it were one"), NOT_A_TIMETABLE);
    assert_eq!(why(&b[..12]), NOT_A_TIMETABLE);
    // (FORMAT.md: eight bytes that say what it is, then the version)
    let mut other = b.clone();
    other[8..12].copy_from_slice(&99u32.to_le_bytes());
    assert_eq!(why(&other), BAD_VERSION);
    // cut short: a section lies outside the file
    assert_eq!(why(&b[..b.len() / 2]), BAD_SECTION);
    // files a little wrong: each reason the reader has comes up among them
    let mut rng = Rng(0xA71A5);
    let mut reasons = [0u32; 6];
    for _ in 0..4000 {
        reasons[why(&fuzz::mutate(&b, &mut rng)) as usize] += 1;
    }
    println!("of 4000 files a little wrong: {reasons:?} (opened, no timetable, version, section, record, days)");
    assert!(reasons[OPENED as usize] > 300 && reasons[BAD_SECTION as usize] > 0 && reasons[BAD_RECORD as usize] > 300, "{reasons:?}");
    // SAFETY: no bytes at all; and no place for the reason
    unsafe {
        let mut said = -7;
        assert!(atlas_transit_open(null(), 100, 0, &mut said).is_null() && said == NOT_A_TIMETABLE);
        // more bytes than memory can hold: not a byte of them is read
        for too_long in [isize::MAX as usize + 1, usize::MAX] {
            said = -7;
            assert!(atlas_transit_open(b.as_ptr(), too_long, 0, &mut said).is_null() && said == NOT_A_TIMETABLE);
        }
        assert!(atlas_transit_open(b"abc".as_ptr(), 3, 0, null_mut()).is_null());
        let t = atlas_transit_open(b.as_ptr(), b.len(), 0, null_mut());
        assert!(!t.is_null());
        atlas_transit_close(t);
    }
}

/// A timetable that would take more memory than the caller allows is not opened, and the reason is its own: to
/// the byte what the planner says its index takes, the lists a plan's search sizes by the file, and the fewest
/// labels a plan may be held to (`Planner::least_bytes`); nothing or less than nothing is the library's own bound.
/// (A bound with room for the index alone opened the file before, and its first plan then asked for the lists and
/// for as many labels as it liked: the reviewer's finding 10 of 30 November.) Opened at the bound exactly, a plan
/// is given the fewest labels, whatever it asks.
#[test]
fn a_file_that_would_pass_the_bound_is_not_opened() {
    for name in ["tiny.tt", "edges.tt", "waits.tt", "utrecht-20261117.tt"] {
        let b = bytes(name);
        let tt = Timetable::open(&b).unwrap();
        let (index, takes) = (Planner::index_bytes(&tt), Planner::least_bytes(&tt));
        assert_eq!(takes, index + Planner::work_bytes(&tt) + MIN_LABELS as u64 * LABEL_BYTES as u64, "{name}");
        assert!(index > 100 && takes < i32::MAX as u64, "{name}: {takes}");
        let at_the_bound = Open::within(&b, takes as i32);
        let mut sent = send(&Query::new(Place::Stop(0), Place::Stop(tt.stops() - 1), 0, hm(8, 0)));
        sent.query[Q_LABELS] = 2_000_000;
        at_the_bound.plan(&sent);
        assert_eq!(at_the_bound.given().0, MIN_LABELS as usize, "{name}");
        for (most, opens) in [(takes as i32, true), (takes as i32 - 1, false), (index as i32, false), (1, false), (0, true), (-1, true), (i32::MIN, true), (i32::MAX, true)] {
            let mut why = -7;
            // SAFETY: the bytes with their length, and a number to write to
            let t = unsafe { atlas_transit_open(b.as_ptr(), b.len(), most, &mut why) };
            // SAFETY: what open gave, closed once (null closes nothing)
            unsafe { atlas_transit_close(t) };
            assert_eq!((!t.is_null(), why), (opens, if opens { OPENED } else { TOO_LARGE }), "{name}: {takes} bytes, held to {most}");
        }
    }
}

/// Files a little wrong that still open, each asked through the interface for journeys at the edge of every field
/// and for its names and numbers: everything comes back.
#[test]
fn files_a_little_wrong_through_the_interface() {
    let mut rng = Rng(0xF11E5);
    let (mut opened, mut journeys, mut shown) = (0, 0usize, 0usize);
    for name in ["edges.tt", "tiny.tt"] {
        let seed = bytes(name);
        for _ in 0..3000 {
            let b = fuzz::mutate(&seed, &mut rng);
            let Ok(tt) = Timetable::open(&b) else { continue };
            let t = Open::of(&b);
            opened += 1;
            for _ in 0..2 {
                let v = t.plan(&send(&in_bounds(fuzz::query(&tt, &mut rng))));
                journeys += received(&v).0.len();
            }
            for id in (0..64).chain([u32::MAX, 1 << 20]) {
                for what in (0..70).step_by(3) {
                    shown += t.text(what, id, id % 5).len();
                    shown += (t.number(what, id, id % 7) != NONE) as usize;
                }
            }
        }
    }
    println!("{opened} files a little wrong opened: {journeys} journeys, {shown} names and numbers");
    assert!(opened > 1000 && journeys > 50 && shown > 100_000, "{opened} {journeys} {shown}");
}

/// A timetable's names and numbers are read from three other threads while plans are made on it, and each comes
/// back as the file has it. That is all this test holds: what the readers are given. It does not hold what makes
/// the reading sound, that a reader and the plan never borrow the same memory at once. A reader that went to the
/// file through the planner the plan is writing (`*(*t).planner.timetable()` for `(*t).tt` in src/lib.rs) would
/// be given the same numbers here, and be undefined. Only Miri would see that, and it runs neither on this machine
/// nor on CI. The reason it is sound is at the handle in src/lib.rs: the timetable stands beside the planner, a
/// copy of its own, no function makes a reference to the whole handle, and the readers take that part alone.
#[test]
fn a_timetable_is_read_while_it_plans() {
    struct Shared(*mut AtlasTransit);
    // SAFETY: the interface's own word: names and numbers from any thread, one plan at a time (this thread's)
    unsafe impl Sync for Shared {}
    let b = bytes("utrecht-20261117.tt");
    let tt = Timetable::open(&b).unwrap();
    let t = Open::of(&b);
    let shared = Shared(t.0);
    let names: usize = (0..tt.stops()).map(|s| tt.stop_text(s, StopText::Name).len()).sum();
    let mut rng = Rng(77);
    std::thread::scope(|scope| {
        let readers: Vec<_> = (0..3)
            .map(|_| {
                let shared = &shared;
                scope.spawn(move || {
                    let mut sum = 0usize;
                    for _ in 0..40 {
                        for s in 0..tt.stops() {
                            let mut len = 0usize;
                            // SAFETY: an open timetable, read only
                            unsafe { atlas_transit_text(shared.0, T_STOP_NAME, s, 0, &mut len) };
                            // SAFETY: the same
                            sum += len + (unsafe { atlas_transit_number(shared.0, N_STOP_LAT, s, 0) } != NONE) as usize;
                        }
                    }
                    sum
                })
            })
            .collect();
        let mut journeys = 0;
        for _ in 0..60 {
            journeys += received(&t.plan(&send(&in_bounds(fuzz::query(&tt, &mut rng))))).0.len();
        }
        assert!(journeys > 0);
        for r in readers {
            assert_eq!(r.join().unwrap(), 40 * (names + tt.stops() as usize));
        }
    });
}

/// A question on Utrecht's day that takes a while: two hours between two points, with wishes that cost and every
/// option asked for.
fn a_long_question(tt: &Timetable) -> Query {
    let stops: Vec<u32> = (0..tt.stops()).filter(|s| tt.stop(*s).kind == 0 && tt.routes_at(*s).0 != tt.routes_at(*s).1).collect();
    let (a, z) = (tt.stop(stops[stops.len() / 7]), tt.stop(stops[stops.len() * 5 / 7]));
    let mut q = Query::new(Place::Point { lat: a.lat + 2500, lon: a.lon - 1500 }, Place::Point { lat: z.lat - 1500, lon: z.lon + 2500 }, 0, 7 * 3600);
    (q.window, q.weigh, q.max_rides, q.limits.options, q.limits.bag) = (7200, false, 16, 1024, 16);
    q.wishes = vec![Wish { what: What::Mode(Mode::Bus), how: How::Avoid(240) }, Wish { what: What::Stop { stop: stops[stops.len() / 2], through: true }, how: How::Avoid(300) }];
    q
}

/// One plan at a time on a timetable, and the library holds to it: while a plan runs, a second plan is refused and
/// so is a giving back of the working memory (`BUSY`, both), and neither touches what the plan is writing. So three
/// threads that plan the same question and have the working memory given back, with no lock between them, each
/// get the whole answer or are told the timetable is busy, and nothing else. (How often two of them meet is the
/// machine's to say: on a busy one the three made their forty plans each almost one after the other, and three
/// refusals were seen where a quiet one sees a hundred thousand. So they go on until each kind of refusal has been
/// seen more than a hundred times among them.)
#[test]
fn a_plan_under_way_refuses_a_second_plan() {
    use std::sync::atomic::{AtomicU32, Ordering::Relaxed};
    struct Shared(*mut AtlasTransit);
    // SAFETY: the interface's own word: a plan that meets a plan under way is refused
    unsafe impl Sync for Shared {}
    let b = bytes("utrecht-20261117.tt");
    let tt = Timetable::open(&b).unwrap();
    let t = Open::of(&b);
    let shared = Shared(t.0);
    let sent = send(&a_long_question(&tt));
    let whole = t.plan(&sent);
    assert!(whole.len() > A_HEAD + J_HEAD && whole[A_CUT_SHORT] == 0 && whole[A_STEPS_K] > 100, "{:?}", &whole[..A_HEAD.min(whole.len())]);
    // the plans and the givings back refused so far, among the three
    let seen = [AtomicU32::new(0), AtomicU32::new(0)];
    let counts = std::thread::scope(|scope| {
        let threads: Vec<_> = (0..3)
            .map(|_| {
                let (shared, sent, whole, seen) = (&shared, &sent, &whole, &seen);
                scope.spawn(move || {
                    let (mut planned, mut refused, mut trimmed, mut untrimmed) = (0u32, 0u32, 0u32, 0u32);
                    // SAFETY (the three calls below): an open timetable
                    let mut trim = || match unsafe { atlas_transit_trim(shared.0) } {
                        1 => {
                            trimmed += 1;
                            true
                        }
                        why => {
                            assert_eq!(why, BUSY);
                            untrimmed += 1;
                            seen[1].fetch_add(1, Relaxed);
                            false
                        }
                    };
                    // (until this thread has made forty plans of its own, so that the three are at it together
                    // for the whole run and not one after the others have given up; and on until the refusals
                    // have been seen, 4,000 plans at the most, so that a library that refuses nothing fails
                    // the count below and does not run for ever)
                    while planned < 40 || (planned < 4000 && seen.iter().any(|kind| kind.load(Relaxed) <= 100)) {
                        match plan_on(shared.0, sent) {
                            Ok(got) => {
                                assert_eq!(&got, whole);
                                planned += 1;
                                // (after every tenth plan of its own a thread has the working memory given back,
                                // asking until no plan of the others' is under way: the plans after it make their
                                // lists anew, and answer the same)
                                while planned % 10 == 0 && !trim() {
                                    std::thread::yield_now();
                                }
                            }
                            Err(why) => {
                                assert_eq!(why, BUSY);
                                refused += 1;
                                seen[0].fetch_add(1, Relaxed);
                                // (and it is asked for in the middle of the others' plans: where this thread's
                                // plan was refused, one of theirs is under way or just over)
                                trim();
                                std::thread::yield_now();
                            }
                        }
                    }
                    [planned, refused, trimmed, untrimmed]
                })
            })
            .collect();
        threads.into_iter().map(|h| h.join().unwrap()).fold([0u32; 4], |sum, one| core::array::from_fn(|k| sum[k] + one[k]))
    });
    println!("three threads at one timetable: {} plans made and {} refused as busy, its working memory given back {} times and {} times not", counts[0], counts[1], counts[2], counts[3]);
    assert!(counts[0] >= 120 && counts[1] > 100 && counts[2] >= 12 && counts[3] > 100, "{counts:?}");
    // and when all is quiet the answer is there, whole
    assert_eq!(t.plan(&sent), whole);
}

/// Three threads at one timetable, each with a question of its own and no lock between them: whatever answer a
/// thread is given is the answer to its own question, never another's. (The reviewer's finding 8 of 30 Nov: a
/// plan left its answer with the timetable for a second call to read, and another thread's plan could replace it
/// between the two. The three threads of the test above ask the same question, so they could not see it. Since
/// the third version of the interface a plan writes its answer to its caller's own array before it returns.)
#[test]
fn a_thread_is_given_the_answer_to_its_own_question() {
    use std::sync::atomic::{AtomicU32, Ordering::Relaxed};
    struct Shared(*mut AtlasTransit);
    // SAFETY: the interface's own word: a plan that meets a plan under way is refused
    unsafe impl Sync for Shared {}
    let b = bytes("utrecht-20261117.tt");
    let tt = Timetable::open(&b).unwrap();
    let t = Open::of(&b);
    let shared = Shared(t.0);
    let stops: Vec<u32> = (0..tt.stops()).filter(|s| tt.stop(*s).kind == 0 && tt.routes_at(*s).0 != tt.routes_at(*s).1).collect();
    let questions: Vec<Sent> = (0..3)
        .map(|k| {
            let mut q = Query::new(Place::Stop(stops[stops.len() * (k + 1) / 9]), Place::Stop(stops[stops.len() * (8 - k) / 9]), 0, (7 + k as u32) * 3600);
            q.window = 1800;
            send(&q)
        })
        .collect();
    let wholes: Vec<Vec<i32>> = questions.iter().map(|sent| t.plan(sent)).collect();
    for (k, whole) in wholes.iter().enumerate() {
        assert!(whole.len() > A_HEAD && whole[A_JOURNEYS] > 0 && whole[A_CUT_SHORT] == 0, "question {k}: {:?}", &whole[..A_HEAD.min(whole.len())]);
        assert!(wholes.iter().skip(k + 1).all(|other| other != whole), "two of the questions have one answer");
    }
    // In turn, as two threads may come to run with no lock between them: the first plans its question, the second
    // plans another, and what the first was given is still the answer to its own. (Before the third version the
    // first then read "the last answer", and was given the second thread's.)
    {
        let (to_second, second_hears) = std::sync::mpsc::channel::<()>();
        let (to_first, first_hears) = std::sync::mpsc::channel::<()>();
        let (shared, questions, wholes) = (&shared, &questions, &wholes);
        let given = std::thread::scope(|scope| {
            let first = scope.spawn(move || {
                let given = plan_on(shared.0, &questions[0]);
                to_second.send(()).unwrap();
                first_hears.recv().unwrap();
                given
            });
            scope.spawn(move || {
                second_hears.recv().unwrap();
                assert_eq!(plan_on(shared.0, &questions[1]).as_ref(), Ok(&wholes[1]));
                to_first.send(()).unwrap();
            });
            first.join().unwrap()
        });
        assert_eq!(given.as_ref(), Ok(&wholes[0]), "the first thread was given another answer than its own");
    }
    let (own, others, refused) = (AtomicU32::new(0), AtomicU32::new(0), AtomicU32::new(0));
    std::thread::scope(|scope| {
        for (sent, whole) in questions.iter().zip(wholes.iter()) {
            let (shared, own, others, refused) = (&shared, &own, &others, &refused);
            scope.spawn(move || {
                for _ in 0..3000 {
                    match plan_on(shared.0, sent) {
                        Ok(got) if &got == whole => own.fetch_add(1, Relaxed),
                        Ok(_) => others.fetch_add(1, Relaxed),
                        Err(why) => {
                            assert_eq!(why, BUSY);
                            std::thread::yield_now();
                            refused.fetch_add(1, Relaxed)
                        }
                    };
                }
            });
        }
    });
    println!("three threads with a question each: {} answers were the thread's own, {} were not, {} plans refused as busy", own.load(Relaxed), others.load(Relaxed), refused.load(Relaxed));
    assert_eq!(others.load(Relaxed), 0, "a thread was given the answer to another thread's question");
    assert!(own.load(Relaxed) >= 300, "{} answers", own.load(Relaxed));
}

/// A plan can be stopped from another thread: the plan under way ends soon, gives what it has, and its answer says
/// that it was stopped, by that bit alone. A stop with no plan under way stops nothing: the plan that begins
/// afterwards runs whole, as does the plan after a stopped one.
#[test]
fn a_plan_is_stopped_from_another_thread() {
    struct Shared(*mut AtlasTransit);
    // SAFETY: the interface's own word: a stop from any thread
    unsafe impl Sync for Shared {}
    let b = bytes("utrecht-20261117.tt");
    let tt = Timetable::open(&b).unwrap();
    let t = Open::of(&b);
    let shared = Shared(t.0);
    let sent = send(&a_long_question(&tt));
    let whole = t.plan(&sent);
    assert!(whole.len() > A_HEAD + J_HEAD && whole[A_CUT_SHORT] == 0 && whole[A_STEPS_K] > 100, "{:?}", &whole[..A_HEAD.min(whole.len())]);
    // nobody plans: nothing to stop, and nothing kept for the plan that comes
    // SAFETY (here and below): an open timetable
    unsafe { atlas_transit_stop(shared.0) };
    unsafe { atlas_transit_stop(null()) };
    assert_eq!(t.plan(&sent), whole);
    let (mut stopped, mut late, mut fewest) = (0, 0, i32::MAX);
    for _ in 0..300 {
        let got = std::thread::scope(|scope| {
            let (shared, sent) = (&shared, &sent);
            let planning = scope.spawn(move || plan_on(shared.0, sent));
            // the plan is under way once the handle says that somebody has its planner (read here as the tests
            // may: no call of the interface says it without taking the planner itself)
            // SAFETY: an open timetable; the flag is read by any thread, as an atomic is
            while !planning.is_finished() && unsafe { &(*shared.0).doing }.load(Ordering::Relaxed) == IDLE {
                std::hint::spin_loop();
            }
            unsafe { atlas_transit_stop(shared.0) };
            // (no other call is at the timetable: the plan is not refused)
            planning.join().unwrap().unwrap()
        });
        if got[A_CUT_SHORT] == 0 {
            // (it was done before the word came)
            assert_eq!(got, whole);
            late += 1;
        } else {
            assert_eq!(got[A_CUT_SHORT], CUT_STOPPED);
            assert!(got[A_STEPS_K] <= whole[A_STEPS_K] && got[A_JOURNEYS] <= whole[A_JOURNEYS], "{:?}", &got[..A_HEAD]);
            assert_eq!(received(&got).0.len(), got[A_JOURNEYS] as usize);
            (stopped, fewest) = (stopped + 1, fewest.min(got[A_STEPS_K]));
        }
        // and the plan after it is whole
        assert_eq!(t.plan(&sent), whole);
    }
    println!("300 plans of {},000 steps told to stop from another thread: {stopped} stopped (the soonest after {fewest},000 steps), {late} done before the word came", whole[A_STEPS_K]);
    assert!(stopped >= 100 && fewest * 4 < whole[A_STEPS_K], "{stopped} stopped, the soonest after {fewest},000 of {},000 steps", whole[A_STEPS_K]);
}

std::thread_local! {
    /// What the thread's next call to plan does where it begins to read its arrays (`reading`): nothing, but in the
    /// one test that holds a call there.
    static AT_READING: std::cell::RefCell<Option<Box<dyn Fn()>>> = const { std::cell::RefCell::new(None) };
}

std::thread_local! {
    /// How many readings this thread's calls have made: each of a caller's arrays (`numbers`) and each query made
    /// of them (`read`). For the one test that holds a call's take to come before them.
    static READINGS: std::cell::Cell<u32> = const { std::cell::Cell::new(0) };
}

/// Called by `numbers` and by `read`, in a test's build alone.
pub(crate) fn read_one() {
    READINGS.with(|n| n.set(n.get() + 1));
}

/// Called by `atlas_transit_plan` where it begins to read its arrays, in a test's build alone.
pub(crate) fn reading() {
    AT_READING.with(|then| {
        if let Some(then) = then.borrow().as_ref() {
            then()
        }
    });
}

/// A stop said once a call to plan has begun is that call's, while its arrays are still being read too (an outline
/// of a million corners is read for a while): the timetable is the call's from its first line. The call is held
/// here where it begins to read (`reading`), the stop is said, and the call let go: its plan ends at its first
/// look, which is as it begins (not a step taken), stopped, with nothing found, where it once ran whole because
/// nobody had the planner yet when the word came. Meanwhile the timetable is busy for another plan and for its
/// memory, and a call refused for its own arguments is refused for them first, as ever, and leaves the timetable
/// to whoever has it. After it the next plan is whole; and a call that had the timetable and is refused for its
/// own arguments gives it back.
///
/// And the take is before the reading, all of it: held where the timetable has just become the call's, the call
/// has read none of its arrays yet, and it reads its four and makes the query of them after. (Nothing held that:
/// with the take, and the pause beside it, moved to after the query is made, every check here passed, and a stop
/// said while an outline of a million corners is collected was lost again.)
#[test]
fn a_stop_said_while_a_call_reads_its_arrays_is_that_calls() {
    use std::sync::mpsc::channel;
    struct Shared(*mut AtlasTransit);
    // SAFETY: the interface's own word: a stop from any thread, and a plan that meets a plan under way is refused
    unsafe impl Sync for Shared {}
    let b = bytes("utrecht-20261117.tt");
    let tt = Timetable::open(&b).unwrap();
    let t = Open::of(&b);
    let shared = Shared(t.0);
    let sent = send(&a_long_question(&tt));
    let whole = t.plan(&sent);
    assert!(whole.len() > A_HEAD + J_HEAD && whole[A_CUT_SHORT] == 0 && whole[A_STEPS_K] > 100, "{:?}", &whole[..A_HEAD.min(whole.len())]);
    for round in 0..20 {
        let got = std::thread::scope(|scope| {
            // (the two ends this thread holds are the scope's own: where a check below fails, they go with it, and
            // the call held is let go, which a panic through the interface could not be)
            let ((there, is_there), (go, may_go)) = (channel::<u32>(), channel::<()>());
            let (shared, sent) = (&shared, &sent);
            let planning = scope.spawn(move || {
                AT_READING.with(|then| {
                    *then.borrow_mut() = Some(Box::new(move || {
                        let _ = there.send(READINGS.with(|n| n.get()));
                        let _ = may_go.recv();
                    }))
                });
                let got = plan_on(shared.0, sent);
                AT_READING.with(|then| *then.borrow_mut() = None);
                (got, READINGS.with(|n| n.get()))
            });
            let read_before = is_there.recv().unwrap();
            // the call is under way and reads: the timetable is its own
            // SAFETY (here and below): an open timetable; the flag is read by any thread, as an atomic is
            assert_eq!(unsafe { &(*shared.0).doing }.load(Ordering::Acquire), PLANNING, "round {round}");
            assert_eq!(plan_on(shared.0, sent), Err(BUSY));
            assert_eq!(unsafe { atlas_transit_trim(shared.0) }, BUSY);
            let mut out = [0i32; 4];
            assert_eq!(unsafe { atlas_transit_plan(shared.0, sent.query.as_ptr(), Q_NEEDED - 1, null(), 0, null(), 0, null(), 0, out.as_mut_ptr(), 4) }, UNREADABLE);
            assert_eq!(unsafe { atlas_transit_plan(shared.0, sent.query.as_ptr(), sent.query.len(), sent.from.as_ptr(), sent.from.len(), sent.to.as_ptr(), sent.to.len(), sent.wishes.as_ptr(), sent.wishes.len(), out.as_mut_ptr(), 4) }, NO_ROOM);
            assert_eq!(unsafe { &(*shared.0).doing }.load(Ordering::Acquire), PLANNING, "round {round}");
            unsafe { atlas_transit_stop(shared.0) };
            go.send(()).unwrap();
            let (got, read) = planning.join().unwrap();
            // the timetable was the call's before it read anything: its four arrays and the query made of them
            // come after
            assert_eq!(read - read_before, 5, "round {round}: of the call's five readings, {} came after its take", read - read_before);
            got.unwrap()
        });
        assert_eq!((got[A_CUT_SHORT], got[A_JOURNEYS], got.len()), (CUT_STOPPED, 0, A_HEAD), "round {round}: {:?}", &got[..A_HEAD]);
        // (its first look is as it begins, before a wish is read: the word was there before the plan began)
        assert_eq!((got[A_STEPS_K], got[A_SEARCHES]), (0, 0), "round {round}: stopped after {},000 of {},000 steps", got[A_STEPS_K], whole[A_STEPS_K]);
        // the timetable is nobody's again, and the plan after it is whole
        assert_eq!(unsafe { &(*shared.0).doing }.load(Ordering::Acquire), IDLE);
        assert_eq!(t.plan(&sent), whole);
    }
    // a call that had the timetable and is refused for its own arguments gives it back
    let mut out = [0i32; 4];
    // SAFETY: an open timetable; arrays with their lengths; room for four numbers
    unsafe {
        assert_eq!(atlas_transit_plan(t.0, sent.query.as_ptr(), Q_NEEDED - 1, null(), 0, null(), 0, null(), 0, out.as_mut_ptr(), 4), UNREADABLE);
        assert_eq!((*t.0).doing.load(Ordering::Acquire), IDLE);
        assert_eq!(atlas_transit_plan(t.0, sent.query.as_ptr(), sent.query.len(), sent.from.as_ptr(), sent.from.len(), sent.to.as_ptr(), sent.to.len(), sent.wishes.as_ptr(), sent.wishes.len(), out.as_mut_ptr(), 4), NO_ROOM);
        assert_eq!((*t.0).doing.load(Ordering::Acquire), IDLE);
    }
    assert_eq!(t.plan(&sent), whole);
}

/// One plan held where its call begins to read its arrays (`reading`), a stop said then, and the call let go: the
/// plan's answer.
fn told_to_stop_while_it_reads(t: *mut AtlasTransit, sent: &Sent) -> Vec<i32> {
    use std::sync::mpsc::channel;
    struct Shared(*mut AtlasTransit);
    // SAFETY: the interface's own word: a stop from any thread
    unsafe impl Sync for Shared {}
    let shared = Shared(t);
    std::thread::scope(|scope| {
        let ((there, is_there), (go, may_go)) = (channel::<()>(), channel::<()>());
        let shared = &shared;
        let planning = scope.spawn(move || {
            AT_READING.with(|then| {
                *then.borrow_mut() = Some(Box::new(move || {
                    let _ = there.send(());
                    let _ = may_go.recv();
                }))
            });
            let got = plan_on(shared.0, sent);
            AT_READING.with(|then| *then.borrow_mut() = None);
            got
        });
        is_there.recv().unwrap();
        // SAFETY: an open timetable
        unsafe { atlas_transit_stop(shared.0) };
        go.send(()).unwrap();
        planning.join().unwrap().unwrap()
    })
}

/// A stop said while a call reads its arrays ends that call's plan as it begins, however short the plan is: a plan
/// looks once before it reads a wish, and not first after the 1,024 steps that lie between two looks. So the
/// answer is `CUT_STOPPED` with no journey and not a step taken, whatever was asked. Two questions that showed
/// otherwise while the first look came after 1,024 steps: on the small feed, from one stop to another, the whole
/// plan is a few hundred steps, and it never looked (it came back whole, cut short by nothing, as if no word had
/// been said); between two points 400 m apart in Utrecht the walk all the way is an option, and the plan, stopped
/// at a look in its search, gave it. After each the timetable is nobody's, and the same question is answered
/// whole.
#[test]
fn a_stop_said_while_a_call_reads_ends_the_shortest_plan_as_it_begins() {
    let (small, utrecht) = (bytes("tiny.tt"), bytes("utrecht-20261117.tt"));
    let tiny = Timetable::open(&small).unwrap();
    let stop = |id: &str| (0..tiny.stops()).find(|s| tiny.stop_text(*s, StopText::Id) == id).unwrap();
    let short = Query::new(Place::Stop(stop("A")), Place::Stop(stop("E")), 0, hm(6, 0));
    let steps = atlas_transit::Planner::new(tiny).unwrap().plan(&short).steps;
    assert!((100..atlas_transit::plan::LOOK_EVERY).contains(&steps), "the short question takes {steps} steps");
    let tt = Timetable::open(&utrecht).unwrap();
    let by = (0..tt.stops()).map(|s| tt.stop(s)).find(|s| s.kind == 0).unwrap();
    let near = Query::new(Place::Point { lat: by.lat + 18_000, lon: by.lon }, Place::Point { lat: by.lat - 18_000, lon: by.lon }, 0, hm(8, 0));
    for (what, b, q) in [("a plan of fewer steps than lie between two looks", &small, short), ("a walk all the way", &utrecht, near)] {
        let t = Open::of(b);
        let sent = send(&q);
        let whole = t.plan(&sent);
        assert!(whole[A_JOURNEYS] >= 1 && whole[A_CUT_SHORT] == 0, "{what}: {:?}", &whole[..A_HEAD]);
        for round in 0..5 {
            let got = told_to_stop_while_it_reads(t.0, &sent);
            assert_eq!((got[A_CUT_SHORT], got[A_JOURNEYS], got[A_STEPS_K], got.len()), (CUT_STOPPED, 0, 0, A_HEAD), "{what}, round {round}: {:?}", &got[..A_HEAD]);
            // SAFETY: an open timetable; the flag is read by any thread, as an atomic is
            assert_eq!(unsafe { &(*t.0).doing }.load(Ordering::Acquire), IDLE, "{what}, round {round}");
            assert_eq!(t.plan(&sent), whole, "{what}, round {round}");
        }
    }
}

/// A number outside what the header says it is held to is taken as the nearest inside: the answer is the bound's
/// own, number for number, and for each bound on a question where the number matters: a number inside gives
/// another answer, where one can be had cheaply. That number is the one beside the bound where that is cheap (the
/// least labels, bag, options, moments and rides, the most options), and one further in for the rest (five thousand
/// steps more, ten minutes of horizon, a fiftieth of the reach, twice or half the speed, a change of ten minutes):
/// there the answer shows that the bound's number matters, not where the bound lies to the unit. No query is
/// refused for one of these numbers too large or too small; for two that are no such number it is, the moment and
/// its window, which are what is asked about: past their bounds the query is refused, and at the bound answered.
/// What no answer shows, and where it is held instead: the most labels and the most steps (an answer that tells
/// them from fewer needs 512 MB, or minutes) by what a plan was given, in
/// `the_labels_and_the_steps_cross_over_their_whole_range`; the most seconds of a caller's walk (twelve days,
/// past every horizon) by the stops a place stands for, in the planner's `tests/tiny.rs`. Held here only as "a
/// number past the bound is answered as the bound is": the most a bag holds and the most rides (no question of
/// these files fills a bag of 16 or needs a seventeenth ride), the most moments (a window has no more than a
/// day's seconds), and the day and the longest change, where every number past the bound is answered alike
/// whatever it is (a day outside the file has no service, a change longer than the horizon is none): those two
/// bounds keep the sums in 32 bits.
#[test]
fn a_number_outside_its_bounds_is_the_nearest_inside() {
    let b = bytes("utrecht-20261117.tt");
    let tt = Timetable::open(&b).unwrap();
    let t = Open::of(&b);
    let with = |base: &Sent, at: usize, v: i32| {
        let mut sent = base.clone();
        sent.query[at] = v;
        t.plan(&sent)
    };
    let mut tried = 0;
    // outside is the bound; and `other`, inside, is not
    let mut held = |base: &Sent, at: usize, outside: i32, bound: i64, other: Option<i64>| {
        let at_bound = with(base, at, bound as i32);
        assert!(at_bound.len() >= A_HEAD, "number {at}: a query with {bound} was refused");
        assert_eq!(with(base, at, outside), at_bound, "number {at}: {outside} is not taken as {bound}");
        if let Some(other) = other {
            assert_ne!(with(base, at, other as i32), at_bound, "number {at}: {other} and {bound} give the same, so the question does not show the bound");
        }
        tried += 1;
    };
    let long = send(&a_long_question(&tt));
    // what an answer may cost, from below: 0 is the least of each
    held(&long, Q_LABELS, 0, MIN_LABELS as i64, Some(MIN_LABELS as i64 + 1));
    held(&long, Q_STEPS_K, 0, MIN_STEPS_K as i64, Some(MIN_STEPS_K as i64 + 5));
    held(&long, Q_BAG, 0, 1, Some(2));
    held(&long, Q_OPTIONS, 0, 1, Some(2));
    held(&long, Q_DEPARTURES, 0, 1, Some(2));
    held(&long, Q_MAX_RIDES, 0, 1, Some(2));
    // and from above. The most options are met by a day between the two busiest stops, with every moment
    // searched. No question here fills a bag of 16, and none can have more moments than a day has seconds, so of
    // those two the test holds only that a number past the bound is answered as the bound is.
    let mut busy: Vec<(u32, u32)> = (0..tt.stops()).filter(|s| tt.stop(*s).kind == 0).map(|s| (tt.routes_at(s).1 - tt.routes_at(s).0, s)).collect();
    busy.sort_unstable_by(|a, b| b.cmp(a));
    let mut day = Query::new(Place::Stop(busy[0].1), Place::Stop(busy[1].1), 0, hm(4, 0));
    (day.window, day.limits.departures) = (MAX_WINDOW, MAX_DEPARTURES);
    let day = send(&day);
    held(&day, Q_OPTIONS, i32::MAX, MAX_OPTIONS as i64, Some(MAX_OPTIONS as i64 - 1));
    let most = with(&day, Q_OPTIONS, i32::MAX);
    assert_eq!((most[A_JOURNEYS], most[A_CUT_SHORT]), (MAX_OPTIONS as i32, CUT_OPTIONS));
    held(&long, Q_BAG, i32::MAX, MAX_BAG as i64, None);
    held(&day, Q_DEPARTURES, i32::MAX, MAX_DEPARTURES as i64, None);
    held(&long, Q_MAX_RIDES, i32::MAX, MAX_RIDES as i64, None);
    // the horizon, followed whole: the answer says how far
    let mut whole = long.clone();
    (whole.query[Q_WHOLE], whole.query[Q_WINDOW]) = (1, 0);
    held(&whole, Q_HORIZON, 0, MIN_HORIZON as i64, Some(MIN_HORIZON as i64 + 600));
    held(&whole, Q_HORIZON, i32::MAX, MAX_HORIZON as i64, Some(MAX_HORIZON as i64 - 600));
    assert_eq!(with(&whole, Q_HORIZON, 0)[A_HORIZON], MIN_HORIZON as i32);
    assert_eq!(with(&whole, Q_HORIZON, i32::MAX)[A_HORIZON], MAX_HORIZON as i32);
    // between two points: how far a stop may be, and how fast one walks
    held(&long, Q_REACH_M, i32::MAX, MAX_REACH_M as i64, Some(MAX_REACH_M as i64 / 50));
    held(&long, Q_WALK_MM_S, 0, MIN_WALK_MM_S as i64, Some(2 * MIN_WALK_MM_S as i64));
    held(&long, Q_WALK_MM_S, i32::MAX, MAX_WALK_MM_S as i64, Some(MAX_WALK_MM_S as i64 / 2));
    held(&long, Q_CHANGE_S, i32::MAX, MAX_CHANGE_S as i64, Some(600));
    // on foot all the way between two points 400 m apart: the walk is an option, and its time says the speed
    let a = tt.stop(busy[0].1);
    let near = send(&Query::new(Place::Point { lat: a.lat + 500, lon: a.lon }, Place::Point { lat: a.lat + 36_500, lon: a.lon }, 0, hm(7, 0)));
    held(&near, Q_WALK_MM_S, 0, MIN_WALK_MM_S as i64, Some(2 * MIN_WALK_MM_S as i64));
    held(&near, Q_WALK_MM_S, i32::MAX, MAX_WALK_MM_S as i64, Some(MAX_WALK_MM_S as i64 / 2));
    // how far a stop may be, from above: from a point 60 km from every stop nothing is in reach, and between two
    // points 110 km apart nobody walks all the way (at the fastest walk, so that only the reach stands in the way)
    let mut far = Query::new(Place::Point { lat: a.lat + 5_400_000, lon: a.lon }, Place::Stop(busy[1].1), 0, hm(7, 0));
    far.walk_mm_s = MAX_WALK_MM_S;
    let mut apart = Query::new(Place::Point { lat: a.lat, lon: a.lon }, Place::Point { lat: a.lat + 9_900_000, lon: a.lon }, 0, hm(7, 0));
    apart.walk_mm_s = MAX_WALK_MM_S;
    for q in [far, apart] {
        let sent = send(&q);
        held(&sent, Q_REACH_M, i32::MAX, MAX_REACH_M as i64, None);
        assert_eq!(with(&sent, Q_REACH_M, i32::MAX)[A_JOURNEYS], 0);
    }
    // a wish's seconds count for a day at most: the cost of a journey by bus says so
    let mut dear = long.clone();
    assert_eq!((dear.wishes[0], dear.wishes[1]), (W_MODE, H_AVOID));
    dear.wishes[2] = i32::MAX;
    let (at_most, mut a_day) = (t.plan(&dear), dear.clone());
    a_day.wishes[2] = MAX_PENALTY as i32;
    assert_eq!(at_most, t.plan(&a_day));
    assert!(received(&at_most).0.iter().any(|j| j.penalty >= MAX_PENALTY), "no journey of the answer rides a bus");
    // The day, the time and the window, on the feed of seven days. A day too far is the farthest day there is:
    // it has no service, and the answer says that it is no day of the file's. The time and the window are what
    // is asked about, so past their bounds the query is refused and not answered for another moment; at the
    // bound it is answered: the third midnight for the time (the journeys leave on the fourth day), and a day's
    // window has more journeys than three hours' and none that leaves after it.
    let b = bytes("tiny.tt");
    let tiny = Timetable::open(&b).unwrap();
    let t = Open::of(&b);
    let with = |base: &Sent, at: usize, v: i32| {
        let mut sent = base.clone();
        sent.query[at] = v;
        t.asked(&sent)
    };
    let stop = |id: &str| (0..tiny.stops()).find(|s| tiny.stop_text(*s, StopText::Id) == id).unwrap();
    let week = send(&Query::new(Place::Stop(stop("A")), Place::Stop(stop("E")), 0, hm(6, 0)));
    for (at, outside, bound) in [(Q_DAY, i32::MAX, MAX_DAY as i32), (Q_DAY, i32::MIN, -MAX_DAY), (Q_TIME, i32::MAX, MAX_QUERY_TIME as i32), (Q_WINDOW, i32::MAX, MAX_WINDOW as i32)] {
        let at_bound = with(&week, at, bound).unwrap();
        let journeys = received(&at_bound).0;
        match at {
            Q_DAY => {
                assert_eq!(with(&week, at, outside).as_ref(), Ok(&at_bound), "number {at}: {outside} is not taken as {bound}");
                assert!(journeys.is_empty() && at_bound[A_CUT_SHORT] == CUT_OUTSIDE, "{:?}", &at_bound[..A_HEAD]);
            }
            _ => {
                for past in [bound + 1, outside] {
                    assert_eq!(with(&week, at, past), Err(UNREADABLE), "number {at}: {past} is past {bound}");
                }
                if at == Q_TIME {
                    assert!(journeys.iter().any(|j| j.depart >= bound && j.depart < bound + 86_400), "{journeys:?}");
                } else {
                    assert!(journeys.len() > received(&with(&week, at, 3 * 3600).unwrap()).0.len() && journeys.iter().all(|j| j.depart <= hm(6, 0) as i32 + bound), "{journeys:?}");
                }
            }
        }
        tried += 1;
    }
    // the horizon from above, arriving by: on Sunday evening the last bus from A to E left on Friday at 23:30. By
    // 23:00 that is inside two days and is the answer; by 23:59 it is not, however long a horizon is asked for
    let mut sunday = Query::new(Place::Stop(stop("A")), Place::Stop(stop("E")), 6, hm(23, 0));
    (sunday.arrive_by, sunday.limits.patient) = (true, false);
    let sunday = send(&sunday);
    let with = |base: &Sent, at: usize, v: i32| with(base, at, v).unwrap();
    let friday = received(&with(&sunday, Q_HORIZON, i32::MAX)).0;
    assert!(friday.len() == 1 && friday[0].depart == hm(23, 30) as i32 - 2 * 86_400, "{friday:?}");
    let mut later = sunday.clone();
    later.query[Q_TIME] = hm(23, 59) as i32;
    for (base, journeys) in [(&sunday, 1), (&later, 0)] {
        let at_bound = with(base, Q_HORIZON, MAX_HORIZON as i32);
        assert_eq!(with(base, Q_HORIZON, i32::MAX), at_bound);
        assert_eq!(at_bound[A_JOURNEYS], journeys);
        tried += 1;
    }
    assert_eq!(tried, 26);
}

// The bytes the tests' own thread asks for and gives back, as the planner's tests/memory.rs counts them: the
// system's allocator with a count, for the test of the working memory given back. (The library's own allocator,
// malloc, is not built into the tests; check.sh runs it.)
mod counted {
    use std::alloc::{GlobalAlloc, Layout, System};
    use std::cell::Cell;
    use std::sync::atomic::{AtomicUsize, Ordering::Relaxed};

    /// Where a count begins, so that bytes given back that were taken before it began pull nothing below zero.
    const START: usize = 1 << 48;
    static LIVE: AtomicUsize = AtomicUsize::new(START);
    /// A size in bytes, and how many pieces of just that size were asked for while counting (`pieces_of`).
    static WATCHED: AtomicUsize = AtomicUsize::new(0);
    static PIECES: AtomicUsize = AtomicUsize::new(0);

    thread_local! {
        static ON: Cell<bool> = const { Cell::new(false) };
    }

    struct Counting;

    fn on() -> bool {
        ON.try_with(|c| c.get()).unwrap_or(false)
    }

    // (the system's allocator, with the bytes counted)
    unsafe impl GlobalAlloc for Counting {
        unsafe fn alloc(&self, l: Layout) -> *mut u8 {
            if on() {
                LIVE.fetch_add(l.size(), Relaxed);
                if l.size() == WATCHED.load(Relaxed) {
                    PIECES.fetch_add(1, Relaxed);
                }
            }
            unsafe { System.alloc(l) }
        }
        unsafe fn dealloc(&self, p: *mut u8, l: Layout) {
            if on() {
                LIVE.fetch_sub(l.size(), Relaxed);
            }
            unsafe { System.dealloc(p, l) }
        }
        unsafe fn realloc(&self, p: *mut u8, l: Layout, new: usize) -> *mut u8 {
            if on() {
                LIVE.fetch_add(new, Relaxed);
                LIVE.fetch_sub(l.size(), Relaxed);
                if new == WATCHED.load(Relaxed) {
                    PIECES.fetch_add(1, Relaxed);
                }
            }
            unsafe { System.realloc(p, l, new) }
        }
    }

    #[global_allocator]
    static COUNTING: Counting = Counting;

    /// How many bytes more (or, below zero, fewer) this thread holds after `f` than before. One count at a time.
    pub fn held_by(f: impl FnOnce()) -> isize {
        static ONE_AT_A_TIME: std::sync::Mutex<()> = std::sync::Mutex::new(());
        let _one = ONE_AT_A_TIME.lock().unwrap_or_else(|poisoned| poisoned.into_inner());
        LIVE.store(START, Relaxed);
        ON.with(|c| c.set(true));
        f();
        ON.with(|c| c.set(false));
        LIVE.load(Relaxed) as isize - START as isize
    }

    /// How many pieces of just `bytes` this thread asks for in `f`, new or grown to that, and how many bytes
    /// more it holds after `f` than before.
    pub fn pieces_of(bytes: usize, f: impl FnOnce()) -> (usize, isize) {
        // (set before the count is on, and by this test alone: `held_by` takes the tests one at a time)
        WATCHED.store(bytes, Relaxed);
        PIECES.store(0, Relaxed);
        let held = held_by(f);
        WATCHED.store(0, Relaxed);
        (PIECES.load(Relaxed), held)
    }
}

/// A timetable gives its working memory back when asked (the app's screen was left, the system asks for memory):
/// all that a plan left held, to the byte. Nothing of an answer is among it: the answer is its caller's, and what
/// the plan held of it while it wrote is given back before the plan returns. The next plan takes the same memory
/// anew and answers the same. No timetable gives nothing back, and says that it is none.
#[test]
fn a_timetable_gives_its_working_memory_back() {
    let b = bytes("utrecht-20261117.tt");
    let tt = Timetable::open(&b).unwrap();
    let t = Open::of(&b);
    let sent = send(&a_long_question(&tt));
    // SAFETY (here and below): an open timetable; four arrays with their lengths; room for the answer, made
    // before anything is counted
    let room = unsafe { atlas_transit_answer_most(sent.query.as_ptr(), sent.query.len()) };
    let mut out = vec![0i32; room];
    let plan = |out: &mut Vec<i32>| unsafe { atlas_transit_plan(t.0, sent.query.as_ptr(), sent.query.len(), sent.from.as_ptr(), sent.from.len(), sent.to.as_ptr(), sent.to.len(), sent.wishes.as_ptr(), sent.wishes.len(), out.as_mut_ptr(), out.len()) };
    let mut n = 0;
    let first = counted::held_by(|| n = plan(&mut out));
    assert!(n as usize > A_HEAD + J_HEAD && first > 500_000, "{n} numbers, {first} bytes");
    let whole = out[..n as usize].to_vec();
    // planned again, nothing more is held; given back, all of it
    assert_eq!(counted::held_by(|| assert_eq!(plan(&mut out), n)), 0);
    let back = -counted::held_by(|| assert_eq!(unsafe { atlas_transit_trim(t.0) }, 1));
    println!("a plan on Utrecht's day left {first} bytes held, and {back} were given back; its answer of {n} numbers is the caller's");
    assert_eq!(back, first);
    // nothing more is there to give back, and no timetable has nothing
    assert_eq!(counted::held_by(|| assert_eq!(unsafe { atlas_transit_trim(t.0) }, 1)), 0);
    assert_eq!(unsafe { atlas_transit_trim(null_mut()) }, NO_TIMETABLE);
    // and the next plan takes anew what was given back, to the byte, and answers the same
    out.fill(0);
    assert_eq!(counted::held_by(|| assert_eq!(plan(&mut out), n)), back);
    assert_eq!(out[..n as usize], whole);
}

/// The bits of an answer's `A_CUT_SHORT` are of three kinds, and `CUT_CAPS` is the caps' and no other: every cap
/// the planner names, without the word that a plan was stopped; nothing of `CUT_STOPPED` or `CUT_OUTSIDE`; and the
/// three together are every bit an answer can have. So whoever reads an answer writes no mask by hand. Held on
/// answers of each kind: one that met a cap, one that was stopped, one whose days pass the file's and met none.
#[test]
fn the_caps_bits_are_one_number_and_the_other_two_are_none_of_them() {
    let caps = Answer::CAPS.iter().map(|c| c.0 as i32).filter(|bit| *bit != CUT_STOPPED).fold(0, |all, bit| all | bit);
    assert_eq!(CUT_CAPS, caps);
    assert_eq!(caps.count_ones() as usize, Answer::CAPS.len() - 1);
    assert_eq!((CUT_CAPS & CUT_STOPPED, CUT_CAPS & CUT_OUTSIDE, CUT_STOPPED & CUT_OUTSIDE), (0, 0, 0));
    assert_eq!(CUT_CAPS | CUT_STOPPED | CUT_OUTSIDE, (Answer::CAPS.iter().fold(0, |all, c| all | c.0) | Answer::OUTSIDE) as i32);
    let b = bytes("tiny.tt");
    let tt = Timetable::open(&b).unwrap();
    let t = Open::of(&b);
    let ask = |q: &Query| {
        let sent = send(q);
        // SAFETY: an open timetable; four arrays with their lengths; room for the answer
        let room = unsafe { atlas_transit_answer_most(sent.query.as_ptr(), sent.query.len()) };
        let mut out = vec![0i32; room];
        let n = unsafe { atlas_transit_plan(t.0, sent.query.as_ptr(), sent.query.len(), sent.from.as_ptr(), sent.from.len(), sent.to.as_ptr(), sent.to.len(), sent.wishes.as_ptr(), sent.wishes.len(), out.as_mut_ptr(), out.len()) };
        assert!(n >= A_HEAD as i32, "{n}");
        (out[A_CUT_SHORT], out[A_JOURNEYS])
    };
    let served: Vec<u32> = (0..tt.stops()).filter(|s| tt.stop(*s).kind == 0 && tt.routes_at(*s).0 != tt.routes_at(*s).1).collect();
    let (a, z) = (served[0], served[served.len() - 1]);
    // a day in the middle of the file, whole: no bit
    let mut q = Query::new(Place::Stop(a), Place::Stop(z), 3, 8 * 3600);
    q.limits.horizon = 3600;
    assert_eq!(ask(&q).0, 0);
    // the day after the file's last: the days' bit alone, and no cap
    q.day = tt.days() as i32;
    let (cut, journeys) = ask(&q);
    assert_eq!((cut, cut & CUT_CAPS, journeys), (CUT_OUTSIDE, 0, 0));
    // one option allowed over a window of a day: a cap, and its bit is one of the caps'
    q.day = 3;
    (q.window, q.limits.options, q.limits.horizon) = (86_400, 1, 86_400);
    let (cut, _) = ask(&q);
    assert!(cut & CUT_CAPS != 0 && cut & CUT_STOPPED == 0, "{cut}");
}

/// A plan asks for the room of its answer once, at what `atlas_transit_answer_most` says of the query, 4 bytes a
/// number, and gives it back before it returns: so what the answer takes beside the caller's own array is that
/// and no more, as the header says. (A list left to grow as the answer is written would be asked for again and
/// again, each time at twice the size, the old held beside the new while it is copied: up to more than twice what
/// the header says.) Held on a question whose room is no power of two, with a long answer and with none, and each
/// in an array of the caller's that is as long as the room and in one that is longer: a plan that asked by the
/// caller's room would take 16 MB beside an array of 16 MB, for an answer the header gives 1.4 MB at the most.
#[test]
fn a_plan_asks_for_its_answers_room_once() {
    let b = bytes("utrecht-20261117.tt");
    let tt = Timetable::open(&b).unwrap();
    let t = Open::of(&b);
    let mut long = a_long_question(&tt);
    for (options, rides) in [(37, 5), (1000, 16), (1, 1)] {
        (long.limits.options, long.max_rides) = (options, rides);
        let sent = send(&long);
        // SAFETY (here and below): an open timetable; four arrays with their lengths; room for the answer
        let room = unsafe { atlas_transit_answer_most(sent.query.as_ptr(), sent.query.len()) };
        assert_eq!(room, A_HEAD + options as usize * (J_HEAD + (2 * rides as usize + 1) * L_LEN));
        assert!(!(room * 4).is_power_of_two());
        let mut out = vec![0i32; room];
        let plan = |out: &mut Vec<i32>| unsafe { atlas_transit_plan(t.0, sent.query.as_ptr(), sent.query.len(), sent.from.as_ptr(), sent.from.len(), sent.to.as_ptr(), sent.to.len(), sent.wishes.as_ptr(), sent.wishes.len(), out.as_mut_ptr(), out.len()) };
        // (once before anything is counted: the working memory is the timetable's from then on)
        let n = plan(&mut out);
        assert!(n as usize >= A_HEAD && n as usize <= room, "{n}");
        let (pieces, held) = counted::pieces_of(room * 4, || assert_eq!(plan(&mut out), n));
        assert_eq!((pieces, held), (1, 0), "options {options}, rides {rides}: an answer of {n} numbers in room for {room}");
        // A caller's array longer than the query's answer can be (one array kept for every question, say): the
        // piece is still by what the answer can take, and none is asked for by what the caller has room for.
        let mut wide = vec![0i32; room + 1000];
        assert_eq!((plan(&mut wide), &wide[..n as usize]), (n, &out[..n as usize]));
        let (pieces, held) = counted::pieces_of(room * 4, || assert_eq!(plan(&mut wide), n));
        assert_eq!((pieces, held), (1, 0), "options {options}, rides {rides}: in room for {} numbers", wide.len());
        assert_eq!(counted::pieces_of(wide.len() * 4, || assert_eq!(plan(&mut wide), n)), (0, 0), "a piece as long as the caller's array");
    }
    // a query the plan refuses asks for no room
    let sent = send(&long);
    let room = unsafe { atlas_transit_answer_most(sent.query.as_ptr(), sent.query.len()) };
    let mut out = vec![0i32; room];
    let refused = |out: &mut Vec<i32>| unsafe { atlas_transit_plan(t.0, sent.query.as_ptr(), sent.query.len(), sent.from.as_ptr(), sent.from.len(), sent.to.as_ptr(), sent.to.len(), sent.wishes.as_ptr(), sent.wishes.len(), out.as_mut_ptr(), out.len() - 1) };
    assert_eq!(counted::pieces_of(room * 4, || assert_eq!(refused(&mut out), NO_ROOM)), (0, 0));
}

/// What a panic says is one line with a 0 after it, as C ends a string: `atlas_transit: panic at <file>:<line>`.
/// On a phone the standard error is closed, and the line goes to the crash's record (bionic's abort message, which
/// takes a C string): so the 0 is there whatever the file's name, a name too long keeps its end, and no letter is
/// cut in two.
#[test]
fn a_panic_says_where_in_one_line() {
    let said = |at: Option<(&str, u32)>| {
        let mut buf = [0xAAu8; PANIC_LINE];
        let n = panic_line(at, &mut buf);
        assert!(n < PANIC_LINE && buf[n] == 0, "{at:?}: {n}");
        assert!(!buf[..n].contains(&0) && !buf[..n].contains(&b'\n'), "{at:?}");
        String::from_utf8(buf[..n].to_vec()).unwrap()
    };
    assert_eq!(said(Some(("src/plan.rs", 2410))), "atlas_transit: panic at src/plan.rs:2410");
    assert_eq!(said(Some(("src/lib.rs", 0))), "atlas_transit: panic at src/lib.rs:0");
    assert_eq!(said(Some(("a.rs", u32::MAX))), "atlas_transit: panic at a.rs:4294967295");
    assert_eq!(said(None), "atlas_transit: panic");
    // a path longer than the line holds: its end stays, with the line's number, and the line is full to the last byte
    let long = format!("{}/planner/src/plan.rs", "a/very/long/way/to".repeat(20));
    let line = said(Some((&long, 77)));
    assert!(line.starts_with("atlas_transit: panic at ") && line.ends_with("/planner/src/plan.rs:77") && line.len() == PANIC_LINE - 1, "{line}");
    // (and one whose cut would fall inside a letter of two bytes gives that letter up whole)
    for pad in 0..4 {
        let odd = format!("{}{}/plan.rs", "é".repeat(200), "x".repeat(pad));
        let line = said(Some((&odd, 4_000_000_000)));
        assert!(line.ends_with(&format!("éé{}/plan.rs:4000000000", "x".repeat(pad))), "{line}");
        assert_eq!(line.len(), PANIC_LINE - 1 - pad % 2, "{line}");
    }
}

/// The library's own allocator (src/lib.rs, `memory`), asked directly: the tests' memory is the standard
/// library's, and nothing an app or the C program calls asks for memory aligned past 16 bytes (no type of the
/// planner or of this library is), so the branch for that would never run before a type one day needed it. Every
/// piece is aligned as asked, keeps what was written to it when it grows and when it shrinks, and can be written
/// whole. Forty pieces of each size and alignment are held at once: memory aligned by chance is not forty times.
///
/// And two things that writing and reading a piece cannot show, the allocator counts for this test alone
/// (`memory::HELD`, `memory::COPIED`): every piece taken is given back, a piece that was moved among them (a leak
/// reads and writes as well as anything); and a piece that is moved is read for no byte more than it has (a copy
/// of the new size from a smaller piece reads what is not its own, and by chance nothing notices).
#[test]
fn the_librarys_own_allocator_gives_what_is_asked() {
    use core::alloc::{GlobalAlloc, Layout};
    use std::sync::atomic::Ordering::Relaxed;
    let a = memory::Malloc;
    let held = || memory::HELD.load(Relaxed);
    assert_eq!(held(), 0, "nothing but this test asks the library's own allocator");
    let fill = |p: *mut u8, from: usize, to: usize, salt: usize| {
        for i in from..to {
            // SAFETY: within a piece of at least `to` bytes
            unsafe { p.add(i).write((i * 31 + salt) as u8) };
        }
    };
    let holds = |p: *mut u8, to: usize, salt: usize| (0..to).all(|i| unsafe { p.add(i).read() } == (i * 31 + salt) as u8);
    for align in [1usize, 2, 4, 8, 16, 32, 64, 4096] {
        for size in [1usize, 24, 1000, 70_000] {
            let l = Layout::from_size_align(size, align).unwrap();
            let mut pieces: Vec<*mut u8> = Vec::new();
            for salt in 0..40 {
                // SAFETY: a layout with a size above 0
                let p = unsafe { a.alloc(l) };
                assert!(!p.is_null() && p as usize % align == 0, "{size} bytes aligned to {align}: {p:?}");
                fill(p, 0, size, salt);
                pieces.push(p);
            }
            assert_eq!(held(), 40, "{size} bytes aligned to {align}");
            for (salt, p) in pieces.iter_mut().enumerate() {
                assert!(holds(*p, size, salt), "{size} bytes aligned to {align}: written over by a later piece");
                // larger, then smaller than it began
                let mut now = size;
                for to in [size * 3 + 5, size.div_ceil(2)] {
                    memory::COPIED.store(usize::MAX, Relaxed);
                    // SAFETY: a piece of this allocator's with the layout it has now, and a new size above 0
                    let q = unsafe { a.realloc(*p, Layout::from_size_align(now, align).unwrap(), to) };
                    assert!(!q.is_null() && q as usize % align == 0, "{now} bytes aligned to {align}, then {to}: {q:?}");
                    let kept = now.min(to);
                    // moved by this library where malloc's own realloc cannot keep the alignment: the old piece
                    // read for what both hold and given back
                    assert_eq!(memory::COPIED.load(Relaxed), if align > 16 { kept } else { usize::MAX }, "{now} bytes aligned to {align}, then {to}");
                    assert_eq!(held(), 40, "{now} bytes aligned to {align}, then {to}: a piece that was moved is still held");
                    assert!(holds(q, kept, salt), "{now} bytes aligned to {align}, then {to}: not what was written");
                    fill(q, kept, to, salt);
                    assert!(holds(q, to, salt));
                    (*p, now) = (q, to);
                }
            }
            for p in pieces {
                // SAFETY: a piece of this allocator's, with the layout it has now
                unsafe { a.dealloc(p, Layout::from_size_align(size.div_ceil(2), align).unwrap()) };
            }
            assert_eq!(held(), 0, "{size} bytes aligned to {align}: not every piece was given back");
        }
    }
}
