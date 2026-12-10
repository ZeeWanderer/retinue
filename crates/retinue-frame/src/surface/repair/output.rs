//! An optional source is an existing accepted backing, not a cached viewport.
//! Match both epoch stamps before transferring, then repaint exposed or changed ink.
use super::*;
use retinue_render::Rect;

#[derive(Clone, Copy)]
pub struct Move {
    pub from: Rect,
    pub to: Rect,
}
impl Move {
    fn copy_rows(self, src: &[u8], dst: &mut [u8], stride: usize, first: usize, end: usize) {
        let y = self.to.y as usize;
        let top = first.max(y);
        let bottom = end.min(y + self.to.height as usize);
        if top >= bottom {
            return;
        }
        let width = self.to.width as usize * 4;
        let from = (self.from.y as usize + (top - y)) * stride + self.from.x as usize * 4;
        let to = (top - first) * stride + self.to.x as usize * 4;
        if width == stride {
            let n = (bottom - top) * stride;
            dst[to..to + n].copy_from_slice(&src[from..from + n]);
        } else {
            for i in 0..bottom - top {
                let (s, d) = (from + i * stride, to + i * stride);
                dst[d..d + width].copy_from_slice(&src[s..s + width]);
            }
        }
    }
    fn map(self, area: Rect) -> Rect {
        let b = area.intersection(self.from);
        if b.is_empty() {
            return Rect::default();
        }
        Rect {
            x: self.to.x + (b.x - self.from.x),
            y: self.to.y + (b.y - self.from.y),
            ..b
        }
    }
    pub fn clipped(old: Rect, new: Rect, delta: (i32, i32)) -> Option<Self> {
        let axis = |a: u32, n: u32, b: u32, m: u32, d: i32| {
            let d = i64::from(d);
            let l = (i64::from(a) + d).max(i64::from(b));
            let r = (i64::from(a) + i64::from(n) + d).min(i64::from(b) + i64::from(m));
            (l < r).then(|| ((l - d) as u32, l as u32, (r - l) as u32))
        };
        let (x, tx, width) = axis(old.x, old.width, new.x, new.width, delta.0)?;
        let (y, ty, height) = axis(old.y, old.height, new.y, new.height, delta.1)?;
        let from = Rect {
            x,
            y,
            width,
            height,
        };
        Some(Self {
            from,
            to: Rect {
                x: tx,
                y: ty,
                ..from
            },
        })
    }
}
pub struct Translation {
    pub movement: Move,
    /// Destination pixels where translated source equality has not been proven.
    pub exceptions: Region,
}

#[cfg(test)]
mod copy_tests {
    use super::*;

    #[test]
    fn physical_cover_joins_strip_seams_but_preserves_expensive_gaps() {
        let rect = |x, y, width, height| Rect {
            x,
            y,
            width,
            height,
        };
        let strip = rect(10, 15, 30, 5);
        let corner = rect(12, 11, 4, 4);
        let remote = rect(100, 10, 3, 9);
        assert_eq!(
            paint_cover(Region::new([strip, corner, remote])),
            Region::new([rect(10, 11, 30, 9), remote])
        );
        let thin = Region::new([rect(4, 5, 1, 80), rect(4, 85, 90, 1)]);
        assert_eq!(paint_cover(thin.clone()), thin);
    }

