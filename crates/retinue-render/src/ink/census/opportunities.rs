//! Offline comparison: expand every issued product, or propagate observed use
//! counts through its immutable dependencies once per distinct product variant.
//! These are opportunity counts, not saved time or a cache admission policy.
use crate::text::GlyphRun;
use std::{
    collections::{BTreeMap, HashMap},
    hash::{Hash, Hasher},
    sync::{
        Mutex,
        atomic::{AtomicBool, Ordering},
    },
};

#[derive(Clone)]
struct Run(GlyphRun);
impl PartialEq for Run {
    fn eq(&self, other: &Self) -> bool {
        self.0 == other.0
    }
}
impl Eq for Run {}
impl Hash for Run {
    fn hash<H: Hasher>(&self, h: &mut H) {
        self.0.fingerprint().hash(h);
    }
}
#[derive(Clone, Hash, PartialEq, Eq)]
struct Issued {
    run: Run,
    scale: u64,
    phase: [u64; 2],
}
#[derive(Default)]
struct Trace {
    rows: Vec<Issued>,
    ends: Vec<usize>,
}
static ACTIVE: AtomicBool = AtomicBool::new(false);
static TRACE: Mutex<Option<Trace>> = Mutex::new(None);

fn phase(v: f64) -> u64 {
    (v - v.floor()).to_bits()
}
pub(crate) fn observe(run: &GlyphRun, scale: f64, origin: (f64, f64)) {
    if ACTIVE.load(Ordering::Relaxed)
        && let Some(trace) = TRACE.lock().unwrap().as_mut()
    {
        trace.rows.push(Issued {
            run: Run(run.clone()),
            scale: scale.to_bits(),
            phase: [phase(origin.0), phase(origin.1)],
        });
    }
}

pub fn accepted() {
    if ACTIVE.load(Ordering::Relaxed)
        && let Some(trace) = TRACE.lock().unwrap().as_mut()
    {
        trace.ends.push(trace.rows.len());
    }
}

/// One isolated trace; its native submissions must have joined on return.
pub fn compare(f: impl FnOnce()) -> BTreeMap<&'static str, u64> {
    assert!(TRACE.lock().unwrap().replace(Trace::default()).is_none());
    ACTIVE.store(true, Ordering::Relaxed);
    f();
    ACTIVE.store(false, Ordering::Relaxed);
    let Trace { rows, ends } = TRACE.lock().unwrap().take().unwrap();
    assert!(!rows.is_empty(), "probe did not observe native work");
    assert_eq!(ends.last(), Some(&rows.len()), "missing frame boundary");
    let mut summary = compare_interval(&rows);
    for (stride, key) in [
        (1, "per_frame_glyph_visits"),
        (8, "per_eight_frames_glyph_visits"),
    ] {
        let mut start = 0;
        let mut visits = 0;
        for boundary in ends.chunks(stride) {
            let end = *boundary.last().unwrap();
            visits += compare_interval(&rows[start..end])["indexed_glyph_visits"];
            start = end;
        }
        summary.insert(key, visits);
    }
    summary.insert("accepted_frames", ends.len() as u64);
    summary
}

fn compare_interval(rows: &[Issued]) -> BTreeMap<&'static str, u64> {
    let mut variants = HashMap::new();
    for row in rows {
        *variants.entry(row).or_insert(0_u64) += 1;
    }
    let expand = |row: &Issued, n, masks: &mut HashMap<_, u64>| {
        let run = &row.run.0;
        let scale = f64::from_bits(row.scale);
        let [x, y] = row.phase.map(f64::from_bits);
        for g in run.glyphs() {
            let key = (
                run.font().identity(),
                run.size().to_bits(),
                row.scale,
                g.id,
                phase(x + g.x * scale),
                phase(y + g.y * scale),
            );
            *masks.entry(key).or_default() += n;
        }
    };
    let mut oracle = HashMap::new();
    for row in rows {
        expand(row, 1, &mut oracle);
    }
    let mut indexed = HashMap::new();
    let mut visits = 0;
    for (&row, &n) in &variants {
        expand(row, n, &mut indexed);
        visits += row.run.0.glyphs().len() as u64;
    }
    assert_eq!(
        indexed, oracle,
        "weighted dependency demand differs from full expansion"
    );
    BTreeMap::from([
        ("issued_runs", rows.len() as u64),
        ("run_variants", variants.len() as u64),
        ("exhaustive_glyph_visits", oracle.values().sum()),
        ("indexed_glyph_visits", visits),
        ("glyph_variants", indexed.len() as u64),
    ])
}
