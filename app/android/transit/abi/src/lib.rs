//! Atlas's public transport planner behind a C interface: include/atlas_transit.h is its other side, and says what
//! each function takes and gives. An app's shared library links this as a static library (libatlastransit.so, beside
//! the core's), and its Kotlin side speaks to it in numbers alone: a query is an array of 32-bit numbers, an answer
//! is one, and a name is the file's own bytes. No structure crosses, so no layout can differ between the two sides.
//!
//! What it holds to:
//! - **Nothing a caller passes can do harm.** A null pointer is an empty array or no timetable; a number out of
//!   range names nothing; a query that cannot be read (a kind this library does not know, a wish cut off, an
//!   amount below zero, a moment or a window past its most) is refused whole and answers nothing, rather than be
//!   planned without the part that was not understood, or for another moment than was asked. What the caller owes is in the header, and is what C always owes: an array as long as it
//!   says, the file's bytes left where they are until the timetable is closed.
//! - **Every line of unsafe code is here,** each with its reason. The planner forbids it.
//! - **No panic reachable from data,** as in the planner; here a panic aborts, as the core's asserts do.
//!
//! One timetable may be read from any thread at any time (its numbers and names: the file is never written). A
//! plan uses the planner's working memory: one plan at a time. The handle holds to that itself (`doing`): a plan
//! that meets a plan under way is refused as busy and touches nothing. And a plan leaves nothing with the timetable:
//! its answer is written to the caller's own array before the call returns, so no call can be given the answer to
//! another's question. What the handle cannot hold is the close: that comes when every other call has returned,
//! and it is the caller's to see to.

#![deny(unsafe_op_in_unsafe_fn)]
// The core and alloc alone, so that none of the standard library's panic and backtrace machinery is linked into the
// app; the tests have the standard library.
#![cfg_attr(not(test), no_std)]

extern crate alloc;

// 64 bits alone. The allocator below takes the C library's malloc to give memory aligned to 16 bytes, which a
// 32-bit bionic does not; and Atlas ships for arm64-v8a and x86_64.
#[cfg(not(target_pointer_width = "64"))]
compile_error!("atlas_transit_abi is built for 64-bit targets alone: its allocator takes malloc's memory as aligned to 16 bytes");

use alloc::boxed::Box;
use alloc::string::String;
use alloc::vec::Vec;
use core::sync::atomic::{AtomicU8, Ordering};
use atlas_transit::file::{LineText, OperatorText, StopText, TripText};
use atlas_transit::{Answer, Area, How, Leg, Limits, Mode, OpenError, Place, Planner, Query, Spot, Timetable, What, Wish};

#[cfg(test)]
mod tests;

/// The library's memory: the C library's. (Apart from `runtime`, which the tests cannot have, so that they can
/// ask it for memory themselves: no type of the planner or of this library is aligned past 16 bytes, so nothing
/// an app or the C program calls ever takes the other branch.)
mod memory {
    use core::alloc::{GlobalAlloc, Layout};
    use core::ffi::c_void;

    unsafe extern "C" {
        fn malloc(size: usize) -> *mut c_void;
        fn free(p: *mut c_void);
        fn realloc(p: *mut c_void, size: usize) -> *mut c_void;
        fn posix_memalign(out: *mut *mut c_void, align: usize, size: usize) -> i32;
    }

    /// The C library's allocator; posix_memalign where an alignment is past malloc's 16 bytes.
    pub(crate) struct Malloc;

    /// For the test that asks it directly, which alone uses it in a test's build: the pieces it holds now, and how
    /// many bytes it last copied from a piece it moved. A piece never given back, and a copy that reads past the
    /// piece it leaves, are seen by these and by nothing else that is sure.
    #[cfg(test)]
    pub(crate) static HELD: core::sync::atomic::AtomicIsize = core::sync::atomic::AtomicIsize::new(0);
    #[cfg(test)]
    pub(crate) static COPIED: core::sync::atomic::AtomicUsize = core::sync::atomic::AtomicUsize::new(usize::MAX);

    /// One piece more or fewer held (the tests' count; nothing in a library).
    #[inline(always)]
    fn count(_pieces: isize) {
        #[cfg(test)]
        HELD.fetch_add(_pieces, core::sync::atomic::Ordering::Relaxed);
    }

    // SAFETY: the C library's allocator gives memory of the size and alignment asked for, or null
    unsafe impl GlobalAlloc for Malloc {
        unsafe fn alloc(&self, l: Layout) -> *mut u8 {
            let mut p = core::ptr::null_mut();
            if l.align() <= 16 {
                // SAFETY: the C library's malloc
                p = unsafe { malloc(l.size()) };
            } else {
                // SAFETY: an alignment of a power of two past 16, a multiple of the pointer's size
                if unsafe { posix_memalign(&mut p, l.align(), l.size()) } != 0 {
                    p = core::ptr::null_mut();
                }
            }
            count(if p.is_null() { 0 } else { 1 });
            p.cast()
        }
        unsafe fn dealloc(&self, p: *mut u8, _: Layout) {
            count(-1);
            // SAFETY: p came from alloc
            unsafe { free(p.cast()) }
        }
        unsafe fn realloc(&self, p: *mut u8, l: Layout, size: usize) -> *mut u8 {
            if l.align() <= 16 {
                // SAFETY: p came from malloc
                return unsafe { realloc(p.cast(), size) }.cast();
            }
            // SAFETY: the layout of the new size, its alignment the old one's
            let q = unsafe { self.alloc(Layout::from_size_align_unchecked(size, l.align())) };
            if !q.is_null() {
                let both = l.size().min(size);
                #[cfg(test)]
                COPIED.store(both, core::sync::atomic::Ordering::Relaxed);
                // SAFETY: both hold at least the lesser size, and do not overlap
                unsafe { core::ptr::copy_nonoverlapping(p, q, both) };
                // SAFETY: p came from alloc
                unsafe { self.dealloc(p, l) };
            }
            q
        }
    }
}

#[cfg(not(test))]
mod runtime {
    unsafe extern "C" {
        fn write(fd: i32, buf: *const u8, n: usize) -> isize;
        fn abort() -> !;
        /// Bionic's own (the NDK's `<android/set_abort_message.h>`, in its C library, so "the C library alone"
        /// holds): it copies the text for the crash's record, where `abort()` alone leaves none. (With the feature
        /// `probe` it is asked for on every machine, and check.sh's C program gives one that prints what it got.)
        #[cfg(any(target_os = "android", feature = "probe"))]
        fn android_set_abort_message(text: *const core::ffi::c_char);
    }

    #[global_allocator]
    static ALLOCATOR: super::memory::Malloc = super::memory::Malloc;

    /// The unwinder's personality the prebuilt core and alloc name (they were built to unwind); never called, as a
    /// panic aborts.
    #[unsafe(no_mangle)]
    extern "C" fn rust_eh_personality() {}

    /// Writes `bytes` to the standard error.
    fn say(bytes: &[u8]) {
        // SAFETY: a buffer of its length
        let _ = unsafe { write(2, bytes.as_ptr(), bytes.len()) };
    }

    #[panic_handler]
    fn panic(info: &core::panic::PanicInfo) -> ! {
        // where, without the formatting machinery and without memory of its own: one line on the stack
        let mut line = [0u8; super::PANIC_LINE];
        let n = super::panic_line(info.location().map(|at| (at.file(), at.line())), &mut line);
        say(&line[..n]);
        say(b"\n");
        // An Android app has no standard error: there the line goes into the crash's record as well (the
        // tombstone's and logcat's "Abort message").
        // SAFETY: a C string, the 0 after the line being `panic_line`'s to write; bionic copies it
        #[cfg(any(target_os = "android", feature = "probe"))]
        unsafe {
            android_set_abort_message(line.as_ptr().cast())
        };
        // SAFETY: the C library's abort
        unsafe { abort() }
    }

