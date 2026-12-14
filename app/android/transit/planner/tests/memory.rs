//! What a timetable takes in memory beside its own bytes: nothing to open it, an index a planner makes once, and
//! what a planner that has answered keeps for the next question. Counted by an allocator that counts every byte
//! asked for and given back, so this file has the only `unsafe` of the crate's tests, and its tests never run at
//! once: one's bytes would be counted with the other's.
//!
//! The numbers are the README's ("What it takes in memory"); the interface's host reads them to know what
//! `atlas_transit_open` costs on a phone. The second test says them for a country's file:
//! `ATLAS_TRANSIT_FILE=<file> cargo test --test memory -- --ignored --nocapture`.

use atlas_transit::plan::{CELL_BYTES, LABEL_BYTES};
use atlas_transit::query::{MAX_LABELS, MAX_RIDES, MIN_LABELS};
use atlas_transit::{Answer, How, TooLarge, Limits, Mode, Place, Planner, Query, Timetable, What, Wish};
use std::alloc::{GlobalAlloc, Layout, System};
use std::cell::Cell;
use std::sync::{Mutex, MutexGuard};
use std::sync::atomic::{AtomicUsize, Ordering::Relaxed};

const NONE: u32 = u32::MAX;

struct Counting;

/// Where a count begins, so that bytes given back that were taken before it began pull nothing below zero.
const START: usize = 1 << 48;
static LIVE: AtomicUsize = AtomicUsize::new(START);
static MOST: AtomicUsize = AtomicUsize::new(START);
/// The largest single piece of memory asked for.
static LARGEST: AtomicUsize = AtomicUsize::new(0);
/// Every piece asked for, by its size, in the order asked (the first `PIECES.len()` of a count), and how many.
static PIECES: [AtomicUsize; 4096] = [const { AtomicUsize::new(0) }; 4096];
static ASKED: AtomicUsize = AtomicUsize::new(0);
static ONE_AT_A_TIME: Mutex<()> = Mutex::new(());

/// One test at a time, whatever became of the one before.
fn alone() -> MutexGuard<'static, ()> {
    ONE_AT_A_TIME.lock().unwrap_or_else(|poisoned| poisoned.into_inner())
}

thread_local! {
    /// Whether this thread's bytes are counted now: the measuring test's own, and no other thread's (the test
    /// harness has its own to write with).
    static COUNTED: Cell<bool> = const { Cell::new(false) };
}

fn counted() -> bool {
    COUNTED.try_with(|c| c.get()).unwrap_or(false)
}

fn more(bytes: usize) {
    if counted() {
        MOST.fetch_max(LIVE.fetch_add(bytes, Relaxed) + bytes, Relaxed);
    }
}

fn piece(bytes: usize) {
    if counted() {
        LARGEST.fetch_max(bytes, Relaxed);
        if let Some(slot) = PIECES.get(ASKED.fetch_add(1, Relaxed)) {
            slot.store(bytes, Relaxed);
        }
    }
}

/// The sizes of the pieces the last count asked for, in the order asked.
fn pieces() -> Vec<usize> {
    let n = ASKED.load(Relaxed);
    assert!(n <= PIECES.len(), "{n} pieces were asked for, more than are kept");
    PIECES[..n].iter().map(|p| p.load(Relaxed)).collect()
}

fn fewer(bytes: usize) {
    if counted() {
        LIVE.fetch_sub(bytes, Relaxed);
    }
}

// (the system's allocator, with the bytes counted)
unsafe impl GlobalAlloc for Counting {
    unsafe fn alloc(&self, l: Layout) -> *mut u8 {
        more(l.size());
        piece(l.size());
        unsafe { System.alloc(l) }
    }

    unsafe fn alloc_zeroed(&self, l: Layout) -> *mut u8 {
        more(l.size());
        piece(l.size());
        unsafe { System.alloc_zeroed(l) }
    }

