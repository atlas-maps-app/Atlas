//! A file's rules must not set a query's time or its answer by how many they are. The file comes over the network:
//! here the hand-written feed (tests/data/edges.tt, see tests/edges.rs for its islands) is given tens of thousands
//! of rules more, built in the test, and the answers worked out on paper must stay what they are. So must they
//! with thousands of stops more than a search begins at, and with a trip that is under way for twelve days: what
//! the format allows and no timetable has. And a walk must be as long as the ground says wherever the feed lies: the
//! same feed moved to seven latitudes, the seconds on foot held to paper.
//!
//! - Wacht: the bus A to B is in at 08:10, and the bus C to Z leaves 08:12 and waits for it (the feed's rule);
//!   no walk joins B and C. The one way is 08:00 to 08:30.
//! - Minstens: A to S is in at 08:10, S to Z leaves 08:12 and 08:20, and the feed wants 300 s from that bus to the
//!   08:12 one. The one way is 08:00 to 08:28.

use atlas_transit::file::{StopText, TripText};
use atlas_transit::reference::{Reference, between_mm, day_start, impossible, places};
use atlas_transit::plan::{LOOK_EVERY, MOVED_A_STEP, REMEMBERED};
use atlas_transit::{Answer, How, Journey, Leg, Limits, Place, Planner, Query, Timetable, What, Wish};
use std::cell::Cell;

const NONE: u32 = u32::MAX;

fn bytes() -> Vec<u8> {
    std::fs::read(concat!(env!("CARGO_MANIFEST_DIR"), "/tests/data/edges.tt")).unwrap()
}

fn hm(h: u32, m: u32) -> u32 {
    h * 3600 + m * 60
}

/// Where a section's line of the table is, and its offset, length and records.
fn table(b: &[u8], tag: &[u8; 4]) -> (usize, usize, usize, u32) {
    let word = |o: usize| u32::from_le_bytes(b[o..o + 4].try_into().unwrap());
    let at = (0..word(12) as usize).map(|i| 16 + i * 16).find(|o| &b[*o..*o + 4] == tag).unwrap();
    (at, word(at + 4) as usize, word(at + 8) as usize, word(at + 12))
}

/// A section's words.
fn section(b: &[u8], tag: &[u8; 4]) -> Vec<u32> {
    let (_, off, len, _) = table(b, tag);
    b[off..off + len].chunks_exact(4).map(|w| u32::from_le_bytes(w.try_into().unwrap())).collect()
}

/// The file with a section put anew: at the end, on a multiple of 8, the table pointing there (FORMAT.md: sections
/// lie anywhere after the table).
fn with_section(b: &[u8], tag: &[u8; 4], words: &[u32], records: u32) -> Vec<u8> {
    let mut out = b.to_vec();
    out.resize(out.len().div_ceil(8) * 8, 0);
    let (at, off) = (table(b, tag).0, out.len() as u32);
    out.extend(words.iter().flat_map(|w| w.to_le_bytes()));
    for (k, v) in [off, words.len() as u32 * 4, records].into_iter().enumerate() {
        out[at + 4 + k * 4..at + 8 + k * 4].copy_from_slice(&v.to_le_bytes());
    }
    out
}

/// The file with rules added, sorted by all eight fields as the format has them: from stop, to stop, from line, to
/// line, from trip, to trip, kind, least time.
fn with_rules(b: &[u8], more: impl Iterator<Item = [u32; 8]>) -> Vec<u8> {
    let mut rules: Vec<[u32; 8]> = section(b, b"TRUL").chunks_exact(8).map(|r| r.try_into().unwrap()).collect();
    rules.extend(more);
    rules.sort_unstable();
    with_section(b, b"TRUL", &rules.concat(), rules.len() as u32)
}

/// A file whose rules are not in the order of their stops is not opened. A search finds the rules of a stop, and of
/// a pair of stops, by halving their list: of a list out of order it finds some and misses others, and says
/// nothing. Only `verify` held the order, which needs the standard library and which an app never calls (the
/// reviewer's finding 10 of 30 November). What `open` holds is what the search needs: the stop changed from, then
/// the stop changed to. Among the rules of one pair of stops any order opens (the packer's is by all eight numbers).
#[test]
fn a_file_whose_rules_are_out_of_order_is_not_opened() {
    use atlas_transit::OpenError;
    let b = bytes();
    let rules: Vec<[u32; 8]> = section(&b, b"TRUL").chunks_exact(8).map(|r| r.try_into().unwrap()).collect();
    let file = |rules: &[[u32; 8]]| with_section(&b, b"TRUL", &rules.concat(), rules.len() as u32);
    let stops = |r: &[u32; 8]| (r[0], r[1]);
    // as the packer wrote them, put anew: opened
    assert!(Timetable::open(&file(&rules)).is_ok());
    let (mut refused, mut opened) = (0, 0);
    for i in 1..rules.len() {
        // two neighbours the other way round
        let mut swapped = rules.clone();
        swapped.swap(i - 1, i);
        let got = Timetable::open(&file(&swapped)).err();
        if stops(&rules[i - 1]) == stops(&rules[i]) {
            assert_eq!(got, None, "rules {} and {i} are of one pair of stops", i - 1);
            opened += 1;
        } else {
            assert_eq!(got, Some(OpenError::Record(*b"TRUL", i as u32)), "rules {} and {i} the other way round", i - 1);
            refused += 1;
        }
    }
    // (the feed has both: neighbours of two pairs of stops, and of one)
    assert!(refused >= 8 && opened >= 1, "{refused} refused, {opened} opened");
    // the last rule put first, and the first put last: the record named is the first that lies before its neighbour
    let mut turned = rules.clone();
    turned.rotate_right(1);
    assert_eq!(Timetable::open(&file(&turned)).err(), Some(OpenError::Record(*b"TRUL", 1)));
    turned = rules.clone();
    turned.rotate_left(1);
    assert_eq!(Timetable::open(&file(&turned)).err(), Some(OpenError::Record(*b"TRUL", rules.len() as u32 - 1)));
    // out of order by the second stop alone, under one first stop
    let mut two = vec![rules[0], rules[0]];
    two[0][1] = rules[0][1].max(1);
    two[1][1] = two[0][1] - 1;
    assert_eq!(Timetable::open(&file(&two)).err(), Some(OpenError::Record(*b"TRUL", 1)));
    two.swap(0, 1);
    assert!(Timetable::open(&file(&two)).is_ok());
}

/// The file with stops added that no line calls at and no walk leads to, far from every other.
fn with_stops(b: &[u8], more: u32) -> Vec<u8> {
    with_stops_of(b, more, NONE)
}

/// The same, the stops added being stops of a station (`parent`), or of none.
fn with_stops_of(b: &[u8], more: u32, parent: u32) -> Vec<u8> {
    let (mut stops, mut walks, mut routes) = (section(b, b"STOP"), section(b, b"XFRI"), section(b, b"SRTI"));
    let had = stops.len() as u32 / 12;
    for k in 0..more {
        // (a place of its own, a stop of the plainest kind, no strings)
        stops.extend([540_000_000 + k, 60_000_000, parent, 0, 0, 0, 0, 0, 0, 0, 0, 0]);
        walks.push(*walks.last().unwrap());
        routes.push(*routes.last().unwrap());
    }
    let b = with_section(b, b"STOP", &stops, had + more);
    let b = with_section(&b, b"XFRI", &walks, walks.len() as u32);
    with_section(&b, b"SRTI", &routes, routes.len() as u32)
}

fn stop(tt: &Timetable, id: &str) -> u32 {
    (0..tt.stops()).find(|s| tt.stop_text(*s, StopText::Id) == id).unwrap()
}

fn trip(tt: &Timetable, id: &str) -> u32 {
    (0..tt.trips()).find(|t| tt.trip_text(*t, TripText::Id) == id).unwrap()
}

fn ask(planner: &mut Planner, q: &Query) -> Vec<(u32, u32, String)> {
    let a = planner.plan(q);
    assert!(!a.cut_short, "{q:?}");
    let tt = *planner.timetable();
    let said = |j: &Journey| {
        let trips: Vec<&str> = j.legs.iter().filter_map(|l| if let Leg::Ride { trip, .. } = l { Some(tt.trip_text(*trip, TripText::Id)) } else { None }).collect();
        (j.depart as u32, j.arrive as u32, trips.join(" "))
    };
    for j in a.journeys.iter() {
        assert_eq!(impossible(planner, q, j), None, "{j:?}");
    }
    a.journeys.iter().map(said).collect()
}

/// The rule that matters is the last of 70,001 between its two stops: the others are changes the feed recommends
/// between lines that never meet there, which bind nothing. It holds all the same: the vehicle that waits is
/// reached (by the search aimed at its end and by the one that is not, forward and back), and the least time a
/// change needs is kept.
#[test]
fn a_rule_holds_however_many_stand_before_it() {
    let b = bytes();
    let tt = Timetable::open(&b).unwrap();
    let line = tt.route(tt.route_of_trip(trip(&tt, "L1a"))).line;
    let (wb, wc, ms) = (stop(&tt, "WB"), stop(&tt, "WC"), stop(&tt, "MS"));
    let recommended = |from: u32, to: u32| (0..70_000u32).map(move |k| [from, to, line, NONE, NONE, NONE, 0, k]);
    let many = with_rules(&b, recommended(wb, wc).chain(recommended(ms, ms)));
    let tt = Timetable::open(&many).unwrap();
    tt.verify().unwrap();
    assert_eq!(tt.rules(), 140_011);
    let mut p = Planner::new(tt).unwrap();
    let waits = vec![(hm(8, 0), hm(8, 30), "W1a W2a".to_string())];
    let least = vec![(hm(8, 0), hm(8, 28), "M1a M2b".to_string())];
    for (from, to, want, by) in [("WA", "WZ", &waits, hm(8, 30)), ("MA", "MZ", &least, hm(8, 28))] {
        for patient in [true, false] {
            for window in [0, 600] {
                let mut q = Query::new(Place::Stop(stop(&tt, from)), Place::Stop(stop(&tt, to)), 0, hm(7, 55));
                (q.limits.patient, q.window) = (patient, window);
                assert_eq!(&ask(&mut p, &q), want, "{from} patient {patient} window {window}");
                (q.arrive_by, q.time) = (true, by);
                assert_eq!(&ask(&mut p, &q), want, "{from} patient {patient} window {window}, arriving by");
            }
        }
    }
}

/// 60,000 stops, at each of which the feed says the bus from C waits for the bus from A. None of them is on any
/// line, so the answer is the one it was; and working out which stops a vehicle waits at takes no longer than
/// reading the rules once. (It took seconds a query: each rule's stop was looked for among all those before it.
/// With more than 65,536 such rules a search back from Z holds a label at each of their stops, meets its cap on
/// those and says so.)
#[test]
fn many_rules_into_one_stop_cost_no_more_than_reading_them() {
    let b = bytes();
    let tt = Timetable::open(&b).unwrap();
    let (had, wc, w1a, w2a) = (tt.stops(), stop(&tt, "WC"), trip(&tt, "W1a"), trip(&tt, "W2a"));
    let many = with_stops(&b, 60_000);
    let many = with_rules(&many, (0..60_000u32).map(|k| [had + k, wc, NONE, NONE, w1a, w2a, 1, NONE]));
    let tt = Timetable::open(&many).unwrap();
    tt.verify().unwrap();
    assert_eq!((tt.stops(), tt.rules()), (had + 60_000, 60_011));
    let mut p = Planner::new(tt).unwrap();
    let want = vec![(hm(8, 0), hm(8, 30), "W1a W2a".to_string())];
    // four queries, three times over: the fastest of the three is what they take when nothing else disturbs
    let mut took = std::time::Duration::MAX;
    for _ in 0..3 {
        let began = std::time::Instant::now();
        for patient in [true, false] {
            let mut q = Query::new(Place::Stop(stop(&tt, "WA")), Place::Stop(stop(&tt, "WZ")), 0, hm(7, 55));
            q.limits.patient = patient;
            assert_eq!(ask(&mut p, &q), want, "patient {patient}");
            (q.arrive_by, q.time) = (true, hm(8, 30));
            assert_eq!(ask(&mut p, &q), want, "patient {patient}, arriving by");
        }
        took = took.min(began.elapsed());
    }
    println!("four queries over 60,000 rules into one stop: {took:?}");
    // (14 ms on the Mac this was written on, and 620 ms there while each rule's stop was looked for among all
    // those before it: a bound that a machine many times slower keeps, and the old way does not)
    assert!(took.as_millis() < 200, "{took:?}");
}

