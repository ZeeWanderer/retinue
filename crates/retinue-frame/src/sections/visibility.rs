//! One projection of painter order for all physical readers. Logical layers
//! remain intact for damage, relocation and future mounts of the same ink.
use super::*;

pub(super) struct Edit {
    layer: usize,
    clip: Rect,
}

pub(super) struct Visibility<'a>(&'a [Edit]);

impl Visibility<'_> {
    /// Readers advance monotonically, but may skip entire runs or only visit
    /// isolation sites. An empty clip removes this read, not its producer.
    pub fn clip(&mut self, layer: usize, original: Rect) -> Rect {
        while let Some(edit) = self.0.first() {
            if edit.layer > layer {
                break;
            }
            self.0 = &self.0[1..];
            if edit.layer == layer {
                return edit.clip;
            }
        }
        original
    }
}

impl Sections {
    pub(super) fn visibility(&self) -> Visibility<'_> {
        if self.overwrite.is_empty() {
            return Visibility(&[]);
        }
        Visibility(self.visibility.get_or_init(|| self.project_visibility()))
    }

    fn project_visibility(&self) -> Box<[Edit]> {
        let mut edits = Vec::new();
        let mut cover = Cover::default();
        let mut base: usize = self
            .runs()
            .map(|(r, _)| r.layers.len() + usize::from(r.special.is_some()))
            .sum();
        for (run, at) in self.runs().rev() {
            if let Some(kind) = &run.special {
                base -= 1;
                match kind {
                    Special::Native(..) => cover.len = 0,
                    Special::Group(b, ..) => {
                        let clip = at.rect(*b);
                        if !clip.is_empty() && cover.remaining(clip).is_empty() {
                            edits.push(Edit {
                                layer: base,
                                clip: Rect::default(),
                            });
                        }
                    }
                }
                continue;
            }
            base -= run.layers.len();
            if cover.len == 0 && run.overwrite.is_empty() {
                continue;
            }
            for (i, s) in run.layers.iter().enumerate().rev() {
                if s.opacity == 0 {
                    continue;
                }
                let origin = at.point(s.origin);
                let clip = at.rect(s.clip);
                if cover.len != 0 {
                    let b = if s.isolated() {
                        s.ink.bounds().visible(origin, clip)
                    } else {
                        s.ink.coverage(origin, clip)
                    };
                    let visible = cover.remaining(b);
                    if visible != b && (visible.is_empty() || (!s.isolated() && s.ink.is_fill())) {
                        edits.push(Edit {
                            layer: base + i,
                            clip: visible,
                        });
                    }
                }
                if s.opacity == 255
                    && let Some(write) = s.ink.overwrite(origin, clip)
                {
                    cover.add(write);
                }
            }
        }
        edits.reverse();
        edits.into_boxed_slice()
    }
}

/// Losing coverage only costs an optimization. Never approximate an opaque
/// union by its bounding box, or split one command into several submissions.
#[derive(Default)]
struct Cover {
    writes: [Rect; 8],
    len: usize,
}
impl Cover {
    fn add(&mut self, r: Rect) {
        if r.is_empty() {
            return;
        }
        if self.len < self.writes.len() {
            self.writes[self.len] = r;
            self.len += 1;
        } else {
            let smallest = self
                .writes
                .iter_mut()
                .min_by_key(|b| u64::from(b.width) * u64::from(b.height))
                .unwrap();
            keep_larger(smallest, r);
        }
    }

    fn remaining(&self, mut b: Rect) -> Rect {
        for &write in &self.writes[..self.len] {
            let common = write.intersection(b);
            if common.is_empty() {
                continue;
            }
            if common == b {
                return Rect::default();
            }
            let mut pieces = b.outside(write);
            if let (Some(only), None) = (pieces.next(), pieces.next()) {
                b = only;
            }
        }
        b
    }
}