    unsafe fn dealloc(&self, p: *mut u8, l: Layout) {
        fewer(l.size());
        unsafe { System.dealloc(p, l) }
    }

    unsafe fn realloc(&self, p: *mut u8, l: Layout, new: usize) -> *mut u8 {
        piece(new);
        if new >= l.size() {
            more(new - l.size());
        } else {
            fewer(l.size() - new);
        }
        unsafe { System.realloc(p, l, new) }
    }
}

#[global_allocator]
static COUNTING: Counting = Counting;

/// What `f` gives, the bytes it leaves taken, and the most it holds at once.
fn taken<T>(f: impl FnOnce() -> T) -> (T, usize, usize) {
    LIVE.store(START, Relaxed);
    MOST.store(START, Relaxed);
    LARGEST.store(0, Relaxed);
    ASKED.store(0, Relaxed);
    COUNTED.with(|c| c.set(true));
    let out = f();
    COUNTED.with(|c| c.set(false));
    (out, LIVE.load(Relaxed).saturating_sub(START), MOST.load(Relaxed).saturating_sub(START))
}

/// The bytes `f` gives back of what was taken before it.
fn given_back(f: impl FnOnce()) -> usize {
    LIVE.store(START, Relaxed);
    COUNTED.with(|c| c.set(true));
    f();
    COUNTED.with(|c| c.set(false));
    START.saturating_sub(LIVE.load(Relaxed))
}

/// A file's bytes taken, each as (kept, the most at once): to open it, for the planner's index, by eight questions
/// of two hours on the first day, and by one more on each of up to twenty more days (a planner keeps the lists of
/// the days asked about lately, sixteen at most from one plan to the next: tests/weeks.rs counts them).
struct Taken {
    open: (usize, usize),
    index: (usize, usize),
    asked: (usize, usize),
    days: (usize, usize),
}

fn of(bytes: &[u8]) -> Taken {
    let (tt, kept, most) = taken(|| Timetable::open(bytes).unwrap());
    let open = (kept, most);
    let (mut planner, kept, most) = taken(|| Planner::new(tt).unwrap());
    let index = (kept, most);
    let served: Vec<u32> = (0..tt.stops()).filter(|s| tt.stop(*s).kind == 0 && tt.routes_at(*s).0 != tt.routes_at(*s).1).collect();
    let ask = |planner: &mut Planner, day: i32, questions: usize| {
        for k in 0..questions {
            let (a, b) = (served[k * served.len() / 8], served[(k * 3 + 5) % 8 * served.len() / 8 + served.len() / 16]);
            let mut q = Query::new(Place::Stop(a), Place::Stop(b), day, 8 * 3600);
            q.window = 7200;
            planner.plan(&q);
        }
    };
    let (_, kept, most) = taken(|| ask(&mut planner, 0, 8));
    let asked = (kept, most);
    let (_, kept, most) = taken(|| (1..tt.days().min(21) as i32).for_each(|day| ask(&mut planner, day, 1)));
    Taken { open, index, asked, days: (kept, most) }
}

fn read(name: &str) -> Vec<u8> {
    std::fs::read(format!("{}/tests/data/{name}", env!("CARGO_MANIFEST_DIR"))).unwrap()
}

fn mb(bytes: usize) -> f64 {
    bytes as f64 / 1e6
}

fn said(name: &str, bytes: &[u8], t: &Taken) {
    let tt = Timetable::open(bytes).unwrap();
    let a_mb = |n: usize| n as f64 / bytes.len() as f64;
    println!(
        "{name}: a file of {:.1} MB, {} stops, {} trips, {} rules, {} days. To open it: {} bytes kept, {} at most. The planner's index: {:.2} MB kept ({:.3} a MB of file, {:.0} bytes a stop), {:.2} MB at most. Eight questions of two hours: {:.2} MB kept ({:.3} a MB of file), {:.2} MB at most. One on each of {} more days: {:.2} MB kept on top, {:.2} MB at most.",
        mb(bytes.len()),
        tt.stops(),
        tt.trips(),
        tt.rules(),
        tt.days(),
        t.open.0,
        t.open.1,
        mb(t.index.0),
        a_mb(t.index.0),
        t.index.0 as f64 / tt.stops() as f64,
        mb(t.index.1),
        mb(t.asked.0),
        a_mb(t.asked.0),
        mb(t.asked.1),
        tt.days().min(21) - 1,
        mb(t.days.0),
        mb(t.days.1)
    );
}

