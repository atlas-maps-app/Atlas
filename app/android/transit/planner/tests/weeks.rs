//! The planner on a feed written by hand for the format's longest times: tests/data/weeks, packed to
//! tests/data/weeks.tt by ../pack/ttpack.py. Monday 4 January 2027 is day 0 of 35, and the clock changes on none.
//!
//! - Lang: one bus a day that is under way for weeks. It leaves A at 291:00 of its service day (twelve days and
//!   three hours on), is at M at 300:00, at N at 570:00 and in at B at 581:45, where the feed has it leave again
//!   at 582:15, which nobody can ride. Its first departure and its time under way are each just under the
//!   format's 2^20 s, so a search on this file touches as many service days as a search on any file can: the
//!   bus that leaves N on a Saturday evening is the one of the Thursday 23 days before.
//! - Kort: a bus A to B every day, 08:00 to 08:30.
//! - Nacht: service days that overlap. Line X1 leaves Nacht A at 00:00, 00:35, 24:30 and 25:30 of every service day
//!   (X1o, X1a, X1b, X1c) and is at Nacht B ten minutes later, the 00:00 after five: the bus of half past midnight
//!   is the day before's, and the 00:35 after it the day's own. Line X2 leaves Nacht C at 00:20 and 00:50 (X2a,
//!   X2b), ten minutes to Nacht Z, and waits at C for what X1 brings to B: the 00:50 for the day before's 24:30 (in
//!   at 00:40) and for the day's own 00:35 (in at 00:45). No walk leads from B to C. Between C and Z it calls at
//!   Nacht D, the 00:20 in the minute it leaves C and the 00:50 in the minute it is at Z: a ride of no time, at
//!   the day's first moment on that line and at its last.
//! - Midden: a line of three stops, to be boarded at the middle one. M1 leaves Midden P at 07:30 and 23:00 of every
//!   day (M1a, M1b), is at Midden Q fifty minutes later and at Midden R twenty after that (the evening bus at
//!   24:10). So at Q a day's first bus has left the route's first stop long before it can be boarded there, and
//!   its last is at the route's end after it was: what the planner knows of a day by the route's two ends is not
//!   what holds at Q (src/plan/tests.rs asks there at every cap).
//!
//! Every answer is held to the connection scan as well (src/reference.rs).

use atlas_transit::file::{StopText, TripText};
use atlas_transit::reference::{Reference, impossible};
use atlas_transit::{Leg, Place, Planner, Query, Timetable};

const DAY: i32 = 86_400;

fn bytes() -> Vec<u8> {
    std::fs::read(concat!(env!("CARGO_MANIFEST_DIR"), "/tests/data/weeks.tt")).unwrap()
}

fn hm(h: u32, m: u32) -> u32 {
    h * 3600 + m * 60
}

fn query(tt: &Timetable, from: &str, to: &str, day: i32, time: u32) -> Query {
    let stop = |id: &str| (0..tt.stops()).find(|s| tt.stop_text(*s, StopText::Id) == id).unwrap();
    Query::new(Place::Stop(stop(from)), Place::Stop(stop(to)), day, time)
}

/// The question of the widest reach: a window of a day, and journeys followed two days past it.
fn widest(tt: &Timetable, from: &str, to: &str, day: i32, time: u32) -> Query {
    let mut q = query(tt, from, to, day, time);
    q.window = 86_400;
    q.limits.horizon = 2 * 86_400;
    q
}

/// The planner's answer, whole, each journey one that can be made, and the scan's word on it: every option by its
/// times, its trips and the service day of its first ride.
fn ask(planner: &mut Planner, q: &Query) -> Vec<(i32, i32, String, i32)> {
    let a = planner.plan(q);
    assert!(!a.cut_short, "{q:?}: cut short by {}", a.cut_by);
    let tt = *planner.timetable();
    for j in a.journeys.iter() {
        assert_eq!(impossible(planner, q, j), None, "{j:?}");
    }
    let (earliest, latest) = q.followed();
    let scan = Reference::new(planner, q.day, earliest - DAY, latest + DAY);
    match q.window {
        0 => assert_eq!(scan.moment_differs(planner, q, &a.journeys), None, "{q:?}"),
        _ => assert_eq!(scan.window_differs(planner, q, &a.journeys), None, "{q:?}"),
    }
    let said = |j: &atlas_transit::Journey| {
        let rides: Vec<(&str, i32)> = j.legs.iter().filter_map(|l| if let Leg::Ride { trip, day, .. } = l { Some((tt.trip_text(*trip, TripText::Id), *day)) } else { None }).collect();
        (j.depart, j.arrive, rides.iter().map(|r| r.0).collect::<Vec<_>>().join(" "), rides.first().map_or(-1, |r| r.1))
    };
    a.journeys.iter().map(said).collect()
}

