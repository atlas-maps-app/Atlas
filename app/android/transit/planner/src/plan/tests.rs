//! The search cut short at every one of its steps, on a feed written by hand. In this crate's own tests a plan may
//! be given fewer steps than a query can ask for (`LEAST_STEPS`), so a question that takes a few hundred steps is
//! asked once for every cap below its need, and the test reads what each answer says of why it was cut.
//!
//! The feed is tests/data/waits (packed to waits.tt; Monday 5 April 2027 is day 0, and the same runs on the 6th).
//! The buses of line K1 leave Druk A every two minutes from 08:00 to 09:28, 45 of them (K1_00 to K1_44), and are
//! at Druk B five minutes later. Line K2 leaves Druk C at 07:00 and at 09:40; its buses wait at C for whatever
//! arrives at B.

use super::*;
use crate::file::{StopText, TripText};
use crate::{How, Mode, Place, Query, What, Wish};

fn waits() -> std::vec::Vec<u8> {
    std::fs::read(concat!(env!("CARGO_MANIFEST_DIR"), "/tests/data/waits.tt")).unwrap()
}

fn hm(h: u32, m: u32) -> u32 {
    h * 3600 + m * 60
}

/// What reading a wish counts, asked of the reading alone (`Prefs::of`, with a count of this test's own): sixteen
/// stops, lines or trips looked at are a step, the header's number, written out here. A wish counts what it looks
/// at, whatever it finds; where a trip costs, the trips are gone over once more, however many wishes made them
/// cost; and what is left of one wish's sixteen counts with the next, so that the whole is told to the step.
#[test]
fn what_reading_a_wish_counts() {
    let b = std::fs::read(concat!(env!("CARGO_MANIFEST_DIR"), "/tests/data/utrecht-20261117.tt")).unwrap();
    let tt = Timetable::open(&b).unwrap();
    let p = Planner::new(tt).unwrap();
    let (stops, lines, trips) = (tt.stops() as u64, tt.lines() as u64, tt.trips() as u64);
    // (steps told, whether a trip costs)
    let read = |wishes: &[Wish]| {
        let mut told = 0u64;
        let prefs = Prefs::of(&tt, wishes, &p.ix.by_lat, &mut |steps| {
            told += steps;
            true
        });
        assert!(prefs.closed.is_none(), "nothing was closed, and the reading was not ended");
        (told, prefs.trip_cost.is_some())
    };
    let wish = |what: What, how: How| Wish { what, how };
    let (no_stop, no_line, no_trip) = (What::Stop { stop: tt.stops() + 5, through: false }, What::Line(tt.lines() + 5), What::Trip(tt.trips() + 5));
    assert_eq!(read(&[]), (0, false));
    assert_eq!(read(&[wish(no_stop.clone(), How::Avoid(60))]), (stops / 16, false));
    assert_eq!(read(&[wish(no_line.clone(), How::Avoid(60))]), (lines / 16, false));
    assert_eq!(read(&[wish(no_line.clone(), How::Prefer(60))]), (lines / 16, false));
    // a trip the file does not have, never taken or avoided: the trips are looked at, and none costs
    assert_eq!(read(&[wish(no_trip.clone(), How::Never)]), (trips / 16, false));
    assert_eq!(read(&[wish(no_trip.clone(), How::Avoid(60))]), (trips / 16, false));
    // preferred: every trip of the file costs, and the trips are gone over once more; once, for two such wishes
    assert_eq!(read(&[wish(no_trip.clone(), How::Prefer(60))]), (2 * trips / 16, true));
    assert_eq!(read(&[wish(no_trip.clone(), How::Prefer(60)), wish(no_trip.clone(), How::Prefer(30))]), (3 * trips / 16, true));
    // what is left of a wish's sixteen counts with the next: of each kind one, and three wishes over the lines,
    // whose steps each by itself are one fewer together
    let all = [wish(no_stop, How::Never), wish(no_line.clone(), How::Never), wish(no_trip, How::Never)];
    assert_eq!(read(&all), ((stops + lines + trips) / 16, false));
    let thrice = [wish(no_line.clone(), How::Never), wish(no_line.clone(), How::Avoid(60)), wish(no_line, How::Prefer(60))];
    assert_eq!(read(&thrice), (3 * lines / 16, false));
    assert!(3 * lines / 16 > 3 * (lines / 16), "{lines} lines: nothing is left over");
    // a wish by the kind of vehicle and one by the operator look at every line, as one that names a line does
    assert_eq!(read(&[wish(What::Mode(Mode::Bus), How::Avoid(60))]), (lines / 16, false));
    assert_eq!(read(&[wish(What::Operator(1 << 30), How::Avoid(60))]), (lines / 16, false));
    // A wish about wheelchairs looks at every trip and then at every stop (a stop that does not say takes its
    // station's word), and one about bicycles at every trip. Where a trip is found to cost, the trips are gone
    // over once more: whether one is, is the file's to say, and is read from it here.
    for (what, costs) in [
        (What::NoWheelchair, (0..tt.trips()).any(|t| tt.trip(t).wheelchair == 2)),
        (What::WheelchairUnknown, (0..tt.trips()).any(|t| tt.trip(t).wheelchair == 0)),
    ] {
        assert_eq!(read(&[wish(what.clone(), How::Avoid(60))]), ((trips + stops + if costs { trips } else { 0 }) / 16, costs), "{what:?}");
    }
    for (what, costs) in [(What::NoBicycles, (0..tt.trips()).any(|t| tt.trip(t).bicycles == 2)), (What::BicyclesUnknown, (0..tt.trips()).any(|t| tt.trip(t).bicycles == 0))] {
        assert_eq!(read(&[wish(what.clone(), How::Avoid(60))]), ((trips + if costs { trips } else { 0 }) / 16, costs), "{what:?}");
    }
    // (the stops of a wheelchair wish are a sixteenth of them in steps, and seen in the count: not lost in what
    // is left over of the trips')
    assert!(stops >= 16 && (trips + stops) / 16 > trips / 16);
}