/// The file with rules added (as `many.rs` adds them): its rules' section put anew at the end, sorted.
fn with_rules(b: &[u8], more: impl Iterator<Item = [u32; 8]>) -> Vec<u8> {
    let word = |o: usize| u32::from_le_bytes(b[o..o + 4].try_into().unwrap());
    let at = (0..word(12) as usize).map(|i| 16 + i * 16).find(|o| &b[*o..*o + 4] == b"TRUL").unwrap();
    let (off, len) = (word(at + 4) as usize, word(at + 8) as usize);
    let mut rules: Vec<[u32; 8]> = b[off..off + len].chunks_exact(32).map(|r| core::array::from_fn(|k| u32::from_le_bytes(r[k * 4..k * 4 + 4].try_into().unwrap()))).collect();
    rules.extend(more);
    rules.sort_unstable();
    let mut out = b.to_vec();
    out.resize(out.len().div_ceil(8) * 8, 0);
    let to = out.len() as u32;
    out.extend(rules.iter().flatten().flat_map(|w| w.to_le_bytes()));
    for (k, v) in [to, rules.len() as u32 * 32, rules.len() as u32].into_iter().enumerate() {
        out[at + 4 + k * 4..at + 8 + k * 4].copy_from_slice(&v.to_le_bytes());
    }
    out
}

/// Utrecht's day: opening takes nothing, the index is a small part of the file, a planner that has answered keeps
/// what the README says, and a rule that names a line that waits costs the index what the README says.
#[test]
fn a_file_takes_what_the_readme_says() {
    let _one = alone();
    let bytes = read("utrecht-20261117.tt");
    let t = of(&bytes);
    said("Utrecht", &bytes, &t);
    let tt = Timetable::open(&bytes).unwrap();
    assert_eq!(t.open, (0, 0));
    // the index: by stop, by walk, by stop of a pattern, and no more than a fifth of the file
    assert!(t.index.0 * 5 < bytes.len() && t.index.1 < t.index.0 * 2, "{:?}", t.index);
    // a planner that has answered: the work of a search is kept for the next, and a day's lists
    assert!(t.asked.0 < 3 * bytes.len() && t.asked.1 < 2 * t.asked.0, "{:?}", t.asked);
    // rules that name a line that waits, between stops no rule joined before: what each costs the index
    let n = 50_000u32;
    assert!((tt.stops() / 2).pow(2) >= n && tt.lines() > 0);
    let pairs = (0..n).map(|k| [k % (tt.stops() / 2), tt.stops() / 2 + k / (tt.stops() / 2), NONE, k % tt.lines(), NONE, NONE, 1, NONE]);
    let with = with_rules(&bytes, pairs);
    let ruled = Timetable::open(&with).unwrap();
    ruled.verify().unwrap();
    assert_eq!(ruled.rules(), tt.rules() + n);
    let (planner, kept, most) = taken(|| Planner::new(ruled).unwrap());
    let (each, made) = ((kept - t.index.0) as f64 / n as f64, (most - t.index.1) as f64 / n as f64);
    println!("with {n} rules more that name a line that waits: {:.2} MB kept, {:.2} MB at most: {each:.1} bytes a rule kept and {made:.0} while the index is made, on top of the 32 it has in the file", mb(kept), mb(most));
    drop(planner);
    // while it is made: its number (4), the pair of stops each way (16), what the change takes at each end (24),
    // and for the rules where one waits and for the rules that bind a stop (4) and a stop with a line (8); and
    // once, a bit a stop each way for where one waits
    assert_eq!(most - t.index.1, 68 * n as usize + 2 * 8 * tt.stops().div_ceil(64) as usize);
    // kept: the pair of stops each way and its number, and what many rules say alike once
    assert!((20.0..40.0).contains(&each), "{each}");
}