    /// A panic to call, so that what the handler above does is seen and not only read: check.sh builds a second
    /// library with the feature `probe`, calls this from C and holds the standard error and the abort message to
    /// the line, and the end to an abort. No app's build names the feature, the header does not have the function,
    /// and check.sh holds that the library as it is built for an app does not give it.
    #[cfg(feature = "probe")]
    #[unsafe(no_mangle)]
    pub extern "C" fn atlas_transit_probe_panic() {
        panic!("the probe's");
    }
}

/// The most a panic's line takes, the 0 after it counted.
pub(crate) const PANIC_LINE: usize = 160;

/// What a panic says, written into `buf` with a 0 after it (C's end of a string): `atlas_transit: panic at
/// <file>:<line>`, or `atlas_transit: panic` where the place is not known. A file's name too long for the line
/// keeps its end, cut where a letter begins. Gives the line's length, the 0 not counted. (Outside `runtime`, which
/// the tests do not build, so that a test can read it.)
pub(crate) fn panic_line(at: Option<(&str, u32)>, buf: &mut [u8; PANIC_LINE]) -> usize {
    let mut n = 0;
    let mut put = |bytes: &[u8]| {
        buf[n..n + bytes.len()].copy_from_slice(bytes);
        n += bytes.len();
    };
    put(b"atlas_transit: panic");
    if let Some((file, line)) = at {
        let mut digits = [0u8; 10];
        let (mut left, mut k) = (line, digits.len());
        loop {
            k -= 1;
            digits[k] = b'0' + (left % 10) as u8;
            left /= 10;
            if left == 0 {
                break;
            }
        }
        // what is left for the name: the line less " at ", the colon, the digits and the 0
        let room = PANIC_LINE - 20 - 4 - 1 - (digits.len() - k) - 1;
        let mut from = file.len().saturating_sub(room);
        while !file.is_char_boundary(from) {
            from += 1;
        }
        put(b" at ");
        put(&file.as_bytes()[from..]);
        put(b":");
        put(&digits[k..]);
    }
    buf[n] = 0;
    n
}

// Every number the two sides share. The header has each as ATLAS_TRANSIT_<name>, and a test holds the two lists
// equal ([`NAMES`]).

/// The interface's version: a number that changes with any change to what crosses it.
pub const ABI: u32 = 3;
/// Nothing: no stop, no station, no colour.
pub const NONE: i32 = -1;
/// No day: not a date.
pub const NO_DAY: i32 = i32::MIN;

// Why a file was not opened.
pub const OPENED: i32 = 0;
pub const NOT_A_TIMETABLE: i32 = 1;
pub const BAD_VERSION: i32 = 2;
pub const BAD_SECTION: i32 = 3;
pub const BAD_RECORD: i32 = 4;
pub const BAD_DAYS: i32 = 5;
pub const TOO_LARGE: i32 = 6;

// Why a plan gave no answer (`atlas_transit_plan` below zero), and why no memory was given back (`atlas_transit_trim`
// the same): each a value of its own, and none of them 0.
/// A plan on this timetable is under way: nothing was touched.
pub const BUSY: i32 = -1;
/// The query cannot be read: nothing was planned.
pub const UNREADABLE: i32 = -2;
/// The caller's array has no room for every answer this query can have, or cannot be written: nothing was planned.
pub const NO_ROOM: i32 = -3;
/// No timetable.
pub const NO_TIMETABLE: i32 = -4;

// A timetable's numbers.
pub const N_FIRST_DAY: u32 = 0;
pub const N_DAYS: u32 = 1;
pub const N_STOPS: u32 = 2;
pub const N_LINES: u32 = 3;
pub const N_OPERATORS: u32 = 4;
pub const N_ROUTES: u32 = 5;
pub const N_TRIPS: u32 = 6;
pub const N_CHANGE_SECONDS: u32 = 7;
pub const N_DAY_OF: u32 = 8;
pub const N_DATE_OF: u32 = 9;
pub const N_STOP_LAT: u32 = 16;
pub const N_STOP_LON: u32 = 17;
pub const N_STOP_STATION: u32 = 18;
pub const N_STOP_KIND: u32 = 19;
pub const N_STOP_WHEELCHAIR: u32 = 20;
pub const N_STOP_PLACE: u32 = 21;
pub const N_LINE_OPERATOR: u32 = 32;
pub const N_LINE_TYPE: u32 = 33;
pub const N_LINE_COLOUR: u32 = 34;
pub const N_LINE_TEXT_COLOUR: u32 = 35;
pub const N_ROUTE_LINE: u32 = 48;
pub const N_ROUTE_STOPS: u32 = 49;
pub const N_ROUTE_STOP: u32 = 50;
pub const N_ROUTE_DIRECTION: u32 = 51;
pub const N_TRIP_ROUTE: u32 = 64;
pub const N_TRIP_WHEELCHAIR: u32 = 65;
pub const N_TRIP_BICYCLES: u32 = 66;
pub const N_TRIP_ARRIVES: u32 = 67;
pub const N_TRIP_LEAVES: u32 = 68;

// A timetable's names.
pub const T_STOP_ID: u32 = 0;
pub const T_STOP_CODE: u32 = 1;
pub const T_STOP_NAME: u32 = 2;
pub const T_STOP_PLATFORM: u32 = 3;
pub const T_STOP_ZONE: u32 = 4;
pub const T_STOP_TIMEZONE: u32 = 5;
pub const T_STOP_DESCRIPTION: u32 = 6;
pub const T_STOP_IFOPT: u32 = 7;
pub const T_LINE_ID: u32 = 16;
pub const T_LINE_SHORT: u32 = 17;
pub const T_LINE_LONG: u32 = 18;
pub const T_LINE_DESCRIPTION: u32 = 19;
pub const T_LINE_URL: u32 = 20;
pub const T_OPERATOR_ID: u32 = 32;
pub const T_OPERATOR_NAME: u32 = 33;
pub const T_OPERATOR_URL: u32 = 34;
pub const T_OPERATOR_TIMEZONE: u32 = 35;
pub const T_OPERATOR_PHONE: u32 = 36;
pub const T_OPERATOR_LANGUAGE: u32 = 37;
pub const T_TRIP_ID: u32 = 48;
pub const T_TRIP_REALTIME: u32 = 49;
pub const T_TRIP_NUMBER: u32 = 50;
pub const T_TRIP_KIND: u32 = 51;
pub const T_TRIP_BLOCK: u32 = 52;
pub const T_ROUTE_HEADSIGN: u32 = 64;

// A query's numbers, by their place in its array.
pub const Q_FROM: usize = 0;
pub const Q_TO: usize = 3;
pub const Q_DAY: usize = 6;
pub const Q_TIME: usize = 7;
/// So many are needed; every later one may be left out, or be negative, and is then the planner's own.
pub const Q_NEEDED: usize = 8;
pub const Q_WINDOW: usize = 8;
pub const Q_ARRIVE_BY: usize = 9;
pub const Q_MAX_RIDES: usize = 10;
pub const Q_REACH_M: usize = 11;
pub const Q_WALK_MM_S: usize = 12;
pub const Q_CHANGE_S: usize = 13;
pub const Q_RULES: usize = 14;
pub const Q_WEIGH: usize = 15;
pub const Q_OPTIONS: usize = 16;
pub const Q_DEPARTURES: usize = 17;
pub const Q_HORIZON: usize = 18;
pub const Q_WHOLE: usize = 19;
pub const Q_BAG: usize = 20;
pub const Q_LABELS: usize = 21;
pub const Q_STEPS_K: usize = 22;
pub const Q_LEN: usize = 23;