/// A waiting rule that names a line and no trip, put into a piece of the real timetable (the city of Utrecht): every
/// bus of `line` waits at `second` for whatever arrives at `from`. The questions are asked of the file without the
/// rule and with it, for one moment and over half an hour, leaving and arriving, and held:
///
/// - every answer, with the rule and without, is the scan's on the same file (the scan reads a waiting rule in its
///   own way, pair of rides by pair), and each journey can be made;
/// - the answers the rule changes are those in which a journey makes the change it speaks of in less time than
///   the walk between the two stops takes (where there is no walk: makes it at all), and no other answer differs;
/// - whoever makes it so boards the one bus that waits: the first of the line to leave once the other vehicle is in.
///
/// Returns the steps without the rule and with it, how many answers the rule changes, how often its change is made
/// in those, and how often the same change is made by the walk.
fn a_waiting_rule(b: &[u8], from: u32, second: u32, line: u32, pairs: &[(u32, u32)]) -> ([u64; 2], u32, u32, usize) {
    let tt = Timetable::open(b).unwrap();
    let (lo, hi) = tt.walks_from(from);
    let walk = (lo..hi).map(|w| tt.walk(w)).find(|w| w.0 == second).map_or(i32::MAX, |w| w.1 as i32);
    let with = with_rules(b, [[from, second, NONE, line, NONE, NONE, 1, NONE]].into_iter());
    let ruled = Timetable::open(&with).unwrap();
    ruled.verify().unwrap();
    let (mut plain, mut waiting) = (Planner::new(tt).unwrap(), Planner::new(ruled).unwrap());
    let scans: Vec<[Reference; 2]> = (0..2).map(|day| [Reference::new(&plain, day, -86_400, 3 * 86_400), Reference::new(&waiting, day, -86_400, 3 * 86_400)]).collect();
    // whether a bus of the line, other than `own` on its day, leaves the second stop from `since` on and before `until`
    let leaves_between = |day: i32, since: i32, until: i32, own: (u32, i32)| {
        let (lo, hi) = tt.routes_at(second);
        (lo..hi).map(|e| tt.route_at(e)).filter(|(r, pos)| tt.route(*r).line == line && pos + 1 < tt.route(*r).stops).any(|(r, pos)| {
            let r = tt.route(r);
            (r.first_trip..r.first_trip + r.trips).any(|t| {
                (-1..=1).any(|off| {
                    let at = day_start(&tt, day, off) + tt.time(tt.trip_times(t), pos).1 as i32;
                    at >= since && at < until && (t, day + off) != own && tt.runs(tt.trip(t).service, day + off)
                })
            })
        })
    };
    // the change the rule speaks of: off at the one stop, on to a bus of the line at the other; as the moment one
    // is in, the moment the bus leaves, and the bus on its day
    let changes = |j: &Journey| -> Vec<(i32, i32, (u32, i32))> {
        let rides: Vec<&Leg> = j.legs.iter().filter(|l| matches!(l, Leg::Ride { .. })).collect();
        let mut out = Vec::new();
        for w in rides.windows(2) {
            if let (Leg::Ride { to, arrive, .. }, Leg::Ride { from: on, depart, trip, day, route, .. }) = (w[0], w[1]) {
                if (*to, *on, tt.route(*route).line) == (from, second, line) {
                    out.push((*arrive, *depart, (*trip, *day)));
                }
            }
        }
        out
    };
    // (without the rule the change takes the walk; with it, less only where the rule is used)
    let by_rule = |js: &[Journey]| -> Vec<(i32, i32, (u32, i32))> { js.iter().flat_map(changes).filter(|c| c.1 - c.0 < walk).collect() };
    let (mut steps, mut differ, mut made, mut walked) = ([0u64; 2], 0, 0, 0);
    for (i, &(a, z)) in pairs.iter().enumerate() {
        let mut q = Query::new(Place::Stop(a), Place::Stop(z), (i % 2) as i32, 6 * 3600 + 421 * i as u32);
        (q.arrive_by, q.window, q.max_rides) = (i % 3 == 1, if i % 2 == 0 { 0 } else { 1800 }, 16);
        let (without, held) = (plain.plan(&q), waiting.plan(&q));
        assert!(!without.cut_short && !held.cut_short, "{q:?}");
        for (k, (planner, answer)) in [(&plain, &without), (&waiting, &held)].into_iter().enumerate() {
            for j in answer.journeys.iter() {
                assert_eq!(impossible(planner, &q, j), None, "{q:?}\n{j:?}");
            }
            let scan = &scans[q.day as usize][k];
            let differs = if q.window == 0 { scan.moment_differs(planner, &q, &answer.journeys) } else { scan.window_differs(planner, &q, &answer.journeys) };
            assert_eq!(differs, None, "question {i}, {}: {q:?}", ["without the rule", "with it"][k]);
        }
        assert!(by_rule(&without.journeys).is_empty(), "question {i}: {q:?}");
        let uses = by_rule(&held.journeys);
        walked += held.journeys.iter().flat_map(changes).count() - uses.len();
        assert_eq!(without.journeys != held.journeys, !uses.is_empty(), "question {i}: the rule changes an answer in which nobody uses it, or is used and changes nothing: {q:?}");
        differ += !uses.is_empty() as u32;
        for (arrive, depart, bus) in uses {
            made += 1;
            assert!(depart >= arrive && !leaves_between(q.day, arrive, depart, bus), "question {i}: in at {arrive}, on the bus of {depart}, and another of the line leaves between: {q:?}");
        }
        (steps[0], steps[1]) = (steps[0] + without.steps, steps[1] + held.steps);
    }
    (steps, differ, made, walked)
}

/// Every bus of the line with the most trips waits, at its second stop, for whatever arrives at the stop most
/// routes call at. Looking for the bus that waits must end where the search does: at the first trip past the moment
/// the search follows journeys to, since every trip after it on its day is later still. (It read on to the end of
/// each day, which cost a quarter more steps on these 150 questions; now a twentieth: what it costs that every
/// arrival at that stop is held apart, as under any rule.) A walk of four minutes joins the two stops, and of these
/// answers the rule changes none: that is held too, with the rest of `a_waiting_rule`.
#[test]
fn a_line_that_waits_is_read_no_further_than_the_search_goes() {
    let b = std::fs::read(concat!(env!("CARGO_MANIFEST_DIR"), "/tests/data/utrecht-20261117.tt")).unwrap();
    let tt = Timetable::open(&b).unwrap();
    // the route with the most trips, its line and second stop; and the stop most routes call at
    let route = (0..tt.routes()).max_by_key(|r| (tt.route(*r).trips, *r)).unwrap();
    let (line, second) = (tt.route(route).line, tt.pattern_stop(tt.route(route).first_stop + 1).stop);
    let served: Vec<u32> = (0..tt.stops()).filter(|s| tt.routes_at(*s).0 != tt.routes_at(*s).1).collect();
    let hub = *served.iter().max_by_key(|s| (tt.routes_at(**s).1 - tt.routes_at(**s).0, **s)).unwrap();
    assert!(tt.route(route).trips > 100 && hub != second, "{} trips", tt.route(route).trips);
    let pairs: Vec<(u32, u32)> = (0..150usize).map(|i| (served[(i * 131 + 7) % served.len()], served[(i * 197 + 61) % served.len()])).collect();
    let (steps, differ, made, walked) = a_waiting_rule(&b, hub, second, line, &pairs);
    let more = steps[1].saturating_sub(steps[0]);
    println!("150 questions: {} steps without the rule, {} with it ({more} more); the rule changes {differ} answers ({made} changes by it, {walked} by the walk)", steps[0], steps[1]);
    assert!(more < steps[0] / 10, "{more} steps more than the {} without the rule", steps[0]);
}

/// The same rule where it changes answers: the buses of that line wait for whatever arrives at a stop a long way
/// off, which no walk joins to theirs; the stop most routes call at among those. The questions lead from stops
/// with a ride to that stop to stops along the line. What the rule changes and what it must not is
/// `a_waiting_rule`'s to hold; here, that it changes enough answers for that to mean something.
#[test]
fn a_line_that_waits_changes_the_answers_it_should_and_no_other() {
    let b = std::fs::read(concat!(env!("CARGO_MANIFEST_DIR"), "/tests/data/utrecht-20261117.tt")).unwrap();
    let tt = Timetable::open(&b).unwrap();
    let route = (0..tt.routes()).max_by_key(|r| (tt.route(*r).trips, *r)).unwrap();
    let (line, second) = (tt.route(route).line, tt.pattern_stop(tt.route(route).first_stop + 1).stop);
    let served: Vec<u32> = (0..tt.stops()).filter(|s| tt.routes_at(*s).0 != tt.routes_at(*s).1).collect();
    // more than two kilometres from the line's second stop, by latitude or by longitude alone
    let apart = |s: u32| (tt.stop(s).lat - tt.stop(second).lat).abs().max((tt.stop(s).lon - tt.stop(second).lon).abs() * 6 / 10);
    let far = *served.iter().filter(|s| apart(**s) > 180_000).max_by_key(|s| (tt.routes_at(**s).1 - tt.routes_at(**s).0, **s)).unwrap();
    let (lo, hi) = tt.walks_from(far);
    assert!(!(lo..hi).any(|w| tt.walk(w).0 == second));
    // the stops with a ride to that stop, and the stops of the line's route past its second
    let (lo, hi) = tt.routes_at(far);
    let mut towards: Vec<u32> = (lo..hi).map(|e| tt.route_at(e)).flat_map(|(r, pos)| (0..pos).map(move |k| (r, k))).map(|(r, k)| tt.pattern_stop(tt.route(r).first_stop + k).stop).collect();
    towards.sort_unstable();
    towards.dedup();
    let along: Vec<u32> = (2..tt.route(route).stops).map(|pos| tt.pattern_stop(tt.route(route).first_stop + pos).stop).collect();
    assert!(towards.len() >= 4 && along.len() >= 4, "{} {}", towards.len(), along.len());
    let pairs: Vec<(u32, u32)> = (0..150usize).map(|i| (towards[(i * 7 + 3) % towards.len()], along[(i * 5) % along.len()])).collect();
    let (steps, differ, made, walked) = a_waiting_rule(&b, far, second, line, &pairs);
    println!("150 questions towards the line that waits: {} steps without the rule, {} with it; the rule changes {differ} answers ({made} changes by it, {walked} by a walk)", steps[0], steps[1]);
    assert!(differ > 40 && made >= differ && walked == 0, "{differ} {made} {walked}");
}

/// A bus that waits is boarded by whoever came in since the one before it left: searching back from it, by every
/// arrival of a route in that time, and where those trips differ in cost, by the last of them and by each cheaper
/// one before it, however many costlier ones stand between (a boarding once looked at 32 and no further).
///
/// A feed written by hand for it (tests/data/waits, packed to waits.tt; Monday 5 April 2027 is day 0). The buses
/// of line K1 leave Druk A every two minutes from 08:00 to 09:28, 45 of them (K1_00 to K1_44), and are at Druk B
/// five minutes later. Line K2 leaves Druk C at 07:00 and at 09:40 and is at Druk Z twenty minutes later; its buses
/// wait at C for whatever arrives at B (the feed's rule, which names the line), and no walk joins B and C. So the
/// 09:40 waits for all 45, and whoever is at Z by 10:00 left A at 09:28 at the latest.
///
/// With the last 40 of the 45 each avoided, a minute a ride: to be at Z by 10:00 one leaves at 09:28, which costs
/// a minute, or at 08:08 by K1_04, the last that costs nothing, 40 costlier trips before the bus that waits.
/// Weighed, the first alone: a minute is less than the hour and twenty it leaves later. Leaving at 08:00, every way
/// is in at 10:00, so the one that costs nothing is the answer, as late as it can leave; from 08:09 only the
/// costly are left. Every answer is the scan's too.
#[test]
fn more_costly_trips_in_a_row_before_a_bus_that_waits() {
    let b = std::fs::read(concat!(env!("CARGO_MANIFEST_DIR"), "/tests/data/waits.tt")).unwrap();
    let tt = Timetable::open(&b).unwrap();
    tt.verify().unwrap();
    assert_eq!((tt.first_day(), tt.days(), tt.stops(), tt.trips(), tt.walks(), tt.rules()), (20270405, 2, 4, 47, 0, 1));
    let mut p = Planner::new(tt).unwrap();
    let scan = Reference::new(&p, 0, -86_400, 3 * 86_400);
    let avoided: Vec<Wish> = (5..45).map(|n| Wish { what: What::Trip(trip(&tt, &format!("K1_{n:02}"))), how: How::Avoid(60) }).collect();
    let mut asked = |time: u32, by: bool, weigh: bool, wishes: &[Wish]| -> Vec<(u32, u32, String, u32)> {
        let mut q = Query::new(Place::Stop(stop(&tt, "KA")), Place::Stop(stop(&tt, "KZ")), 0, time);
        (q.arrive_by, q.weigh, q.max_rides, q.limits.options, q.limits.bag) = (by, weigh, 16, 1024, 16);
        q.wishes = wishes.to_vec();
        let a = p.plan(&q);
        assert!(!a.cut_short, "{q:?}");
        for j in a.journeys.iter() {
            assert_eq!(impossible(&p, &q, j), None, "{j:?}");
        }
        assert_eq!(scan.moment_differs(&p, &q, &a.journeys), None, "{q:?}");
        let trips = |j: &Journey| j.legs.iter().filter_map(|l| if let Leg::Ride { trip, .. } = l { Some(tt.trip_text(*trip, TripText::Id)) } else { None }).collect::<Vec<_>>().join(" ");
        a.journeys.iter().map(|j| (j.depart as u32, j.arrive as u32, trips(j), j.penalty)).collect()
    };
    let way = |leaves: (u32, u32), trips: &str, cost: u32| (hm(leaves.0, leaves.1), hm(10, 0), trips.to_string(), cost);
    let (last, free) = (way((9, 28), "K1_44 K2b", 60), way((8, 8), "K1_04 K2b", 0));
    // without wishes, the last bus the 09:40 waits for, whichever way it is asked
    assert_eq!(asked(hm(10, 0), true, false, &[]), [way((9, 28), "K1_44 K2b", 0)]);
    assert_eq!(asked(hm(8, 0), false, false, &[]), [way((9, 28), "K1_44 K2b", 0)]);
    assert_eq!(asked(hm(9, 59), true, false, &[]), []);
    // the last 40 avoided
    assert_eq!(asked(hm(10, 0), true, false, &avoided), [free.clone(), last.clone()]);
    assert_eq!(asked(hm(10, 0), true, true, &avoided), [last.clone()]);
    assert_eq!(asked(hm(8, 0), false, false, &avoided), [free.clone()]);
    assert_eq!(asked(hm(8, 0), false, true, &avoided), [free.clone()]);
    assert_eq!(asked(hm(8, 9), false, false, &avoided), [last.clone()]);
    assert_eq!(asked(hm(8, 9), false, true, &avoided), [last.clone()]);
}