/// A question on Utrecht's day whose searches make many labels (more than 12,000): two hours between two points,
/// with wishes that cost and every option asked for.
fn many_labels(tt: &Timetable) -> Query {
    let stops: Vec<u32> = (0..tt.stops()).filter(|s| tt.stop(*s).kind == 0 && tt.routes_at(*s).0 != tt.routes_at(*s).1).collect();
    let (a, z) = (tt.stop(stops[stops.len() / 7]), tt.stop(stops[stops.len() * 5 / 7]));
    let mut q = Query::new(Place::Point { lat: a.lat + 2500, lon: a.lon - 1500 }, Place::Point { lat: z.lat - 1500, lon: z.lon + 2500 }, 0, 7 * 3600);
    (q.window, q.weigh, q.limits.options, q.limits.bag) = (7200, false, 1024, 16);
    q.wishes = vec![Wish { what: What::Mode(Mode::Bus), how: How::Avoid(240) }, Wish { what: What::Stop { stop: stops[stops.len() / 2], through: true }, how: How::Avoid(300) }];
    q
}

/// What the labels' cap costs is what the cap says. A label is `LABEL_BYTES`, and the list of a search's labels has
/// room for as many as the cap and never more: it grows by doubling as far as the cap, not past it, so a cap that
/// is no power of two is not paid for as the next one. Whoever sets the cap by a phone's memory multiplies, as the
/// interface's header says (`ATLAS_TRANSIT_Q_LABELS`). And beside the labels a planner keeps `CELL_BYTES` a stop
/// for each ride a journey may have and one more, which is what `max_rides` costs.
#[test]
fn the_labels_take_what_their_cap_says() {
    let _one = alone();
    let bytes = read("utrecht-20261117.tt");
    let tt = Timetable::open(&bytes).unwrap();
    let mut q = many_labels(&tt);
    let mut kept_at = Vec::new();
    for (cap, rides) in [(5000u32, 8u32), (9000, 8), (12_000, 8), (12_000, 16)] {
        let mut planner = Planner::new(tt).unwrap();
        (q.limits.labels, q.max_rides) = (cap, rides);
        let (answer, kept, most) = taken(|| planner.plan(&q));
        let largest = LARGEST.load(Relaxed);
        println!("a cap of {cap} labels and {rides} rides on Utrecht's {} stops: {} labels made; the largest piece {largest} bytes, {kept} kept, {most} at the most", tt.stops(), answer.labels);
        // the cap was met, and the labels are the largest piece of all: the cap's worth to the byte
        assert!(answer.cut_by & Answer::LABELS != 0 && answer.labels == cap, "the cap of {cap} was not met: {} labels", answer.labels);
        assert!(cap as usize * LABEL_BYTES > tt.stops() as usize * (rides as usize + 1) * CELL_BYTES);
        assert_eq!(largest, cap as usize * LABEL_BYTES, "a cap of {cap} labels");
        kept_at.push(kept);
    }
    // and a plan takes what it needs, not what it may: under a cap it does not meet, the list has room for what
    // was made and less than as much again
    let mut planner = Planner::new(tt).unwrap();
    (q.limits.labels, q.max_rides) = (1_000_000, 8);
    let (answer, _, _) = taken(|| planner.plan(&q));
    let (largest, made) = (LARGEST.load(Relaxed), answer.labels as usize * LABEL_BYTES);
    assert!(answer.cut_by == 0 && answer.labels > 8192 && (made..2 * made).contains(&largest), "{} labels, the largest piece {largest}", answer.labels);
    // eight rides more a journey: eight cells more a stop, and for each round the heads of four small lists
    let more = kept_at[3] - kept_at[2];
    let cells = 8 * tt.stops() as usize * CELL_BYTES;
    assert!((cells..=cells + 8 * 128).contains(&more), "{more} bytes for eight rides more, {cells} of them cells");
}