/// The question asked with every cap on the steps from none to its need: for each, the answer's `cut_by`. And the
/// need itself, with which it is whole.
fn at_every_cap(p: &mut Planner, q: &Query) -> (std::vec::Vec<u32>, u64) {
    let whole = p.plan(q);
    assert!(!whole.cut_short && !whole.journeys.is_empty(), "{q:?}");
    let need = whole.steps;
    assert!(need < MIN_STEPS, "a question of {need} steps: no cap a query can ask for would cut it");
    let mut q = q.clone();
    let mut said = std::vec::Vec::new();
    for cap in 0..=need {
        q.limits.steps = cap;
        let a = p.plan(&q);
        // short of its need by a step or more it is cut short, and says the steps; with its need it is whole
        assert_eq!((a.cut_short, a.cut_by & Answer::STEPS != 0), (cap < need, cap < need), "{cap} steps of {need}");
        assert!(a.cut_by & Answer::CHEAPER == 0 || a.cut_by & Answer::STEPS != 0);
        if cap == need {
            assert_eq!(a.journeys, whole.journeys);
        }
        said.push(a.cut_by);
    }
    (said, need)
}

/// The runs of caps in a row whose answers say that the steps ran out while a boarding read on for a cheaper trip:
/// how long each is.
fn reading_on(said: &[u32]) -> std::vec::Vec<usize> {
    let mut runs = std::vec::Vec::new();
    let mut n = 0;
    for by in said.iter().chain([0].iter()) {
        if by & Answer::CHEAPER != 0 {
            n += 1;
        } else if n > 0 {
            runs.push(n);
            n = 0;
        }
    }
    runs
}

fn avoid(tt: &Timetable, trips: core::ops::Range<u32>) -> std::vec::Vec<Wish> {
    trips
        .map(|n| {
            let id = std::format!("K1_{n:02}");
            let trip = (0..tt.trips()).find(|t| tt.trip_text(*t, TripText::Id) == id).unwrap();
            Wish { what: What::Trip(trip), how: How::Avoid(60) }
        })
        .collect()
}

fn stop(tt: &Timetable, id: &str) -> u32 {
    (0..tt.stops()).find(|s| tt.stop_text(*s, StopText::Id) == id).unwrap()
}

/// An answer says that its steps ran out while a boarding read on for a cheaper trip only where one did: a trip
/// was boarded that costs more than the route's least, and the steps ended the reading of the trips after it.
/// One step is one trip looked at, so along a row of costlier trips that is one cap for each of them and no more:
/// the cap that ends the search as the first is boarded, and one for each read after it. Not the cap that ends it
/// before the boarding begins (nothing was boarded), nor the one that ends it as the trip of the least cost is
/// read (nothing cheaper follows that), nor the one that ends it at the first trip past the search's limit.
///
/// A question for one moment is searched again from the later moments at which a trip leaves, each with a
/// boarding of its own that has fewer costly trips before it: the longest row of caps is the asked moment's.
#[test]
fn reading_on_for_a_cheaper_trip_is_said_only_where_a_boarding_was() {
    let b = waits();
    let tt = Timetable::open(&b).unwrap();
    let mut p = Planner::new(tt).unwrap();
    let ask = |from: &str, to: &str, time: u32, wishes: std::vec::Vec<Wish>| {
        let mut q = Query::new(Place::Stop(stop(&tt, from)), Place::Stop(stop(&tt, to)), 0, time);
        (q.weigh, q.max_rides, q.limits.options, q.limits.bag, q.wishes) = (false, 16, 1024, 16, wishes);
        q
    };
    // The first four avoided, leaving at 07:59: K1_00 is boarded, K1_01 to K1_03 are read and cost as much, K1_04
    // costs nothing and ends the reading. Four caps: the one that ends it as K1_00 is boarded, three as the others
    // are read; the cap that ends it as K1_04 is read is not one.
    let q = ask("KA", "KB", hm(7, 59), avoid(&tt, 0..4));
    let (said, need) = at_every_cap(&mut p, &q);
    let runs = reading_on(&said);
    std::println!("four costly trips, then one that costs nothing: {need} steps, rows of caps that say reading on: {runs:?}");
    assert_eq!(runs.iter().max(), Some(&4), "{runs:?}");
    // The last forty avoided, leaving at 08:09 with an hour's horizon, so the search's limit is 09:09: K1_05
    // (08:10) is boarded and the 29 to K1_34 (09:08) are read; K1_35 (09:10) is past the limit and ends the
    // reading. Thirty caps, and the one that ends it as K1_35 is read is not one.
    let mut q = ask("KA", "KB", hm(8, 9), avoid(&tt, 5..45));
    q.limits.horizon = 3600;
    let (said, need) = at_every_cap(&mut p, &q);
    let runs = reading_on(&said);
    std::println!("thirty costly trips to the search's limit: {need} steps, rows of caps that say reading on: {runs:?}");
    assert_eq!(runs.iter().max(), Some(&30), "{runs:?}");
    // The same with a day's horizon: all forty to K1_44 (09:28), the day's last. The reading goes on to the next
    // day's trips, the first of which (K1_00 at 08:00, within the limit of 08:09 a day on) costs nothing: forty
    // caps, the last of them the one that ends the search as K1_44 is read, with the next day still to read.
    let q = ask("KA", "KB", hm(8, 9), avoid(&tt, 5..45));
    let (said, need) = at_every_cap(&mut p, &q);
    let runs = reading_on(&said);
    std::println!("forty costly trips to the day's last, and the next day's first costs nothing: {need} steps, rows of caps that say reading on: {runs:?}");
    assert_eq!(runs.iter().max(), Some(&40), "{runs:?}");
    // Searching back from the bus that waits (to be at Z by 10:00): the 09:40 of K2 waits at C for every arrival
    // of K1 at B. K1_44 is the last of them and is boarded, the 39 before it to K1_05 are read, K1_04 costs
    // nothing and ends the reading. A trip read for a vehicle that waits is two steps: the trip, and the one rule
    // the feed has for that arrival, read to know that it does not bar the change. Two caps a trip: eighty.
    let mut q = ask("KA", "KZ", hm(10, 0), avoid(&tt, 5..45));
    q.arrive_by = true;
    let (said, need) = at_every_cap(&mut p, &q);
    let runs = reading_on(&said);
    std::println!("forty costly trips before a bus that waits, searching back: {need} steps, rows of caps that say reading on: {runs:?}");
    assert_eq!(runs, [80]);
}