/// A place may stand for more stops than a search begins at (4,096): a list of walks the app worked out, a
/// station of many stops, every stop within reach of a point. The nearest stay, and the answer says that it is
/// cut short; a list that only repeats itself is not too long. (The first 4,096 lines of a list were read and no
/// more, and of more stops the nearest were kept: both without a word.)
#[test]
fn a_place_of_more_stops_than_a_search_begins_at_says_so() {
    let b = bytes();
    let had = Timetable::open(&b).unwrap().stops();
    let more = with_stops(&b, 5000);
    let tt = Timetable::open(&more).unwrap();
    let mut p = Planner::new(tt).unwrap();
    let (wa, wz) = (stop(&tt, "WA"), stop(&tt, "WZ"));
    // ten minutes on foot to Wacht's A, and ten seconds to stops no line calls at
    let dead = |n: u32| (had..had + n).map(|s| (s, 10u32));
    let way = vec![(hm(7, 50), hm(8, 30), "W1a W2a".to_string())];
    let from = |walks: Vec<(u32, u32)>| Query::new(Place::Walks(walks), Place::Stop(wz), 0, hm(7, 45));
    // 4,096 stops are all kept, wherever in the list the one that matters stands
    let q = from(dead(4095).chain([(wa, 600)]).collect());
    assert_eq!(ask(&mut p, &q), way);
    // and so are they when the list says some of them twice before it comes to that one
    let q = from(dead(4095).chain(dead(900)).chain([(wa, 600)]).collect());
    assert_eq!(p.ends(&q).from.len(), 4096);
    assert_eq!(ask(&mut p, &q), way);
    // one more: the 4,096 nearest stay, the stop ten minutes off is not among them, and the answer says so
    for first in [true, false] {
        let a_stop = |at: bool| (at == first).then_some((wa, 600));
        let q = from(a_stop(true).into_iter().chain(dead(4096)).chain(a_stop(false)).collect());
        let ends = p.ends(&q);
        assert!(ends.cut && ends.from.len() == 4096 && !ends.from.iter().any(|e| e.0 == wa), "first {first}");
        let a = p.plan(&q);
        assert!(a.cut_short && a.journeys.is_empty(), "first {first}: {:?}", a.journeys);
        assert_eq!(a.cut_by, Answer::PLACE);
    }
    // arriving there, the same
    let mut q = Query::new(Place::Stop(wa), Place::Walks(dead(4096).chain([(wz, 600)]).collect()), 0, hm(8, 45));
    q.arrive_by = true;
    assert!(p.plan(&q).cut_short);
    q.to = Place::Walks(dead(4095).chain(dead(4095)).chain([(wz, 600)]).collect());
    assert_eq!(ask(&mut p, &q), [(hm(8, 0), hm(8, 40), "W1a W2a".to_string())]);

    // a station of 5,001 stops: the search begins at 4,096 of them and says so
    let station = with_stops_of(&b, 5000, wa);
    let tt = Timetable::open(&station).unwrap();
    let mut p = Planner::new(tt).unwrap();
    let q = Query::new(Place::Station(wa), Place::Stop(wz), 0, hm(7, 55));
    let ends = p.ends(&q);
    assert!(ends.cut && ends.from.len() == 4096);
    let a = p.plan(&q);
    assert!(a.cut_short);
    assert_eq!(a.cut_by, Answer::PLACE);
    // (of stops as near as each other those of the lower number stay: A is among them)
    assert_eq!(a.journeys.iter().map(|j| (j.depart as u32, j.arrive as u32)).collect::<Vec<_>>(), [(hm(8, 0), hm(8, 30))]);
    // and a station of 4,096 is whole
    let station = with_stops_of(&b, 4095, wa);
    let tt = Timetable::open(&station).unwrap();
    let mut p = Planner::new(tt).unwrap();
    assert!(!p.ends(&q).cut && p.ends(&q).from.len() == 4096);
    assert_eq!(ask(&mut p, &q), [(hm(8, 0), hm(8, 30), "W1a W2a".to_string())]);
}

/// The format lets a trip's first departure and its time under way each be just under 2^20 s, twelve days: a file
/// may hold a trip that ends twenty-four days after its service day began. Every search then looks that many
/// service days back for what may still be running, and must not lose the asked day over it. (Sixteen days were
/// read from the earliest on: the asked one was not among them, and the answer was empty without a word.)
#[test]
fn a_trip_of_many_days_hides_no_other() {
    let b = bytes();
    let tt = Timetable::open(&b).unwrap();
    let (late, long) = (trip(&tt, "L3a"), trip(&tt, "L2a"));
    // L3a, alone on its route, leaves 1,040,000 s into its service day; L2a, alone on its route too, gets times
    // of its own: 1,040,000 s to its second stop
    let (mut trips, mut profiles, mut times) = (section(&b, b"TRIP"), section(&b, b"PROF"), section(&b, b"PTIM"));
    trips[late as usize * 4] = 1_040_000;
    trips[long as usize * 4 + 1] = profiles.len() as u32 / 2;
    profiles.extend([times.len() as u32 / 2, 2]);
    times.extend([0, 0, 1_040_000, 1_040_000]);
    let b = with_section(&b, b"TRIP", &trips, trips.len() as u32 / 4);
    let b = with_section(&b, b"PROF", &profiles, profiles.len() as u32 / 2);
    let b = with_section(&b, b"PTIM", &times, times.len() as u32 / 2);
    let tt = Timetable::open(&b).unwrap();
    tt.verify().unwrap();
    let mut p = Planner::new(tt).unwrap();
    // Wacht, as it ever was: 08:00 to 08:30, forward and back, for one moment and over a window
    let waits = vec![(hm(8, 0), hm(8, 30), "W1a W2a".to_string())];
    for window in [0, 600] {
        let mut q = Query::new(Place::Stop(stop(&tt, "WA")), Place::Stop(stop(&tt, "WZ")), 0, hm(7, 55));
        q.window = window;
        assert_eq!(ask(&mut p, &q), waits, "window {window}");
        (q.arrive_by, q.time) = (true, hm(8, 30));
        assert_eq!(ask(&mut p, &q), waits, "window {window}, arriving by");
    }
    // and the widest question there is: a day's window, followed two days on
    let mut q = Query::new(Place::Stop(stop(&tt, "WA")), Place::Stop(stop(&tt, "WZ")), 0, hm(7, 55));
    (q.window, q.limits.horizon) = (86_400, 2 * 86_400);
    assert_eq!(ask(&mut p, &q), waits);
    // and Laat's last way that evening is gone: its bus to B is twelve days under way, further than any question
    // follows a journey
    let mut q = Query::new(Place::Stop(stop(&tt, "LA")), Place::Stop(stop(&tt, "LB")), 0, hm(23, 30));
    q.limits.horizon = 2 * 86_400;
    assert_eq!(ask(&mut p, &q), []);
}

/// A walk is as long as the ground says, at any latitude. The hand-written feed lies at 52 degrees north, and a
/// degree of longitude is as long there as nowhere else: here the whole feed is moved, so that Lopen's stop A lies on
/// the equator, at 30, 52.1, 59.95, 70 and 80 degrees north and at 45 south, and a point is put a hundredth of a
/// degree east of it, half a hundredth north, and both the other way. The seconds are paper's: a degree of latitude
/// 111,194.93 m, a degree of longitude that times the cosine of the latitude, the way 1.3 times the line, 1.25 m/s,
/// rounded up.
///
/// Held to them: what the search takes from the point to the stop (within a second and half a per cent: its cosine
/// is from a table by the tenth of a degree); what the scan allows for it by its own distance (reference::between_mm:
/// paper lies between its least and its most), and that the scan has no word against the search's stops for the
/// place (reference::places); the walk all the way between the point and the stop's own place; and every journey
/// (reference::impossible, which reads the walks' seconds from the scan's places).
#[test]
fn a_walk_is_as_long_as_the_ground_says_at_any_latitude() {
    let b = bytes();
    let home = Timetable::open(&b).unwrap();
    let (pa, pz) = (stop(&home, "PA"), stop(&home, "PZ"));
    let mut journeys = 0;
    for (lat, east, north, both) in [(0, 1157u32, 579u32, 1293u32), (300_000_000, 1002, 579, 1157), (-450_000_000, 818, 579, 1002), (521_000_000, 711, 579, 916), (599_500_000, 580, 579, 819), (700_000_000, 396, 579, 701), (800_000_000, 201, 579, 613)] {
        let mut stops = section(&b, b"STOP");
        let shift = lat - home.stop(pa).lat;
        for s in stops.chunks_exact_mut(12) {
            s[0] = (s[0] as i32 + shift) as u32;
        }
        let moved = with_section(&b, b"STOP", &stops, stops.len() as u32 / 12);
        let tt = Timetable::open(&moved).unwrap();
        tt.verify().unwrap();
        let mut p = Planner::new(tt).unwrap();
        let at = tt.stop(pa);
        assert_eq!(at.lat, lat);
        for (dlat, dlon, paper) in [(0, 100_000, east), (50_000, 0, north), (-50_000, -100_000, both)] {
            let close = |secs: u32| secs.abs_diff(paper) <= 1 + paper / 200;
            let point = Place::Point { lat: at.lat + dlat, lon: at.lon + dlon };
            let mut q = Query::new(point.clone(), Place::Stop(pz), 0, hm(7, 30));
            q.reach_m = 2000;
            let secs = p.ends(&q).from.iter().find(|e| e.0 == pa).map(|e| e.1);
            assert!(secs.is_some_and(close), "at {lat}, {dlat} north and {dlon} east: the search has {secs:?} s, paper {paper}");
            let mm = between_mm(at.lat + dlat, at.lon + dlon, at.lat, at.lon);
            assert!((mm.0 * 13 / 10 / 1250) as u32 <= paper && paper <= (mm.1 * 13 / 10).div_ceil(1250) as u32, "at {lat}: the scan has {mm:?} mm, paper {paper} s");
            assert!(mm.1 - mm.0 <= mm.1 / 20 + 4 || lat >= 800_000_000, "at {lat}: the scan allows {mm:?} mm");
            assert_eq!(places(&p, &q).wrong, None, "at {lat}, {dlat} north and {dlon} east");
            journeys += ask(&mut p, &q).len();
            // all the way on foot, to the stop's own place
            let mut q = Query::new(point, Place::Point { lat: at.lat, lon: at.lon }, 0, hm(7, 30));
            q.reach_m = 2000;
            let a = p.plan(&q);
            let walk: Vec<u32> = a.journeys.iter().filter(|j| j.rides == 0).map(|j| (j.arrive - j.depart) as u32).collect();
            assert!(walk.len() == 1 && close(walk[0]), "at {lat}, {dlat} north and {dlon} east: on foot all the way {walk:?} s, paper {paper}");
            for j in a.journeys.iter() {
                assert_eq!(impossible(&p, &q, j), None, "at {lat}: {j:?}");
            }
        }
    }
    assert!(journeys > 20, "{journeys}");
}

