//! Untimed, process-isolated frame attribution. End a frame only after its contexts join.
use std::{collections::BTreeMap, sync::Mutex};
pub mod opportunities;

type Counts = BTreeMap<&'static str, u64>;
type Report = BTreeMap<&'static str, Counts>;
static FRAME: Mutex<Option<Frame>> = Mutex::new(None);

#[derive(Default)]
struct Frame {
    target: Option<usize>,
    report: Report,
}

pub fn begin_frame() {
    assert!(FRAME.lock().unwrap().replace(Frame::default()).is_none());
}

pub fn destination(pixels: &[u8]) {
    let mut frame = FRAME.lock().unwrap();
    let Some(frame) = frame.as_mut() else { return };
    let old = frame.target.replace(pixels.as_ptr() as usize);
    assert!(old.is_none_or(|p| p == pixels.as_ptr() as usize));
}

pub fn finish_frame() -> Report {
    FRAME.lock().unwrap().take().unwrap().report
}

pub(crate) struct ContextLog {
    address: usize,
    counts: Counts,
}

impl ContextLog {
    pub(crate) fn new(pixels: &[u8]) -> Self {
        Self {
            address: pixels.as_ptr() as usize,
            counts: Counts::new(),
        }
    }

    pub(crate) fn issued(&mut self, op: &'static str, clip: crate::Rect) {
        *self.counts.entry(op).or_default() += 1;
        if op == "clear" {
            *self.counts.entry("clear_pixels").or_default() +=
                u64::from(clip.width) * u64::from(clip.height);
        }
    }
}

impl Drop for ContextLog {
    fn drop(&mut self) {
        let mut slot = FRAME.lock().unwrap();
        let Some(frame) = slot.as_mut() else { return };
        let role = if frame.target == Some(self.address) {
            "destination"
        } else {
            "offscreen"
        };
        let counts = frame.report.entry(role).or_default();
        *counts.entry("contexts").or_default() += 1;
        for (op, n) in &self.counts {
            *counts.entry(op).or_default() += n;
        }
    }
}