/// The same of a vehicle that waits, forward, where the reading ends at the wait's end. In tests/data/edges
/// (edges.rs has its islands) the buses of line N2 leave C at 08:11, 08:41 and 09:30 and wait for line N1, in at B
/// at 08:00: the 08:11 is the one vehicle of that arrival. Avoided, it is boarded and the reading goes on to the
/// 08:41, which leaves after the wait is over and ends it: nothing cheaper waits. Two caps say reading on (the
/// 08:11's two steps: the trip, and the feed's one rule for that arrival), and the cap that ends the search as
/// the 08:41 is read does not. (No walk leads from B to C: nobody boards there the usual way.)
#[test]
fn reading_on_ends_where_the_wait_does() {
    let b = std::fs::read(concat!(env!("CARGO_MANIFEST_DIR"), "/tests/data/edges.tt")).unwrap();
    let tt = Timetable::open(&b).unwrap();
    let mut p = Planner::new(tt).unwrap();
    let trip = (0..tt.trips()).find(|t| tt.trip_text(*t, TripText::Id) == "N2a").unwrap();
    let mut q = Query::new(Place::Stop(stop(&tt, "NA")), Place::Stop(stop(&tt, "NZ")), 0, hm(7, 55));
    (q.weigh, q.max_rides, q.limits.options, q.limits.bag) = (false, 16, 1024, 16);
    q.wishes = std::vec![Wish { what: What::Trip(trip), how: How::Avoid(60) }];
    let (said, need) = at_every_cap(&mut p, &q);
    let runs = reading_on(&said);
    std::println!("a costly bus that waits, and the next leaves after the wait: {need} steps, rows of caps that say reading on: {runs:?}");
    assert_eq!(runs, [2]);
}

/// A trip the feed's rules bar is no boarding, whatever it costs. In tests/data/edges the bus M1a is at S at
/// 08:10, and the feed gives the change to M2a (08:12) five minutes: it cannot be made, and the 08:20 is taken.
/// With the 08:12 avoided the boarding reads a costly trip first and boards nothing by it: no cap says reading on.
#[test]
fn a_trip_the_rules_bar_is_not_read_on_from() {
    let b = std::fs::read(concat!(env!("CARGO_MANIFEST_DIR"), "/tests/data/edges.tt")).unwrap();
    let tt = Timetable::open(&b).unwrap();
    let mut p = Planner::new(tt).unwrap();
    let trip = |id: &str| (0..tt.trips()).find(|t| tt.trip_text(*t, TripText::Id) == id).unwrap();
    let mut q = Query::new(Place::Stop(stop(&tt, "MA")), Place::Stop(stop(&tt, "MZ")), 0, hm(7, 55));
    (q.weigh, q.max_rides, q.limits.options, q.limits.bag) = (false, 16, 1024, 16);
    q.wishes = std::vec![Wish { what: What::Trip(trip("M2a")), how: How::Avoid(60) }];
    let whole = p.plan(&q);
    assert_eq!(whole.journeys.len(), 1);
    let rides: std::vec::Vec<u32> = whole.journeys[0].legs.iter().filter_map(|l| if let crate::Leg::Ride { trip, .. } = l { Some(*trip) } else { None }).collect();
    assert_eq!(rides, [trip("M1a"), trip("M2b")]);
    let (said, need) = at_every_cap(&mut p, &q);
    let runs = reading_on(&said);
    std::println!("a costly trip that the rules bar, then one that costs nothing: {need} steps, rows of caps that say reading on: {runs:?}");
    assert_eq!(runs, []);
}

/// What a route's trips cost at the least is taken over the trips a wish leaves open: a trip that may not be
/// ridden ends no reading, and none is read on for. The first five buses of K1 are closed and the forty after
/// them avoided, so every bus that can be boarded costs the same and the first caught is as good as any: the
/// boarding ends with it, no cap says that it was reading on for a cheaper trip, and the question takes the steps
/// it takes with the closed five avoided as well, where no trip of the route costs less than those forty. (With
/// the least taken over every trip, the closed five's nothing was never met and each boarding read on to the
/// search's limit, or to the end of the wait: a step a trip for nothing, and "reading on" said of a trip nobody
/// may board.)
#[test]
fn the_least_a_route_costs_is_an_open_trips() {
    let b = waits();
    let tt = Timetable::open(&b).unwrap();
    let mut p = Planner::new(tt).unwrap();
    let closed = |tt: &Timetable| -> std::vec::Vec<Wish> { avoid(tt, 0..5).into_iter().map(|w| Wish { what: w.what, how: How::Never }).collect() };
    let ask = |from: &str, to: &str, time: u32, by: bool, horizon: u32, all: bool| {
        let mut q = Query::new(Place::Stop(stop(&tt, from)), Place::Stop(stop(&tt, to)), 0, time);
        (q.weigh, q.max_rides, q.limits.options, q.limits.bag, q.arrive_by, q.limits.horizon) = (false, 16, 1024, 16, by, horizon);
        q.wishes = closed(&tt);
        q.wishes.extend(avoid(&tt, if all { 0..45 } else { 5..45 }));
        q
    };
    // leaving at 08:09 with an hour's horizon (K1_05 at 08:10 is boarded; the limit is 09:09), with a day's (the
    // next day's buses are within it), and searching back from the 09:40 of K2, which waits for K1_44 and those
    // before it
    for (what, from, to, time, by, horizon) in [("an hour's horizon", "KA", "KB", hm(8, 9), false, 3600), ("a day's", "KA", "KB", hm(8, 9), false, 86_400), ("back from the bus that waits", "KA", "KZ", hm(10, 0), true, 86_400)] {
        let (open, every) = (ask(from, to, time, by, horizon, false), ask(from, to, time, by, horizon, true));
        let (a, e) = (p.plan(&open), p.plan(&every));
        assert!(!a.cut_short && !a.journeys.is_empty(), "{what}");
        assert_eq!(a.journeys, e.journeys, "{what}");
        std::println!("{what}: {} steps with the closed five costing nothing, {} with them avoided too", a.steps, e.steps);
        // (reading the wishes is steps too, sixteen trips looked at a step, and once more over the trips for what
        // each route costs at the least: what the five wishes more take to read is no step of the search)
        let read = |q: &Query| (q.wishes.len() as u64 + 1) * tt.trips() as u64 / crate::query::UNITS_A_STEP;
        assert_eq!(a.steps - read(&open), e.steps - read(&every), "{what}");
        let (said, _) = at_every_cap(&mut p, &open);
        assert_eq!(reading_on(&said), [], "{what}");
    }
}