#[test]
fn the_file_is_sound() {
    let b = bytes();
    let tt = Timetable::open(&b).unwrap();
    tt.verify().unwrap();
    assert_eq!((tt.first_day(), tt.days(), tt.stops(), tt.trips(), tt.walks(), tt.rules()), (20270104, 35, 12, 10, 0, 1));
    assert_eq!(tt.meta("odd_days"), None);
}

/// A ride is found on the trip of the service day it belongs to, however long before the asked day that began.
#[test]
fn a_bus_under_way_for_weeks_is_boarded_from_its_own_day() {
    let b = bytes();
    let tt = Timetable::open(&b).unwrap();
    let mut p = Planner::new(tt).unwrap();
    // day 26, from 03:00 over a day: of the long bus the one that leaves N in that day left A on day 15 and is of
    // service day 3: at N 23 days and 18 hours after that day began, in at B at 05:45 the morning after
    let late = hm(24 + 5, 45) as i32;
    assert_eq!(ask(&mut p, &widest(&tt, "WN", "WB", 26, hm(3, 0))), [(hm(18, 0) as i32, late, "L1a".to_string(), 3)]);
    // asked for one moment, and to be there by one: the same bus
    assert_eq!(ask(&mut p, &query(&tt, "WN", "WB", 26, hm(17, 0))), [(hm(18, 0) as i32, late, "L1a".to_string(), 3)]);
    let mut by = query(&tt, "WN", "WB", 27, hm(6, 0));
    by.arrive_by = true;
    assert_eq!(ask(&mut p, &by), [(hm(18, 0) as i32 - DAY, hm(5, 45) as i32, "L1a".to_string(), 3)]);
    // from A it leaves at 03:00, the bus of service day 14, and is at M nine hours later; the short bus is beside it
    assert_eq!(ask(&mut p, &query(&tt, "WA", "WM", 26, hm(2, 0))), [(hm(3, 0) as i32, hm(12, 0) as i32, "L1a".to_string(), 14)]);
    assert_eq!(ask(&mut p, &query(&tt, "WA", "WB", 26, hm(2, 0))), [(hm(8, 0) as i32, hm(8, 30) as i32, "K1a".to_string(), 26)]);
}

/// Service days that overlap: after midnight a stop has the day before's late buses and the day's own early ones,
/// and each ride is of the day its bus belongs to. So is the arrival a vehicle waits for.
#[test]
fn a_night_bus_is_the_day_befores_or_the_days_own() {
    let b = bytes();
    let tt = Timetable::open(&b).unwrap();
    let mut p = Planner::new(tt).unwrap();
    // at 00:20 the next bus is the day before's 24:30, in at 00:40; five minutes later the day's own leaves
    assert_eq!(ask(&mut p, &query(&tt, "XA", "XB", 30, hm(0, 20))), [(hm(0, 30) as i32, hm(0, 40) as i32, "X1b".to_string(), 29)]);
    assert_eq!(ask(&mut p, &query(&tt, "XA", "XB", 30, hm(0, 31))), [(hm(0, 35) as i32, hm(0, 45) as i32, "X1a".to_string(), 30)]);
    // to be there by 00:42 it is the day before's, by 00:45 the day's own, and by 00:39 the day's first
    let by = |time: u32| {
        let mut q = query(&tt, "XA", "XB", 30, time);
        q.arrive_by = true;
        q
    };
    assert_eq!(ask(&mut p, &by(hm(0, 42))), [(hm(0, 30) as i32, hm(0, 40) as i32, "X1b".to_string(), 29)]);
    assert_eq!(ask(&mut p, &by(hm(0, 45))), [(hm(0, 35) as i32, hm(0, 45) as i32, "X1a".to_string(), 30)]);
    assert_eq!(ask(&mut p, &by(hm(0, 39))), [(0, hm(0, 5) as i32, "X1o".to_string(), 30)]);
    // On to Z: the 00:50 of X2 waits for both, and whoever leaves A at 00:20 or later is as soon there with the
    // later of the two; the 00:20 of X2 waits for the day's first alone.
    assert_eq!(ask(&mut p, &query(&tt, "XA", "XZ", 30, hm(0, 20))), [(hm(0, 35) as i32, hm(1, 0) as i32, "X1a X2b".to_string(), 30)]);
    let mut q = query(&tt, "XA", "XZ", 30, hm(1, 0));
    q.arrive_by = true;
    assert_eq!(ask(&mut p, &q), [(hm(0, 35) as i32, hm(1, 0) as i32, "X1a X2b".to_string(), 30)]);
    q.time = hm(0, 30);
    assert_eq!(ask(&mut p, &q), [(0, hm(0, 30) as i32, "X1o X2a".to_string(), 30)]);
    // Over the forty minutes from midnight three buses leave A for B, the day's own, the day before's and the
    // day's own again, and each is an option. To Z, the day before's is none: the day's own leaves five minutes
    // after it and is there with it, so a window that ends between the two has nothing.
    let mut q = query(&tt, "XA", "XB", 30, 0);
    q.window = 40 * 60;
    assert_eq!(
        ask(&mut p, &q),
        [(0, hm(0, 5) as i32, "X1o".to_string(), 30), (hm(0, 30) as i32, hm(0, 40) as i32, "X1b".to_string(), 29), (hm(0, 35) as i32, hm(0, 45) as i32, "X1a".to_string(), 30)]
    );
    let mut q = query(&tt, "XA", "XZ", 30, hm(0, 20));
    q.window = 14 * 60;
    assert_eq!(ask(&mut p, &q), []);
    q.window = 15 * 60;
    assert_eq!(ask(&mut p, &q), [(hm(0, 35) as i32, hm(1, 0) as i32, "X1a X2b".to_string(), 30)]);
    // A day's buses are read where one of them can lie within the search's limit, to the second. From C to D at
    // 23:20 of the day before, with an hour to look ahead: that day's buses are long gone, and the next day's
    // first leaves at the limit's very second and is at D in it.
    let mut q = query(&tt, "XC", "XD", 29, hm(23, 20));
    q.limits.horizon = 3600;
    assert_eq!(ask(&mut p, &q), [(DAY + hm(0, 20) as i32, DAY + hm(0, 20) as i32, "X2a".to_string(), 30)]);
    // From D to be at Z by 02:00, with an hour to look back: the day's last bus is in at the limit's very second,
    // and left D in it.
    let mut q = query(&tt, "XD", "XZ", 30, hm(2, 0));
    (q.arrive_by, q.limits.horizon) = (true, 3600);
    assert_eq!(ask(&mut p, &q), [(hm(1, 0) as i32, hm(1, 0) as i32, "X2b".to_string(), 30)]);
}