/// Along a route a search keeps the boardings that others are ahead of who could not have boarded their trips, for
/// what waits for those trips further on: 64 at most a route and a round. Past that the newest is let go, and the
/// answer says that a bag was full. (With no cap the list grows with a file's rules, a boarding a rule, and every
/// boarding after reads all of it.)
///
/// Put into a piece of the real timetable (the city of Utrecht): the route with the most trips, and twelve stops
/// to start from at once, of which nothing of that route is a ride or a walk away. One ride from them ends at 78
/// stops. For each of the first so many of those, in the order they are reached, a rule: one bus of the route waits
/// at its first stop for whatever arrives there, each arrival's own, the first to leave once it is in that no
/// arrival before it has. So in the round after, each arrival boards its one bus at the route's first stop; the
/// earliest rides, and every other is kept behind it (the one vehicle of one arrival is no other's). With 65
/// rules that is 64 kept, and the answer is whole; with 66 it is cut short and says by a full bag. Either way the
/// journey is the one by the first bus, at the route's last stop at 08:09 where the file without the rules is
/// there at 08:26; it can be made, and it is the scan's.
#[test]
fn more_boardings_kept_along_a_route_than_a_search_holds() {
    let b = std::fs::read(concat!(env!("CARGO_MANIFEST_DIR"), "/tests/data/utrecht-20261117.tt")).unwrap();
    let tt = Timetable::open(&b).unwrap();
    let route = (0..tt.routes()).max_by_key(|r| (tt.route(*r).trips, *r)).unwrap();
    let r = tt.route(route);
    let along: Vec<u32> = (0..r.stops).map(|pos| tt.pattern_stop(r.first_stop + pos).stop).collect();
    let (first, end) = (along[0], *along.last().unwrap());
    let walks = |s: u32| -> Vec<u32> {
        let (lo, hi) = tt.walks_from(s);
        (lo..hi).map(|w| tt.walk(w).0).collect()
    };
    // the stops a ride from `s` ends at
    let rides = |s: u32| -> Vec<u32> {
        let (lo, hi) = tt.routes_at(s);
        (lo..hi).map(|e| tt.route_at(e)).flat_map(|(r, pos)| (pos + 1..tt.route(r).stops).map(move |k| tt.pattern_stop(tt.route(r).first_stop + k).stop)).collect()
    };
    // Where to start: the stops from which no stop of the route is reached by a ride, with a walk before it or
    // after or neither; of those, the twelve with the most stops a ride away. So whoever boards the route in the
    // round after the first ride does so by a rule of this test, and by nothing else.
    let served: Vec<u32> = (0..tt.stops()).filter(|s| tt.routes_at(*s).0 != tt.routes_at(*s).1).collect();
    let mut starts: Vec<(usize, u32)> = Vec::new();
    for o in served.iter().copied() {
        let mut near = walks(o);
        near.push(o);
        let mut reached: Vec<u32> = near.iter().flat_map(|s| rides(*s)).collect();
        reached.extend(near);
        let more: Vec<u32> = reached.iter().flat_map(|s| walks(*s)).collect();
        if !reached.iter().chain(more.iter()).any(|s| along.contains(s)) {
            let mut ends = rides(o);
            ends.sort_unstable();
            ends.dedup();
            starts.push((ends.len(), o));
        }
    }
    starts.sort_unstable_by(|a, b| b.cmp(a));
    let from = Place::Walks(starts.iter().take(12).map(|e| (e.1, 0)).collect());
    let at = hm(8, 0);
    // the stops one ride ends at, and when: asked of the planner, one ride at most
    let mut plain = Planner::new(tt).unwrap();
    let mut ends: Vec<(i32, u32)> = Vec::new();
    for f in served.iter().copied() {
        let mut q = Query::new(from.clone(), Place::Stop(f), 0, at);
        (q.max_rides, q.limits.patient) = (1, false);
        let a = plain.plan(&q);
        assert!(!a.cut_short);
        if let Some([Leg::Ride { to, arrive, .. }]) = a.journeys.first().map(|j| &j.legs[..]) {
            if *to == f {
                ends.push((*arrive, f));
            }
        }
    }
    ends.sort_unstable();
    assert!(ends.len() >= 70, "{} stops a ride away", ends.len());
    // each arrival its own bus: the first to leave the route's first stop once it is in, that no arrival before it has
    let mut leaving: Vec<(i32, u32)> = (r.first_trip..r.first_trip + r.trips).filter(|t| tt.runs(tt.trip(*t).service, 0)).map(|t| (tt.time(tt.trip_times(t), 0).1 as i32, t)).collect();
    leaving.sort_unstable();
    let mut next = 0;
    let rules: Vec<[u32; 8]> = ends
        .iter()
        .map(|e| {
            next = next.max(leaving.partition_point(|t| t.0 < e.0));
            next += 1;
            [e.1, first, NONE, NONE, NONE, leaving[next - 1].1, 1, NONE]
        })
        .collect();
    let mut q = Query::new(from.clone(), Place::Stop(end), 0, at);
    q.limits.patient = false;
    let bare = plain.plan(&q);
    assert!(!bare.cut_short && bare.journeys.iter().map(|j| (j.depart, j.arrive, j.rides)).collect::<Vec<_>>() == [(hm(8, 3) as i32, hm(8, 26) as i32, 2)], "{:?}", bare.journeys);
    let mut answers = Vec::new();
    for (n, cut_by) in [(1, 0), (64, 0), (65, 0), (66, Answer::BAG), (70, Answer::BAG)] {
        let ruled = with_rules(&b, rules[..n].iter().copied());
        let ruled = Timetable::open(&ruled).unwrap();
        ruled.verify().unwrap();
        let mut planner = Planner::new(ruled).unwrap();
        let a = planner.plan(&q);
        assert_eq!((a.cut_by, a.cut_short), (cut_by, cut_by != 0), "{n} rules");
        for j in a.journeys.iter() {
            assert_eq!(impossible(&planner, &q, j), None, "{n} rules: {j:?}");
        }
        // (what was let go is a bus that leaves later than the one ridden, and nothing waits for it further on:
        // so here the answer cut short is whole all the same, and the scan says so)
        let scan = Reference::new(&planner, 0, -86_400, 3 * 86_400);
        assert_eq!(scan.moment_differs(&planner, &q, &a.journeys), None, "{n} rules");
        assert_eq!(a.journeys.iter().map(|j| (j.depart, j.arrive, j.rides)).collect::<Vec<_>>(), [(hm(8, 0) as i32, hm(8, 9) as i32, 2)], "{n} rules");
        answers.push(a.journeys);
    }
    assert!(answers.windows(2).all(|w| w[0] == w[1]));
}

/// The hub of a file and an arrival beside it: the stop most routes call at, with the line of the first of them;
/// and the route with the most trips that does not call there, its first stop and its second.
fn hub_and_an_arrival(tt: &Timetable) -> (u32, u32, u32, u32) {
    let served: Vec<u32> = (0..tt.stops()).filter(|s| tt.routes_at(*s).0 != tt.routes_at(*s).1).collect();
    let hub = *served.iter().max_by_key(|s| (tt.routes_at(**s).1 - tt.routes_at(**s).0, **s)).unwrap();
    let (lo, hi) = tt.routes_at(hub);
    let route = (0..tt.routes()).filter(|r| !(lo..hi).any(|e| tt.route_at(e).0 == *r)).max_by_key(|r| (tt.route(*r).trips, *r)).unwrap();
    let first = tt.route(route).first_stop;
    (hub, tt.route(tt.route_at(lo).0).line, tt.pattern_stop(first).stop, tt.pattern_stop(first + 1).stop)
}

/// A file may say the same of two rides any number of times: 60,000 rules by which the hub's line waits for
/// whatever arrives at one stop, alike but for a least time that means nothing there. What waits for an arrival
/// is worked out once for each thing its rules can name, so they cost the reading of them and no more: one step a
/// rule. (Each rule had the hub's 22 routes read on every day in reach: 5,353,147 steps for the one ride of this
/// question where 13,065 do without the rules, and 105 ms where it takes one.) Forward the arrival is at the
/// rules' near stop; searching back it is the ride that leaves the hub, and the rules are read from their far end.
#[test]
fn rules_that_say_the_same_of_one_arrival_are_worked_out_once() {
    let b = std::fs::read(concat!(env!("CARGO_MANIFEST_DIR"), "/tests/data/utrecht-20261117.tt")).unwrap();
    let tt = Timetable::open(&b).unwrap();
    let (hub, line, a, x) = hub_and_an_arrival(&tt);
    let (lo, hi) = tt.routes_at(hub);
    assert!(hi - lo >= 20 && hub != x && hub != a, "{} routes at the hub", hi - lo);
    // a ride away from the hub, for the search back: the first of its routes that goes on from there
    let (r, pos) = (lo..hi).map(|e| tt.route_at(e)).find(|(r, pos)| pos + 1 < tt.route(*r).stops).unwrap();
    let next = tt.pattern_stop(tt.route(r).first_stop + pos + 1).stop;
    let many = with_rules(&b, (0..60_000u32).map(|k| [x, hub, NONE, line, NONE, NONE, 1, k]));
    let ruled = Timetable::open(&many).unwrap();
    ruled.verify().unwrap();
    let (mut plain, mut waiting) = (Planner::new(tt).unwrap(), Planner::new(ruled).unwrap());
    let mut forward = Query::new(Place::Stop(a), Place::Stop(x), 0, hm(8, 0));
    forward.max_rides = 1;
    let mut back = Query::new(Place::Stop(hub), Place::Stop(next), 0, hm(9, 0));
    (back.max_rides, back.arrive_by) = (1, true);
    for (name, q) in [("forward", forward), ("back", back)] {
        let (without, with) = (plain.plan(&q), waiting.plan(&q));
        assert!(!without.cut_short && !with.cut_short && !without.journeys.is_empty(), "{name}");
        assert_eq!(with.journeys, without.journeys, "{name}");
        let more = with.steps - without.steps;
        println!("{name}: {} steps without the rules, {more} more with 60,000 that say the same", without.steps);
        // (read once, a step a rule, for each ride of the question that they are looked at for: one forward, and
        // back the four buses that leave the hub for the next stop in time)
        assert!(more >= 60_000 && more % 60_001 < 1_000 && more / 60_001 <= 4, "{name}: {more} steps more");
    }
}

/// And a file may have any number of rules that each name another vehicle: here one for every trip that calls at
/// the hub, 2,128 of them, each to be worked out for the arrival. That is counted, a step for every route read and
/// every day, and the search looks at its cap between two of them: given 20,000 steps where the question takes
/// 13,065 without the rules, it ends within one working out of them and says the steps. (It went on to the last
/// rule whatever the cap.) A plan told to stop ends as soon.
#[test]
fn the_cap_is_looked_at_between_the_rules_of_one_arrival() {
    let b = std::fs::read(concat!(env!("CARGO_MANIFEST_DIR"), "/tests/data/utrecht-20261117.tt")).unwrap();
    let tt = Timetable::open(&b).unwrap();
    let (hub, _, a, x) = hub_and_an_arrival(&tt);
    let (lo, hi) = tt.routes_at(hub);
    let mut trips: Vec<u32> = (lo..hi).map(|e| tt.route(tt.route_at(e).0)).flat_map(|r| r.first_trip..r.first_trip + r.trips).collect();
    trips.sort_unstable();
    trips.dedup();
    let many = with_rules(&b, trips.iter().map(|t| [x, hub, NONE, NONE, NONE, *t, 1, NONE]));
    let ruled = Timetable::open(&many).unwrap();
    ruled.verify().unwrap();
    let (mut plain, mut waiting) = (Planner::new(tt).unwrap(), Planner::new(ruled).unwrap());
    let mut q = Query::new(Place::Stop(a), Place::Stop(x), 0, hm(8, 0));
    q.max_rides = 1;
    let (without, whole) = (plain.plan(&q), waiting.plan(&q));
    assert!(!without.cut_short && !whole.cut_short && whole.journeys == without.journeys);
    // one working out: every route at the hub, and the days in reach for the one its trip is of
    let one = (hi - lo) as u64 + 8;
    println!("{} trips at the hub, a rule each: {} steps without them, {} with ({} a rule)", trips.len(), without.steps, whole.steps, (whole.steps - without.steps) / trips.len() as u64);
    assert!(trips.len() > 2000 && without.steps < 20_000 - trips.len() as u64 && whole.steps > 20_000 + 20 * one, "{} {} {}", trips.len(), without.steps, whole.steps);
    q.limits.steps = 20_000;
    let cut = waiting.plan(&q);
    assert_eq!((cut.cut_short, cut.cut_by), (true, Answer::STEPS));
    assert!(cut.steps > 20_000 && cut.steps <= 20_000 + one, "{} steps with a cap of 20,000", cut.steps);
    // told to stop at each look in turn
    q.limits.steps = Limits::default().steps;
    let asked = Cell::new(0u64);
    let again = waiting.plan_while(&q, &|| {
        asked.set(asked.get() + 1);
        true
    });
    let all = asked.get();
    assert!(again.steps == whole.steps && all > 40, "asked {all} times in {} steps", again.steps);
    let mut most_after = 0;
    for looks in 0..all {
        let asked = Cell::new(0u64);
        let got = waiting.plan_while(&q, &|| {
            asked.set(asked.get() + 1);
            asked.get() <= looks
        });
        assert_eq!((got.cut_short, got.cut_by, asked.get()), (true, Answer::STOPPED, looks + 1), "told to stop at look {looks}");
        most_after = most_after.max(got.steps.saturating_sub(looks * LOOK_EVERY));
    }
    // (a look comes late by what was counted at once before it, as an arrival's rules are: in all no more than the
    // whole run's steps past its looks' own; and told to stop, the plan ends within the steps of one look more)
    // (the first of the looks is at the plan's beginning, before a step)
    let late = whole.steps - (all - 1) * LOOK_EVERY;
    println!("told to stop at each of {all} looks: {most_after} steps past the look's own at most, of which {late} may be its lateness");
    assert!(most_after <= late + LOOK_EVERY, "{most_after} {late}");
}