fn avoid_ids(tt: &Timetable, ids: &[&str]) -> std::vec::Vec<Wish> {
    ids.iter().map(|id| Wish { what: What::Trip((0..tt.trips()).find(|t| tt.trip_text(*t, TripText::Id) == *id).unwrap()), how: How::Avoid(60) }).collect()
}

/// Reading on is not said at the turn to a service day none of whose trips can lie within the search's limit: such
/// a day is not read, and the reading ended with the day before it. (It was said there. The cap that ended the
/// search as the first trip past the limit was read, or as the day's last was, came to the next day's head with
/// the word still standing, though nothing of that day could be boarded: one cap too many, each time.)
#[test]
fn reading_on_is_not_said_at_the_turn_to_a_day_with_nothing_within_the_limit() {
    let b = waits();
    let tt = Timetable::open(&b).unwrap();
    let mut p = Planner::new(tt).unwrap();
    let ask = |day: i32, time: u32, by: bool, horizon: u32| {
        let mut q = Query::new(Place::Stop(stop(&tt, "KA")), Place::Stop(stop(&tt, "KB")), day, time);
        (q.weigh, q.max_rides, q.limits.options, q.limits.bag, q.arrive_by, q.limits.horizon) = (false, 16, 1024, 16, by, horizon);
        q.wishes = avoid(&tt, 5..45);
        q
    };
    // To be at B by 09:25 on the feed's second day, with an hour's horizon: the limit is 08:25. K1_40 (in at
    // 09:25) is boarded and the thirty before it to K1_10 (in at 08:25) are read; K1_09 (08:23) is past the limit
    // and ends the reading. The first day's buses, searching back the next to read, were all in a day before
    // that. Thirty-one caps, and the one that ends the search as K1_09 is read is not one.
    let (said, need) = at_every_cap(&mut p, &ask(1, hm(9, 25), true, 3600));
    let runs = reading_on(&said);
    std::println!("thirty-one costly trips back to the search's limit, and a day before it: {need} steps, rows of caps that say reading on: {runs:?}");
    assert_eq!(runs.iter().max(), Some(&31), "{runs:?}");
    // Leaving at 08:09 on the first day with sixteen hours' horizon: the limit is 00:09 of the second day. K1_05
    // (08:10) is boarded and the 39 after it are read to K1_44, the day's last; the second day's first bus leaves
    // at 08:00, hours past the limit. Thirty-nine caps: the one that ends the search as K1_44 is read is not one,
    // for nothing is left to read. (With a day's horizon it is one: reading_on_for_a_cheaper_trip_is_said_only_
    // where_a_boarding_was has that, where the second day's first bus lies within the limit.)
    let (said, need) = at_every_cap(&mut p, &ask(0, hm(8, 9), false, 16 * 3600));
    let runs = reading_on(&said);
    std::println!("forty costly trips to the day's last, and the next day's first is past the limit: {need} steps, rows of caps that say reading on: {runs:?}");
    assert_eq!(runs.iter().max(), Some(&39), "{runs:?}");
}

/// And it is said at a day's turn where trips of the next day do lie within the limit, as they do where service
/// days overlap: a reading that ended at the limit in one day has not ended in the other. tests/data/weeks has a
/// night line for it (weeks.rs has the island whole): X1 leaves Nacht A at 00:00, 00:35, 24:30 and 25:30 of every
/// service day (X1o, X1a, X1b, X1c) and is at Nacht B ten minutes later, the 00:00 after five. So the bus of half
/// past midnight is the day before's, and the 00:35 after it the day's own.
#[test]
fn reading_on_goes_over_a_days_turn_to_trips_within_the_limit() {
    let b = std::fs::read(concat!(env!("CARGO_MANIFEST_DIR"), "/tests/data/weeks.tt")).unwrap();
    let tt = Timetable::open(&b).unwrap();
    let mut p = Planner::new(tt).unwrap();
    let ask = |time: u32, by: bool, costly: &[&str]| {
        let mut q = Query::new(Place::Stop(stop(&tt, "XA")), Place::Stop(stop(&tt, "XB")), 30, time);
        (q.weigh, q.max_rides, q.limits.options, q.limits.bag, q.arrive_by, q.limits.horizon) = (false, 16, 1024, 16, by, 3600);
        q.wishes = avoid_ids(&tt, costly);
        q
    };
    // Leaving at 00:20, the limit 01:20, the two late buses avoided. The day before's 24:30 (00:30) is boarded;
    // its 25:30 (01:30) is past the limit and ends that day's reading; the day's own 00:35 is within the limit,
    // costs nothing, and is still to read. Two caps: the one that ends the search as the 00:30 is boarded, and
    // the one that ends it as the 01:30 is read, with the cheaper bus of the day after unread.
    let (said, need) = at_every_cap(&mut p, &ask(hm(0, 20), false, &["X1b", "X1c"]));
    let runs = reading_on(&said);
    std::println!("a costly night bus, the limit, and the next day's bus within it: {need} steps, rows of caps that say reading on: {runs:?}");
    assert_eq!(runs.iter().max(), Some(&2), "{runs:?}");
    // To be at B by 01:10, the limit 00:10, the two early buses avoided. The day's own 00:35 (in at 00:45) is
    // boarded; its 00:00 (in at 00:05) is past the limit and ends that day's reading; the day before's 24:30 (in
    // at 00:40) is within the limit and costs nothing. Two caps again.
    let (said, need) = at_every_cap(&mut p, &ask(hm(1, 10), true, &["X1o", "X1a"]));
    let runs = reading_on(&said);
    std::println!("the same searching back: {need} steps, rows of caps that say reading on: {runs:?}");
    assert_eq!(runs.iter().max(), Some(&2), "{runs:?}");
}

