//! Resolve local translations, clips and native font leases once per recording.
//! The resulting list can be issued at any integral surface origin at its scale.
use super::text::{BoundRun, FontBindings};
use crate::{
    Color, Command, PaintExtent,
    painter::{Painter, PainterError},
};
use std::{borrow::Cow, ops::ControlFlow, sync::Arc};
mod coverage;
#[cfg(feature = "issue-census")]
mod edits;
mod repair;

enum Draw {
    Primitive(Command),
    Text((f32, f32), Result<BoundRun, PainterError>, Color),
}
struct Entry {
    clip: Option<PaintExtent>,
    draw: Draw,
}
#[derive(Default)]
pub struct CanvasInk {
    entries: Vec<Entry>,
    scale: f32,
    bounds: PaintExtent,
    coverage: PaintExtent,
    unbounded: bool,
    has_bands: bool,
    isolate: bool,
    sample_candidate: bool,
    raster_work: usize,
    // Needed only when an opaque recording diffs its individual leaves.
    footprints: Vec<Option<PaintExtent>>,
}
impl CanvasInk {
    pub fn prepare(ops: &[Command], scale: f32, fonts: &mut FontBindings) -> Self {
        Self::lower::<true>(ops, scale, (0., 0.), fonts)
    }
    /// Card membership already carries bounds for whole-card invalidation.
    pub fn prepare_unit(
        ops: &[Command],
        scale: f32,
        position: (f32, f32),
        fonts: &mut FontBindings,
    ) -> Self {
        Self::lower::<false>(ops, scale, position, fonts)
    }
    /// All coats share one rounded outline. Their composition with the inset
    /// is part of the source, independent of the destination and cache policy.
    pub fn shaded_shape(shadow: Command, coats: &[[u8; 4]], fonts: &mut FontBindings) -> Self {
        let Command::InsetShadow { bounds, radius, .. } = shadow else {
            unreachable!("shaded shape requires an inset")
        };
        let commands: Vec<_> = coats
            .iter()
            .map(|&color| Command::Fill {
                bounds,
                radius,
                color: Color::from_bgra(color),
            })
            .chain([shadow])
            .collect();
        let mut ink = Self::prepare_unit(&commands, 1., (0., 0.), fonts);
        ink.isolate = true;
        ink
    }
    fn lower<const TRACK_LEAVES: bool>(
        ops: &[Command],
        scale: f32,
        position: (f32, f32),
        fonts: &mut FontBindings,
    ) -> Self {
        let mut ink = Self {
            scale,
            ..Default::default()
        };
        let _ = Self::visit(ops, scale, position, None, &mut |op, clip| {
            let known = op.cull_bounds(scale);
            let extent = known.unwrap_or_else(|| op.bounds().pixels(scale));
            // Rank competing producers by avoided native work, not traversal order.
            ink.raster_work = ink.raster_work.saturating_add(match op.as_ref() {
                Command::InsetShadow { blur, spread, .. } => {
                    ink.has_bands = true;
                    ((spread.max(0.) + 1.5 * blur.max(0.)) * scale).ceil() as usize
                }
                Command::Fill { radius, .. } if *radius > 0. => {
                    ink.sample_candidate = true;
                    // Four curved corners versus a single rectangular span.
                    4
                }
                Command::GlyphRun { run, .. } => run.glyphs().len(),
                _ => 1,
            });
            ink.bounds = ink
                .bounds
                .union(clip.map_or(extent, |c| extent.intersection(c)));
            let proof = coverage::device_extent(&op, scale, known);
            if TRACK_LEAVES {
                ink.footprints.push(match (proof, clip) {
                    (Some(r), Some(c)) => Some(r.intersection(c)),
                    (r, c) => r.or(c),
                });
            }
            match (proof, clip) {
                (Some(r), Some(c)) => ink.coverage = ink.coverage.union(r.intersection(c)),
                (Some(r), None) | (None, Some(r)) => ink.coverage = ink.coverage.union(r),
                (None, None) => ink.unbounded = true,
            }
            let draw = match op.as_ref() {
                Command::GlyphRun { origin, run, color } => {
                    Draw::Text(*origin, fonts.bind(run), *color)
                }
                Command::Composite { .. } | Command::External { .. } | Command::Fragment { .. } => {
                    panic!("fixed direct canvas needs a binding for this nested surface")
                }
                _ => Draw::Primitive(op.into_owned()),
            };
            // A plain fill or image already has a cheap direct operation.
            // Only nominate bounded recordings with nontrivial raster work.
            ink.sample_candidate |= matches!(
                &draw,
                Draw::Text(_, Ok(_), _)
                    | Draw::Primitive(
                        Command::Ring { .. } | Command::Polygon { .. } | Command::Outline { .. }
                    )
            );
            ink.entries.push(Entry { clip, draw });
            ControlFlow::Continue(())
        });
        ink.isolate = ink.has_bands && ink.entries.len() == 1;
        ink
    }
    /// An opaque recording has no dependency token. Compare its lowered leaves in
    /// order, against the executable product itself; no second command tree is kept.
    pub fn resolve(
        previous: Option<&Arc<Self>>,
        ops: &[Command],
        scale: f32,
        fonts: &mut FontBindings,
    ) -> Arc<Self> {
        if let Some(old) = previous.filter(|p| p.scale == scale) {
            let mut entries = old.entries.iter();
            let equal = Self::visit(ops, scale, (0., 0.), None, &mut |op, clip| {
                let Some(e) = entries.next() else {
                    return ControlFlow::Break(());
                };
                let same = e.clip == clip
                    && match (&e.draw, op.as_ref()) {
                        (Draw::Text(a, Ok(b), c), Command::GlyphRun { origin, run, color }) => {
                            a == origin && c == color && b.matches(run)
                        }
                        (Draw::Primitive(prior), current) => prior == current,
                        _ => false,
                    };
                if same {
                    ControlFlow::Continue(())
                } else {
                    ControlFlow::Break(())
                }
            })
            .is_continue()
                && entries.next().is_none();
            if equal {
                return old.clone();
            }
        }
        Arc::new(Self::prepare(ops, scale, fonts))
    }
    fn visit(
        ops: &[Command],
        scale: f32,
        at: (f32, f32),
        clip: Option<PaintExtent>,
        leaf: &mut impl FnMut(Cow<'_, Command>, Option<PaintExtent>) -> ControlFlow<()>,
    ) -> ControlFlow<()> {
        for op in ops {
            match op {
                Command::Translate { offset, commands } => {
                    let offset = (at.0 + offset.0, at.1 + offset.1);
                    Self::visit(commands, scale, offset, clip, leaf)?;
                }
                Command::Fragment { program, .. } => {
                    Self::visit(program.commands(), scale, at, clip, leaf)?;
                }
                Command::Clip { bounds, commands } => {
                    let b = placed_bounds(*bounds, at).pixels(scale);
                    let b = clip.map_or(b, |c| c.intersection(b));
                    if !b.is_empty() {
                        Self::visit(commands, scale, at, Some(b), leaf)?;
                    }
                }
                _ => leaf(placed_leaf(op, at), clip)?,
            }
        }
        ControlFlow::Continue(())
    }
    pub fn coverage(&self, at: (i32, i32), clip: crate::Rect) -> crate::Rect {
        if self.unbounded {
            clip
        } else {
            self.coverage.visible(at, clip)
        }
    }
    pub fn bounds(&self) -> PaintExtent {
        self.bounds
    }
    /// A banded effect blends into the destination exactly once. A raw
    /// compound canvas that cannot be split must keep its original draw order.
    pub fn isolated_effect(&self) -> bool {
        self.isolate
    }
    pub fn sample_candidate(&self) -> bool {
        !self.has_bands && !self.unbounded && (self.sample_candidate || self.entries.len() > 1)
    }
    pub fn raster_work(&self) -> usize {
        self.raster_work
    }
    /// Every covered pixel gets the same source-over operation, including
    /// translucent fills. This is stronger than a conservative ink bound.
    pub fn rectangular_fill(&self) -> Option<Color> {
        let [entry] = self.entries.as_slice() else {
            return None;
        };
        match &entry.draw {
            Draw::Primitive(Command::Fill { color, radius, .. }) if *radius == 0. => Some(*color),
            _ => None,
        }
    }
    /// Guaranteed overwrite, not a conservative coverage estimate.
    pub fn overwrite(&self, at: (i32, i32), clip: crate::Rect) -> Option<crate::Rect> {
        (self.rectangular_fill()?.bgra()[3] == 255).then(|| self.bounds.visible(at, clip))
    }

    pub fn is_fill(&self) -> bool {
        matches!(
            self.entries.as_slice(),
            [Entry {
                draw: Draw::Primitive(Command::Fill { .. }),
                ..
            }]
        )
    }

    /// A later overwrite can clip an earlier fill without changing its
    /// geometry. Do not split one operation into multiple draws.
    pub fn trim_fill(&self, at: (i32, i32), clip: crate::Rect, write: crate::Rect) -> crate::Rect {
        if !self.is_fill() {
            return clip;
        }
        let bounds = self.bounds.visible(at, clip);
        if bounds.intersection(write).is_empty() {
            return clip;
        }
        let mut pieces = bounds.outside(write);
        match (pieces.next(), pieces.next()) {
            (Some(r), None) => r,
            (None, _) => crate::Rect::default(),
            _ => clip,
        }
    }
    /// A topmost integral opaque fill replaces everything before it.
    pub fn uniform_at(&self, area: crate::Rect) -> Option<Color> {
        let last = self.entries.last()?;
        let Draw::Primitive(Command::Fill {
            bounds,
            radius,
            color,
        }) = &last.draw
        else {
            return None;
        };
        if *radius != 0. || color.bgra()[3] != 255 {
            return None;
        }
        let mut b = bounds.pixels(self.scale);
        if let Some(c) = last.clip {
            b = b.intersection(c);
        }
        (b.visible((0, 0), area) == area).then_some(*color)
    }
    pub fn issue(&self, p: &mut Painter<'_>, origin: (i32, i32)) {
        for entry in &self.entries {
            let draw = |p: &mut Painter<'_>| match &entry.draw {
                Draw::Primitive(op) => op.issue_primitive(p, self.scale, origin),
                Draw::Text(pos, Ok(run), color) => run.draw_scaled(
                    p,
                    (
                        f64::from(origin.0) + f64::from(pos.0) * f64::from(self.scale),
                        f64::from(origin.1) + f64::from(pos.1) * f64::from(self.scale),
                    ),
                    self.scale.into(),
                    *color,
                ),
                Draw::Text(_, Err(error), _) => p.fail(*error),
            };
            let clip = entry.clip.map(|c| c.visible(origin, p.visible_bounds()));
            if let Some(clip) = clip {
                if !clip.is_empty() {
                    p.viewport(clip, (0, 0), draw);
                }
            } else {
                draw(p)
            }
        }
    }
}