/// What is worked out once is worked out for what the rule names, and for nothing wider. In Utrecht's piece: the
/// stop most lines call at, a stop beside it on the busiest route there, and for the arrivals a stop a long way
/// from both that no route joins to either, with the most lines of those. Rules from that stop into each of the two, the far stop's lines in three
/// groups, so that no rule's vehicle is also another's: for the lines of the first, whatever leaves there waits;
/// for the second's, each line that calls there; for the third's, each of forty trips of the busiest route by
/// name. So one arrival has rules that differ in the stop alone, in the line alone, in the trip alone and in
/// naming nothing on the far side, forward; and searching back one vehicle has rules that name it, its line and
/// neither. Every answer is the scan's on the same file (it reads each rule in its own way, pair of rides by pair)
/// and can be made.
#[test]
fn rules_that_name_a_stop_a_line_a_trip_or_none_each_hold_their_own() {
    let b = std::fs::read(concat!(env!("CARGO_MANIFEST_DIR"), "/tests/data/utrecht-20261117.tt")).unwrap();
    let tt = Timetable::open(&b).unwrap();
    let lines_at = |s: u32| {
        let (lo, hi) = tt.routes_at(s);
        let mut lines: Vec<u32> = (lo..hi).map(|e| tt.route(tt.route_at(e).0).line).collect();
        lines.sort_unstable();
        lines.dedup();
        lines
    };
    let served: Vec<u32> = (0..tt.stops()).filter(|s| tt.routes_at(*s).0 != tt.routes_at(*s).1).collect();
    let most = *served.iter().max_by_key(|s| (lines_at(**s).len(), tt.routes_at(**s).1 - tt.routes_at(**s).0, **s)).unwrap();
    let (lo, hi) = tt.routes_at(most);
    // The stop beside it: on the route with the most trips for which that can be so, the stop before or after
    // whose number is on the other side of this one's than its place along the route. The rules are read in the
    // order of the stops' numbers, so what is worked out for the first read is the later vehicle: one remembered
    // for the wrong stop is then a vehicle that waits too long.
    let beside = |(r, pos): (u32, u32)| {
        let at = |k: u32| tt.pattern_stop(tt.route(r).first_stop + k).stop;
        let after = (pos + 1 < tt.route(r).stops).then(|| at(pos + 1)).filter(|s| *s < most);
        after.or((pos > 0).then(|| at(pos - 1)).filter(|s| *s > most))
    };
    let (route, _) = (lo..hi).map(|e| tt.route_at(e)).filter(|e| beside(*e).is_some()).max_by_key(|(r, _)| (tt.route(*r).trips, *r)).unwrap();
    let other = (lo..hi).map(|e| tt.route_at(e)).find(|e| e.0 == route).and_then(beside).unwrap();
    let apart = |s: u32, of: u32| (tt.stop(s).lat - tt.stop(of).lat).abs().max((tt.stop(s).lon - tt.stop(of).lon).abs() * 6 / 10);
    // the stops with a ride to a stop
    let before = |s: u32| {
        let (lo, hi) = tt.routes_at(s);
        let mut stops: Vec<u32> = (lo..hi).map(|e| tt.route_at(e)).flat_map(|(r, pos)| (0..pos).map(move |k| (r, k))).map(|(r, k)| tt.pattern_stop(tt.route(r).first_stop + k).stop).collect();
        stops.sort_unstable();
        stops.dedup();
        stops
    };
    // (far: more than two kilometres off by latitude or longitude alone, no route calls at it and at either, and
    // eight stops or more have a ride to it)
    let rides_to = |s: u32, to: u32| {
        let (lo, hi) = tt.routes_at(s);
        (lo..hi).map(|e| tt.route_at(e).0).any(|r| (0..tt.route(r).stops).any(|k| tt.pattern_stop(tt.route(r).first_stop + k).stop == to))
    };
    let far = *served.iter().filter(|s| apart(**s, most) > 180_000 && apart(**s, other) > 180_000 && !rides_to(**s, most) && !rides_to(**s, other) && before(**s).len() >= 8).max_by_key(|s| (lines_at(**s).len(), tt.routes_at(**s).1 - tt.routes_at(**s).0, **s)).unwrap();
    let named: Vec<u32> = (0..40.min(tt.route(route).trips)).map(|k| tt.route(route).first_trip + k * (tt.route(route).trips / 40).max(1)).collect();
    let mut rules: Vec<[u32; 8]> = Vec::new();
    for to in [most, other] {
        for (i, came_by) in lines_at(far).into_iter().enumerate() {
            match i % 3 {
                0 => rules.push([far, to, came_by, NONE, NONE, NONE, 1, NONE]),
                1 => rules.extend(lines_at(to).iter().map(|l| [far, to, came_by, *l, NONE, NONE, 1, NONE])),
                _ => rules.extend(named.iter().map(|t| [far, to, came_by, NONE, NONE, *t, 1, NONE])),
            }
        }
    }
    println!("{} rules from stop {far} ({} lines) into stops {most} ({} lines) and {other} ({} lines); the route has {} trips", rules.len(), lines_at(far).len(), lines_at(most).len(), lines_at(other).len(), tt.route(route).trips);
    assert!(lines_at(most).len() >= 3 && lines_at(other).len() >= 2 && lines_at(far).len() >= 3 && named.len() >= 20);
    let with = with_rules(&b, rules.iter().copied());
    let ruled = Timetable::open(&with).unwrap();
    ruled.verify().unwrap();
    let (mut p, mut plain) = (Planner::new(ruled).unwrap(), Planner::new(tt).unwrap());
    let scans: Vec<Reference> = (0..2).map(|day| Reference::new(&p, day, -86_400, 3 * 86_400)).collect();
    // from stops with a ride to the far stop, to stops further along the routes that call at the first
    let towards = before(far);
    let mut along: Vec<u32> = (lo..hi).map(|e| tt.route_at(e)).flat_map(|(r, pos)| (pos + 2..tt.route(r).stops).map(move |k| (r, k))).map(|(r, k)| tt.pattern_stop(tt.route(r).first_stop + k).stop).filter(|s| *s != other).collect();
    along.sort_unstable();
    along.dedup();
    assert!(towards.len() >= 4 && along.len() >= 4, "{} {}", towards.len(), along.len());
    let (mut journeys, mut other, mut full) = (0, [0, 0], 0);
    for i in 0..150usize {
        let mut q = Query::new(Place::Stop(towards[(i * 7 + 3) % towards.len()]), Place::Stop(along[(i * 5) % along.len()]), (i / 2 % 2) as i32, 6 * 3600 + 421 * i as u32);
        // (half of them leaving, half arriving; of each, half for one moment and half over half an hour)
        (q.arrive_by, q.window, q.max_rides) = (i % 2 == 1, if i % 4 < 2 { 0 } else { 1800 }, 16);
        let got = p.plan(&q);
        for j in got.journeys.iter() {
            assert_eq!(impossible(&p, &q, j), None, "question {i}: {q:?}\n{j:?}");
        }
        // (so many vehicles wait at one stop that a search may keep more boardings along a route than it holds:
        // it says so, an option may be missing, and such an answer is not held to the scan)
        if got.cut_short {
            assert_eq!(got.cut_by, Answer::BAG, "question {i}: {q:?}");
            full += 1;
            continue;
        }
        let scan = &scans[q.day as usize];
        let differs = if q.window == 0 { scan.moment_differs(&p, &q, &got.journeys) } else { scan.window_differs(&p, &q, &got.journeys) };
        assert_eq!(differs, None, "question {i}: {q:?}");
        journeys += got.journeys.len();
        other[q.arrive_by as usize] += (got.journeys != plain.plan(&q).journeys) as u32;
    }
    println!("150 questions, of which {full} say a bag was full; in the others {journeys} journeys, and the rules change {} answers leaving and {} arriving", other[0], other[1]);
    assert!(full <= 15 && journeys > 150 && other[0] >= 10 && other[1] >= 10, "{full} {journeys} {other:?}");
}

/// Searching back, rules by which one vehicle waits for arrivals at many stops name as many far sides, and each
/// is held; but which vehicle left before it is one question for them all, worked out once. The hub's line waits
/// for whatever arrives at each of 400 other stops: a bus that leaves the hub reads the 400 and works out the bus
/// before it once (every route at the hub, on every day in reach), where it did so 400 times.
#[test]
fn searching_back_the_vehicle_before_is_worked_out_once_for_every_stop_it_waits_for() {
    let b = std::fs::read(concat!(env!("CARGO_MANIFEST_DIR"), "/tests/data/utrecht-20261117.tt")).unwrap();
    let tt = Timetable::open(&b).unwrap();
    let (hub, line, _, _) = hub_and_an_arrival(&tt);
    let (lo, hi) = tt.routes_at(hub);
    let (r, pos) = (lo..hi).map(|e| tt.route_at(e)).find(|(r, pos)| pos + 1 < tt.route(*r).stops).unwrap();
    let next = tt.pattern_stop(tt.route(r).first_stop + pos + 1).stop;
    let far: Vec<u32> = (0..tt.stops()).filter(|s| *s != hub && *s != next && tt.routes_at(*s).0 != tt.routes_at(*s).1).take(400).collect();
    assert_eq!(far.len(), 400);
    let under = |n: usize| Planner::new(Timetable::open(&with_rules(&b, far[..n].iter().map(|s| [*s, hub, NONE, line, NONE, NONE, 1, NONE]))).unwrap()).unwrap().plan(&{
        let mut q = Query::new(Place::Stop(hub), Place::Stop(next), 0, hm(9, 0));
        (q.max_rides, q.arrive_by) = (1, true);
        q
    });
    let (one, all) = (under(1), under(400));
    assert!(!one.cut_short && !all.cut_short && !one.journeys.is_empty() && all.journeys == one.journeys);
    // (the 399 rules more are a step each to read for each of the four buses that leave the hub in time, and a
    // few steps for what they hold: 2,135 in all. A working out is a step for each of the hub's routes at the
    // least, so worked out for every rule they would be more than that for one bus alone.)
    let more = all.steps - one.steps;
    println!("{} steps under one rule, {more} more under 400 from as many stops", one.steps);
    assert!(hi - lo >= 20 && more >= 399 && more < 399 * (hi - lo) as u64, "{more} steps more");
}

/// And they hold what one of them holds, once. The question rides on from the hub, so what waits there is
/// boarded: under one rule by which the hub's line waits for the arrival, and under 60,000 that say it. Each of
/// those held a label of its own at the hub, boarded apart on every route there (a thousand of them made this
/// question 54,809,201 steps where 29,036 do under one; 60,000 met the cap on what a round holds, and the answer
/// was cut short for it and a journey short). Now the same answer, the same labels, and a step more for each rule
/// each time the rules are read (81 arrivals at their stop in this question's searches, leaving); leaving and
/// arriving.
#[test]
fn rules_that_say_the_same_of_one_arrival_hold_it_once() {
    let b = std::fs::read(concat!(env!("CARGO_MANIFEST_DIR"), "/tests/data/utrecht-20261117.tt")).unwrap();
    let tt = Timetable::open(&b).unwrap();
    let (hub, line, a, x) = hub_and_an_arrival(&tt);
    let (lo, hi) = tt.routes_at(hub);
    let (r, pos) = (lo..hi).map(|e| tt.route_at(e)).find(|(r, pos)| pos + 1 < tt.route(*r).stops).unwrap();
    let next = tt.pattern_stop(tt.route(r).first_stop + pos + 1).stop;
    let under = |n: u32| with_rules(&b, (0..n).map(|k| [x, hub, NONE, line, NONE, NONE, 1, k]));
    let (one, many) = (under(1), under(60_000));
    let (mut plain, mut one, mut many) = (Planner::new(tt).unwrap(), Planner::new(Timetable::open(&one).unwrap()).unwrap(), Planner::new(Timetable::open(&many).unwrap()).unwrap());
    let mut changed = 0;
    for arrive_by in [false, true] {
        let mut q = Query::new(Place::Stop(a), Place::Stop(next), 0, if arrive_by { hm(9, 30) } else { hm(8, 0) });
        q.arrive_by = arrive_by;
        let (without, once, often) = (plain.plan(&q), one.plan(&q), many.plan(&q));
        assert!(!once.cut_short && !once.journeys.is_empty(), "arriving {arrive_by}");
        assert_eq!((often.cut_short, often.cut_by, &often.journeys, often.labels), (false, 0, &once.journeys, once.labels), "arriving {arrive_by}");
        let more = often.steps - once.steps;
        println!("arriving {arrive_by}: {} steps under one rule, {more} more under 60,000 that say the same; {} labels", once.steps, once.labels);
        // (read once, a step a rule, for each arrival they are looked at for: no more of those than labels)
        assert!(more >= 59_999 && more % 59_999 == 0 && more / 59_999 <= once.labels as u64, "arriving {arrive_by}: {more} steps more");
        changed += (once.journeys != without.journeys || once.labels != without.labels) as u32;
    }
    // (the rule is one the search holds labels for, in both directions)
    assert_eq!(changed, 2);
}

/// What is remembered for one arrival is a list no longer than the planner says (`REMEMBERED`: 1,024 things named),
/// whatever the file. Two rules alike for each of the hub's 2,128 trips: the first 1,024 trips named are worked
/// out once, each of the others twice, as if nothing were remembered, and counted all the same. To the step: what
/// the second rule of every trip adds, less the reading of it, is what the trips past the first 1,024 add to a
/// file that names the first 1,024, less the reading of theirs.
#[test]
fn what_is_remembered_for_an_arrival_is_a_list_no_longer_than_it_says() {
    let b = std::fs::read(concat!(env!("CARGO_MANIFEST_DIR"), "/tests/data/utrecht-20261117.tt")).unwrap();
    let tt = Timetable::open(&b).unwrap();
    let (hub, _, a, x) = hub_and_an_arrival(&tt);
    let (lo, hi) = tt.routes_at(hub);
    let mut trips: Vec<u32> = (lo..hi).map(|e| tt.route(tt.route_at(e).0)).flat_map(|r| r.first_trip..r.first_trip + r.trips).collect();
    trips.sort_unstable();
    trips.dedup();
    let mut q = Query::new(Place::Stop(a), Place::Stop(x), 0, hm(8, 0));
    q.max_rides = 1;
    let plain = Planner::new(tt).unwrap().plan(&q);
    // the steps of the question under rules for these trips, so many alike for each
    let steps = |named: &[u32], alike: u32| {
        let with = with_rules(&b, named.iter().flat_map(|t| (0..alike).map(move |k| [x, hub, NONE, NONE, NONE, *t, 1, k])));
        let ruled = Timetable::open(&with).unwrap();
        ruled.verify().unwrap();
        let got = Planner::new(ruled).unwrap().plan(&q);
        assert!(!got.cut_short && got.journeys == plain.journeys);
        got.steps
    };
    // (rules are read in the order of the trips' numbers, so the first 1,024 named are the first 1,024 here)
    let (n, past) = (trips.len() as u64, &trips[REMEMBERED..]);
    let (once, twice, first_alone) = (steps(&trips, 1), steps(&trips, 2), steps(&trips[..REMEMBERED], 1));
    // (what the trips past the first 1,024 add to a file that names those: a step each to read, and the rest)
    let working_out_past = once - first_alone - past.len() as u64;
    println!("{n} trips named: {once} steps with a rule each, {twice} with two; the {} past the first {REMEMBERED} take {working_out_past} to work out", past.len());
    assert!(past.len() >= 1000 && working_out_past >= 20 * past.len() as u64 && first_alone > plain.steps + 20 * REMEMBERED as u64);
    assert_eq!(twice - once - n, working_out_past);
}