/// At a stop in a route's middle, a day can be in reach by the route's two ends of which nothing can be boarded
/// there: its first bus has left the route's first stop by the limit and is at this stop after it. Such a day is
/// not read, and steps that run out where it would begin say nothing of a cheaper trip: none of it can be
/// boarded. tests/data/weeks has a line of three stops for it: M1 leaves Midden P at 07:30 and 23:00 of every
/// day, is at Midden Q fifty minutes later and at Midden R twenty after that.
#[test]
fn reading_on_is_not_said_for_a_day_of_which_nothing_can_be_boarded_at_the_stop() {
    let b = std::fs::read(concat!(env!("CARGO_MANIFEST_DIR"), "/tests/data/weeks.tt")).unwrap();
    let tt = Timetable::open(&b).unwrap();
    let mut p = Planner::new(tt).unwrap();
    let ask = |from: &str, to: &str, time: u32, by: bool, horizon: u32, costly: &str| {
        let mut q = Query::new(Place::Stop(stop(&tt, from)), Place::Stop(stop(&tt, to)), 30, time);
        (q.weigh, q.max_rides, q.limits.options, q.limits.bag, q.arrive_by, q.limits.horizon) = (false, 16, 1024, 16, by, horizon);
        q.wishes = avoid_ids(&tt, &[costly]);
        q
    };
    // Leaving Q at 08:25 with the evening bus avoided, and 23:30 hours to look ahead: the limit is 07:55 of the
    // next day. The 23:50 is boarded at a cost and the reading goes on, for the morning bus costs nothing. The
    // next day's morning bus leaves P at 07:30, within the limit, and Q at 08:20, past it: no cap says reading on.
    let (said, need) = at_every_cap(&mut p, &ask("MQ", "MR", hm(8, 25), false, hm(23, 30), "M1b"));
    let runs = reading_on(&said);
    std::println!("boarded in a route's middle, the next day's first bus past the limit there: {need} steps, rows of caps that say reading on: {runs:?}");
    assert_eq!(runs, [], "forward");
    // With half an hour more to look ahead that bus can be boarded at Q (08:20, the limit 08:25): the one cap
    // that ends the search as the 23:50 is boarded says so.
    let (said, need) = at_every_cap(&mut p, &ask("MQ", "MR", hm(8, 25), false, hm(24, 0), "M1b"));
    let runs = reading_on(&said);
    std::println!("and within it: {need} steps, rows of caps that say reading on: {runs:?}");
    assert_eq!(runs.iter().max(), Some(&1), "forward, within the limit: {runs:?}");
    // Searching back: to be at Q by 08:30 with the morning bus avoided, and 8:30 hours to look back, the limit
    // midnight. The 08:20 is boarded at a cost. The day before's evening bus is at R at 00:10, within the limit,
    // and was at Q at 23:50, past it: no cap says reading on.
    let (said, need) = at_every_cap(&mut p, &ask("MP", "MQ", hm(8, 30), true, hm(8, 30), "M1a"));
    let runs = reading_on(&said);
    std::println!("the same searching back: {need} steps, rows of caps that say reading on: {runs:?}");
    assert_eq!(runs, [], "back");
    // and with a quarter of an hour more it is within the limit at Q too (the limit 23:45)
    let (said, need) = at_every_cap(&mut p, &ask("MP", "MQ", hm(8, 30), true, hm(8, 45), "M1a"));
    let runs = reading_on(&said);
    std::println!("and within it: {need} steps, rows of caps that say reading on: {runs:?}");
    assert_eq!(runs.iter().max(), Some(&1), "back, within the limit: {runs:?}");
}

/// The same of a vehicle that waits, over a day's turn. Searching back, a vehicle waits for every arrival since
/// the one before it left, and the days' arrivals are read day by day from the earliest. In tests/data/weeks the
/// 00:50 of X2 waits at Nacht C for what X1 brings to Nacht B after the 00:20 has left: the day before's 24:30 (in
/// at 00:40) and the day's own 00:35 (in at 00:45). With the day before's avoided, it is boarded; that day's bus
/// before it was in a day earlier and ends the day's reading; and the day's own, which costs nothing, is still to
/// read. Three caps: two as the costly arrival is boarded (the trip, and the feed's one rule for that arrival),
/// and the one that ends the search as the bus of a day earlier is read, with the next day's cheaper arrival unread.
#[test]
fn reading_on_for_what_a_vehicle_waits_for_goes_over_a_days_turn() {
    let b = std::fs::read(concat!(env!("CARGO_MANIFEST_DIR"), "/tests/data/weeks.tt")).unwrap();
    let tt = Timetable::open(&b).unwrap();
    let mut p = Planner::new(tt).unwrap();
    let mut q = Query::new(Place::Stop(stop(&tt, "XA")), Place::Stop(stop(&tt, "XZ")), 30, hm(1, 0));
    (q.weigh, q.max_rides, q.limits.options, q.limits.bag, q.arrive_by) = (false, 16, 1024, 16, true);
    q.wishes = avoid_ids(&tt, &["X1b"]);
    let (said, need) = at_every_cap(&mut p, &q);
    let runs = reading_on(&said);
    std::println!("a costly arrival of the day before, and the day's own within the wait: {need} steps, rows of caps that say reading on: {runs:?}");
    assert_eq!(runs.iter().max(), Some(&3), "{runs:?}");
}

/// A reading that ended at a trip of the least cost is over, and over a day's turn too: the days after it are
/// read (a later service day may have an earlier bus), but not for a cheaper trip, and steps that run out there
/// say nothing of one. On the night line of tests/data/weeks, leaving Nacht A at 00:20 with two hours' horizon
/// and the day before's 24:30 avoided: that bus (00:30) is boarded and the reading goes on; the day before's
/// 25:30 (01:30) costs nothing and ends it. The day's own buses are read after it all the same. One cap says
/// reading on, the one that ends the search as the 00:30 is boarded; the one that ends it as the 01:30 is read
/// does not, though the next day's head comes after it.
#[test]
fn a_reading_that_ended_at_the_least_is_over_at_the_next_days_head() {
    let b = std::fs::read(concat!(env!("CARGO_MANIFEST_DIR"), "/tests/data/weeks.tt")).unwrap();
    let tt = Timetable::open(&b).unwrap();
    let mut p = Planner::new(tt).unwrap();
    let mut q = Query::new(Place::Stop(stop(&tt, "XA")), Place::Stop(stop(&tt, "XB")), 30, hm(0, 20));
    (q.weigh, q.max_rides, q.limits.options, q.limits.bag, q.limits.horizon) = (false, 16, 1024, 16, 7200);
    q.wishes = avoid_ids(&tt, &["X1b"]);
    let (said, need) = at_every_cap(&mut p, &q);
    let runs = reading_on(&said);
    std::println!("a costly night bus, then one that costs nothing, then the next day: {need} steps, rows of caps that say reading on: {runs:?}");
    assert_eq!(runs.iter().max(), Some(&1), "{runs:?}");
}