// What a place is.
pub const P_STOP: i32 = 0;
pub const P_STATION: i32 = 1;
pub const P_POINT: i32 = 2;
pub const P_WALKS: i32 = 3;

// A wish: what it names, and how strongly. Each is four numbers (what, how, seconds, how many numbers follow) and
// then those that follow.
pub const W_HEAD: usize = 4;
pub const W_STOP: i32 = 0;
pub const W_STATION: i32 = 1;
pub const W_LINE: i32 = 2;
pub const W_OPERATOR: i32 = 3;
pub const W_MODE: i32 = 4;
pub const W_TRIP: i32 = 5;
pub const W_NO_WHEELCHAIR: i32 = 6;
pub const W_WHEELCHAIR_UNKNOWN: i32 = 7;
pub const W_NO_BICYCLES: i32 = 8;
pub const W_BICYCLES_UNKNOWN: i32 = 9;
pub const W_CIRCLE: i32 = 10;
pub const W_BOX: i32 = 11;
pub const W_OUTLINE: i32 = 12;
pub const W_KIND: i32 = 13;
pub const H_NEVER: i32 = 0;
pub const H_AVOID: i32 = 1;
pub const H_PREFER: i32 = 2;
/// As many wishes as the planner reads.
pub const MAX_WISHES: usize = 64;

// What the planner holds a query's numbers to, by the planner's own names (`atlas_transit::query`); the steps in
// thousands, as they cross. And what a label and a stop's round take in memory.
pub use atlas_transit::plan::{CELL_BYTES, LABEL_BYTES};
pub use atlas_transit::query::{
    MAX_BAG, MAX_CHANGE_S, MAX_DAY, MAX_DEPARTURES, MAX_HORIZON, MAX_LABELS, MAX_OPTIONS, MAX_PENALTY, MAX_QUERY_TIME, MAX_REACH_M, MAX_RIDES, MAX_WALK_MM_S, MAX_WINDOW, MIN_HORIZON, MIN_LABELS, MIN_WALK_MM_S,
};
pub const MIN_STEPS_K: u32 = (atlas_transit::query::MIN_STEPS / 1000) as u32;
pub const MAX_STEPS_K: u32 = (atlas_transit::query::MAX_STEPS / 1000) as u32;
/// A walk of a caller's own ([`P_WALKS`]) takes fewer seconds than this, or its stop is left out.
pub const MAX_WALK_S: u32 = atlas_transit::file::MAX_TIME;
/// The stops a place may stand for: of more, the nearest stay, and the answer says `CUT_PLACE`.
pub const MAX_ENDS: usize = atlas_transit::plan::MAX_ENDS;

// An answer's numbers: its head, then each journey's head and legs.
pub const A_HEAD: usize = 8;
pub const A_JOURNEYS: usize = 0;
pub const A_CUT_SHORT: usize = 1;
pub const A_HORIZON: usize = 2;
pub const A_SEARCHES: usize = 3;
pub const A_LABELS: usize = 4;
pub const A_STEPS_K: usize = 5;
pub const A_LATER: usize = 6;
/// The head's last number: 0, and nothing yet.
pub const A_SPARE: usize = 7;
// Which caps an answer met, a bit each, in its head at `A_CUT_SHORT`: the planner's own numbers.
pub const CUT_STEPS: i32 = Answer::STEPS as i32;
pub const CUT_LABELS: i32 = Answer::LABELS as i32;
pub const CUT_MOMENTS: i32 = Answer::MOMENTS as i32;
pub const CUT_BAG: i32 = Answer::BAG as i32;
pub const CUT_OPTIONS: i32 = Answer::OPTIONS as i32;
pub const CUT_PLACE: i32 = Answer::PLACE as i32;
pub const CUT_DAYS: i32 = Answer::DAYS as i32;
pub const CUT_CHEAPER: i32 = Answer::CHEAPER as i32;
/// The caps' bits together: an answer with any of them met a cap, and one with none of them met none. The two
/// below are no cap, and whoever reads an answer tells the three kinds apart by this (no mask written by hand).
pub const CUT_CAPS: i32 = CUT_STEPS | CUT_LABELS | CUT_MOMENTS | CUT_BAG | CUT_OPTIONS | CUT_PLACE | CUT_DAYS | CUT_CHEAPER;
pub const CUT_STOPPED: i32 = Answer::STOPPED as i32;
pub const CUT_OUTSIDE: i32 = Answer::OUTSIDE as i32;
pub const J_HEAD: usize = 6;
pub const J_DEPART: usize = 0;
pub const J_ARRIVE: usize = 1;
pub const J_RIDES: usize = 2;
pub const J_PENALTY: usize = 3;
pub const J_WALKING: usize = 4;
pub const J_LEGS: usize = 5;
pub const L_LEN: usize = 10;
pub const L_KIND: usize = 0;
pub const L_FROM: usize = 1;
pub const L_TO: usize = 2;
pub const L_DEPART: usize = 3;
pub const L_ARRIVE: usize = 4;
pub const L_TRIP: usize = 5;
pub const L_ROUTE: usize = 6;
pub const L_DAY: usize = 7;
pub const L_BOARD: usize = 8;
pub const L_ALIGHT: usize = 9;
pub const L_WALK: i32 = 0;
pub const L_RIDE: i32 = 1;
/// The two ends of a journey, where a walk's end is no stop.
pub const ORIGIN: i32 = -1;
pub const DESTINATION: i32 = -2;