/// That list is kept in order, so a thing named goes to its place in it and what stands after it there is moved:
/// nothing where a file names them in rising order, every one before it in falling order, 0 + 1 + … + 1,023 moves
/// for one arrival under 1,024 rules that each name another trip. (Rising and falling are said of what the rules
/// name, the list's own order. It is the packer's for these 1,024, which name a trip each and no line, and not
/// for every file: the test after this one.) They are counted, `MOVED_A_STEP` things moved a
/// step, to the step: the same file with the rules of that pair of stops the other way round finds the same in
/// that many steps more, and a cap that the rising order stays under cuts the falling one short, which says the
/// steps. (They were not counted: here the falling order took 118 µs more for that one arrival, where the 25,671
/// steps of its rules took 197.)
#[test]
fn what_an_arrivals_rules_move_in_the_remembered_list_is_counted() {
    let b = std::fs::read(concat!(env!("CARGO_MANIFEST_DIR"), "/tests/data/utrecht-20261117.tt")).unwrap();
    let tt = Timetable::open(&b).unwrap();
    let (hub, _, a, x) = hub_and_an_arrival(&tt);
    let (lo, hi) = tt.routes_at(hub);
    let mut trips: Vec<u32> = (lo..hi).map(|e| tt.route(tt.route_at(e).0)).flat_map(|r| r.first_trip..r.first_trip + r.trips).collect();
    trips.sort_unstable();
    trips.dedup();
    trips.truncate(REMEMBERED);
    assert_eq!(trips.len(), REMEMBERED);
    let mut rules: Vec<[u32; 8]> = section(&b, b"TRUL").chunks_exact(8).map(|r| r.try_into().unwrap()).collect();
    // (the file has no rule of its own from that stop into the hub: the 1,024 are all the arrival reads there)
    assert!(!rules.iter().any(|r| (r[0], r[1]) == (x, hub)));
    rules.extend(trips.iter().map(|t| [x, hub, NONE, NONE, NONE, *t, 1, 0]));
    rules.sort_unstable();
    let rising = with_section(&b, b"TRUL", &rules.concat(), rules.len() as u32);
    // (the rules of one pair of stops lie together, and in any order the file opens)
    let first = rules.iter().position(|r| (r[0], r[1]) == (x, hub)).unwrap();
    rules[first..first + REMEMBERED].reverse();
    let falling = with_section(&b, b"TRUL", &rules.concat(), rules.len() as u32);
    let mut q = Query::new(Place::Stop(a), Place::Stop(x), 0, hm(8, 0));
    q.max_rides = 1;
    let plan = |file: &[u8], q: &Query| Planner::new(Timetable::open(file).unwrap()).unwrap().plan(q);
    let (up, down) = (plan(&rising, &q), plan(&falling, &q));
    assert!(!up.cut_short && !down.cut_short && !up.journeys.is_empty() && down.journeys == up.journeys);
    let moved = (REMEMBERED * (REMEMBERED - 1) / 2) as u64;
    println!("{} steps in rising order and {} in falling: {moved} things moved, {MOVED_A_STEP} a step", up.steps, down.steps);
    assert_eq!(down.steps - up.steps, moved / MOVED_A_STEP);
    // In rising order nothing is counted for them, to the step: what eight such rules add to a file that has eight
    // others is what they add to one that has four others, the reading and the working out of each. (A thing named
    // that counted as moved itself would make the sixteen of the one file a step, and the twelve of the other none.)
    let steps = |named: &[u32]| {
        let got = plan(&with_rules(&b, named.iter().map(|t| [x, hub, NONE, NONE, NONE, *t, 1, 0])), &q);
        assert!(!got.cut_short && got.journeys == up.journeys);
        got.steps
    };
    let n = MOVED_A_STEP as usize;
    let (others, eight, four) = (&trips[..n / 2], &trips[n / 2..n], &trips[n..n + n / 4]);
    let (to_others, to_four) = (steps(&trips[..n]) - steps(others), steps(&[eight, four].concat()) - steps(four));
    println!("{} rules in rising order add {to_others} steps to {} others and {to_four} to {}", eight.len(), others.len(), four.len());
    assert_eq!(to_others, to_four);
    // and the cap sees them, between two rules
    q.limits.steps = up.steps + moved / MOVED_A_STEP / 2;
    let (under, cut) = (plan(&rising, &q), plan(&falling, &q));
    assert!(!under.cut_short && under.steps == up.steps && under.journeys == up.journeys);
    assert_eq!((cut.cut_short, cut.cut_by), (true, Answer::STEPS));
    assert!(cut.steps > q.limits.steps && cut.steps <= q.limits.steps + (hi - lo) as u64 + 8 + (REMEMBERED as u64).div_ceil(MOVED_A_STEP), "{} steps with a cap of {}", cut.steps, q.limits.steps);
}

/// The list's order is not the packer's. The list has what an arrival's rules name by the far stop, then its trip,
/// then its line; the packer sorts a file's rules by all eight numbers, the lines before the trips. The two agree
/// where the rules are all from one trip to another, as OVapi's are. Where some of an arrival's rules name a line
/// and others a trip, the packer has the lines' first and the list the trips', and a file in the packer's own
/// order moves things: for one arrival, four rules that name a line and four that name a trip are sixteen moves,
/// a step more to the step than the same eight with the trips' first, which move nothing. And fewer than
/// `MOVED_A_STEP` moved for one arrival are no step: with three that name a trip, twelve moves, the two orders
/// take the same.
#[test]
fn the_packers_order_moves_what_names_a_trip_before_what_names_a_line() {
    let b = std::fs::read(concat!(env!("CARGO_MANIFEST_DIR"), "/tests/data/utrecht-20261117.tt")).unwrap();
    let tt = Timetable::open(&b).unwrap();
    let (hub, _, a, x) = hub_and_an_arrival(&tt);
    let (lo, hi) = tt.routes_at(hub);
    // (the hub's routes are of one line: the lines are the file's first, the hub's among them, and what a rule
    // names is remembered whether or not a vehicle of it calls there)
    let mut lines: Vec<u32> = (0..tt.routes()).map(|r| tt.route(r).line).chain([tt.route(tt.route_at(lo).0).line]).collect();
    let mut trips: Vec<u32> = (lo..hi).map(|e| tt.route(tt.route_at(e).0)).flat_map(|r| r.first_trip..r.first_trip + r.trips).collect();
    for list in [&mut lines, &mut trips] {
        list.sort_unstable();
        list.dedup();
    }
    let n = MOVED_A_STEP as usize / 4;
    assert!(n * n == MOVED_A_STEP as usize && lines.len() >= n && trips.len() >= n, "{} lines, {} trips", lines.len(), trips.len());
    let mut q = Query::new(Place::Stop(a), Place::Stop(x), 0, hm(8, 0));
    q.max_rides = 1;
    // the steps of a plan on the file with `n` rules that name a line and `named` that name a trip, in the
    // packer's order and with the trips' first
    let steps = |named: usize| {
        let mut rules: Vec<[u32; 8]> = section(&b, b"TRUL").chunks_exact(8).map(|r| r.try_into().unwrap()).collect();
        assert!(!rules.iter().any(|r| (r[0], r[1]) == (x, hub)));
        rules.extend(lines[..n].iter().map(|l| [x, hub, NONE, *l, NONE, NONE, 1, 0]));
        rules.extend(trips[..named].iter().map(|t| [x, hub, NONE, NONE, NONE, *t, 1, 0]));
        rules.sort_unstable();
        let first = rules.iter().position(|r| (r[0], r[1]) == (x, hub)).unwrap();
        // (the packer's order: the rules that name a line lie before those that name a trip)
        assert!(rules[first..first + n].iter().all(|r| r[3] != NONE && r[5] == NONE) && rules[first + n..first + n + named].iter().all(|r| r[3] == NONE && r[5] != NONE));
        let packers = with_section(&b, b"TRUL", &rules.concat(), rules.len() as u32);
        rules[first..first + n + named].rotate_left(n);
        let lists = with_section(&b, b"TRUL", &rules.concat(), rules.len() as u32);
        let plan = |file: &[u8]| Planner::new(Timetable::open(file).unwrap()).unwrap().plan(&q);
        let (packed, listed) = (plan(&packers), plan(&lists));
        assert!(!packed.cut_short && !listed.cut_short && !packed.journeys.is_empty() && packed.journeys == listed.journeys);
        (packed.steps, listed.steps)
    };
    let (packed, listed) = steps(n);
    println!("{n} rules that name a line and {n} that name a trip: {packed} steps in the packer's order, {listed} with the trips' first");
    assert_eq!(packed - listed, 1);
    let (packed, listed) = steps(n - 1);
    assert_eq!(packed, listed);
}

/// Searching back the arrival is a vehicle that leaves, and what is remembered for it is the vehicle that left
/// before it, of those a rule's near side speaks of: another for a rule that names the trip, its line, or neither.
/// On paper, at Terug's P (`keten.tt`; `chains.rs` has the island): T2a leaves at 10:10, T4a of another line at
/// 10:12, T2b at 10:14; T2a is at S at 10:20, T2b at 10:24. A rule added from a stop of another island into P,
/// by which what leaves P waits for a line there, holds for each arrival the first vehicle to leave at that
/// moment or later: of any line where it names none (T2a up to 10:10, T4a up to 10:12, T2b after), of line T2
/// where it names that (T2a up to 10:10, T2b after), T2b alone where it names the trip. Five lines that arrive
/// somewhere: two whose last bus by 10:14 is early (Q1a and R1a, in at 10:00), two whose last is in after T2a
/// has left and no later than T4a leaves (ZX2 at 10:11, L2c at 10:12; ZX1 and L2b before them are in at 10:10,
/// for T2a), one in after T4a (W2b at 10:14). Two rules in a file, from two of the five lines' stops, for every
/// two of the five and for every pair of what the two name: the answer from each line's first stop is its own
/// rule's, on paper, whatever the other rule names and whichever of the two is read first; asked to be at S by
/// 10:24, and to leave when that answer does. Each answer is the scan's too.
///
/// The two rules come from two stops. Leaving, an arrival stands under one of them and the other is a rule for
/// another stop of the file; only arriving by, where what is asked about is the vehicle that leaves P, does one
/// of them meet both, read in the order of the stops they come from. Two rules for one arrival both ways are the
/// next test's.
#[test]
fn a_vehicle_waits_as_the_rule_from_each_of_two_stops_names_it() {
    let b = std::fs::read(concat!(env!("CARGO_MANIFEST_DIR"), "/tests/data/keten.tt")).unwrap();
    let tt = Timetable::open(&b).unwrap();
    let line_of = |id: &str| tt.route(tt.route_of_trip(trip(&tt, id))).line;
    let (p_stop, s_stop, t2, t2b) = (stop(&tt, "TP"), stop(&tt, "TS"), line_of("T2b"), trip(&tt, "T2b"));
    assert_eq!(line_of("T2a"), t2);
    assert_ne!(line_of("T4a"), t2);
    // (the stop arrived at, a trip of the line, where it comes from; and the answer where the rule names no
    // vehicle, the line T2, the trip T2b: when it leaves, when it is at S, by what)
    let sides = [
        ("QA", "Q1a", "QO", [(hm(9, 50), hm(10, 20), "Q1a T2a"), (hm(9, 50), hm(10, 20), "Q1a T2a"), (hm(9, 50), hm(10, 24), "Q1a T2b")]),
        ("RA", "R1a", "RO", [(hm(9, 50), hm(10, 20), "R1a T2a"), (hm(9, 50), hm(10, 20), "R1a T2a"), (hm(9, 50), hm(10, 24), "R1a T2b")]),
        ("ZD", "ZX2", "ZB", [(hm(10, 2), hm(10, 20), "ZX1 T2a"), (hm(10, 3), hm(10, 24), "ZX2 T2b"), (hm(10, 3), hm(10, 24), "ZX2 T2b")]),
        ("LP", "L2c", "LA", [(hm(10, 4), hm(10, 20), "L2b T2a"), (hm(10, 6), hm(10, 24), "L2c T2b"), (hm(10, 6), hm(10, 24), "L2c T2b")]),
        ("WP", "W2b", "WB", [(hm(10, 5), hm(10, 24), "W2b T2b"), (hm(10, 5), hm(10, 24), "W2b T2b"), (hm(10, 5), hm(10, 24), "W2b T2b")]),
    ];
    // what a rule names of the vehicle that waits: nothing, its line, its trip, both (a trip named is that trip
    // whatever line is named beside it)
    let names = [(NONE, NONE), (t2, NONE), (NONE, t2b), (t2, t2b)];
    let rule = |side: usize, name: usize| [stop(&tt, sides[side].0), p_stop, line_of(sides[side].1), names[name].0, NONE, names[name].1, 1, NONE];
    let mut files = 0;
    for one in 0..sides.len() {
        for two in one + 1..sides.len() {
            // (searching back, rules into a stop are read in the order of the stops they come from: of every
            // two, each of the four names is read first beside each of the four)
            for (name_one, name_two) in (0..16).map(|k| (k / 4, k % 4)) {
                let with = with_rules(&b, [rule(one, name_one), rule(two, name_two)].into_iter());
                let ruled = Timetable::open(&with).unwrap();
                ruled.verify().unwrap();
                assert_eq!(ruled.rules(), tt.rules() + 2);
                let mut planner = Planner::new(ruled).unwrap();
                let scan = Reference::new(&planner, 0, -86_400, 3 * 86_400);
                for (side, name) in [(one, name_one), (two, name_two)] {
                    let want = sides[side].3[name.min(2)];
                    for arrive_by in [true, false] {
                        let mut q = Query::new(Place::Stop(stop(&tt, sides[side].2)), Place::Stop(s_stop), 0, if arrive_by { hm(10, 24) } else { want.0 });
                        q.arrive_by = arrive_by;
                        let said = format!("rules {:?} and {:?}, from {}, arriving {arrive_by}", rule(one, name_one), rule(two, name_two), sides[side].2);
                        assert_eq!(ask(&mut planner, &q), [(want.0, want.1, want.2.to_string())], "{said}");
                        let got = planner.plan(&q);
                        assert_eq!(scan.moment_differs(&planner, &q, &got.journeys), None, "{said}");
                    }
                }
                files += 1;
            }
        }
    }
    assert_eq!(files, 160);
}