/// The search's limit is looked at before the wish. A trip nobody may board ends a reading where it lies past the
/// limit, as any other trip does there, and is not read past. (It was the other way about: a closed trip was
/// passed over before its time was looked at, so a boarding that was reading on for a cheaper trip said so among
/// buses that leave after the search has ended.) On `waits`, leaving at 08:09 with an hour's horizon (the limit
/// 09:09), K1_05 to K1_34 avoided and the ten after them, which leave from 09:10, closed: K1_05 is boarded, the
/// 29 to K1_34 are read, and K1_35 is past the limit and ends the reading, closed or not. Thirty caps say reading
/// on, as with those ten open.
#[test]
fn the_limit_ends_a_reading_whatever_a_wish_says_of_the_trip_there() {
    let b = waits();
    let tt = Timetable::open(&b).unwrap();
    let mut p = Planner::new(tt).unwrap();
    let mut q = Query::new(Place::Stop(stop(&tt, "KA")), Place::Stop(stop(&tt, "KB")), 0, hm(8, 9));
    (q.weigh, q.max_rides, q.limits.options, q.limits.bag, q.limits.horizon) = (false, 16, 1024, 16, 3600);
    q.wishes = avoid(&tt, 5..35);
    q.wishes.extend(avoid(&tt, 35..45).into_iter().map(|w| Wish { what: w.what, how: How::Never }));
    let (said, need) = at_every_cap(&mut p, &q);
    let runs = reading_on(&said);
    std::println!("thirty costly trips to the search's limit and ten closed ones past it: {need} steps, rows of caps that say reading on: {runs:?}");
    assert_eq!(runs.iter().max(), Some(&30), "{runs:?}");
}

/// And no step is taken for a closed trip past the limit. With every bus within the limit closed nobody boards,
/// and the boarding reads the closed buses as far as the limit: closing those past it as well takes not a step
/// more of the search. (Before, each of them was a step, on every day in reach and at every boarding: where a
/// wish closes the trips of a route one by one, as the wheelchair's do, a boarding read the route to the day's
/// end.) Leaving at 08:09 with an hour's horizon, K1_05 to K1_34 leave within the limit; to be there by 09:25,
/// with the limit 08:25, K1_40 back to K1_10 are in within it. (Reading a wish is steps too: sixteen trips
/// looked at are one, the trips of all the wishes counted together. Those are taken off here.)
#[test]
fn a_closed_trip_past_the_limit_takes_no_step() {
    let b = waits();
    let tt = Timetable::open(&b).unwrap();
    let mut p = Planner::new(tt).unwrap();
    let ask = |time: u32, by: bool, closed: core::ops::Range<u32>| {
        let mut q = Query::new(Place::Stop(stop(&tt, "KA")), Place::Stop(stop(&tt, "KB")), 0, time);
        (q.weigh, q.max_rides, q.limits.options, q.limits.bag, q.arrive_by, q.limits.horizon) = (false, 16, 1024, 16, by, 3600);
        q.wishes = avoid(&tt, closed).into_iter().map(|w| Wish { what: w.what, how: How::Never }).collect();
        q
    };
    let read = |q: &Query| q.wishes.len() as u64 * tt.trips() as u64 / crate::query::UNITS_A_STEP;
    for (what, time, by, within, every) in [("leaving at 08:09", hm(8, 9), false, 5..35, 5..45), ("to be there by 09:25", hm(9, 25), true, 10..41, 0..41)] {
        let (near, all) = (ask(time, by, within), ask(time, by, every));
        let (a, e) = (p.plan(&near), p.plan(&all));
        assert!(!a.cut_short && !e.cut_short && a.journeys.is_empty() && e.journeys.is_empty(), "{what}");
        std::println!("{what}, nobody boards: {} steps of the search with the buses within the limit closed, {} with those past it closed too", a.steps - read(&near), e.steps - read(&all));
        assert_eq!(a.steps - read(&near), e.steps - read(&all), "{what}");
    }
}

/// The days a search reads begin with the first whose last moment is no sooner than the search's first second,
/// and end with the last that has begun by its last second. (The first was rounded down: wherever the search did
/// not begin in the very second of the day a file's trips can end at, the day before the first that can matter was
/// read too. No trip of it can be boarded, so no journey was wrong; a list of its trips was made and kept for it,
/// and at the most days a search may read the answer said days were left out of which none could matter.) A day
/// too few loses journeys, a day too many costs a list: held to the second, by the days themselves. Where a
/// file has a day the clock changes on, a day begins up to two hours off, and one day more may be read at
/// either end, never one fewer, whichever day is asked about.
#[test]
fn the_days_a_search_reads_are_those_that_can_matter() {
    for (name, plain) in [("waits.tt", true), ("weeks.tt", true), ("autumn.tt", false)] {
        let b = std::fs::read(std::format!("{}/tests/data/{name}", env!("CARGO_MANIFEST_DIR"))).unwrap();
        let tt = Timetable::open(&b).unwrap();
        let p = Planner::new(tt).unwrap();
        let most = p.ix.max_time;
        assert_eq!(p.ix.odd.is_empty(), plain, "{name}");
        let mut seen = (0, 0);
        for days in -2..=2 {
            for by in [-7201, -7200, -3601, -3600, -1, 0, 1, 3599, 3600, 7200, 7201, DAY / 2] {
                // the search's first second about the second a day's trips can end at, and its last about a day's first
                for (earliest, latest) in [(most + days * DAY + by, most + (days + 3) * DAY), (-DAY, days * DAY + by)] {
                    let (lo, hi, every) = p.offsets(earliest, latest);
                    assert!(every, "{name}: {earliest} to {latest}");
                    for day in 0..tt.days() as i32 {
                        let first = (-64..64).find(|&off| p.zero(day, off) + most >= earliest).unwrap();
                        let last = (-64..64).rev().find(|&off| p.zero(day, off) <= latest).unwrap();
                        if plain {
                            assert_eq!((lo, hi), (first, last), "{name}, day {day}: {earliest} to {latest}");
                        } else {
                            assert!((lo == first || lo == first - 1) && (hi == last || hi == last + 1), "{name}, day {day}: {earliest} to {latest}: {lo} to {hi}, and {first} to {last} can matter");
                            seen = (seen.0 + (lo == first) as u32, seen.1 + (lo < first) as u32);
                        }
                    }
                }
            }
        }
        // (with the clock's change both are met: the day more is read only where the two hours reach it)
        assert!(plain || seen.0 > 0 && seen.1 > 0, "{name}: {seen:?}");
    }
}