/// Every shared number by its name in the header, less the `ATLAS_TRANSIT_` before it.
pub const NAMES: &[(&str, i64)] = &[
    ("ABI", ABI as i64),
    ("NONE", NONE as i64),
    ("NO_DAY", NO_DAY as i64),
    ("OPENED", OPENED as i64),
    ("NOT_A_TIMETABLE", NOT_A_TIMETABLE as i64),
    ("BAD_VERSION", BAD_VERSION as i64),
    ("BAD_SECTION", BAD_SECTION as i64),
    ("BAD_RECORD", BAD_RECORD as i64),
    ("BAD_DAYS", BAD_DAYS as i64),
    ("TOO_LARGE", TOO_LARGE as i64),
    ("BUSY", BUSY as i64),
    ("UNREADABLE", UNREADABLE as i64),
    ("NO_ROOM", NO_ROOM as i64),
    ("NO_TIMETABLE", NO_TIMETABLE as i64),
    ("N_FIRST_DAY", N_FIRST_DAY as i64),
    ("N_DAYS", N_DAYS as i64),
    ("N_STOPS", N_STOPS as i64),
    ("N_LINES", N_LINES as i64),
    ("N_OPERATORS", N_OPERATORS as i64),
    ("N_ROUTES", N_ROUTES as i64),
    ("N_TRIPS", N_TRIPS as i64),
    ("N_CHANGE_SECONDS", N_CHANGE_SECONDS as i64),
    ("N_DAY_OF", N_DAY_OF as i64),
    ("N_DATE_OF", N_DATE_OF as i64),
    ("N_STOP_LAT", N_STOP_LAT as i64),
    ("N_STOP_LON", N_STOP_LON as i64),
    ("N_STOP_STATION", N_STOP_STATION as i64),
    ("N_STOP_KIND", N_STOP_KIND as i64),
    ("N_STOP_WHEELCHAIR", N_STOP_WHEELCHAIR as i64),
    ("N_STOP_PLACE", N_STOP_PLACE as i64),
    ("N_LINE_OPERATOR", N_LINE_OPERATOR as i64),
    ("N_LINE_TYPE", N_LINE_TYPE as i64),
    ("N_LINE_COLOUR", N_LINE_COLOUR as i64),
    ("N_LINE_TEXT_COLOUR", N_LINE_TEXT_COLOUR as i64),
    ("N_ROUTE_LINE", N_ROUTE_LINE as i64),
    ("N_ROUTE_STOPS", N_ROUTE_STOPS as i64),
    ("N_ROUTE_STOP", N_ROUTE_STOP as i64),
    ("N_ROUTE_DIRECTION", N_ROUTE_DIRECTION as i64),
    ("N_TRIP_ROUTE", N_TRIP_ROUTE as i64),
    ("N_TRIP_WHEELCHAIR", N_TRIP_WHEELCHAIR as i64),
    ("N_TRIP_BICYCLES", N_TRIP_BICYCLES as i64),
    ("N_TRIP_ARRIVES", N_TRIP_ARRIVES as i64),
    ("N_TRIP_LEAVES", N_TRIP_LEAVES as i64),
    ("T_STOP_ID", T_STOP_ID as i64),
    ("T_STOP_CODE", T_STOP_CODE as i64),
    ("T_STOP_NAME", T_STOP_NAME as i64),
    ("T_STOP_PLATFORM", T_STOP_PLATFORM as i64),
    ("T_STOP_ZONE", T_STOP_ZONE as i64),
    ("T_STOP_TIMEZONE", T_STOP_TIMEZONE as i64),
    ("T_STOP_DESCRIPTION", T_STOP_DESCRIPTION as i64),
    ("T_STOP_IFOPT", T_STOP_IFOPT as i64),
    ("T_LINE_ID", T_LINE_ID as i64),
    ("T_LINE_SHORT", T_LINE_SHORT as i64),
    ("T_LINE_LONG", T_LINE_LONG as i64),
    ("T_LINE_DESCRIPTION", T_LINE_DESCRIPTION as i64),
    ("T_LINE_URL", T_LINE_URL as i64),
    ("T_OPERATOR_ID", T_OPERATOR_ID as i64),
    ("T_OPERATOR_NAME", T_OPERATOR_NAME as i64),
    ("T_OPERATOR_URL", T_OPERATOR_URL as i64),
    ("T_OPERATOR_TIMEZONE", T_OPERATOR_TIMEZONE as i64),
    ("T_OPERATOR_PHONE", T_OPERATOR_PHONE as i64),
    ("T_OPERATOR_LANGUAGE", T_OPERATOR_LANGUAGE as i64),
    ("T_TRIP_ID", T_TRIP_ID as i64),
    ("T_TRIP_REALTIME", T_TRIP_REALTIME as i64),
    ("T_TRIP_NUMBER", T_TRIP_NUMBER as i64),
    ("T_TRIP_KIND", T_TRIP_KIND as i64),
    ("T_TRIP_BLOCK", T_TRIP_BLOCK as i64),
    ("T_ROUTE_HEADSIGN", T_ROUTE_HEADSIGN as i64),
    ("Q_FROM", Q_FROM as i64),
    ("Q_TO", Q_TO as i64),
    ("Q_DAY", Q_DAY as i64),
    ("Q_TIME", Q_TIME as i64),
    ("Q_NEEDED", Q_NEEDED as i64),
    ("Q_WINDOW", Q_WINDOW as i64),
    ("Q_ARRIVE_BY", Q_ARRIVE_BY as i64),
    ("Q_MAX_RIDES", Q_MAX_RIDES as i64),
    ("Q_REACH_M", Q_REACH_M as i64),
    ("Q_WALK_MM_S", Q_WALK_MM_S as i64),
    ("Q_CHANGE_S", Q_CHANGE_S as i64),
    ("Q_RULES", Q_RULES as i64),
    ("Q_WEIGH", Q_WEIGH as i64),
    ("Q_OPTIONS", Q_OPTIONS as i64),
    ("Q_DEPARTURES", Q_DEPARTURES as i64),
    ("Q_HORIZON", Q_HORIZON as i64),
    ("Q_WHOLE", Q_WHOLE as i64),
    ("Q_BAG", Q_BAG as i64),
    ("Q_LABELS", Q_LABELS as i64),
    ("Q_STEPS_K", Q_STEPS_K as i64),
    ("Q_LEN", Q_LEN as i64),
    ("P_STOP", P_STOP as i64),
    ("P_STATION", P_STATION as i64),
    ("P_POINT", P_POINT as i64),
    ("P_WALKS", P_WALKS as i64),
    ("W_HEAD", W_HEAD as i64),
    ("W_STOP", W_STOP as i64),
    ("W_STATION", W_STATION as i64),
    ("W_LINE", W_LINE as i64),
    ("W_OPERATOR", W_OPERATOR as i64),
    ("W_MODE", W_MODE as i64),
    ("W_TRIP", W_TRIP as i64),
    ("W_NO_WHEELCHAIR", W_NO_WHEELCHAIR as i64),
    ("W_WHEELCHAIR_UNKNOWN", W_WHEELCHAIR_UNKNOWN as i64),
    ("W_NO_BICYCLES", W_NO_BICYCLES as i64),
    ("W_BICYCLES_UNKNOWN", W_BICYCLES_UNKNOWN as i64),
    ("W_CIRCLE", W_CIRCLE as i64),
    ("W_BOX", W_BOX as i64),
    ("W_OUTLINE", W_OUTLINE as i64),
    ("W_KIND", W_KIND as i64),
    ("H_NEVER", H_NEVER as i64),
    ("H_AVOID", H_AVOID as i64),
    ("H_PREFER", H_PREFER as i64),
    ("MAX_WISHES", MAX_WISHES as i64),
    ("MAX_DAY", MAX_DAY as i64),
    ("MAX_QUERY_TIME", MAX_QUERY_TIME as i64),
    ("MAX_WINDOW", MAX_WINDOW as i64),
    ("MAX_RIDES", MAX_RIDES as i64),
    ("MAX_REACH_M", MAX_REACH_M as i64),
    ("MIN_WALK_MM_S", MIN_WALK_MM_S as i64),
    ("MAX_WALK_MM_S", MAX_WALK_MM_S as i64),
    ("MAX_CHANGE_S", MAX_CHANGE_S as i64),
    ("MAX_WALK_S", MAX_WALK_S as i64),
    ("MAX_ENDS", MAX_ENDS as i64),
    ("MAX_PENALTY", MAX_PENALTY as i64),
    ("MAX_OPTIONS", MAX_OPTIONS as i64),
    ("MAX_DEPARTURES", MAX_DEPARTURES as i64),
    ("MIN_HORIZON", MIN_HORIZON as i64),
    ("MAX_HORIZON", MAX_HORIZON as i64),
    ("MAX_BAG", MAX_BAG as i64),
    ("MIN_LABELS", MIN_LABELS as i64),
    ("MAX_LABELS", MAX_LABELS as i64),
    ("MIN_STEPS_K", MIN_STEPS_K as i64),
    ("MAX_STEPS_K", MAX_STEPS_K as i64),
    ("LABEL_BYTES", LABEL_BYTES as i64),
    ("CELL_BYTES", CELL_BYTES as i64),
    ("A_HEAD", A_HEAD as i64),
    ("A_JOURNEYS", A_JOURNEYS as i64),
    ("A_CUT_SHORT", A_CUT_SHORT as i64),
    ("A_HORIZON", A_HORIZON as i64),
    ("A_SEARCHES", A_SEARCHES as i64),
    ("A_LABELS", A_LABELS as i64),
    ("A_STEPS_K", A_STEPS_K as i64),
    ("A_LATER", A_LATER as i64),
    ("A_SPARE", A_SPARE as i64),
    ("CUT_STEPS", CUT_STEPS as i64),
    ("CUT_LABELS", CUT_LABELS as i64),
    ("CUT_MOMENTS", CUT_MOMENTS as i64),
    ("CUT_BAG", CUT_BAG as i64),
    ("CUT_OPTIONS", CUT_OPTIONS as i64),
    ("CUT_PLACE", CUT_PLACE as i64),
    ("CUT_DAYS", CUT_DAYS as i64),
    ("CUT_CHEAPER", CUT_CHEAPER as i64),
    ("CUT_CAPS", CUT_CAPS as i64),
    ("CUT_STOPPED", CUT_STOPPED as i64),
    ("CUT_OUTSIDE", CUT_OUTSIDE as i64),
    ("J_HEAD", J_HEAD as i64),
    ("J_DEPART", J_DEPART as i64),
    ("J_ARRIVE", J_ARRIVE as i64),
    ("J_RIDES", J_RIDES as i64),
    ("J_PENALTY", J_PENALTY as i64),
    ("J_WALKING", J_WALKING as i64),
    ("J_LEGS", J_LEGS as i64),
    ("L_LEN", L_LEN as i64),
    ("L_KIND", L_KIND as i64),
    ("L_FROM", L_FROM as i64),
    ("L_TO", L_TO as i64),
    ("L_DEPART", L_DEPART as i64),
    ("L_ARRIVE", L_ARRIVE as i64),
    ("L_TRIP", L_TRIP as i64),
    ("L_ROUTE", L_ROUTE as i64),
    ("L_DAY", L_DAY as i64),
    ("L_BOARD", L_BOARD as i64),
    ("L_ALIGHT", L_ALIGHT as i64),
    ("L_WALK", L_WALK as i64),
    ("L_RIDE", L_RIDE as i64),
    ("ORIGIN", ORIGIN as i64),
    ("DESTINATION", DESTINATION as i64),
];