#[test]
#[ignore = "needs the whole country's file: ATLAS_TRANSIT_FILE=<file> cargo test --test memory -- --ignored --nocapture"]
fn a_country_takes_what_the_readme_says() {
    let _one = alone();
    let file = std::env::var("ATLAS_TRANSIT_FILE").expect("ATLAS_TRANSIT_FILE names no timetable file of the Netherlands");
    let bytes = std::fs::read(&file).unwrap();
    let t = of(&bytes);
    said(&file, &bytes, &t);
    assert_eq!(t.open, (0, 0));
    assert!(t.index.0 * 5 < bytes.len() && t.index.1 < t.index.0 * 2, "{:?}", t.index);
    assert!(t.asked.0 + t.days.0 < 3 * bytes.len(), "{:?} {:?}", t.asked, t.days);
    // and the most the index held while it was made is what was known of the file before
    let says = Planner::index_bytes(&Timetable::open(&bytes).unwrap());
    println!("its index was said to take {says} bytes before it was made (the packer's summary says the same of the file)");
    assert_eq!(t.index.1 as u64, says);
}

/// What a planner's index takes is known before it is made, to the byte: of every file here the most held at once
/// while it is made is what `Planner::index_bytes` said, and what stays is no more. The six files written by
/// hand take what the packer says of them when it writes them, and so does a planner at the least (its index, a
/// search's lists and the fewest labels, which the packer holds to a phone's bound before it writes a file, or to
/// the bound its run says):
/// ../pack/test_ttpack.py holds the same twelve numbers.
#[test]
fn an_index_takes_what_was_said_before_it_was_made() {
    let _one = alone();
    for (name, packer) in [
        ("tiny.tt", Some((352, 36084))),
        ("edges.tt", Some((1704, 51168))),
        ("autumn.tt", Some((152, 34720))),
        ("waits.tt", Some((160, 34112))),
        ("keten.tt", Some((2660, 54106))),
        ("weeks.tt", Some((292, 36600))),
        ("utrecht-20261117.tt", None),
    ] {
        let bytes = read(name);
        let tt = Timetable::open(&bytes).unwrap();
        let says = Planner::index_bytes(&tt);
        let (planner, kept, most) = taken(|| Planner::new(tt).unwrap());
        drop(planner);
        println!("{name}: said {says} bytes, held {most} at the most, kept {kept}");
        assert_eq!(most as u64, says, "{name}: the most held at once is not what was said");
        assert!(kept <= most, "{name}");
        if let Some(packer) = packer {
            assert_eq!((says, Planner::least_bytes(&tt)), packer, "{name}: the packer's test has other numbers");
        }
    }
    // and with rules that name the same line at the same stop many times over, which the index keeps once
    let bytes = read("utrecht-20261117.tt");
    let tt = Timetable::open(&bytes).unwrap();
    let n = 50_000u32;
    let with = with_rules(&bytes, (0..n).map(|k| [k % 40, 300 + k % 7, NONE, k % 3, k % 5, NONE, 1 + k % 4, NONE]));
    let ruled = Timetable::open(&with).unwrap();
    assert_eq!(ruled.rules(), tt.rules() + n);
    let says = Planner::index_bytes(&ruled);
    let (planner, kept, most) = taken(|| Planner::new(ruled).unwrap());
    drop(planner);
    println!("with {n} rules more, many alike: said {says} bytes, held {most} at the most, kept {kept}");
    assert_eq!(most as u64, says);
    assert!(kept * 2 < most, "rules alike are kept once: {kept} of {most}");
}