/// What the two hours cover, and what they do not. `autumn.tt` says other days the clock changes here: its
/// description rewritten in place, from the line of the walks' rule (which no reader reads) to its end, the same
/// bytes long. Days that are together up to two hours short or long between the asked day and one read, and
/// changes that go one way and back: every day that can matter is read, as with the one change the file has.
/// More than two hours either way, which the format allows: the file opens as any other, and for some day asked
/// about and some search the first day that can matter is not read, or the last. And a day more than two hours
/// off is read as no odd day at all. (The searches here are over more seconds than a query has: which of these
/// days a query can lose is the next test's.)
#[test]
fn the_two_hours_cover_days_two_hours_short_together_and_no_more() {
    let autumn = std::fs::read(concat!(env!("CARGO_MANIFEST_DIR"), "/tests/data/autumn.tt")).unwrap();
    let find = |what: &[u8]| autumn.windows(what.len()).position(|w| w == what).unwrap();
    let was = b"odd_days=20271030:90000\n";
    let (from, to) = (find(b"walks="), find(was) + was.len());
    let saying = |odd: &str| {
        let mut text = std::format!("odd_days={odd}\npad=");
        assert!(text.len() < to - from, "{odd}");
        while text.len() + 1 < to - from {
            text.push('x');
        }
        text.push('\n');
        let mut b = autumn.clone();
        b[from..to].copy_from_slice(text.as_bytes());
        b
    };
    // (the days the clock changes, how many of them are read as odd, whether every day that can matter is read)
    for (odd, read, covered) in [
        ("20271030:90000", 1, true),
        ("20271029:82800 20271030:82800", 2, true),
        ("20271030:79200", 1, true),
        ("20271029:82800 20271030:82800 20271031:82800", 3, false),
        ("20271029:79200 20271031:82800", 2, false),
        ("20271030:93600", 1, true),
        ("20271029:82800 20271030:90000 20271031:82800", 3, true),
        ("20271029:90000 20271030:90000 20271031:90000", 3, false),
        ("20271029:93600 20271030:93600", 2, false),
        ("20271030:97200", 0, true),
        ("20271030:75600", 0, true),
    ] {
        let b = saying(odd);
        let tt = Timetable::open(&b).unwrap();
        assert_eq!((tt.days(), tt.meta("odd_days")), (4, Some(odd)));
        let p = Planner::new(tt).unwrap();
        assert_eq!(p.ix.odd.len(), read, "{odd}");
        let most = p.ix.max_time;
        let mut short = 0;
        for days in -4..=4 {
            for by in [-10801, -10800, -7201, -7200, -3600, 0, 3600, 7200, 7201, 10800, 10801] {
                // (the search's first second about the second a day's trips can end at, with three days to its
                // last; and its last second about a day's first, five days after its first)
                for (earliest, latest) in [(most + days * DAY + by, most + (days + 3) * DAY), (-5 * DAY - 10801, days * DAY + by)] {
                    assert!(earliest <= latest);
                    let (lo, hi, every) = p.offsets(earliest, latest);
                    assert!(every, "{odd}: {earliest} to {latest}");
                    for day in 0..tt.days() as i32 {
                        let first = (-64..64).find(|&off| p.zero(day, off) + most >= earliest).unwrap();
                        let last = (-64..64).rev().find(|&off| p.zero(day, off) <= latest).unwrap();
                        // (never more than the one day more at either end)
                        assert!(lo >= first - 1 && hi <= last + 1, "{odd}, day {day}: {earliest} to {latest}: {lo} to {hi}, and {first} to {last} can matter");
                        short += (lo > first || hi < last) as u32;
                    }
                }
            }
        }
        std::println!("{odd}: {read} read as odd, a day that can matter left out {short} times");
        assert_eq!(short == 0, covered, "{odd}: {short}");
    }
}

