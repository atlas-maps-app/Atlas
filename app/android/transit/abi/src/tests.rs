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
use atlas_transit::Journey;
use std::ptr::{null, null_mut};

fn bytes(name: &str) -> Vec<u8> {
    std::fs::read(format!("{}/../planner/tests/data/{name}", env!("CARGO_MANIFEST_DIR"))).unwrap()
}

/// A timetable opened through the interface, closed when it goes.
struct Open(*mut AtlasTransit);

impl Open {
    fn of(b: &[u8]) -> Open {
        let mut why = -7;
        // SAFETY: the bytes outlive every Open made of them here, which the tests see to
        let t = unsafe { atlas_transit_open(b.as_ptr(), b.len(), 0, &mut why) };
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
    /// A plan as an app makes one: the numbers in, the answer's length out, then the answer copied to a buffer of
    /// that length.
    fn plan(&self, sent: &Sent) -> Vec<i32> {
        // SAFETY: an open timetable, used by this thread alone; four arrays with their lengths
        let n = unsafe { atlas_transit_plan(self.0, sent.query.as_ptr(), sent.query.len(), sent.from.as_ptr(), sent.from.len(), sent.to.as_ptr(), sent.to.len(), sent.wishes.as_ptr(), sent.wishes.len()) };
        let mut out = vec![i32::MIN; n];
        // SAFETY: room for `n` numbers
        assert_eq!(unsafe { atlas_transit_answer(self.0, out.as_mut_ptr(), n) }, n);
        out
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
    for words in ["3 a generic node, 4 a boarding area", "-1 is a latitude and a longitude like any other", "built for 64-bit targets alone", "after every other call on that timetable has returned", "a second atlas_transit_plan on that timetable is refused (0), and so are atlas_transit_answer", "atlas_transit_trim (0: the memory is in use)"] {
        assert!(said.contains(words), "the header no longer says: {words}");
    }
    // what the planner takes where a number is left out, and what the labels cost at their cap and at the most:
    // the header's own figures, worked out here from the planner's
    let own = Query::new(Place::Stop(0), Place::Stop(0), 0, 0);
    let mb = |labels: u32| labels as usize * LABEL_BYTES / 1_000_000;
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
        "measured once (November 2026, on the Netherlands' timetable of 16 November, 28 days) and no test holds them".to_string(),
        "a place stood for more than ATLAS_TRANSIT_MAX_ENDS stops".to_string(),
        "the planner's own 100,000,000 is seconds".to_string(),
    ] {
        assert!(said.contains(&words), "the header no longer says: {words}");
    }
    assert_eq!((own.limits.labels, own.limits.steps), (2_000_000, 100_000_000));
    // and each function the library gives is declared there
    for function in ["abi", "open", "close", "number", "text", "meta", "plan", "stop", "answer", "trim"] {
        assert!(header.contains(&format!("atlas_transit_{function}(")), "{function}");
    }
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
/// short, and what the search did. Both planners are asked the same questions in the same order.
#[test]
fn an_answer_crosses_whole() {
    let mut seen = [0usize; 6];
    let mut caps = [0usize; 8];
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
            let sent = send(&q);
            let own = planner.plan(&q);
            let v = t.plan(&sent);
            assert!(v.len() >= A_HEAD, "{name}, query {i}: refused: {q:?}");
            let (journeys, head) = received(&v);
            assert_eq!(journeys, own.journeys, "{name}, query {i}: {q:?}");
            assert_eq!(head, head_of(&own), "{name}, query {i}: {q:?}");
            // (what the queries were: enough of each kind for the check to mean something)
            seen[0] += !own.journeys.is_empty() as usize;
            seen[1] += own.cut_short as usize;
            assert_eq!(own.cut_short, v[A_CUT_SHORT] != 0);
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
    assert!(seen[0] > 3000 && seen[1] > 300 && seen[2] > 50_000 && seen[3] > 10_000 && seen[4] > 6000 && seen[5] > 30_000, "{seen:?}");
    // which cap an answer met crosses too, a bit each: the caps these queries meet, by how many answers
    println!("{:?}", Answer::CAPS.iter().zip(caps.iter()).map(|(cap, n)| (cap.1, *n)).collect::<Vec<_>>());
    assert!(caps.iter().filter(|n| **n > 0).count() >= 4, "{caps:?}");
}

/// An answer's first numbers, as the header says them, from the planner's own answer.
fn head_of(own: &Answer) -> [i32; A_HEAD] {
    [own.journeys.len() as i32, own.cut_by as i32, own.horizon as i32, own.searches as i32, own.labels as i32, own.steps.div_ceil(1000) as i32, own.later as i32, 0]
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
    let t = Open::of(&b);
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
}

/// A query that cannot be read is refused whole: 0, and no answer. Each case here is a query that is planned as it
/// should be, and then the same with one thing wrong.
#[test]
fn a_query_that_cannot_be_read_is_refused() {
    let b = bytes("edges.tt");
    let tt = Timetable::open(&b).unwrap();
    let t = Open::of(&b);
    let stop = |id: &str| (0..tt.stops()).find(|s| tt.stop_text(*s, StopText::Id) == id).unwrap() as i32;
    let good = Sent { query: vec![P_STOP, stop("WA"), 0, P_STOP, stop("WZ"), 0, 0, hm(7, 55) as i32], ..Sent::default() };
    let planned = |s: &Sent| {
        let v = t.plan(s);
        assert!(v.is_empty() || v.len() >= A_HEAD);
        // (nothing of an answer before is left where a query is refused)
        // SAFETY: an open timetable; no buffer, so nothing is written
        assert_eq!(unsafe { atlas_transit_answer(t.0, null_mut(), 0) }, v.len());
        !v.is_empty()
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

/// Null where a pointer is asked for, a buffer shorter than the answer, an array that is not there: no harm, and
/// what could be given is given.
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
        assert_eq!(atlas_transit_plan(none, q.as_ptr(), q.len(), null(), 0, null(), 0, null(), 0), 0);
        let mut out = [5i32; 4];
        assert_eq!(atlas_transit_answer(none, out.as_mut_ptr(), 4), 0);
        assert_eq!(out, [5; 4]);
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
        let whole = A_HEAD + J_HEAD + 3 * L_LEN;
        let dangling = core::ptr::NonNull::<i32>::dangling().as_ptr() as *const i32;
        assert_eq!(atlas_transit_plan(t.0, q.as_ptr(), q.len(), null(), 0, null(), 0, null(), 0), whole);
        assert_eq!(atlas_transit_plan(t.0, q.as_ptr(), q.len(), dangling, 0, dangling, 0, dangling, 0), whole);
        assert_eq!(atlas_transit_plan(t.0, q.as_ptr(), q.len(), q.as_ptr().byte_add(1), 0, null(), 0, q.as_ptr().byte_add(3), 0), whole);
        let wish = [W_NO_WHEELCHAIR, H_NEVER, 0, 0];
        let walk = [stop("WA"), 60];
        let good: [&[i32]; 4] = [&q, &walk, &walk, &wish];
        let plan = |a: [(*const i32, usize); 4]| atlas_transit_plan(t.0, a[0].0, a[0].1, a[1].0, a[1].1, a[2].0, a[2].1, a[3].0, a[3].1);
        let sent = good.map(|a| (a.as_ptr(), a.len()));
        assert_eq!(plan(sent), whole);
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
                assert_eq!(plan(with), 0, "{name}: {why}");
                // (and a refused plan leaves no answer of the plan before)
                assert_eq!(atlas_transit_answer(t.0, null_mut(), 0), 0);
            }
        }
        let n = atlas_transit_plan(t.0, q.as_ptr(), q.len(), null(), 0, null(), 0, null(), 0);
        assert_eq!(n, whole);
        // the answer into no buffer, into one too short, into one just long enough, into a longer one
        assert_eq!(atlas_transit_answer(t.0, null_mut(), 100), n);
        assert_eq!(atlas_transit_answer(t.0, out.as_mut_ptr(), 0), n);
        assert_eq!(out, [5; 4]);
        assert_eq!(atlas_transit_answer(t.0, out.as_mut_ptr(), 2), n);
        assert_eq!(out, [1, 0, 5, 5]);
        let mut whole = vec![-9i32; n + 3];
        assert_eq!(atlas_transit_answer(t.0, whole.as_mut_ptr(), n), n);
        assert_eq!(whole[n..], [-9; 3]);
        let mut again = vec![-9i32; n + 3];
        assert_eq!(atlas_transit_answer(t.0, again.as_mut_ptr(), n + 3), n);
        assert_eq!(again, whole);
        assert_eq!(received(&whole[..n]).0.len(), 1);
        // and into a buffer that is no number's place nothing is written
        let mut bytes = [0x55u8; 64];
        let odd = bytes.as_mut_ptr().add(bytes.as_ptr().align_offset(4) + 1) as *mut i32;
        assert_eq!(atlas_transit_answer(t.0, odd, 8), n);
        assert_eq!(bytes, [0x55u8; 64]);
        // a place of walks with an empty array: no stop to begin at, so no journey, but a query all the same
        let walks = [P_WALKS, 0, 0, P_STOP, stop("WZ"), 0, 0, hm(7, 55) as i32];
        assert_eq!(atlas_transit_plan(t.0, walks.as_ptr(), walks.len(), null(), 0, null(), 0, null(), 0), A_HEAD);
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

/// A timetable whose index would take more memory than the caller allows is not opened, and the reason is its
/// own: to the byte what the planner says the index takes, and nothing or less than nothing is the library's own
/// bound.
#[test]
fn a_file_whose_index_would_pass_the_bound_is_not_opened() {
    for name in ["tiny.tt", "edges.tt", "waits.tt", "utrecht-20261117.tt"] {
        let b = bytes(name);
        let takes = Planner::index_bytes(&Timetable::open(&b).unwrap());
        assert!(takes > 100 && takes < i32::MAX as u64, "{name}: {takes}");
        for (most, opens) in [(takes as i32, true), (takes as i32 - 1, false), (1, false), (0, true), (-1, true), (i32::MIN, true), (i32::MAX, true)] {
            let mut why = -7;
            // SAFETY: the bytes with their length, and a number to write to
            let t = unsafe { atlas_transit_open(b.as_ptr(), b.len(), most, &mut why) };
            // SAFETY: what open gave, closed once (null closes nothing)
            unsafe { atlas_transit_close(t) };
            assert_eq!((!t.is_null(), why), (opens, if opens { OPENED } else { INDEX_TOO_LARGE }), "{name}: {takes} bytes, held to {most}");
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
                let v = t.plan(&send(&fuzz::query(&tt, &mut rng)));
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
            journeys += received(&t.plan(&send(&fuzz::query(&tt, &mut rng)))).0.len();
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
/// so is a reading of the answer and a giving back of the working memory (0, all three), and none touches what the
/// plan is writing. So three threads that plan the same question, read its answer and have the working memory
/// given back, with no lock between them, each get the whole answer or nothing. (How often two of them meet is
/// the machine's to say: on a busy one the three made their forty plans each almost one after the other, and
/// three refusals were seen where a quiet one sees a hundred thousand. So they go on until each kind of refusal
/// has been seen more than a hundred times among them.)
#[test]
fn a_plan_under_way_refuses_a_second_plan_and_a_reading() {
    use std::sync::atomic::{AtomicU32, Ordering::Relaxed};
    struct Shared(*mut AtlasTransit);
    // SAFETY: the interface's own word since this test: a plan or a reading that meets a plan under way is refused
    unsafe impl Sync for Shared {}
    let b = bytes("utrecht-20261117.tt");
    let tt = Timetable::open(&b).unwrap();
    let t = Open::of(&b);
    let shared = Shared(t.0);
    let sent = send(&a_long_question(&tt));
    let whole = t.plan(&sent);
    assert!(whole.len() > A_HEAD + J_HEAD && whole[A_CUT_SHORT] == 0 && whole[A_STEPS_K] > 100, "{:?}", &whole[..A_HEAD.min(whole.len())]);
    // the plans, the readings and the givings back refused so far, among the three
    let seen = [AtomicU32::new(0), AtomicU32::new(0), AtomicU32::new(0)];
    let counts = std::thread::scope(|scope| {
        let threads: Vec<_> = (0..3)
            .map(|_| {
                let (shared, sent, whole, seen) = (&shared, &sent, &whole, &seen);
                scope.spawn(move || {
                    let (mut planned, mut refused, mut read, mut unread, mut trimmed, mut untrimmed) = (0u32, 0u32, 0u32, 0u32, 0u32, 0u32);
                    let mut out = vec![0i32; whole.len()];
                    // (until this thread has made forty plans of its own, so that the three are at it together
                    // for the whole run and not one after the others have given up; and on until the refusals
                    // have been seen, 4,000 plans at the most, so that a library that refuses nothing fails
                    // the count below and does not run for ever)
                    while planned < 40 || (planned < 4000 && seen.iter().any(|kind| kind.load(Relaxed) <= 100)) {
                        // SAFETY: an open timetable and four arrays with their lengths
                        let n = unsafe { atlas_transit_plan(shared.0, sent.query.as_ptr(), sent.query.len(), sent.from.as_ptr(), sent.from.len(), sent.to.as_ptr(), sent.to.len(), sent.wishes.as_ptr(), sent.wishes.len()) };
                        if n == 0 {
                            refused += 1;
                            seen[0].fetch_add(1, Relaxed);
                            std::thread::yield_now();
                        } else {
                            assert_eq!(n, whole.len());
                            planned += 1;
                            // (after every tenth plan of its own a thread has the working memory given back,
                            // asking until no plan of the others' is under way: the plans after it make their
                            // lists anew, and answer the same)
                            while planned % 10 == 0 {
                                // SAFETY: an open timetable
                                match unsafe { atlas_transit_trim(shared.0) } {
                                    0 => {
                                        untrimmed += 1;
                                        seen[2].fetch_add(1, Relaxed);
                                    }
                                    _ => {
                                        trimmed += 1;
                                        break;
                                    }
                                }
                                std::thread::yield_now();
                            }
                        }
                        // SAFETY: an open timetable, and room for as many numbers as said
                        let m = unsafe { atlas_transit_answer(shared.0, out.as_mut_ptr(), out.len()) };
                        if m == 0 {
                            unread += 1;
                            seen[1].fetch_add(1, Relaxed);
                        } else {
                            assert_eq!((m, &out), (whole.len(), whole));
                            read += 1;
                        }
                        // (and it is asked for in the middle of the others' plans: where this thread's plan was
                        // refused, one of theirs is under way or just over)
                        if n == 0 {
                            // SAFETY: an open timetable
                            match unsafe { atlas_transit_trim(shared.0) } {
                                0 => {
                                    untrimmed += 1;
                                    seen[2].fetch_add(1, Relaxed);
                                }
                                _ => trimmed += 1,
                            }
                        }
                    }
                    [planned, refused, read, unread, trimmed, untrimmed]
                })
            })
            .collect();
        threads.into_iter().map(|h| h.join().unwrap()).fold([0u32; 6], |sum, one| core::array::from_fn(|k| sum[k] + one[k]))
    });
    println!("three threads at one timetable: {} plans made and {} refused, {} answers read and {} refused, its working memory given back {} times and {} times not", counts[0], counts[1], counts[2], counts[3], counts[4], counts[5]);
    assert!(counts[0] >= 120 && counts[1] > 100 && counts[2] > 0 && counts[3] > 100 && counts[4] >= 12 && counts[5] > 100, "{counts:?}");
    // and when all is quiet the answer is there, whole
    assert_eq!(t.plan(&sent), whole);
}

/// A plan can be stopped from another thread: the plan under way ends soon, gives what it has, and its answer says
/// that it was stopped, by that bit alone. A stop with no plan under way stops nothing: the plan that begins
/// afterwards runs whole, as does the plan after a stopped one.
#[test]
fn a_plan_is_stopped_from_another_thread() {
    struct Shared(*mut AtlasTransit);
    // SAFETY: the interface's own word: a stop from any thread, and a reading that meets a plan is refused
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
    let (mut stopped, mut late, mut refused, mut fewest) = (0, 0, 0, i32::MAX);
    for _ in 0..300 {
        let got = std::thread::scope(|scope| {
            let (shared, sent) = (&shared, &sent);
            let planning = scope.spawn(move || {
                // SAFETY: an open timetable and four arrays with their lengths
                let n = unsafe { atlas_transit_plan(shared.0, sent.query.as_ptr(), sent.query.len(), sent.from.as_ptr(), sent.from.len(), sent.to.as_ptr(), sent.to.len(), sent.wishes.as_ptr(), sent.wishes.len()) };
                let mut out = vec![i32::MIN; n];
                // (a refused plan has no answer of its own; and a reading may meet the other thread's look)
                while n > 0 {
                    // SAFETY: room for `n` numbers
                    match unsafe { atlas_transit_answer(shared.0, out.as_mut_ptr(), n) } {
                        0 => std::hint::spin_loop(),
                        m => {
                            assert_eq!(m, n);
                            break;
                        }
                    }
                }
                out
            });
            // the plan is under way once the answer before it can no longer be read
            while !planning.is_finished() && unsafe { atlas_transit_answer(shared.0, null_mut(), 0) } != 0 {
                std::hint::spin_loop();
            }
            unsafe { atlas_transit_stop(shared.0) };
            planning.join().unwrap()
        });
        if got.is_empty() {
            // (the plan met this thread's look at the answer, and was refused: I4)
            refused += 1;
        } else if got[A_CUT_SHORT] == 0 {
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
    println!("300 plans of {},000 steps told to stop from another thread: {stopped} stopped (the soonest after {fewest},000 steps), {late} done before the word came, {refused} refused", whole[A_STEPS_K]);
    assert!(stopped >= 100 && fewest * 4 < whole[A_STEPS_K], "{stopped} stopped, the soonest after {fewest},000 of {},000 steps", whole[A_STEPS_K]);
}

/// A number outside what the header says it is held to is taken as the nearest inside: the answer is the bound's
/// own, number for number, and for each bound on a question where the number matters: a number inside gives
/// another answer, where one can be had cheaply. That number is the one beside the bound where that is cheap (the
/// least labels, bag, options, moments and rides, the most options), and one further in for the rest (five thousand
/// steps more, ten minutes of horizon, a fiftieth of the reach, twice or half the speed, a change of ten minutes):
/// there the answer shows that the bound's number matters, not where the bound lies to the unit. No query is
/// refused for a number too large or too small.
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
    // the day, the time and the window, on the feed of seven days: a day too far has no service, a time past three
    // days is the third midnight (the answer leaves before the time asked for), a window past a day is a day
    let b = bytes("tiny.tt");
    let tiny = Timetable::open(&b).unwrap();
    let t = Open::of(&b);
    let with = |base: &Sent, at: usize, v: i32| {
        let mut sent = base.clone();
        sent.query[at] = v;
        t.plan(&sent)
    };
    let stop = |id: &str| (0..tiny.stops()).find(|s| tiny.stop_text(*s, StopText::Id) == id).unwrap();
    let week = send(&Query::new(Place::Stop(stop("A")), Place::Stop(stop("E")), 0, hm(6, 0)));
    for (at, outside, bound) in [(Q_DAY, i32::MAX, MAX_DAY as i32), (Q_DAY, i32::MIN, -MAX_DAY), (Q_TIME, i32::MAX, MAX_QUERY_TIME as i32), (Q_WINDOW, i32::MAX, MAX_WINDOW as i32)] {
        let at_bound = with(&week, at, bound);
        assert!(at_bound.len() >= A_HEAD);
        assert_eq!(with(&week, at, outside), at_bound, "number {at}: {outside} is not taken as {bound}");
        let journeys = received(&at_bound).0;
        match at {
            Q_DAY => assert!(journeys.is_empty()),
            Q_TIME => assert!(journeys.iter().any(|j| j.depart >= bound && j.depart < bound + 86_400), "{journeys:?}"),
            _ => assert!(journeys.len() > received(&with(&week, at, 3 * 3600)).0.len() && journeys.iter().all(|j| j.depart <= hm(6, 0) as i32 + bound), "{journeys:?}"),
        }
        tried += 1;
    }
    // the horizon from above, arriving by: on Sunday evening the last bus from A to E left on Friday at 23:30. By
    // 23:00 that is inside two days and is the answer; by 23:59 it is not, however long a horizon is asked for
    let mut sunday = Query::new(Place::Stop(stop("A")), Place::Stop(stop("E")), 6, hm(23, 0));
    (sunday.arrive_by, sunday.limits.patient) = (true, false);
    let sunday = send(&sunday);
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
}

/// A timetable gives its working memory back when asked (the app's screen was left, the system asks for memory):
/// what a plan left held, all but the answer, which stays to be read. The next plan takes the same memory anew and
/// answers the same. No timetable gives nothing back.
#[test]
fn a_timetable_gives_its_working_memory_back() {
    let b = bytes("utrecht-20261117.tt");
    let tt = Timetable::open(&b).unwrap();
    let t = Open::of(&b);
    let sent = send(&a_long_question(&tt));
    // SAFETY (here and below): an open timetable; four arrays with their lengths
    let plan = || unsafe { atlas_transit_plan(t.0, sent.query.as_ptr(), sent.query.len(), sent.from.as_ptr(), sent.from.len(), sent.to.as_ptr(), sent.to.len(), sent.wishes.as_ptr(), sent.wishes.len()) };
    let read = |n: usize| {
        let mut out = vec![0i32; n];
        assert_eq!(unsafe { atlas_transit_answer(t.0, out.as_mut_ptr(), n) }, n);
        out
    };
    let mut n = 0;
    let first = counted::held_by(|| n = plan());
    let whole = read(n);
    assert!(n > A_HEAD + J_HEAD && first > 500_000, "{n} numbers, {first} bytes");
    // planned again, nothing more is held; given back, all of it but the answer's own numbers
    assert_eq!(counted::held_by(|| assert_eq!(plan(), n)), 0);
    let back = -counted::held_by(|| assert_eq!(unsafe { atlas_transit_trim(t.0) }, 1));
    println!("a plan on Utrecht's day left {first} bytes held; {back} were given back, and the answer of {n} numbers stays");
    assert!(back > 500_000 && back <= first && first - back <= 8 * n as isize + 64, "{back} of {first}");
    // the answer stays to be read, nothing more is there to give back, and no timetable has nothing
    assert_eq!(read(n), whole);
    assert_eq!(counted::held_by(|| assert_eq!(unsafe { atlas_transit_trim(t.0) }, 1)), 0);
    assert_eq!(unsafe { atlas_transit_trim(null_mut()) }, 0);
    // and the next plan takes anew what was given back, to the byte, and answers the same
    assert_eq!(counted::held_by(|| assert_eq!(plan(), n)), back);
    assert_eq!(read(n), whole);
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
#[test]
fn the_librarys_own_allocator_gives_what_is_asked() {
    use core::alloc::{GlobalAlloc, Layout};
    let a = memory::Malloc;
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
            let mut held: Vec<*mut u8> = Vec::new();
            for salt in 0..40 {
                // SAFETY: a layout with a size above 0
                let p = unsafe { a.alloc(l) };
                assert!(!p.is_null() && p as usize % align == 0, "{size} bytes aligned to {align}: {p:?}");
                fill(p, 0, size, salt);
                held.push(p);
            }
            for (salt, p) in held.iter_mut().enumerate() {
                assert!(holds(*p, size, salt), "{size} bytes aligned to {align}: written over by a later piece");
                // larger, then smaller than it began
                let mut now = size;
                for to in [size * 3 + 5, size.div_ceil(2)] {
                    // SAFETY: a piece of this allocator's with the layout it has now, and a new size above 0
                    let q = unsafe { a.realloc(*p, Layout::from_size_align(now, align).unwrap(), to) };
                    assert!(!q.is_null() && q as usize % align == 0, "{now} bytes aligned to {align}, then {to}: {q:?}");
                    let kept = now.min(to);
                    assert!(holds(q, kept, salt), "{now} bytes aligned to {align}, then {to}: not what was written");
                    fill(q, kept, to, salt);
                    assert!(holds(q, to, salt));
                    (*p, now) = (q, to);
                }
            }
            for p in held {
                // SAFETY: a piece of this allocator's, with the layout it has now
                unsafe { a.dealloc(p, Layout::from_size_align(size.div_ceil(2), align).unwrap()) };
            }
        }
    }
}