/// An open timetable: the file as it is read, and the planner over it with its working memory. The first is read
/// by any thread; the second by one call at a time, which `doing` says. So no function here makes a reference to
/// the whole of it: each takes the part it uses. (No answer is kept here: a plan writes its own to its caller.)
pub struct AtlasTransit {
    tt: Timetable<'static>,
    planner: Planner<'static>,
    /// Who has the planner now: nobody (`IDLE`), a plan (`PLANNING`; `STOPPING` once it was told to stop), or a
    /// call that gives its working memory back (`TRIMMING`).
    doing: AtomicU8,
}

const IDLE: u8 = 0;
const PLANNING: u8 = 1;
const STOPPING: u8 = 2;
const TRIMMING: u8 = 3;

/// An open timetable's planner, taken for one call: given back when this goes.
struct Taken<'t>(&'t AtomicU8);

impl Drop for Taken<'_> {
    fn drop(&mut self) {
        self.0.store(IDLE, Ordering::Release);
    }
}

/// Takes an open timetable's planner for a call that is `doing` this, or nothing where another call has it: a
/// plan under way, the working memory being given back.
///
/// # Safety
/// `t` is an open timetable.
unsafe fn take<'t>(t: *const AtlasTransit, doing: u8) -> Option<Taken<'t>> {
    // SAFETY: an open timetable; the flag is read and written by any thread, as an atomic is
    let flag = unsafe { &(*t).doing };
    flag.compare_exchange(IDLE, doing, Ordering::Acquire, Ordering::Relaxed).ok().map(|_| Taken(flag))
}

/// The caller's array. One of no numbers is the empty array, wherever its pointer points. One that has numbers
/// and cannot be read (no pointer, a pointer that is no number's place, more numbers than memory holds) is
/// nothing, and never the empty array: a plan made without the wishes it was sent with would pass for the answer
/// to them.
///
/// # Safety
/// `p`, where it is not null, points to `len` numbers that nothing writes while the slice is used.
unsafe fn numbers<'a>(p: *const i32, len: usize) -> Option<&'a [i32]> {
    #[cfg(test)]
    tests::read_one();
    if len == 0 {
        return Some(&[]);
    }
    if p.is_null() || !p.is_aligned() || len > isize::MAX as usize / 4 {
        return None;
    }
    // SAFETY: not null, aligned, `len` numbers by the caller's word, and no longer than a slice may be
    Some(unsafe { core::slice::from_raw_parts(p, len) })
}

/// A number of the file as the interface gives it: `NONE` for the file's "nothing", and never past what 32 bits
/// with a sign hold.
fn out(v: u32) -> i32 {
    if v == atlas_transit::NONE { NONE } else { v.min(i32::MAX as u32) as i32 }
}

/// The interface's version, for the other side to hold against the header it was built with.
#[unsafe(no_mangle)]
pub extern "C" fn atlas_transit_abi() -> u32 {
    ABI
}

/// Opens a timetable that lies in memory. Null where the bytes are no timetable this library reads, or where the
/// planner's index for it, the lists a plan's search sizes by the file and the fewest labels a plan may be held
/// to would take more than `memory_most` bytes of memory (0 or less: the library's own bound,
/// `Limits::default().memory`), which is found before any of that memory is asked for; `why`, where it is not
/// null, gets the reason, or `OPENED`. Every plan's labels are held to what `memory_most` leaves
/// (`Planner::within`).
///
/// # Safety
/// `bytes` points to `len` bytes that stay where they are, unchanged, until the timetable is closed; `why` is null
/// or points to a number that may be written.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn atlas_transit_open(bytes: *const u8, len: usize, memory_most: i32, why: *mut i32) -> *mut AtlasTransit {
    let opened = if bytes.is_null() || len > isize::MAX as usize {
        Err(NOT_A_TIMETABLE)
    } else {
        // SAFETY: `len` bytes by the caller's word, which it keeps unchanged for as long as the timetable is open:
        // that is the lifetime the planner is given here, and `atlas_transit_close` ends it
        let b: &'static [u8] = unsafe { core::slice::from_raw_parts(bytes, len) };
        Timetable::open(b).map_err(|e| match e {
            OpenError::NotATimetable => NOT_A_TIMETABLE,
            OpenError::Version(_) => BAD_VERSION,
            OpenError::Section(_) => BAD_SECTION,
            OpenError::Record(..) => BAD_RECORD,
            OpenError::Days => BAD_DAYS,
        })
    };
    let opened = opened.and_then(|tt| {
        let mut limits = Limits::default();
        if memory_most > 0 {
            limits.memory = memory_most as u64;
        }
        Planner::within(tt, &limits).map(|planner| (tt, planner)).map_err(|_| TOO_LARGE)
    });
    if !why.is_null() {
        // SAFETY: a number that may be written, by the caller's word
        unsafe { why.write(opened.as_ref().err().copied().unwrap_or(OPENED)) };
    }
    match opened {
        Ok((tt, planner)) => Box::into_raw(Box::new(AtlasTransit { tt, planner, doing: AtomicU8::new(IDLE) })),
        Err(_) => core::ptr::null_mut(),
    }
}

/// Closes a timetable; null closes nothing. The file's bytes are the caller's again.
///
/// # Safety
/// `t` is null or came from `atlas_transit_open`, was not closed before, and no other call uses it now or later.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn atlas_transit_close(t: *mut AtlasTransit) {
    if !t.is_null() {
        // SAFETY: the box `atlas_transit_open` made, given back once
        drop(unsafe { Box::from_raw(t) });
    }
}