/// Which way the days must pass the two hours for a search to leave one out, over all that a query can ask: its
/// time up to three days past its day's start, its window, the horizon, either direction ([`Query::followed`]).
/// The test above asks `offsets` about more seconds than a query has. Days more than two hours short together:
/// the first day that can matter is not read for some asks, and the last for others, also where an hour back
/// follows three forward (what a window's days come to in all says nothing; an hour back between the forward
/// ones is another matter). Days long together cost a search a day read for nothing and lose it none, with one
/// exception: two days in a row more than two hours long together, in a file whose trips are all over before
/// 22:00 (`max_time` under 79,200, set by hand here: autumn's is 105,300), asked more than two days past the
/// first one's start. There the first day that can matter is not read. The packer refuses either way
/// (`days_refused` in ../pack/ttpack.py), so no file of its making has such days.
#[test]
fn a_search_loses_a_day_where_the_days_are_short_together_and_seldom_where_they_are_long() {
    let autumn = std::fs::read(concat!(env!("CARGO_MANIFEST_DIR"), "/tests/data/autumn.tt")).unwrap();
    let find = |what: &[u8]| autumn.windows(what.len()).position(|w| w == what).unwrap();
    let was = b"odd_days=20271030:90000\n";
    let (from, to) = (find(b"walks="), find(was) + was.len());
    let saying = |odd: &str| {
        let mut text = std::format!("odd_days={odd}\npad=");
        assert!(text.len() < to - from, "{odd}");
        while text.len() + 1 < to - from {
            text.push('x');
        }
        text.push('\n');
        let mut b = autumn.clone();
        b[from..to].copy_from_slice(text.as_bytes());
        b
    };
    const OWN: i32 = 105_300;
    // (the days the clock changes; the latest time a trip has; for some ask, is the first day that can matter
    // not read, is the last. A first day lost to short days is one before the day asked about, or that day;
    // one lost to long days is after it)
    for (odd, most, first_lost, last_lost) in [
        // two hours either way, and an hour back between the forward ones: every day is read
        ("20271029:82800 20271030:82800", OWN, false, false),
        ("20271029:93600", 43_200, false, false),
        ("20271029:82800 20271030:82800 20271031:90000 20271101:82800", OWN, false, false),
        // short together
        ("20271029:82800 20271030:82800 20271031:82800", OWN, true, true),
        ("20271029:79200 20271031:82800", OWN, true, true),
        ("20271029:82800 20271030:82800 20271031:82800 20271101:90000", OWN, true, true),
        ("20271029:82800 20271030:82800 20271031:82800", 43_200, true, true),
        // long together: three days, or two with a day between them
        ("20271029:90000 20271030:90000 20271031:90000", OWN, false, false),
        ("20271029:90000 20271030:90000 20271031:90000", 43_200, false, false),
        ("20271029:93600 20271031:90000", 43_200, false, false),
        // long together, two days in a row: lost only where every trip is over before 22:00
        ("20271029:93600 20271030:90000", OWN, false, false),
        ("20271029:93600 20271030:90000", 79_200, false, false),
        ("20271029:93600 20271030:90000", 79_199, true, false),
        ("20271029:93600 20271030:93600", 79_200, false, false),
        ("20271029:93600 20271030:93600", 79_199, true, false),
    ] {
        let b = saying(odd);
        let mut p = Planner::new(Timetable::open(&b).unwrap()).unwrap();
        assert_eq!(p.ix.max_time, OWN);
        p.ix.max_time = most;
        let (mut first_not_read, mut last_not_read, mut after, mut least_time) = (0, 0, 0, u32::MAX);
        for day in -3..8 {
            for time in (0..=crate::query::MAX_QUERY_TIME).step_by(600) {
                for window in [0, 3600, crate::query::MAX_WINDOW] {
                    for horizon in [crate::query::MIN_HORIZON, 86_400, crate::query::MAX_HORIZON] {
                        for arrive_by in [false, true] {
                            let mut q = Query::new(crate::Place::Stop(0), crate::Place::Stop(1), day, time);
                            (q.window, q.arrive_by, q.limits.horizon) = (window, arrive_by, horizon);
                            let (earliest, latest) = q.followed();
                            let (lo, hi, every) = p.offsets(earliest, latest);
                            assert!(every, "{odd}: {earliest} to {latest}");
                            let first = (-64..64).find(|&off| p.zero(day, off) + most >= earliest).unwrap();
                            let last = (-64..64).rev().find(|&off| p.zero(day, off) <= latest).unwrap();
                            first_not_read += (lo > first) as u32;
                            last_not_read += (hi < last) as u32;
                            if lo > first && first > 0 {
                                (after, least_time) = (after + 1, least_time.min(time));
                            }
                        }
                    }
                }
            }
        }
        std::println!("{odd}, no trip's time past {most}: the first day that can matter not read {first_not_read} times, the last {last_not_read}");
        assert_eq!((first_not_read > 0, last_not_read > 0), (first_lost, last_lost), "{odd}, {most}: {first_not_read}, {last_not_read}");
        // (lost to long days: a day after the one asked about, and only where the time asked is more than two
        // days and two hours past the last time a trip has; to short days: never such a day)
        let long = first_lost && !last_lost;
        assert_eq!(after, if long { first_not_read } else { 0 }, "{odd}, {most}");
        assert!(!long || least_time as i32 > 2 * DAY + most + 7200, "{odd}, {most}: {least_time}");
    }
}

/// The trips ridden along a route at once are as many as the bag holds, two at the least, and the one more is
/// let go as it comes, with the answer saying that a bag was full (`join`: the header's "one more than _Q_BAG at
/// the most" is the list between the push and the drop). On `waits`, leaving Druk A at 08:00 for Druk C, with
/// Druk B closed, so that nobody gets off K1 there and no stop's bag is asked: the first buses of K1 are each
/// avoided by a minute less than the one before, down to one that costs nothing, and one boarding rides them
/// all, each later and cheaper than the one before it. As many as the bag holds: nothing is cut. One more: a bag
/// was full, and nothing else is said. (With `>` for `>=` at the drop a route rode one more than that and said
/// nothing; a stop's bag would say the same word, and the tests of the caps judge that one.)
#[test]
fn a_route_rides_as_many_trips_at_once_as_the_bag_holds_and_says_so_of_one_more() {
    let b = waits();
    let tt = Timetable::open(&b).unwrap();
    let mut p = Planner::new(tt).unwrap();
    let k1 = |n: usize| {
        let id = std::format!("K1_{n:02}");
        (0..tt.trips()).find(|t| tt.trip_text(*t, TripText::Id) == id).unwrap()
    };
    for bag in [1usize, 2, 3, 5] {
        // (said here and not read from `riding_most`: a bag of one holds two along a route)
        let holds = bag.max(2);
        for trips in [holds, holds + 1] {
            let mut q = Query::new(Place::Stop(stop(&tt, "KA")), Place::Stop(stop(&tt, "KC")), 0, hm(8, 0));
            (q.weigh, q.max_rides, q.limits.options, q.limits.bag) = (false, 16, 1024, bag as u32);
            q.wishes = (0..trips - 1).map(|n| Wish { what: What::Trip(k1(n)), how: How::Avoid(60 * (trips - 1 - n) as u32) }).collect();
            q.wishes.push(Wish { what: What::Stop { stop: stop(&tt, "KB"), through: false }, how: How::Never });
            let got = p.plan(&q);
            assert!(got.journeys.is_empty(), "a bag of {bag}, {trips} trips: {} journeys", got.journeys.len());
            let said = if trips > holds { Answer::BAG } else { 0 };
            assert_eq!((got.cut_short, got.cut_by), (said != 0, said), "a bag of {bag}, {trips} trips ridden at once");
        }
    }
}