/// Over what it may take no planner is made, and not a byte was asked for; at it one is. What it takes at the least
/// is its index, the lists a plan's search sizes by the file, and the fewest labels a plan may be held to
/// (`Planner::least_bytes`): a bound with room for the index alone made a planner before, whose first plan then
/// asked for the lists and for as many labels as its query said, with no bound on either (the reviewer's finding 10
/// of 30 November). At the bound a planner's plans hold the fewest labels, whatever they ask. The library's own
/// bound is far from any timetable.
#[test]
fn what_would_pass_the_bound_is_refused_before_any_memory_is_asked_for() {
    let _one = alone();
    for name in ["tiny.tt", "edges.tt", "waits.tt", "utrecht-20261117.tt"] {
        let bytes = read(name);
        let tt = Timetable::open(&bytes).unwrap();
        let (index, work, least) = (Planner::index_bytes(&tt), Planner::work_bytes(&tt), Planner::least_bytes(&tt));
        assert_eq!(least, index + work + MIN_LABELS as u64 * LABEL_BYTES as u64, "{name}");
        for limit in [least - 1, index + work, index, least / 2, 0] {
            let limits = Limits { memory: limit, ..Limits::default() };
            let (refused, kept, most) = taken(|| Planner::within(tt, &limits).err());
            assert_eq!(refused, Some(TooLarge { bytes: least, limit }), "{name}");
            assert_eq!((kept, most), (0, 0), "{name}: memory was asked for all the same");
        }
        let mut planner = Planner::within(tt, &Limits { memory: least, ..Limits::default() }).unwrap();
        let mut q = Query::new(Place::Stop(0), Place::Stop(tt.stops() - 1), 0, 8 * 3600);
        for asked in [0, MIN_LABELS, 2_000_000, u32::MAX] {
            q.limits.labels = asked;
            planner.plan(&q);
            assert_eq!(planner.given().0, MIN_LABELS as usize, "{name}: {asked} labels asked for");
        }
        assert!(least * 100 < Limits::default().memory, "{name}");
    }
    assert_eq!(Limits::default().memory, 256 << 20);
}