fn placed_bounds(mut bounds: crate::Bounds, at: (f32, f32)) -> crate::Bounds {
    bounds.x += at.0;
    bounds.y += at.1;
    bounds
}

// Compose logical placement into the leaf before its native operation chooses
// sampling. Splitting one translation over several containers must not move ink.
fn placed_leaf(op: &Command, at: (f32, f32)) -> Cow<'_, Command> {
    if at == (0., 0.) {
        return Cow::Borrowed(op);
    }
    let mut placed = op.clone();
    let point = |p: &mut (f32, f32)| {
        p.0 += at.0;
        p.1 += at.1;
    };
    match &mut placed {
        Command::Fill { bounds, .. }
        | Command::Outline { bounds, .. }
        | Command::InsetShadow { bounds, .. }
        | Command::Image { bounds, .. } => *bounds = placed_bounds(*bounds, at),
        Command::GlyphRun { origin, .. } => point(origin),
        Command::Ring { center, .. } => point(center),
        Command::Line { from, to, .. } => {
            point(from);
            point(to);
        }
        Command::Polygon { points, .. } => {
            for p in points {
                p[0] += at.0;
                p[1] += at.1;
            }
        }
        Command::Translate { .. } | Command::Clip { .. } => {
            unreachable!("structural command at leaf")
        }
        Command::External { .. } | Command::Composite { .. } | Command::Fragment { .. } => {
            panic!("unbound surface in direct canvas")
        }
    }
    Cow::Owned(placed)
}