/// Two rules from one line at one stop into P (the paper of the test above): where they name the same of the
/// vehicle, one of them holds it; where they differ each holds its own, the second as if the first were not
/// there. Every two of the four namings, and each naming twice (alike but for a least time, which means nothing
/// to a vehicle that waits), from each of the five lines; with T2a as the feed has it, and with a wish that closes
/// it. Closed, nothing waits where T2a was the one vehicle (the file alone says which waits), and S is reached by
/// T2b alone: by an early arrival only under a rule that names T2b, by one after 10:10 under one that names line
/// T2 too, by the one after T4a under any. The answer is the better of the two rules' own on paper: the later to
/// leave, and of two that leave together the sooner at S. Leaving and arriving, and the scan's too.
#[test]
fn two_rules_for_one_arrival_hold_what_each_names_and_the_same_once() {
    let b = std::fs::read(concat!(env!("CARGO_MANIFEST_DIR"), "/tests/data/keten.tt")).unwrap();
    let tt = Timetable::open(&b).unwrap();
    let line_of = |id: &str| tt.route(tt.route_of_trip(trip(&tt, id))).line;
    let (p_stop, s_stop, t2, t2a, t2b) = (stop(&tt, "TP"), stop(&tt, "TS"), line_of("T2b"), trip(&tt, "T2a"), trip(&tt, "T2b"));
    type Way = Option<(u32, u32, &'static str)>;
    // (as above: the stop, a trip of the line, where from; the answer under a rule that names no vehicle, line
    // T2, trip T2b; and the three with T2a closed)
    let sides: [(&str, &str, &str, [Way; 3], [Way; 3]); 5] = [
        ("QA", "Q1a", "QO", [Some((hm(9, 50), hm(10, 20), "Q1a T2a")), Some((hm(9, 50), hm(10, 20), "Q1a T2a")), Some((hm(9, 50), hm(10, 24), "Q1a T2b"))], [None, None, Some((hm(9, 50), hm(10, 24), "Q1a T2b"))]),
        ("RA", "R1a", "RO", [Some((hm(9, 50), hm(10, 20), "R1a T2a")), Some((hm(9, 50), hm(10, 20), "R1a T2a")), Some((hm(9, 50), hm(10, 24), "R1a T2b"))], [None, None, Some((hm(9, 50), hm(10, 24), "R1a T2b"))]),
        ("ZD", "ZX2", "ZB", [Some((hm(10, 2), hm(10, 20), "ZX1 T2a")), Some((hm(10, 3), hm(10, 24), "ZX2 T2b")), Some((hm(10, 3), hm(10, 24), "ZX2 T2b"))], [None, Some((hm(10, 3), hm(10, 24), "ZX2 T2b")), Some((hm(10, 3), hm(10, 24), "ZX2 T2b"))]),
        ("LP", "L2c", "LA", [Some((hm(10, 4), hm(10, 20), "L2b T2a")), Some((hm(10, 6), hm(10, 24), "L2c T2b")), Some((hm(10, 6), hm(10, 24), "L2c T2b"))], [None, Some((hm(10, 6), hm(10, 24), "L2c T2b")), Some((hm(10, 6), hm(10, 24), "L2c T2b"))]),
        ("WP", "W2b", "WB", [Some((hm(10, 5), hm(10, 24), "W2b T2b")); 3], [Some((hm(10, 5), hm(10, 24), "W2b T2b")); 3]),
    ];
    let names = [(NONE, NONE), (t2, NONE), (NONE, t2b), (t2, t2b)];
    let (mut files, mut both_needed) = (0, 0);
    for (side, (at, by, from, open, closed)) in sides.iter().enumerate() {
        let rule = |name: usize, least: u32| [stop(&tt, at), p_stop, line_of(by), names[name].0, NONE, names[name].1, 1, least];
        for (one, two) in (0..16).map(|k| (k / 4, k % 4)).filter(|(one, two)| one <= two) {
            let with = with_rules(&b, [rule(one, NONE), rule(two, 0)].into_iter());
            let ruled = Timetable::open(&with).unwrap();
            ruled.verify().unwrap();
            assert_eq!(ruled.rules(), tt.rules() + 2);
            let mut planner = Planner::new(ruled).unwrap();
            let scan = Reference::new(&planner, 0, -86_400, 3 * 86_400);
            for (shut, paper) in [(false, open), (true, closed)] {
                let (first, second) = (paper[one.min(2)], paper[two.min(2)]);
                let want = [first, second].into_iter().flatten().max_by_key(|w| (w.0, std::cmp::Reverse(w.1)));
                both_needed += (first != second) as u32;
                for arrive_by in [true, false] {
                    // (leaving: when the answer does; where there is none, when the line's first bus does)
                    let leave = want.map_or(tt.trip(trip(&tt, by)).first_departure.min(hm(9, 50)), |w| w.0);
                    let mut q = Query::new(Place::Stop(stop(&tt, from)), Place::Stop(s_stop), 0, if arrive_by { hm(10, 24) } else { leave });
                    q.arrive_by = arrive_by;
                    if shut {
                        q.wishes.push(Wish { what: What::Trip(t2a), how: How::Never });
                    }
                    let said = format!("side {side}, rules {:?} and {:?}, T2a closed {shut}, arriving {arrive_by}", rule(one, NONE), rule(two, 0));
                    let paper: Vec<(u32, u32, String)> = want.iter().map(|w| (w.0, w.1, w.2.to_string())).collect();
                    assert_eq!(ask(&mut planner, &q), paper, "{said}");
                    let got = planner.plan(&q);
                    assert_eq!(scan.moment_differs(&planner, &q, &got.journeys), None, "{said}");
                }
            }
            files += 1;
        }
    }
    // (in 28 of the hundred the two rules' own answers differ on paper: there each must be held for the better)
    assert_eq!((files, both_needed), (50, 28));
}

/// Two vehicles of a line that leave in the same second: each of them waits. `edges`' Lijn has the 08:11 of line
/// N2 from C, which waits for line N1 at B (no walk leads from B to C), and beside it the faster 08:11 of another
/// line, which does not wait and is not reached (`tests/edges.rs`). Here the faster one's pattern is given to
/// line N2: a line of two routes that leave C in the same second, as two branches of a line do. A timed
/// connection is a meeting of vehicles, and the feed does not say which of two that leave together it means. So
/// both are held for the bus that is in at 08:10: one is at Z at 08:20 by the faster; at 08:25 by the other where
/// a wish closes the faster; and closing the other changes nothing. Leaving at 08:00 and arriving by 08:25, and
/// the scan says the same.
#[test]
fn two_vehicles_of_a_line_that_leave_in_the_same_second_both_wait() {
    let b = bytes();
    let tt = Timetable::open(&b).unwrap();
    let (slow, fast) = (tt.route(tt.route_of_trip(trip(&tt, "N2a"))), tt.route(tt.route_of_trip(trip(&tt, "N3a"))));
    assert_ne!(slow.line, fast.line);
    let mut patterns = section(&b, b"PATN");
    patterns[fast.pattern as usize * 5] = slow.line;
    let branched = with_section(&b, b"PATN", &patterns, patterns.len() as u32 / 5);
    let two = Timetable::open(&branched).unwrap();
    two.verify().unwrap();
    assert_eq!(two.route(two.route_of_trip(trip(&two, "N3a"))).line, slow.line);
    let (by_the_slow, by_the_fast) = (vec![(hm(8, 0), hm(8, 25), "N1a N2a".to_string())], vec![(hm(8, 0), hm(8, 20), "N1a N3a".to_string())]);
    for (file, closed, want) in [(tt, None, &by_the_slow), (two, None, &by_the_fast), (two, Some("N3a"), &by_the_slow), (two, Some("N2a"), &by_the_fast)] {
        let mut planner = Planner::new(file).unwrap();
        let scan = Reference::new(&planner, 0, -86_400, 3 * 86_400);
        for arrive_by in [false, true] {
            let mut q = Query::new(Place::Stop(stop(&tt, "NA")), Place::Stop(stop(&tt, "NZ")), 0, if arrive_by { hm(8, 25) } else { hm(8, 0) });
            q.arrive_by = arrive_by;
            if let Some(id) = closed {
                q.wishes.push(Wish { what: What::Trip(trip(&tt, id)), how: How::Never });
            }
            let said = format!("two routes of the line {}, closed {closed:?}, arriving {arrive_by}", file.route(file.route_of_trip(trip(&tt, "N3a"))).line == slow.line);
            assert_eq!(&ask(&mut planner, &q), want, "{said}");
            let got = planner.plan(&q);
            assert_eq!(scan.moment_differs(&planner, &q, &got.journeys), None, "{said}");
        }
    }
}

/// The vehicles of a line that leave a stop on the file's first day, in the order they leave: the moment, the trip,
/// the next stop and the moment it is in there.
fn leaving(tt: &Timetable, stop: u32, line: u32) -> Vec<(u32, u32, u32, u32)> {
    let (lo, hi) = tt.routes_at(stop);
    let mut leaves = Vec::new();
    for (r, pos) in (lo..hi).map(|e| tt.route_at(e)) {
        let route = tt.route(r);
        if route.line != line || pos + 1 >= route.stops {
            continue;
        }
        for t in (route.first_trip..route.first_trip + route.trips).filter(|t| tt.runs(tt.trip(*t).service, 0)) {
            leaves.push((tt.time(tt.trip_times(t), pos).1, t, tt.pattern_stop(route.first_stop + pos + 1).stop, tt.time(tt.trip_times(t), pos + 1).0));
        }
    }
    leaves.sort();
    leaves
}

/// Searching back, a vehicle that waits is held for what arrived since the one before it left. That one is itself
/// an arrival it waits for, and for longer: since the one before that left, and where there is none, as far back
/// as the search reads at all. The longer wait is that one vehicle's, on the route it runs on. It was taken for
/// every route at the stop: each was read back to the search's limit, a step a trip, past every arrival the
/// vehicle does not wait for.
///
/// The line whose day begins last, and its second bus of the day (20:52, half an hour after the first): by a rule
/// by line it waits for what arrives at the stop most routes call at (22). A wish closes the 58 arrivals it waits
/// for, so its wait has nothing to board, and the answer is the one of a file in which the day's first bus alone
/// waits (a rule by trip). What its wait costs on top of that file's question is then the looking up of the bus
/// before and the reading at the 22 routes, a step for each closed arrival and one to end (none where the first
/// arrival of a day to read already lies past the wait: that day is not read): 1,277 steps where the search may
/// read two hours back, 1,292 with eight, 1,299 with a day (it was 1,464, 2,150 and 2,910: a step for each of the
/// 1,631 arrivals earlier in the day that the limit let it reach). Held: no further apart than a step a route,
/// and with a day less than those earlier arrivals would take to read.
///
/// The hub's routes stand after that line's in the file. So the same again the other way about, at a stop whose
/// routes all stand before the line's: the one with the most arrivals before such a line's first bus (17 routes,
/// 291 arrivals before line 67's first of the day, 8 while its second waits): 137, 137 and 138 steps, where it
/// was 196, 403 and 423.
#[test]
fn searching_back_a_vehicle_that_waits_reads_no_route_past_its_wait() {
    let b = std::fs::read(concat!(env!("CARGO_MANIFEST_DIR"), "/tests/data/utrecht-20261117.tt")).unwrap();
    let tt = Timetable::open(&b).unwrap();
    let served: Vec<u32> = (0..tt.stops()).filter(|s| tt.routes_at(*s).0 != tt.routes_at(*s).1).collect();
    // the trips of the routes at a stop: the first of them, and the one past the last
    let trips_at = |stop: u32| {
        let (lo, hi) = tt.routes_at(stop);
        let routes = || (lo..hi).map(|e| tt.route(tt.route_at(e).0));
        (routes().map(|r| r.first_trip).min().unwrap(), routes().map(|r| r.first_trip + r.trips).max().unwrap())
    };
    // each line's first bus of the day at each stop it leaves, where a second follows it: the moment, the trip, the
    // stop, the line, and the moment the second leaves
    let mut firsts: Vec<(u32, u32, u32, u32, u32)> = Vec::new();
    for &stop in served.iter() {
        let (lo, hi) = tt.routes_at(stop);
        for line in (lo..hi).map(|e| tt.route(tt.route_at(e).0).line) {
            let leaves = leaving(&tt, stop, line);
            if leaves.len() >= 2 && leaves[0].0 < leaves[1].0 {
                firsts.push((leaves[0].0, leaves[0].1, stop, line, leaves[1].0));
            }
        }
    }
    // what arrives at a stop on that day: the moment, the trip and the stop before
    let arrivals_at = |stop: u32| -> Vec<(u32, u32, u32)> {
        let (lo, hi) = tt.routes_at(stop);
        (lo..hi)
            .map(|e| tt.route_at(e))
            .filter(|(_, pos)| *pos > 0)
            .flat_map(|(r, pos)| {
                let (route, tt) = (tt.route(r), &tt);
                (route.first_trip..route.first_trip + route.trips).filter(move |t| tt.runs(tt.trip(*t).service, 0)).map(move |t| (tt.time(tt.trip_times(t), pos).0, t, tt.pattern_stop(route.first_stop + pos - 1).stop))
            })
            .collect()
    };
    // what the wait of the line's second bus at `second` takes, for what arrives at `far`, under three horizons;
    // with the routes there, the arrivals waited for and the earlier ones
    let wait = |far: u32, second: u32, line: u32| {
        let (lo, hi) = tt.routes_at(far);
        let leaves = leaving(&tt, second, line);
        let (first, bus) = (leaves[0], leaves[1]);
        let arrivals = arrivals_at(far);
        let waited: Vec<(u32, u32, u32)> = arrivals.iter().copied().filter(|a| a.0 > first.0 && a.0 <= bus.0).collect();
        let earlier = arrivals.iter().filter(|a| a.0 <= first.0).count() as u64;
        let origin = waited.iter().max().unwrap().2;
        let alone = with_rules(&b, [[far, second, NONE, NONE, NONE, first.1, 1, NONE]].into_iter());
        let by_line = with_rules(&b, [[far, second, NONE, line, NONE, NONE, 1, NONE]].into_iter());
        let mut planners = [Planner::new(Timetable::open(&alone).unwrap()).unwrap(), Planner::new(Timetable::open(&by_line).unwrap()).unwrap()];
        let scan = Reference::new(&planners[1], 0, -86_400, 3 * 86_400);
        let mut more = Vec::new();
        for horizon in [2 * 3600, 8 * 3600, 86_400] {
            let mut q = Query::new(Place::Stop(origin), Place::Stop(bus.2), 0, bus.3);
            (q.arrive_by, q.max_rides, q.limits.horizon, q.limits.patient) = (true, 2, horizon, false);
            q.wishes = waited.iter().map(|a| Wish { what: What::Trip(a.1), how: How::Never }).collect();
            let [first_alone, line_waits] = [0, 1].map(|k| planners[k].plan(&q));
            assert!(!first_alone.cut_short && !line_waits.cut_short && !line_waits.journeys.is_empty() && line_waits.journeys == first_alone.journeys, "{q:?}");
            for j in line_waits.journeys.iter() {
                assert_eq!(impossible(&planners[1], &q, j), None, "{j:?}");
            }
            assert_eq!(scan.moment_differs(&planners[1], &q, &line_waits.journeys), None, "a horizon of {horizon} s");
            more.push(line_waits.steps - first_alone.steps);
        }
        println!("line {line}'s second bus of the day leaves stop {second} at {} ({} s after the first): it waits for {} arrivals at the {} routes of stop {far}, and {earlier} arrive earlier; its wait takes {more:?} steps where the search reads two hours back, eight, and a day", bus.0, bus.0 - first.0, waited.len(), hi - lo);
        (more, (hi - lo) as u64, waited.len(), earlier)
    };
    // the stop most routes call at, and the line whose day begins last: its routes stand before the hub's
    let hub = *served.iter().max_by_key(|s| (tt.routes_at(**s).1 - tt.routes_at(**s).0, **s)).unwrap();
    let (_, first, second, line, _) = firsts.iter().copied().filter(|f| f.2 != hub).max().unwrap();
    assert!(first < trips_at(hub).0, "trip {first}, the hub's from {}", trips_at(hub).0);
    let (more, routes, waited, earlier) = wait(hub, second, line);
    assert!(routes >= 20 && waited >= 20 && earlier >= 1000, "{routes} routes, {waited} arrivals waited for, {earlier} earlier");
    assert!(more.iter().all(|m| *m <= more[0] + routes) && more[2] < earlier, "{more:?}");
    // (the numbers themselves, as the words above have them: a day whose first arrival to read lies past the
    // wait is not read, which is a step fewer for each such day at each route)
    assert_eq!(more, [1277, 1292, 1299]);
    // and the other way about: a stop whose routes all stand before a line's in the file, with the second bus of
    // that line where it has an arrival there to wait for; of those the one with the most arrivals before
    let (earlier, far, second, line) = served
        .iter()
        .flat_map(|far| {
            let (arrivals, last) = (arrivals_at(*far), trips_at(*far).1);
            let before = move |f: &(u32, u32, u32, u32, u32)| arrivals.iter().filter(|a| a.0 <= f.0).count();
            let arrivals = arrivals_at(*far);
            firsts.iter().filter(move |f| f.2 != *far && last <= f.1 && arrivals.iter().any(|a| a.0 > f.0 && a.0 <= f.4)).map(move |f| (before(f), *far, f.2, f.3)).max()
        })
        .max()
        .unwrap();
    let (more, routes, waited, _) = wait(far, second, line);
    assert!(waited >= 1 && earlier as u64 >= 10 * routes, "{routes} routes, {waited} arrivals waited for, {earlier} earlier");
    assert!(more.iter().all(|m| *m <= more[0] + routes) && more[2] < earlier as u64, "{more:?}");
    assert_eq!(more, [137, 137, 138]);
}

/// Where the feed has rules for a change, reading them is counted, a step a rule each time: where an arrival's
/// rules are read; for each trip they are asked about (may it be boarded, and when); and to ask whether they speak
/// of a route at all, which decides how a trip boarded there is held behind the others. That last asking is for
/// a trip that is boarded: it is made when the first one is, once, and a label that boards nothing on a route
/// has not read the rules for it. (It was made for every route such a label stood before, whatever came of it:
/// 3 to 11 % of the steps of a country's questions.) **This holds the count and not the answer:** the answers are
/// the same either way, and each case says so only of itself, with the rules and without.
///
/// On paper, `edges`. Island M: M1a is in at MS at 08:10 and by the feed needs five minutes for M2a (08:12), so
/// M2b (08:20) is boarded. Island T: T1a is in at TB at 08:10, needs eight minutes for T2a at TC (08:16), and
/// T2b (08:25) and T2c (09:13) follow. A hundred more rules for the same two stops, which name two other trips
/// and fit nothing, cost each case a hundred times the steps a rule that it says.
#[test]
fn the_rules_are_asked_about_a_route_when_a_trip_of_it_is_boarded() {
    let b = bytes();
    let tt = Timetable::open(&b).unwrap();
    let (s, t) = (|id: &str| stop(&tt, id), |id: &str| trip(&tt, id));
    let never = |id: &str| Wish { what: What::Trip(t(id)), how: How::Never };
    let m2 = tt.route(tt.route_of_trip(t("M2a"))).line;
    let (m, on_t) = (["MA", "MZ", "MS", "MS", "M2a", "M1a"], ["TA", "TZ", "TB", "TC", "T2a", "T1a"]);
    // the island (its ends, the two stops of its rule, two trips no arrival fits), arriving by or not, the moment,
    // the wishes, weighed or not; and the steps a rule
    let cases: [(&str, [&str; 6], bool, u32, Vec<Wish>, bool, u64); 6] = [
        // the arrival reads them; they are asked about M2a, which they bar, and about M2b; and whether they speak
        // of the route, as M2b is boarded
        ("M as the feed is", m, false, hm(8, 0), vec![], true, 4),
        // nothing is boarded and no trip is asked about: the arrival reads them, in each of the plan's two
        // searches (the second, further, since the first found nothing), and that is all
        ("M, both trips of M2 closed", m, false, hm(8, 0), vec![never("M2a"), never("M2b")], true, 2),
        // (as where the label never stands before the route)
        ("M, the line M2 closed", m, false, hm(8, 0), vec![Wish { what: What::Line(m2), how: How::Never }], true, 2),
        // the one trip left is asked about and barred: nothing is boarded
        ("M, M2b closed", m, false, hm(8, 0), vec![never("M2b")], true, 4),
        // searching back from M2a, the one trip before it is asked about and barred: nothing is boarded
        ("M, arriving by 08:20", m, true, hm(8, 20), vec![], true, 4),
        // two trips are boarded in one boarding, the costlier T2b and then T2c: the arrival reads them, they are
        // asked about T2a, T2b and T2c, and once whether they speak of the route
        ("T, T2b avoided and every option asked for", on_t, false, hm(8, 0), vec![Wish { what: What::Trip(t("T2b")), how: How::Avoid(600) }], false, 5),
    ];
    let mut counts = Vec::new();
    for (name, island, back, time, wishes, weigh, a_rule) in cases {
        let under = |more: u32| {
            let file = with_rules(&b, (0..more).map(|i| [s(island[2]), s(island[3]), NONE, NONE, t(island[4]), t(island[5]), 2, 600 + i]));
            let mut planner = Planner::new(Timetable::open(&file).unwrap()).unwrap();
            let mut q = Query::new(Place::Stop(s(island[0])), Place::Stop(s(island[1])), 0, time);
            (q.arrive_by, q.wishes, q.weigh) = (back, wishes.clone(), weigh);
            let a = planner.plan(&q);
            assert!(!a.cut_short, "{name}");
            for j in a.journeys.iter() {
                assert_eq!(impossible(&planner, &q, j), None, "{name}: {j:?}");
            }
            a
        };
        let (plain, more) = (under(0), under(100));
        assert_eq!(more.journeys, plain.journeys, "{name}");
        assert_eq!(more.steps - plain.steps, 100 * a_rule, "{name}: {} steps, and {} under a hundred rules more", plain.steps, more.steps);
        counts.push((name, plain.journeys.len(), plain.steps));
    }
    // (and the cases are what their names say: a journey where a trip is boarded, none where none is)
    assert_eq!(counts.iter().map(|c| c.1).collect::<Vec<_>>(), [1, 0, 0, 0, 0, 2], "{counts:?}");
}

/// The same on a country's file, where a stop has hundreds of routes: the one ride of the question, its arrival
/// under 60,000 rules that say the same, in steps and in milliseconds (the least of five).
/// `ATLAS_TRANSIT_FILE=<file> cargo test --release --test many -- --ignored --nocapture`
#[test]
#[ignore = "needs the whole country's file: ATLAS_TRANSIT_FILE=<file> cargo test --release --test many -- --ignored --nocapture"]
fn an_arrival_under_many_rules_on_a_countrys_file() {
    let file = std::env::var("ATLAS_TRANSIT_FILE").expect("ATLAS_TRANSIT_FILE names no timetable file");
    let b = std::fs::read(&file).unwrap();
    let tt = Timetable::open(&b).unwrap();
    let (hub, line, a, to) = hub_and_an_arrival(&tt);
    let (lo, hi) = tt.routes_at(hub);
    let mut lines: Vec<u32> = (lo..hi).map(|e| tt.route(tt.route_at(e).0).line).collect();
    lines.sort_unstable();
    lines.dedup();
    let of_line = (lo..hi).filter(|e| tt.route(tt.route_at(*e).0).line == line).count() as u64;
    let mut q = Query::new(Place::Stop(a), Place::Stop(to), 0, hm(8, 0));
    // (the cap on the steps out of the way: this measures what an arrival takes, however much)
    (q.max_rides, q.limits.steps) = (1, 10_000_000_000);
    // The arrival the rules are about: where the answer's ride ends, and the line it is by. (Not always the stop
    // asked for: on a day the busiest route does not run, the way there is another line's to a stop beside it.)
    let (x, came_by) = Planner::new(tt).unwrap().plan(&q).journeys.iter().flat_map(|j| j.legs.iter()).find_map(|l| if let Leg::Ride { route, to, .. } = l { Some((*to, tt.route(*route).line)) } else { None }).expect("no ride from the busiest route's first stop to its second");
    assert!(x != hub);
    println!("{file}: {} routes call at stop {hub}, of {} lines ({of_line} of the first's); the arrival is at stop {x} from {a}", hi - lo, lines.len());
    let measure = |name: &str, bytes: &[u8]| {
        let mut p = Planner::new(Timetable::open(bytes).unwrap()).unwrap();
        let (mut least, mut steps) = (std::time::Duration::MAX, 0);
        for _ in 0..5 {
            let began = std::time::Instant::now();
            let got = p.plan(&q);
            least = least.min(began.elapsed());
            assert!(!got.cut_short && !got.journeys.is_empty(), "{name}");
            steps = got.steps;
        }
        println!("{name}: {steps} steps, {:.3} ms", least.as_secs_f64() * 1000.0);
        steps
    };
    let without = measure("without the rules", &b);
    let same = measure("60,000 rules that say the same (the first line waits)", &with_rules(&b, (0..60_000u32).map(|k| [x, hub, NONE, line, NONE, NONE, 1, k])));
    let any = measure("60,000 rules by which whatever leaves there waits for the line one came by", &with_rules(&b, (0..60_000u32).map(|k| [x, hub, came_by, NONE, NONE, NONE, 1, k])));
    // Reading them, and one working out: a step for each route at the hub, and for each of the line's another for
    // every service day in reach (eight at the most here).
    let once = (hi - lo) as u64 + 8 * of_line + 100;
    assert!(same > without + 60_000 && same - without < 60_000 + once, "{without} {same}");
    // (whatever leaves the hub: every route there is of a line the rule fits, so one working out reads them all)
    assert!(any > without + 60_000 && any - without < 60_000 + 9 * (hi - lo) as u64 + 100, "{without} {any}");
}