/// What a plan's search holds that the file sizes is known before any of it is asked for, to the byte
/// (`Planner::work_bytes`, for the most rides a query may ask): each list it counts is a piece the first plan asks
/// for, of just that size (but the one by pattern, which is asked for by the first plan that counts rides from a
/// journey's end: on Utrecht's day this one, which looks for a way with fewer rides). Asked again, a plan asks
/// for none of them anew. The lists made for one count of rides go before those for another are asked for, so
/// what the most rides take is the most there is, whatever was asked before. What a plan holds beside these and
/// its labels no bound holds, and it is said here for what it is: the lists of the days it reads, and the lists
/// that grow as a search goes.
#[test]
fn a_plans_lists_take_what_was_said_before_they_were_made() {
    let _one = alone();
    for name in ["tiny.tt", "edges.tt", "waits.tt", "keten.tt", "utrecht-20261117.tt"] {
        let bytes = read(name);
        let tt = Timetable::open(&bytes).unwrap();
        let (stops, routes, patterns) = (tt.stops() as usize, tt.routes() as usize, tt.patterns() as usize);
        let says = Planner::work_bytes(&tt) as usize;
        // the lists it counts: a cell a stop for every ride and one more, six lists by stop, two by route, one by
        // pattern
        let lists = [stops * (MAX_RIDES as usize + 1) * CELL_BYTES, stops, stops * 4, stops * 4, stops, stops * 4, stops * 4, routes * 4, routes * 4];
        assert_eq!(lists.iter().sum::<usize>() + patterns * 4, says, "{name}");
        let served: Vec<u32> = (0..tt.stops()).filter(|s| tt.stop(*s).kind == 0 && tt.routes_at(*s).0 != tt.routes_at(*s).1).collect();
        let mut q = Query::new(Place::Stop(served[served.len() / 8]), Place::Stop(served[served.len() * 5 / 8]), 0, 8 * 3600);
        (q.window, q.max_rides) = (3600, MAX_RIDES);
        let mut planner = Planner::new(tt).unwrap();
        let (answer, kept, most) = taken(|| planner.plan(&q));
        let asked = pieces();
        for size in lists {
            let (counted, made) = (lists.iter().filter(|l| **l == size).count(), asked.iter().filter(|a| **a == size).count());
            assert!(made >= counted, "{name}: {counted} lists of {size} bytes are counted, and {made} pieces of that size were asked for");
        }
        println!("{name}: a search's lists were said to take {says} bytes; the first plan ({} labels made) kept {kept} and held {most} at the most, in {} pieces", answer.labels, asked.len());
        assert!(kept >= says - patterns * 4, "{name}");
        if name.starts_with("utrecht") {
            // Beside the counted lists and the labels (their list grows by doubling from room for 1,024, and is
            // the largest piece of that kind): the two days' lists and what grows as a search goes.
            let labels = asked.iter().copied().filter(|a| a % (1024 * LABEL_BYTES) == 0).max().unwrap_or(0);
            // (this plan asked for the list by pattern too: one piece of its size more than the lists above have)
            let of_its_size = |pieces: &[usize]| pieces.iter().filter(|a| **a == patterns * 4).count();
            assert_eq!(of_its_size(&asked), of_its_size(&lists) + 1, "{name}: {patterns} patterns");
            assert!(kept >= says, "{name}");
            let neither = kept - says - labels;
            println!("{name}: of the {kept} bytes kept, {says} are the counted lists and {labels} the labels' list; {neither} are neither");
            assert!(labels >= answer.labels as usize * LABEL_BYTES && neither < 2 * says, "{name}");
            // asked again, the plan asks for none of the counted lists anew
            taken(|| planner.plan(&q));
            let again = pieces();
            assert!(lists.iter().chain([&(patterns * 4)]).all(|size| !again.contains(size)), "{name}");
            // Fewer rides, then the most again: nothing is held twice. One ride fewer gives a cell a stop back
            // before anything is asked for, and the plan holds no more at once than it kept before; back at the
            // most it asks for that one cell a stop more. (Made before the old were given back, either would hold
            // the cells twice: sixteen and seventeen a stop more.)
            let cell = stops * CELL_BYTES;
            q.max_rides = MAX_RIDES - 1;
            let (_, _, fewer) = taken(|| planner.plan(&q));
            q.max_rides = MAX_RIDES;
            let (_, _, again) = taken(|| planner.plan(&q));
            println!("{name}: one ride fewer held {fewer} bytes more at once than were kept, the most rides again {again}; a cell a stop is {cell}");
            assert!(fewer < cell && again >= cell && again < 3 * cell, "{fewer} and {again} bytes, a cell a stop being {cell}");
        }
    }
}