/// The file an open timetable reads, by itself: a copy of its few words, so that no reference is held to what a
/// plan on another thread is writing.
///
/// # Safety
/// `t` is null or an open timetable.
unsafe fn file(t: *const AtlasTransit) -> Option<Timetable<'static>> {
    if t.is_null() {
        return None;
    }
    // SAFETY: an open timetable; its file is set once when it is opened and only read after
    Some(unsafe { (*t).tt })
}

/// A number of the timetable: `what` says which, of which stop, line, route or trip (`id`), and for a route or a
/// trip at which place along it (`at`). `NONE` where there is none.
///
/// # Safety
/// `t` is null or an open timetable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn atlas_transit_number(t: *const AtlasTransit, what: u32, id: u32, at: u32) -> i32 {
    // SAFETY: the caller's word
    match unsafe { file(t) } {
        Some(tt) => number(&tt, what, id, at),
        // (no timetable knows no day; -1 is a day, the one before a file's first)
        None if what == N_DAY_OF => NO_DAY,
        None => NONE,
    }
}

fn number(tt: &Timetable, what: u32, id: u32, at: u32) -> i32 {
    match what {
        N_FIRST_DAY => out(tt.first_day()),
        N_DAYS => out(tt.days()),
        N_STOPS => out(tt.stops()),
        N_LINES => out(tt.lines()),
        N_OPERATORS => out(tt.operators()),
        N_ROUTES => out(tt.routes()),
        N_TRIPS => out(tt.trips()),
        N_CHANGE_SECONDS => out(tt.change_seconds()),
        // (a date the calendar has: the planner's reader takes 30 February for 2 March, and that is none)
        N_DAY_OF => tt.day_of(id).filter(|day| tt.date_of(*day) == id).unwrap_or(NO_DAY),
        // (a day far outside the file is no date the calendar has)
        N_DATE_OF if (id as i32).unsigned_abs() <= 1_000_000 => out(tt.date_of(id as i32)),
        N_STOP_LAT..=N_STOP_PLACE if id < tt.stops() => {
            let s = tt.stop(id);
            match what {
                N_STOP_LAT => s.lat,
                N_STOP_LON => s.lon,
                N_STOP_STATION => out(s.parent),
                N_STOP_KIND => s.kind as i32,
                N_STOP_WHEELCHAIR => s.wheelchair as i32,
                _ => s.place as i32,
            }
        }
        N_LINE_OPERATOR..=N_LINE_TEXT_COLOUR if id < tt.lines() => match what {
            N_LINE_OPERATOR => out(tt.line_operator(id)),
            N_LINE_TYPE => out(tt.line_type(id)),
            N_LINE_COLOUR => tt.line_colours(id).0.map_or(NONE, out),
            _ => tt.line_colours(id).1.map_or(NONE, out),
        },
        N_ROUTE_LINE..=N_ROUTE_DIRECTION if id < tt.routes() => {
            let r = tt.route(id);
            match what {
                N_ROUTE_LINE => out(r.line),
                N_ROUTE_STOPS => out(r.stops),
                N_ROUTE_STOP if at < r.stops => out(tt.pattern_stop(r.first_stop.saturating_add(at)).stop),
                N_ROUTE_DIRECTION => out(tt.pattern_direction(r.pattern)),
                _ => NONE,
            }
        }
        N_TRIP_ROUTE..=N_TRIP_LEAVES if id < tt.trips() => {
            let route = tt.route_of_trip(id);
            match what {
                N_TRIP_ROUTE => out(route),
                N_TRIP_WHEELCHAIR => tt.trip(id).wheelchair as i32,
                N_TRIP_BICYCLES => tt.trip(id).bicycles as i32,
                _ if at < tt.route(route).stops => {
                    let (arrives, leaves) = tt.time(tt.trip_times(id), at);
                    out(if what == N_TRIP_ARRIVES { arrives } else { leaves })
                }
                _ => NONE,
            }
        }
        _ => NONE,
    }
}

/// A name of the timetable, as the file's own bytes of UTF-8: `what` says which, of which stop, line, operator,
/// trip or route (`id`), and for a route's headsign from which place along it on (`at`). The bytes are not ended
/// by a zero: `len` gets how many they are. They stay until the timetable is closed. Never null; no name is no
/// bytes.
///
/// # Safety
/// `t` is null or an open timetable; `len` is null or points to a number that may be written.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn atlas_transit_text(t: *const AtlasTransit, what: u32, id: u32, at: u32, len: *mut usize) -> *const u8 {
    // SAFETY: the caller's word
    let s = unsafe { file(t) }.map_or("", |tt| text(&tt, what, id, at));
    // SAFETY: the caller's word
    unsafe { give(s, len) }
}

/// A string as the interface gives one.
///
/// # Safety
/// `len` is null or points to a number that may be written.
unsafe fn give(s: &'static str, len: *mut usize) -> *const u8 {
    if !len.is_null() {
        // SAFETY: a number that may be written, by the caller's word
        unsafe { len.write(s.len()) };
    }
    s.as_ptr()
}

fn text(tt: &Timetable<'static>, what: u32, id: u32, at: u32) -> &'static str {
    let stop = |which| if id < tt.stops() { tt.stop_text(id, which) } else { "" };
    let line = |which| if id < tt.lines() { tt.line_text(id, which) } else { "" };
    let operator = |which| if id < tt.operators() { tt.operator_text(id, which) } else { "" };
    let trip = |which| if id < tt.trips() { tt.trip_text(id, which) } else { "" };
    match what {
        T_STOP_ID => stop(StopText::Id),
        T_STOP_CODE => stop(StopText::Code),
        T_STOP_NAME => stop(StopText::Name),
        T_STOP_PLATFORM => stop(StopText::Platform),
        T_STOP_ZONE => stop(StopText::Zone),
        T_STOP_TIMEZONE => stop(StopText::Timezone),
        T_STOP_DESCRIPTION => stop(StopText::Description),
        T_STOP_IFOPT => stop(StopText::Ifopt),
        T_LINE_ID => line(LineText::Id),
        T_LINE_SHORT => line(LineText::Short),
        T_LINE_LONG => line(LineText::Long),
        T_LINE_DESCRIPTION => line(LineText::Description),
        T_LINE_URL => line(LineText::Url),
        T_OPERATOR_ID => operator(OperatorText::Id),
        T_OPERATOR_NAME => operator(OperatorText::Name),
        T_OPERATOR_URL => operator(OperatorText::Url),
        T_OPERATOR_TIMEZONE => operator(OperatorText::Timezone),
        T_OPERATOR_PHONE => operator(OperatorText::Phone),
        T_OPERATOR_LANGUAGE => operator(OperatorText::Language),
        T_TRIP_ID => trip(TripText::Id),
        T_TRIP_REALTIME => trip(TripText::Realtime),
        T_TRIP_NUMBER => trip(TripText::Number),
        T_TRIP_KIND => trip(TripText::Kind),
        T_TRIP_BLOCK => trip(TripText::Block),
        T_ROUTE_HEADSIGN if id < tt.routes() => {
            // what the feed shows from that stop on, or the pattern's own
            let r = tt.route(id);
            let from_there = if at < r.stops { tt.pattern_stop_headsign(r.first_stop.saturating_add(at)) } else { "" };
            if from_there.is_empty() { tt.pattern_headsign(r.pattern) } else { from_there }
        }
        _ => "",
    }
}

/// A line of the file's own description of itself (FORMAT.md, `META`), by its key: `first_day`, `feed_version`.
/// As `atlas_transit_text` gives a name; no bytes where the file has no such line or the key is not UTF-8.
///
/// # Safety
/// `t` is null or an open timetable; `key` is null or points to `key_len` bytes; `len` is null or points to a
/// number that may be written.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn atlas_transit_meta(t: *const AtlasTransit, key: *const u8, key_len: usize, len: *mut usize) -> *const u8 {
    let key = if key.is_null() || key_len > 4096 {
        None
    } else {
        // SAFETY: `key_len` bytes by the caller's word
        core::str::from_utf8(unsafe { core::slice::from_raw_parts(key, key_len) }).ok()
    };
    // SAFETY: the caller's word
    let value = unsafe { file(t) }.zip(key).and_then(|(tt, key)| tt.meta(key)).unwrap_or("");
    // SAFETY: the caller's word
    unsafe { give(value, len) }
}