/// A bus is boarded at a route's middle stop and left there, forward and back, the day's own and the next day's:
/// each answer the scan's.
#[test]
fn a_bus_is_boarded_and_left_at_a_routes_middle_stop() {
    let b = bytes();
    let tt = Timetable::open(&b).unwrap();
    let mut p = Planner::new(tt).unwrap();
    // from Q after the morning bus: the evening's, and with a day followed nothing more (the next morning's
    // leaves later and is no sooner there)
    assert_eq!(ask(&mut p, &query(&tt, "MQ", "MR", 30, hm(8, 25))), [(hm(23, 50) as i32, hm(24, 10) as i32, "M1b".to_string(), 30)]);
    // after the evening bus: the next day's morning bus
    assert_eq!(ask(&mut p, &query(&tt, "MQ", "MR", 30, hm(23, 55))), [(DAY + hm(8, 20) as i32, DAY + hm(8, 40) as i32, "M1a".to_string(), 31)]);
    // to be at Q before the morning bus is: the evening bus of the day before
    let mut q = query(&tt, "MP", "MQ", 30, hm(8, 15));
    q.arrive_by = true;
    assert_eq!(ask(&mut p, &q), [(hm(23, 0) as i32 - DAY, hm(23, 50) as i32 - DAY, "M1b".to_string(), 29)]);
    // and a window over a day at Q has both
    let mut q = query(&tt, "MQ", "MR", 30, hm(8, 25));
    q.window = 86_400;
    assert_eq!(
        ask(&mut p, &q),
        [(hm(23, 50) as i32, hm(24, 10) as i32, "M1b".to_string(), 30), (DAY + hm(8, 20) as i32, DAY + hm(8, 40) as i32, "M1a".to_string(), 31)]
    );
}

/// The lists of the days' trips. One search holds a list for every day of the file it touches, and on this file
/// it touches the most a file can make it touch: 28 (the format's longest first departure and longest time under
/// way, a window of a day, two days followed past it, asked at an hour at which they reach a day more). From one
/// plan to the next a planner keeps sixteen at the most, whatever the plan before read.
#[test]
fn one_search_holds_a_list_for_every_day_it_touches_and_sixteen_are_kept() {
    let b = bytes();
    let tt = Timetable::open(&b).unwrap();
    let mut p = Planner::new(tt).unwrap();
    assert_eq!(p.day_lists(), (0, 0));
    // day 26 at 03:00: the long bus of 24 days before could still be under way by the planner's bound (its first
    // departure and its longest time are 24 days and 6 hours together: until 06:00; the one of 25 days before
    // could not, and its day is not read), and the journeys followed end three days on
    let q = widest(&tt, "WN", "WB", 26, hm(3, 0));
    let first = ask(&mut p, &q);
    assert_eq!(first.len(), 1);
    assert_eq!(p.day_lists(), (28, 16), "the lists a search of the widest reach held, and those kept after it");
    // asked again it answers the same, reads again what it gave up, and keeps no more
    assert_eq!(ask(&mut p, &q), first);
    assert_eq!(p.day_lists(), (28, 16));
    // a question about other days: the lists kept give way to its own, one for one. (Day 5 at 07:00 with a day
    // followed touches days 0 to 6; the days before the file's first have no list.)
    assert_eq!(ask(&mut p, &query(&tt, "WA", "WB", 5, hm(7, 0))), [(hm(8, 0) as i32, hm(8, 30) as i32, "K1a".to_string(), 5)]);
    assert_eq!(p.day_lists(), (16, 16));
    // and the widest again, from those: never more than its own 28
    assert_eq!(ask(&mut p, &q), first);
    assert_eq!(p.day_lists(), (28, 16));
    // given back, all of them; the next plan reads its own again
    p.trim();
    assert_eq!(p.day_lists().1, 0);
    assert_eq!(ask(&mut p, &query(&tt, "WA", "WB", 5, hm(7, 0))).len(), 1);
    assert_eq!(p.day_lists(), (7, 7));
    assert_eq!(ask(&mut p, &q), first);
    assert_eq!(p.day_lists(), (28, 16));
}