    #[test]
    fn strips_copy_translations_without_touching_other_bytes() {
        let rect = |x, y, width, height| Rect {
            x,
            y,
            width,
            height,
        };
        let source: Vec<_> = (0..9 * 7 * 4).map(|n| n as u8).collect();
        for (from, to) in [
            (rect(0, 0, 9, 5), rect(0, 2, 9, 5)),
            (rect(3, 2, 5, 4), rect(1, 0, 5, 4)),
            (rect(2, 1, 4, 4), rect(2, 1, 4, 4)),
        ] {
            let mut expected = vec![0xff; source.len()];
            for y in 0..to.height {
                for x in 0..to.width {
                    let p = |r: Rect| (((r.y + y) * 9 + r.x + x) * 4) as usize;
                    expected[p(to)..p(to) + 4].copy_from_slice(&source[p(from)..p(from) + 4]);
                }
            }
            for rows in 1..=7 {
                let mut result = vec![0xff; source.len()];
                for (i, dst) in result.chunks_mut(rows * 36).enumerate() {
                    let first = i * rows;
                    Move { from, to }.copy_rows(&source, dst, 36, first, first + dst.len() / 36);
                }
                assert_eq!(result, expected);
            }
        }
    }
}
/// Ordered slots supplied by the compiled moving plane, not globally matched
/// draw commands. Admission or a changed product invalidates both footprints.
pub struct Plane {
    movement: Move,
    holes: Vec<Rect>,
}
impl Plane {
    pub(crate) fn same(&mut self, before: Rect, after: Rect) {
        let left = self.movement.map(before);
        let right = after.intersection(self.movement.to);
        self.holes.extend(left.outside(right));
        self.holes.extend(right.outside(left));
    }
    pub fn new(movement: Move) -> Self {
        Self {
            movement,
            holes: vec![],
        }
    }
    pub fn exclude(&mut self, before: Rect, after: Rect) {
        for r in [
            self.movement.map(before),
            after.intersection(self.movement.to),
        ] {
            if !r.is_empty() {
                self.holes.push(r);
            }
        }
    }
    pub fn ordered<'a, T: 'a>(
        &mut self,
        old: impl IntoIterator<Item = (usize, crate::source::Placed<'a, T>)>,
        new: impl IntoIterator<Item = (usize, crate::source::Placed<'a, T>)>,
    ) {
        let m = self.movement;
        let delta = (
            i64::from(m.to.x) - i64::from(m.from.x),
            i64::from(m.to.y) - i64::from(m.from.y),
        );
        let (mut old, mut new) = (old.into_iter().peekable(), new.into_iter().peekable());
        loop {
            match (old.peek(), new.peek()) {
                (None, None) => break,
                (Some((i, _)), Some((j, _))) if i == j => {
                    let (_, a) = old.next().unwrap();
                    let (_, b) = new.next().unwrap();
                    if std::ptr::eq(a.product, b.product)
                        && a.opacity == b.opacity
                        && i64::from(a.origin.0) + delta.0 == i64::from(b.origin.0)
                        && i64::from(a.origin.1) + delta.1 == i64::from(b.origin.1)
                    {
                        self.same(a.coverage, b.coverage);
                    } else {
                        self.exclude(a.coverage, b.coverage);
                    }
                }
                (Some((i, _)), n) if n.is_none_or(|(j, _)| i < j) => {
                    self.exclude(old.next().unwrap().1.coverage, Rect::default())
                }
                _ => self.exclude(Rect::default(), new.next().unwrap().1.coverage),
            }
        }
    }
    pub fn finish(self) -> Translation {
        Translation {
            movement: self.movement,
            exceptions: Region::new(self.holes),
        }
    }
}
pub struct Offer {
    base: Stamp,
    next: Stamp,
    transfer: Translation,
}
impl<S> RepairSurface<S> {
    pub fn offer(
        &self,
        frame: &Frame<Revision<S>>,
        prove: impl FnOnce(&S, &S) -> Option<Translation>,
    ) -> Option<Offer> {
        let accepted = self.owner.accepted()?;
        let next = frame.scene();
        if next.base != Some(accepted.stamp()) || next.size != accepted.scene().size {
            return None;
        }
        let transfer = prove(&accepted.scene().scene, &next.scene)?;
        Some(Offer {
            base: accepted.stamp(),
            next: frame.stamp(),
            transfer,
        })
    }
}

pub struct Output<R> {
    size: (u32, u32),
    source: Option<R>,
    copies: Vec<Move>,
    repair: Region,
}

// A repair scissor clips the native path before antialiasing. Avoid cutting
// the same curve twice at an artificial seam between an exposed strip and
// its touching exceptions. This is a paint cover, not compositor damage.
fn paint_cover(exact: Region) -> Region {
    let input = exact.rects();
    if !(2..=64).contains(&input.len()) {
        return exact;
    }
    let mut out = Vec::<Rect>::with_capacity(input.len());
    for &part in input {
        let mut r = part;
        let mut i = 0;
        while i < out.len() {
            let s = out[i];
            if r.x <= s.x + s.width
                && s.x <= r.x + r.width
                && r.y <= s.y + s.height
                && s.y <= r.y + r.height
            {
                r = r.union(out.swap_remove(i));
                i = 0;
            } else {
                i += 1;
            }
        }
        out.push(r);
    }
    if out.len() == input.len() {
        return exact;
    }
    let area = out
        .iter()
        .map(|r| u64::from(r.width) * u64::from(r.height))
        .sum::<u64>();
    // Do not turn a narrow L-shaped edit into a mostly undamaged rectangle.
    if area > exact.area().saturating_mul(4) {
        exact
    } else {
        Region::new(out)
    }
}
impl<R> Output<R> {
    pub fn repair(&self) -> &Region {
        &self.repair
    }
    pub fn translated_pixels(&self) -> u64 {
        self.copies
            .iter()
            .filter(|c| c.from != c.to)
            .map(|c| u64::from(c.to.width) * u64::from(c.to.height))
            .sum()
    }
    pub fn copied(&self) -> u64 {
        self.copies
            .iter()
            .map(|c| u64::from(c.to.width) * u64::from(c.to.height))
            .sum()
    }
}
impl Output<&[u8]> {
    /// The source and target cannot alias. Never read compositor-owned pixels
    /// through a writable target pointer, or self-blit inside the MT rasterizer.
    fn copy(&self, target: &mut [u8]) {
        if let Some(source) = self.source {
            let stride = self.size.0 as usize * 4;
            assert_eq!(source.len(), target.len());
            for m in &self.copies {
                m.copy_rows(source, target, stride, 0, self.size.1 as usize);
            }
        }
    }
    /// Experimental control: lend the already-admitted team disjoint strips of
    /// the writable backing. All strips complete before native paint starts.
    #[cfg(any(test, feature = "test-control"))]
    pub(crate) fn copy_on_team(
        &self,
        target: &mut [u8],
        team: &mut retinue_render::work::Parallelism,
    ) {
        let Some(source) = self.source else { return };
        assert_eq!(source.len(), target.len());
        let stride = self.size.0 as usize * 4;
        let height = self.size.1 as usize;
        let rows = height.div_ceil(team.participants().get());
        if rows == 0 || stride == 0 || rows == height {
            return self.copy(target);
        }
        let mut strips: Vec<_> = target.chunks_mut(rows * stride).enumerate().collect();
        team.for_each(&mut strips, |(i, dst)| {
            let top = *i * rows;
            for m in &self.copies {
                m.copy_rows(source, dst, stride, top, top + dst.len() / stride);
            }
        });
    }
    /// Seed the target first, then issue only the native repair. No post-replay copies.
    pub fn execute<'dst, T: Default, E>(
        &self,
        target: &'dst mut [u8],
        paint: impl FnOnce(&'dst mut [u8], &Region) -> Result<T, E>,
    ) -> Result<T, E> {
        self.copy(target);
        if self.repair.is_empty() {
            Ok(T::default())
        } else {
            paint(target, &self.repair)
        }
    }
}

/// A graph can compile its producers against residual repair without mapping
/// any pixels. The submitted worker must bind the same version of its input.
pub struct OutputPlan<S, B> {
    frame: Frame<Revision<S>>,
    target: Target<B>,
    output: Output<Stamp>,
}
fn byte_len(size: (u32, u32)) -> Option<u64> {
    (u64::from(size.0) * u64::from(size.1)).checked_mul(4)
}
impl<S, B> OutputPlan<S, B> {
    pub fn scene(&self) -> &S {
        &self.frame.scene().scene
    }
    pub fn size(&self) -> (u32, u32) {
        self.output.size
    }
    pub fn reads_source(&self) -> bool {
        self.output.source.is_some()
    }
    pub fn repair(&self) -> &Region {
        self.output.repair()
    }
    pub fn issue<E>(
        self,
        source: Option<(Stamp, &[u8])>,
        write: impl FnOnce(&S, &Output<&[u8]>, &mut B) -> Result<(), E>,
    ) -> Result<Drawn<Revision<S>, B>, (Target<B>, Rejection<E>)> {
        let Output {
            size,
            source: required,
            copies,
            repair,
        } = self.output;
        let bytes = match required {
            Some(expected) => match source {
                Some((stamp, bytes))
                    if stamp == expected && byte_len(size) == Some(bytes.len() as u64) =>
                {
                    Some(bytes)
                }
                _ => return Err((self.target, Rejection::Obsolete)),
            },
            None => None,
        };
        let out = Output {
            size,
            source: bytes,
            copies,
            repair,
        };
        self.target.draw(self.frame, |revision, _, buf| {
            if out.repair.is_empty() && out.copies.is_empty() {
                Ok(())
            } else {
                write(&revision.scene, &out, buf)
            }
        })
    }
}
impl<S, B> Plan<S, B> {
    pub fn issue_output<E>(
        self,
        source: Option<(Stamp, &[u8])>,
        offer: Option<&Offer>,
        write: impl FnOnce(&S, &Output<&[u8]>, &mut B) -> Result<(), E>,
    ) -> Result<Drawn<Revision<S>, B>, (Target<B>, Rejection<E>)> {
        let len = byte_len(self.frame.scene().size);
        let available = source
            .filter(|(_, bytes)| Some(bytes.len() as u64) == len)
            .map(|(s, _)| s);
        self.plan_output(available, offer).issue(source, write)
    }
    pub fn plan_output(self, source: Option<Stamp>, offer: Option<&Offer>) -> OutputPlan<S, B> {
        let Self {
            frame,
            target,
            repair,
        } = self;
        let rev = frame.scene();
        let size = rev.size;
        let source = source.filter(|s| Some(*s) == rev.base);
        let mut out = Output {
            size,
            source: None,
            copies: Vec::new(),
            repair,
        };
        if let Some(base) = source.filter(|_| !out.repair.is_empty()) {
            let logical = rev.change.regions(size);
            let stationary = (logical.area() < out.repair.area())
                .then(|| out.repair.exact_difference(&logical))
                .flatten();
            let seed = stationary.is_some();
            let initial = if seed { &logical } else { &out.repair };
            let mut patch = None;
            let movement = offer
                .filter(|o| o.base == base && o.next == frame.stamp())
                .and_then(|o| {
                    let t = &o.transfer;
                    let m = t.movement;
                    let surface = Rect {
                        width: size.0,
                        height: size.1,
                        ..Default::default()
                    };
                    if m.from.intersection(surface) != m.from
                        || m.to.intersection(surface) != m.to
                        || (m.to.width, m.to.height) != (m.from.width, m.from.height)
                    {
                        return None;
                    }
                    let remaining = paint_cover(Region::new(
                        initial
                            .rects()
                            .iter()
                            .flat_map(|r| r.outside(m.to))
                            .chain(t.exceptions.rects().iter().map(|r| r.intersection(m.to))),
                    ));
                    if remaining.area() >= initial.area() {
                        return None;
                    }
                    patch = Some(remaining);
                    Some(m)
                });
            if let Some(m) = movement {
                out.copies.push(m);
            }
            if let Some(stationary) = stationary {
                for r in stationary {
                    for p in r.outside(movement.map_or(Rect::default(), |m| m.to)) {
                        out.copies.push(Move { from: p, to: p });
                    }
                }
            }
            if !out.copies.is_empty() {
                out.source = Some(base);
                out.repair =
                    patch.unwrap_or_else(|| if seed { logical } else { out.repair.clone() });
            }
        }
        OutputPlan {
            frame,
            target,
            output: out,
        }
    }
}