/// The most numbers an answer to this query has: the room `atlas_transit_plan` asks of its caller. From the query's
/// own numbers alone, as the planner will hold them (`most`); 0 for an array that has numbers and cannot be read
/// (`numbers`), which no plan takes.
///
/// # Safety
/// `query` is null or as long as its length says.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn atlas_transit_answer_most(query: *const i32, query_len: usize) -> usize {
    // SAFETY: the caller's array, as long as it says
    unsafe { numbers(query, query_len) }.map_or(0, most)
}

/// Plans, and writes the answer's numbers to `out`. `query` is the query's numbers (`Q_*`; `Q_NEEDED` at least),
/// `from_walks` and `to_walks` the stops of a place of kind `P_WALKS` as pairs of a stop and the seconds on foot,
/// `wishes` the wishes one after another (`W_*`); `out` has room for `cap` numbers. Gives how many numbers the
/// answer has (`A_HEAD` at least, and never more than `atlas_transit_answer_most` says for the query), or, below
/// zero, why there is none, the first of these that holds:
/// - `NO_TIMETABLE`;
/// - `UNREADABLE`: the query could not be read; an array that has numbers and cannot be read (`numbers`) is such a
///   query, whichever of the four it is;
/// - `NO_ROOM`: `cap` is below what `atlas_transit_answer_most` says for this query, or `out` is null or no
///   number's place;
/// - `BUSY`: another plan on this timetable is under way, or its working memory is being given back.
///
/// In each of the four nothing was planned and nothing was written to `out`. What a call's own arguments say is
/// told whatever else runs: the same call gives the same refusal, in the order above. (The timetable is touched
/// all the same, for the moment the arrays are read: the call takes the timetable's turn in its first line, so
/// that a stop said meanwhile is kept, and gives it back as it refuses; another thread's call that meets that
/// moment is told `BUSY`.) The answer is the caller's when this returns, and nothing of it stays here: a plan
/// from another thread cannot change it.
///
/// # Safety
/// `t` is null or an open timetable; each array is null or as long as its length says; `out` is null or has room
/// for `cap` numbers, which no other thread reads or writes meanwhile.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn atlas_transit_plan(
    t: *mut AtlasTransit,
    query: *const i32,
    query_len: usize,
    from_walks: *const i32,
    from_walks_len: usize,
    to_walks: *const i32,
    to_walks_len: usize,
    wishes: *const i32,
    wishes_len: usize,
    out: *mut i32,
    cap: usize,
) -> i32 {
    if t.is_null() {
        return NO_TIMETABLE;
    }
    // The planner is this call's from here on, before its arrays are read: a stop said from now on is for this
    // call's plan, and is kept while the query is read (which takes as long as its arrays are: an outline of a
    // million corners is no moment). Where another call has the planner, this call is told so last, after what
    // its own arguments say: the same call is refused the same way whatever else runs. A call refused below
    // gives the planner back as it returns.
    // SAFETY: an open timetable
    let taken = unsafe { take(t, PLANNING) };
    #[cfg(test)]
    tests::reading();
    // SAFETY: the caller's arrays, each as long as it says
    let arrays = unsafe { (numbers(query, query_len), numbers(from_walks, from_walks_len), numbers(to_walks, to_walks_len), numbers(wishes, wishes_len)) };
    let (Some(q), Some(from), Some(to), Some(wishes)) = arrays else {
        return UNREADABLE;
    };
    let Some(query) = read(q, from, to, wishes) else {
        return UNREADABLE;
    };
    if out.is_null() || !out.is_aligned() || cap < most(q) {
        return NO_ROOM;
    }
    let Some(taken) = taken else {
        return BUSY;
    };
    // SAFETY: an open timetable, whose planner is this call's alone for as long as it has taken it; the file beside
    // it is not touched through this
    let planner = unsafe { &mut (*t).planner };
    // (the answer's own list is asked for once, at the room the query's answer can take, and never grows: what it
    // takes beside the caller's array is that and no more, which the header says in bytes)
    let mut answer = Vec::with_capacity(most(q));
    write(&planner.plan_while(&query, &|| taken.0.load(Ordering::Relaxed) != STOPPING), &mut answer);
    // (the room was asked for the longest answer the query can have, so this holds; were the planner ever to give
    // a longer one, the caller's memory would still not be written past its end, and no part of an answer given)
    if answer.len() > cap {
        return NO_ROOM;
    }
    // SAFETY: room for `cap` numbers by the caller's word, of which no more than that are written; the answer is
    // this library's own memory and cannot overlap the caller's
    unsafe { core::ptr::copy_nonoverlapping(answer.as_ptr(), out, answer.len()) };
    // (no more than `most` gives at its most, 344,072 numbers: far below what 32 bits hold)
    answer.len() as i32
}

/// Tells the plan under way on this timetable to stop, from any thread: it ends where it next looks (as it begins,
/// and then every `atlas_transit::plan::LOOK_EVERY` steps) and gives what it has, cut short by `CUT_STOPPED`. A
/// plan is under way from the first line of its call, while its arrays are read too: a stop said then is kept,
/// and the plan ends as it begins, at its first look: before it reads a wish, with no journey and no step taken.
/// With no call to plan under way it does nothing, and nothing of it is kept: the word is for the
/// plan whose call has begun, and the plan that begins afterwards runs whole. (So is the flag one number: only a
/// plan under way can become one that is stopping, and a plan that ends leaves nobody at all.)
///
/// # Safety
/// `t` is null or an open timetable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn atlas_transit_stop(t: *const AtlasTransit) {
    if !t.is_null() {
        // SAFETY: an open timetable; the flag is read and written by any thread, as an atomic is
        let _ = unsafe { &(*t).doing }.compare_exchange(PLANNING, STOPPING, Ordering::Release, Ordering::Relaxed);
    }
}

/// Gives a timetable's working memory back to the C library: the search's lists and the days' lists, which the next
/// plan makes again. The index, made at open, stays. 1 when it was given back; with nothing done, `NO_TIMETABLE`
/// for none, and `BUSY` while a plan on this one is under way: ask again then.
///
/// # Safety
/// `t` is null or an open timetable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn atlas_transit_trim(t: *mut AtlasTransit) -> i32 {
    if t.is_null() {
        return NO_TIMETABLE;
    }
    // SAFETY: an open timetable
    let Some(_taken) = (unsafe { take(t, TRIMMING) }) else {
        return BUSY;
    };
    // SAFETY: an open timetable, whose planner no other call touches for as long as this one has taken it
    unsafe { (*t).planner.trim() };
    1
}

/// A number of a query that may be left out: what was sent, or nothing where the array is shorter or the number
/// below zero, which leaves the planner's own.
fn given(q: &[i32], at: usize) -> Option<u32> {
    q.get(at).copied().filter(|v| *v >= 0).map(|v| v as u32)
}