/// Of the lists a search read beyond the sixteen kept, the earliest are given up and the latest stay: the asked
/// day's and those after it among them. And what was given up is made again by the next plan that reads those
/// days, every time: twelve lists for the widest question asked again and again, each a pass over every trip of
/// the file before the search, which is no step. A plan told to stop as it begins makes none.
#[test]
fn the_latest_days_lists_stay_and_those_given_up_are_made_again() {
    let b = bytes();
    let tt = Timetable::open(&b).unwrap();
    let mut p = Planner::new(tt).unwrap();
    assert_eq!(p.days_kept(), (vec![], 0));
    // day 26 at 03:00, the widest: days 2 to 29 are read, each list made
    let q = widest(&tt, "WN", "WB", 26, hm(3, 0));
    let first = ask(&mut p, &q);
    assert_eq!(p.days_kept(), ((14..=29).collect(), 28), "the latest sixteen of days 2 to 29 stay");
    // asked again: the twelve given up are made again, and again
    for _ in 0..3 {
        assert_eq!(ask(&mut p, &q), first);
        assert_eq!(p.days_kept(), ((14..=29).collect(), 12));
    }
    // a plan told to stop as it begins reads no day: it makes no list, and those kept stay
    let stopped = p.plan_while(&q, &|| false);
    assert_eq!((stopped.cut_by, stopped.steps, p.days_kept()), (atlas_transit::Answer::STOPPED, 0, ((14..=29).collect(), 0)));
    // a question that reads sixteen days or fewer makes each of its lists once, and finds them there afterwards
    // (day 5 at 07:00 with a day followed: days 0 to 6)
    let near = query(&tt, "WA", "WB", 5, hm(7, 0));
    let once = ask(&mut p, &near);
    assert_eq!(p.days_kept().1, 7);
    assert_eq!(ask(&mut p, &near), once);
    assert_eq!(p.days_kept().1, 0);
}

/// A service day the file does not have is taken to run as the file's own days do: from the earliest first
/// departure until the latest last arrival. Until the arrival, not until the bus leaves its last stop again, which
/// this feed has it do half an hour later and which nobody can ride: asked in that half hour, nothing of the day
/// before the file's first could still be under way, and the answer does not say that its days pass the file's.
#[test]
fn a_day_the_file_lacks_runs_until_the_last_arrival_and_no_longer() {
    let b = bytes();
    let tt = Timetable::open(&b).unwrap();
    let mut p = Planner::new(tt).unwrap();
    // The long bus of the day before the file's first would be in at B 24 days and 5:45 hours after that day
    // began: on day 23 at 05:45, and the feed has it leave there at 06:15. (Of the days before the file's first
    // that one runs latest, and a day followed from day 23 passes no day after the file's last.)
    let mut outside = |time: u32, arrive_by: bool| {
        let mut q = query(&tt, "WA", "WB", 23, time);
        q.arrive_by = arrive_by;
        let a = p.plan(&q);
        assert!(!a.cut_short);
        // (the short bus of that morning or, arriving by a time before it, of the morning before)
        assert_eq!(a.journeys.len(), 1, "{q:?}");
        a.outside
    };
    assert!(outside(hm(5, 30), false), "a bus of the day before the file's first would still be under way");
    assert!(outside(hm(5, 45), false), "and at the second it would be in");
    for time in [hm(5, 45) + 1, hm(6, 0), hm(6, 15), hm(6, 15) + 1, hm(9, 0)] {
        assert!(!outside(time, false), "at {time} s every bus of a day the file lacks would be in");
    }
    // arriving by a time, the seconds asked about lie before it: they reach back into the bus's last hours
    assert!(outside(hm(9, 0), true));
}
