//! The five buildings of the Netherlands that the cleaning left a count on (the pack build of 19 November 2026: one
//! group unsettled and its four overlapping pairs, four outlines unmeasured), each as mapped with what stands about it
//! (../seeds, tests only). All five are one fault, the arrangement's and not the footprints': its plain way of
//! splitting did not settle them (crate::arrange's node says how), and its second way does.

use crate::clean::{COVERED, Cleaned, Footprint, HIDDEN, Params, VANISHED, clean};
use crate::geom::P;

/// A seed's footprints, and the grid's units in metres where it lies (as load/Window.cpp's frame has them). The
/// file: `at <lat> <lon>`, the corner its points are counted from, in grid units; per footprint `F <part 0|1> <min>
/// <top> <id> <rings>`, then each of its rings as `<n> <lat> <lon> ...`, or as `= <k>` where it is the file's ring k
/// again (storeys mapped one on another).
fn seed(text: &str) -> (Vec<Footprint>, Params) {
    let mut at = P::new(0, 0);
    let mut rings: Vec<Vec<P>> = Vec::new();
    let mut fps: Vec<Footprint> = Vec::new();
    let mut said = Vec::new();
    for line in text.lines().filter(|l| !l.starts_with('#')) {
        let w: Vec<&str> = line.split_whitespace().collect();
        let ring: Vec<P> = match w[0] {
            "at" => {
                at = P::new(w[2].parse().unwrap(), w[1].parse().unwrap());
                continue;
            }
            "F" => {
                let (min, top) = (w[2].parse().unwrap(), w[3].parse().unwrap());
                fps.push(Footprint { rings: Vec::new(), min, top, part: w[1] == "1" });
                said.push(w[5].parse::<usize>().unwrap());
                continue;
            }
            "=" => rings[w[1].parse::<usize>().unwrap()].clone(),
            _ => {
                let v: Vec<i64> = w.iter().map(|s| s.parse().unwrap()).collect();
                (0..v[0] as usize).map(|i| P::new(at.x + v[2 + 2 * i], at.y + v[1 + 2 * i])).collect()
            }
        };
        rings.push(ring.clone());
        fps.last_mut().unwrap().rings.push(ring);
    }
    assert!(fps.iter().zip(&said).all(|(f, &n)| f.rings.len() == n), "each footprint has the rings it says");
    let lat = (at.y as f64 / 1e7).to_radians();
    (fps, Params::new(111_320.0 * lat.cos() / 1e7, 110_540.0 / 1e7))
}

fn cleaned(text: &str) -> Cleaned {
    let (fps, p) = seed(text);
    clean(&fps, p)
}

/// The counts the pack build's gate holds at 0, and the one it warns of: unsettled groups, overlapping pairs, outlines
/// left uncovered, outlines unmeasured.
fn left(c: &Cleaned) -> (u32, u32, u32, u32) {
    (c.counts.unsettled, c.counts.overlapping_pairs, c.counts.uncovered_outlines, c.counts.unmeasured)
}

#[test]
fn the_centre_ceramiques_parts_settle() {
    // Its parts are mapped with building:min_level, which the core does not read, so all five stand on the ground
    // and overlap: 4 pairs to clip. The part of 15 m lies under those of 21 and 18 m, and clipping it by them is the
    // arrangement that crept: two of their edges leave one corner nine degrees apart, each some 6 m long, and the
    // 15 m part's edge to the same far corner leaves two grid units beside it. The group of six went back as mapped,
    // its four pairs with it.
    let c = cleaned(include_str!("../seeds/ceramique.fp"));
    assert_eq!(left(&c), (0, 0, 0, 0));
    assert_eq!(c.counts.pairs_before, 4);
    // the outline less its parts; the 15 m part gone under the two above it; the two of 18 m clipped by the 21 m one
    assert_eq!(c.drawn, [true, true, false, true, true, true]);
    assert_eq!(c.what[0], COVERED);
    assert_eq!(c.what[2], VANISHED);
    assert_eq!((c.counts.covered, c.counts.clipped, c.counts.vanished), (1, 2, 1));
}

#[test]
fn pontsteigers_outline_is_measured() {
    // the outline with its courtyard, less the part above it: measuring what is left of it against all that is drawn
    // crept along two of the part's edges
    let c = cleaned(include_str!("../seeds/pontsteiger.fp"));
    assert_eq!(left(&c), (0, 0, 0, 0));
    assert_eq!(c.what[0] & COVERED, COVERED);
    assert!(c.drawn[0] && c.uncovered[0] == 0.0);
}

#[test]
fn the_outline_under_four_balconies_is_measured() {
    // its ground-floor part covers it whole, so it is not drawn; the four balconies above change nothing of it
    let c = cleaned(include_str!("../seeds/balconies.fp"));
    assert_eq!(left(&c), (0, 0, 0, 0));
    assert_eq!(c.what[0], HIDDEN);
    assert!(!c.drawn[0] && c.uncovered[0] == 0.0);
}

#[test]
fn orions_outline_is_measured() {
    let c = cleaned(include_str!("../seeds/orion.fp"));
    assert_eq!(left(&c), (0, 0, 0, 0));
    assert_eq!(c.what[0], COVERED);
    assert!(c.drawn[0] && c.uncovered[0] == 0.0);
}

#[test]
fn groeneveens_outline_is_measured_among_its_stacked_storeys() {
    // 278 footprints, most of them storeys mapped one on another: 175 of their rings are another's again. Against
    // all that is drawn about it the outline's arrangement has 4,442 edges, 1,096 of them distinct, and the plain way
    // ends at 6,009 pieces, nine past MAX_SEGMENTS (6,000): the bound, and the reason any one footprint less measured
    // it. The second way counts a piece once and settles at 1,214.
    let (fps, p) = seed(include_str!("../seeds/groeneveen.fp"));
    assert_eq!((fps.len(), fps.iter().filter(|f| f.part).count()), (278, 268));
    let c = clean(&fps, p);
    assert_eq!(left(&c), (0, 0, 0, 0));
    assert!(c.uncovered[0] == 0.0);
}