/// The most numbers an answer to a query of these numbers has: its head, and for each journey it may give a head
/// and the most legs a journey may have (`Answer::most`, by the options and the rides as `read` takes them: what
/// was sent, or the planner's own). For numbers that are no query, a number all the same; the plan refuses them.
pub fn most(q: &[i32]) -> usize {
    let own = Query::new(Place::Stop(0), Place::Stop(0), 0, 0);
    let (journeys, legs) = Answer::most(given(q, Q_OPTIONS).unwrap_or(own.limits.options), given(q, Q_MAX_RIDES).unwrap_or(own.max_rides));
    A_HEAD + journeys * (J_HEAD + legs * L_LEN)
}

/// The query a caller's numbers say, or nothing where they say none.
pub fn read(q: &[i32], from_walks: &[i32], to_walks: &[i32], wishes: &[i32]) -> Option<Query> {
    #[cfg(test)]
    tests::read_one();
    // (more numbers than a query has: the caller reads another header than this library was built with)
    if q.len() < Q_NEEDED || q.len() > Q_LEN || q[Q_TIME] < 0 {
        return None;
    }
    // The moment and its window are what is asked about, not what an answer may cost. The planner takes each as
    // the nearest inside its bound, as it takes every number: for these two that is the answer to another question
    // than was asked, so past their bounds a query is refused here, as one of too many numbers is.
    if q[Q_TIME] as u32 > MAX_QUERY_TIME || given(q, Q_WINDOW).is_some_and(|window| window > MAX_WINDOW) {
        return None;
    }
    let place = |at: usize, walks: &[i32]| match q[at] {
        P_STOP => Some(Place::Stop(q[at + 1] as u32)),
        P_STATION => Some(Place::Station(q[at + 1] as u32)),
        P_POINT => Some(Place::Point { lat: q[at + 1], lon: q[at + 2] }),
        // pairs, and no time on foot below zero
        P_WALKS if walks.len() % 2 == 0 && walks.chunks_exact(2).all(|w| w[1] >= 0) => Some(Place::Walks(walks.chunks_exact(2).map(|w| (w[0] as u32, w[1] as u32)).collect())),
        _ => None,
    };
    let mut query = Query::new(place(Q_FROM, from_walks)?, place(Q_TO, to_walks)?, q[Q_DAY], q[Q_TIME] as u32);
    // a number left out, or below zero, leaves the planner's own
    let given = |at: usize| given(q, at);
    let set = |at: usize, field: &mut u32| {
        if let Some(v) = given(at) {
            *field = v;
        }
    };
    let flag = |at: usize, field: &mut bool, yes: bool| {
        if let Some(v) = given(at) {
            *field = (v != 0) == yes;
        }
    };
    set(Q_WINDOW, &mut query.window);
    flag(Q_ARRIVE_BY, &mut query.arrive_by, true);
    set(Q_MAX_RIDES, &mut query.max_rides);
    set(Q_REACH_M, &mut query.reach_m);
    set(Q_WALK_MM_S, &mut query.walk_mm_s);
    query.change_s = given(Q_CHANGE_S);
    flag(Q_RULES, &mut query.rules, true);
    flag(Q_WEIGH, &mut query.weigh, true);
    set(Q_OPTIONS, &mut query.limits.options);
    set(Q_DEPARTURES, &mut query.limits.departures);
    set(Q_HORIZON, &mut query.limits.horizon);
    flag(Q_WHOLE, &mut query.limits.patient, false);
    set(Q_BAG, &mut query.limits.bag);
    set(Q_LABELS, &mut query.limits.labels);
    if let Some(v) = given(Q_STEPS_K) {
        query.limits.steps = v as u64 * 1000;
    }
    let mut rest = wishes;
    while !rest.is_empty() {
        let (head, after) = rest.split_at_checked(W_HEAD)?;
        let (what, how, seconds, n) = (head[0], head[1], head[2], head[3]);
        if seconds < 0 || n < 0 || query.wishes.len() >= MAX_WISHES {
            return None;
        }
        let (more, after) = after.split_at_checked(n as usize)?;
        rest = after;
        let how = match how {
            H_NEVER => How::Never,
            H_AVOID => How::Avoid(seconds as u32),
            H_PREFER => How::Prefer(seconds as u32),
            _ => return None,
        };
        let through = |v: i32| match v {
            0 => Some(false),
            1 => Some(true),
            _ => None,
        };
        let what = match (what, more) {
            (W_STOP, &[stop, t]) => What::Stop { stop: stop as u32, through: through(t)? },
            (W_STATION, &[station, t]) => What::Station { station: station as u32, through: through(t)? },
            (W_LINE, &[line]) => What::Line(line as u32),
            (W_OPERATOR, &[operator]) => What::Operator(operator as u32),
            (W_MODE, &[route_type]) => What::Mode(Mode::of(route_type as u32)),
            (W_TRIP, &[trip]) => What::Trip(trip as u32),
            (W_NO_WHEELCHAIR, &[]) => What::NoWheelchair,
            (W_WHEELCHAIR_UNKNOWN, &[]) => What::WheelchairUnknown,
            (W_NO_BICYCLES, &[]) => What::NoBicycles,
            (W_BICYCLES_UNKNOWN, &[]) => What::BicyclesUnknown,
            (W_CIRCLE, &[t, lat, lon, radius_m]) if radius_m >= 0 => What::Area { area: Area::Circle { lat, lon, radius_m: radius_m as u32 }, through: through(t)? },
            (W_BOX, &[t, south, west, north, east]) => What::Area { area: Area::Box { south, west, north, east }, through: through(t)? },
            (W_OUTLINE, [t, corners @ ..]) if corners.len() % 2 == 0 => What::Area { area: Area::Outline(corners.chunks_exact(2).map(|c| (c[0], c[1])).collect()), through: through(*t)? },
            // a kind of trip by its name ("Intercity"): the bytes of its UTF-8, a number each
            (W_KIND, bytes) => What::Kind(String::from_utf8(bytes.iter().map(|b| u8::try_from(*b).ok()).collect::<Option<Vec<u8>>>()?).ok()?),
            _ => return None,
        };
        query.wishes.push(Wish { what, how });
    }
    Some(query)
}

/// An answer as numbers: its head, then each journey's head and its legs.
pub fn write(a: &Answer, v: &mut Vec<i32>) {
    let n = |x: u32| x.min(i32::MAX as u32) as i32;
    let head = [n(a.journeys.len() as u32), n(a.cut_by | if a.outside { Answer::OUTSIDE } else { 0 }), n(a.horizon), n(a.searches), n(a.labels), a.steps.div_ceil(1000).min(i32::MAX as u64) as i32, n(a.later), 0];
    v.extend(head);
    let spot = |s: Spot| match s {
        Spot::Origin => ORIGIN,
        Spot::Destination => DESTINATION,
        Spot::Stop(s) => n(s),
    };
    for j in a.journeys.iter() {
        v.extend([j.depart, j.arrive, n(j.rides), n(j.penalty), n(j.walking), n(j.legs.len() as u32)]);
        for l in j.legs.iter() {
            match *l {
                Leg::Walk { from, to, depart, arrive } => v.extend([L_WALK, spot(from), spot(to), depart, arrive, NONE, NONE, 0, NONE, NONE]),
                Leg::Ride { trip, route, day, board, alight, from, to, depart, arrive } => v.extend([L_RIDE, n(from), n(to), depart, arrive, n(trip), n(route), day, n(board), n(alight)]),
            }
        }
    }
}
