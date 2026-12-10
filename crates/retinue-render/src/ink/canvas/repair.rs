use super::{CanvasInk, Color, Command, Draw, Entry};
use crate::Rect;

impl Entry {
    pub(super) fn flat_color(&self) -> Option<Color> {
        match &self.draw {
            Draw::Primitive(Command::Fill { color, radius, .. }) if *radius == 0. => Some(*color),
            _ => None,
        }
    }
    fn same(&self, other: &Self) -> bool {
        self.clip == other.clip
            && match (&self.draw, &other.draw) {
                (Draw::Primitive(a), Draw::Primitive(b)) => a == b,
                (Draw::Text(p, Ok(a), c), Draw::Text(q, Ok(b), d)) => {
                    p == q && c == d && a.same_glyphs(b)
                }
                _ => false,
            }
    }
}

impl CanvasInk {
    /// A translated recording sees the same geometry in the common crop. Only
    /// leaves whose native clip changed can have different analytic edge coverage.
    pub fn changed_crop(
        &self,
        old: ((i32, i32), Rect),
        new: ((i32, i32), Rect),
        mut exclude: impl FnMut(Rect, Rect),
    ) {
        let local = |r: Rect, (x, y): (i32, i32)| {
            (
                i64::from(r.x) - i64::from(x),
                i64::from(r.y) - i64::from(y),
                r.width,
                r.height,
            )
        };
        if local(old.1, old.0) == local(new.1, new.0) {
            return;
        }
        let mut changed = |a: Rect, b: Rect| {
            if !a.is_empty() && !b.is_empty() && local(a, old.0) != local(b, new.0) {
                exclude(a, b);
            }
        };
        for (i, e) in self.entries.iter().enumerate() {
            let a = self.entry_bounds(i, old.0, old.1);
            let b = self.entry_bounds(i, new.0, new.1);
            if a.is_empty() || b.is_empty() || local(a, old.0) == local(b, new.0) {
                continue;
            }
            let (bounds, reach) = match &e.draw {
                Draw::Primitive(Command::Fill { bounds, radius, .. }) => {
                    let r = (*radius * self.scale).round() as u32;
                    if r == 0 {
                        continue;
                    }
                    (bounds.pixels(self.scale), r.saturating_add(1))
                }
                Draw::Primitive(Command::InsetShadow {
                    bounds,
                    radius,
                    blur,
                    spread,
                    ..
                }) => {
                    // The painter strokes nested, integral rounded rectangles.
                    // Bound every corner, including the innermost one-pixel stroke.
                    let depth = ((spread * self.scale).max(0.) + 1.5 * (blur * self.scale).max(0.))
                        .ceil() as u32;
                    let r = (*radius * self.scale).round() as u32;
                    (bounds.pixels(self.scale), r.max(depth).saturating_add(2))
                }
                _ => {
                    changed(a, b);
                    continue;
                }
            };
            // Straight horizontal and vertical segments have constant coverage
            // under integral clipping. A corner fully visible in both crops is
            // also unchanged; only a differently cut curve needs repair.
            let w = reach.min(bounds.width);
            let h = reach.min(bounds.height);
            for dx in [0, bounds.width - w] {
                for dy in [0, bounds.height - h] {
                    let (Ok(x), Ok(y)) = (
                        i32::try_from(i64::from(bounds.x) + i64::from(dx)),
                        i32::try_from(i64::from(bounds.y) + i64::from(dy)),
                    ) else {
                        changed(a, b);
                        continue;
                    };
                    let corner = crate::PaintExtent {
                        x,
                        y,
                        width: w,
                        height: h,
                    };
                    changed(corner.visible(old.0, a), corner.visible(new.0, b));
                }
            }
        }
    }

    pub(super) fn entry_bounds(&self, index: usize, origin: (i32, i32), clip: Rect) -> Rect {
        let extent = self.footprints.get(index).copied().unwrap_or_else(|| {
            // Local units do not store a second footprint array. Only ask for
            // bounds of changed commands; never infer glyph ink from its origin.
            let e = &self.entries[index];
            let ink = match &e.draw {
                Draw::Primitive(op) => {
                    super::coverage::device_extent(op, self.scale, op.cull_bounds(self.scale))
                }
                Draw::Text(..) => None,
            };
            match (ink, e.clip) {
                (Some(a), Some(b)) => Some(a.intersection(b)),
                (a, b) => a.or(b),
            }
        });
        extent.map_or(clip, |r| r.visible(origin, clip))
    }
    /// Only called for changed opaque recordings at the same placement and
    /// authored clip. Compare in paint order: no spatial matching or reordering.
    pub fn changed_ink(
        &self,
        next: &Self,
        origin: (i32, i32),
        clip: Rect,
        mut include: impl FnMut(Rect),
    ) {
        if self.scale != next.scale {
            include(self.coverage(origin, clip));
            include(next.coverage(origin, clip));
            return;
        }
        // An image becoming available inserts one command, not a change to
        // everything painted on top of it. Preserve the common ordered suffix.
        let suffix = if self.entries.len() != next.entries.len() {
            self.entries
                .iter()
                .rev()
                .zip(next.entries.iter().rev())
                .take_while(|(a, b)| a.same(b))
                .count()
        } else {
            0
        };
        let old = &self.entries[..self.entries.len() - suffix];
        let new = &next.entries[..next.entries.len() - suffix];
        for i in 0..old.len().max(new.len()) {
            let a = old.get(i);
            let b = new.get(i);
            if let Some((a, b)) = a.zip(b) {
                if a.same(b) {
                    continue;
                }
                if let Some(color) = a.flat_color()
                    && b.flat_color() == Some(color)
                {
                    let old = self.entry_bounds(i, origin, clip);
                    let new = next.entry_bounds(i, origin, clip);
                    for r in old.outside(new).chain(new.outside(old)) {
                        include(r);
                    }
                    continue;
                }
            }
            if a.is_some() {
                include(self.entry_bounds(i, origin, clip));
            }
            if b.is_some() {
                include(next.entry_bounds(i, origin, clip));
            }
        }
    }
}