/// A plan's labels are held to what the planner's bound leaves beside its index and its search's lists, whatever
/// the query asks: so many labels at `LABEL_BYTES` each, the bytes short of one more left over. A plan that would
/// make more is cut short there and says that the labels did it, as at a cap of its own; one that asks for fewer
/// than the bound leaves is given what it asks. Under the library's own bound that is what 256 MB leave, which is
/// fewer than the most a query may ask.
#[test]
fn a_plans_labels_are_held_to_what_the_bound_leaves() {
    let _one = alone();
    let bytes = read("utrecht-20261117.tt");
    let tt = Timetable::open(&bytes).unwrap();
    let mut q = many_labels(&tt);
    let fixed = Planner::index_bytes(&tt) + Planner::work_bytes(&tt);
    for (room, asked, given) in [(1024u32, 1_000_000u32, 1024u32), (5000, 1_000_000, 5000), (9000, u32::MAX, 9000), (12_000, 12_001, 12_000), (12_000, 12_000, 12_000), (9000, 6000, 6000), (9000, 0, 1024)] {
        // (31 bytes more than the labels take: not one label more)
        let limits = Limits { memory: fixed + room as u64 * LABEL_BYTES as u64 + LABEL_BYTES as u64 - 1, ..Limits::default() };
        let mut planner = Planner::within(tt, &limits).unwrap();
        q.limits.labels = asked;
        let (answer, _, _) = taken(|| planner.plan(&q));
        let (largest, made) = (LARGEST.load(Relaxed), pieces());
        assert_eq!(planner.given().0, given as usize, "room for {room} labels, {asked} asked for");
        // the question makes more than any of these, so each is met, and the labels take what was given to the
        // byte: a piece of that size was asked for, and none larger but the cells where those are (a stop's cells
        // for the query's eight rides and one more)
        assert!(answer.cut_by & Answer::LABELS != 0 && answer.labels == given, "room for {room} labels, {asked} asked for: {} made", answer.labels);
        let (labels, cells) = (given as usize * LABEL_BYTES, tt.stops() as usize * 9 * CELL_BYTES);
        assert!(made.contains(&labels) && largest == labels.max(cells), "room for {room} labels, {asked} asked for: the largest piece {largest}");
    }
    // the library's own bound: what 256 MB leave, for a query that asks the most
    let mut planner = Planner::new(tt).unwrap();
    q.limits.labels = MAX_LABELS;
    planner.plan(&q);
    let left = ((256u64 << 20) - fixed) / LABEL_BYTES as u64;
    assert!(left > 2_000_000 && left < MAX_LABELS as u64, "{left}");
    assert_eq!(planner.given().0 as u64, left);
    // and a bound with room for them all: the most
    let mut planner = Planner::within(tt, &Limits { memory: 1 << 30, ..Limits::default() }).unwrap();
    planner.plan(&q);
    assert_eq!(planner.given().0, MAX_LABELS as usize);
}

/// A planner that has answered gives its working memory back when asked: all of it, to the byte, so that what it
/// holds is its index again. Asked the same afterwards it answers the same, and takes the same memory anew.
#[test]
fn a_planner_gives_its_working_memory_back() {
    let _one = alone();
    let bytes = read("utrecht-20261117.tt");
    let tt = Timetable::open(&bytes).unwrap();
    let mut planner = Planner::new(tt).unwrap();
    let served: Vec<u32> = (0..tt.stops()).filter(|s| tt.stop(*s).kind == 0 && tt.routes_at(*s).0 != tt.routes_at(*s).1).collect();
    let mut q = Query::new(Place::Stop(served[served.len() / 8]), Place::Stop(served[served.len() * 5 / 8]), 0, 8 * 3600);
    q.window = 7200;
    // (what an answer is made of is given back with the answer, inside the count)
    let ask = |planner: &mut Planner| {
        let a = planner.plan(&q);
        let said: Vec<(i32, i32, u32)> = a.journeys.iter().map(|j| (j.depart, j.arrive, j.rides)).collect();
        (said.len(), said.iter().fold(0i64, |sum, j| sum.wrapping_mul(31).wrapping_add(j.0 as i64 + j.1 as i64 * 7 + j.2 as i64)), a.steps)
    };
    let (first, kept, most) = taken(|| ask(&mut planner));
    println!("Utrecht, two hours: {} options; the planner keeps {kept} bytes to work with ({most} at most)", first.0);
    assert!(first.0 > 3 && kept > 500_000, "{first:?}, {kept} bytes kept");
    // asked again it takes nothing more; trimmed, it gives back what it kept, to the byte
    assert_eq!(taken(|| ask(&mut planner)), (first, 0, taken(|| ask(&mut planner)).2));
    assert_eq!(given_back(|| planner.trim()), kept);
    // and the next plan takes it anew: the same answer, and the same memory as a planner that never answered
    let (anew, kept_anew, _) = taken(|| ask(&mut planner));
    assert_eq!((anew, kept_anew), (first, kept));
    // (nothing to give back twice, and nothing taken to give it back)
    assert_eq!(given_back(|| planner.trim()), kept);
    assert_eq!((given_back(|| planner.trim()), taken(|| planner.trim()).2), (0, 0));
}

