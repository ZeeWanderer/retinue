//! Resolve local recordings and external slots on the owner thread. Workers see
//! only immutable programs and declared image dependencies, never UI callbacks.
use retinue_frame::sections::{Mount, Sections};
use retinue_render::{
    CachePolicy, Command, FrameRevision, Key, PaintExtent, PaintFrame, PaintProgram, ProgramId,
    Rect,
    ink::{canvas::CanvasInk, text::FontBindings},
};
use std::{
    collections::HashMap,
    sync::{Arc, Weak},
};

type Point = (i32, i32);
type Program = Arc<Sections>;
pub type Output = Result<Program, String>;

#[derive(Clone)]
enum Content {
    Ink(Arc<CanvasInk>),
    Program(Program),
    Slot(Key),
}
struct Local {
    content: Content,
    at: Point,
    clip: Option<PaintExtent>,
}
enum Piece {
    Fixed(Program, Point, Rect),
    Slot(Key, Point, Rect),
}
#[derive(Default)]
struct Frame {
    revision: Option<FrameRevision>,
    recipes: HashMap<(ProgramId, bool), (FrameRevision, Vec<Local>)>,
    pieces: Vec<Piece>,
    children: Vec<(Program, Point)>,
    bound: Program,
}
#[derive(Default)]
pub struct Programs {
    bindings: Bindings,
    roots: HashMap<u64, (u64, Frame)>,
    visit: u64,
}
#[derive(Default)]
struct Bindings {
    fonts: FontBindings,
    shapes: HashMap<Shape, Weak<CanvasInk>>,
    recordings: HashMap<ProgramId, Weak<CanvasInk>>,
    prune_at: usize,
}
#[derive(Hash, Eq, PartialEq)]
struct Shape {
    size: (u32, u32),
    radius: u32,
    shadow: Option<(u32, u32)>,
    color: [u8; 4],
    coats: Box<[[u8; 4]]>,
}
impl Bindings {
    fn recording(&mut self, p: &PaintProgram) -> Arc<CanvasInk> {
        let entry = self.recordings.entry(p.id()).or_default();
        if let Some(ink) = entry.upgrade() {
            return ink;
        }
        let ink = Arc::new(CanvasInk::prepare_unit(
            p.commands(),
            p.scale(),
            (0., 0.),
            &mut self.fonts,
        ));
        *entry = Arc::downgrade(&ink);
        ink
    }
    fn reclaim(&mut self) {
        self.fonts.reclaim();
        if self.recordings.len() + self.shapes.len() >= self.prune_at.max(64) {
            self.recordings.retain(|_, ink| ink.strong_count() > 0);
            self.shapes.retain(|_, ink| ink.strong_count() > 0);
            self.prune_at = 2 * (self.recordings.len() + self.shapes.len());
        }
    }
}
impl Programs {
    pub fn root(&mut self, resolve: impl FnOnce(&mut Self) -> Output) -> Output {
        self.visit = self.visit.wrapping_add(1);
        let result = resolve(self);
        self.roots.retain(|_, (seen, _)| *seen == self.visit);
        self.bindings.reclaim();
        result
    }
    pub fn leaf(&mut self, f: &PaintFrame) -> Output {
        self.frame(f, |_, k| Err(format!("unbound leaf slot {k:?}")))
    }
    pub fn frame(
        &mut self,
        f: &PaintFrame,
        mut child: impl FnMut(&mut Self, Key) -> Result<(Program, Point), String>,
    ) -> Output {
        let rev = f.revision();
        let (_, mut entry) = self.roots.remove(&rev.root()).unwrap_or_default();
        let changed = entry.revision != Some(rev);
        if changed {
            entry.pieces.clear();
            let mut batch = Vec::new();
            for i in f.instances().iter().filter(|i| !i.clip().is_empty()) {
                let p = &i.program;
                let whole = i.cache == CachePolicy::Prefer && p.analysis().direct;
                let key = (p.id(), whole);
                let (seen, local) = entry.recipes.entry(key).or_insert_with(|| {
                    if whole {
                        return (
                            rev,
                            vec![Local {
                                content: Content::Ink(self.bindings.recording(p)),
                                at: (0, 0),
                                clip: None,
                            }],
                        );
                    }
                    let mut local = Vec::new();
                    lower(
                        p.commands(),
                        p.scale(),
                        (0., 0.),
                        None,
                        &mut self.bindings,
                        &mut local,
                    );
                    (rev, local)
                });
                place(
                    local,
                    i.key,
                    i.origin(),
                    i.clip(),
                    &mut batch,
                    &mut entry.pieces,
                );
                *seen = rev;
            }
            flush(&mut batch, &mut entry.pieces);
            entry.recipes.retain(|_, (seen, _)| *seen == rev);
            entry.revision = Some(rev);
        }
        let mut index = 0;
        let mut rebind = changed;
        for piece in &entry.pieces {
            if let Piece::Slot(k, ..) = piece {
                let (p, offset) = child(self, *k)?;
                if let Some((old, at)) = entry.children.get_mut(index) {
                    if *at != offset || !Arc::ptr_eq(old, &p) {
                        *old = p;
                        *at = offset;
                        rebind = true;
                    }
                } else {
                    entry.children.push((p, offset));
                    rebind = true;
                }
                index += 1;
            }
        }
        entry.children.truncate(index);
        if rebind {
            let mut children = entry.children.iter();
            let mounted = Sections::compose(entry.pieces.iter().map(|piece| match piece {
                Piece::Fixed(p, at, c) => Mount::new(p.clone(), *at, *c),
                Piece::Slot(_, at, c) => {
                    let (p, d) = children.next().unwrap();
                    Mount::new(p.clone(), add(*at, *d), *c)
                }
            }));
            entry.bound = Arc::new(mounted.with_viewports(f.groups().iter().filter_map(|g| {
                let v = g.context.get::<crate::layout::scroll::ScrollPlacement>()?;
                Some(retinue_frame::sections::Viewport {
                    owner: rev.root(),
                    key: g.key,
                    clip: v.clip,
                    content: v.content,
                })
            })));
        }
        let result = entry.bound.clone();
        self.roots.insert(rev.root(), (self.visit, entry));
        Ok(result)
    }
}
const ALL: Rect = Rect {
    x: 0,
    y: 0,
    width: u32::MAX,
    height: u32::MAX,
};
type Batch = Vec<(Key, Arc<CanvasInk>, Point, Rect)>;
fn add(a: Point, b: Point) -> Point {
    (a.0.saturating_add(b.0), a.1.saturating_add(b.1))
}
fn flush(batch: &mut Batch, out: &mut Vec<Piece>) {
    if !batch.is_empty() {
        out.push(Piece::Fixed(
            Arc::new(Sections::local_ink(std::mem::take(batch))),
            (0, 0),
            ALL,
        ));
    }
}
fn place(
    locals: &[Local],
    key: Key,
    origin: Point,
    clip: Rect,
    batch: &mut Batch,
    out: &mut Vec<Piece>,
) {
    // Restrict overwrite elimination to one recording. A slot or sibling
    // can move or change independently of its neighbors.
    let mut previous = false;
    for l in locals {
        let at = add(origin, l.at);
        let c = l.clip.map_or(clip, |b| b.visible(origin, clip));
        if c.is_empty() {
            continue;
        }
        match &l.content {
            Content::Ink(i) => {
                if previous
                    && let Some(write) = i.overwrite(at, c)
                    && let Some((_, ink, origin, prior)) = batch.last_mut()
                {
                    *prior = ink.trim_fill(*origin, *prior, write);
                    if prior.is_empty() {
                        batch.pop();
                    }
                }
                batch.push((key, i.clone(), at, c));
                previous = true;
            }
            Content::Program(p) => {
                previous = false;
                flush(batch, out);
                out.push(Piece::Fixed(p.clone(), at, c));
            }
            Content::Slot(k) => {
                previous = false;
                flush(batch, out);
                out.push(Piece::Slot(*k, at, c));
            }
        }
    }
}
fn lower(
    mut ops: &[Command],
    s: f32,
    at: (f32, f32),
    clip: Option<PaintExtent>,
    bindings: &mut Bindings,
    out: &mut Vec<Local>,
) {
    let is_shape = |op: &Command| {
        matches!(op, Command::InsetShadow { .. })
            || matches!(op, Command::Fill { radius, .. } if *radius > 0.)
    };
    while let Some((op, tail)) = ops.split_first() {
        let placed = |mut b: retinue_render::Bounds| {
            b.x += at.0;
            b.y += at.1;
            b.pixels(s)
        };
        let clipped = |b: PaintExtent| clip.map_or(b, |c| c.intersection(b));
        match op {
            Command::Translate { offset, commands } => lower(
                commands,
                s,
                (at.0 + offset.0, at.1 + offset.1),
                clip,
                bindings,
                out,
            ),
            Command::Clip { bounds, commands } => {
                let c = clipped(placed(*bounds));
                if !c.is_empty() {
                    lower(commands, s, at, Some(c), bindings, out);
                }
            }
            Command::Fragment { program, .. } => {
                lower(program.commands(), s, at, clip, bindings, out)
            }
            Command::External { bounds, key } => {
                let b = placed(*bounds);
                out.push(Local {
                    content: Content::Slot(*key),
                    at: (b.x, b.y),
                    clip: Some(clipped(b)),
                });
            }
            Command::Composite { group, alpha } => {
                let p = group.program();
                let b = if s == p.scale() && at == (0., 0.) {
                    p.bounds()
                } else {
                    placed(p.logical_bounds())
                };
                if *alpha != 0 && !b.is_empty() {
                    let c = Rect {
                        width: b.width,
                        height: b.height,
                        ..Default::default()
                    };
                    let mut inner = Vec::new();
                    lower(
                        p.commands(),
                        s,
                        (at.0 - b.x as f32 / s, at.1 - b.y as f32 / s),
                        None,
                        bindings,
                        &mut inner,
                    );
                    let (mut batch, mut pieces) = (vec![], vec![]);
                    place(&inner, 0.into(), (0, 0), c, &mut batch, &mut pieces);
                    flush(&mut batch, &mut pieces);
                    let program =
                        Arc::new(Sections::compose(pieces.into_iter().map(
                            |piece| match piece {
                                Piece::Fixed(p, d, c) => Mount::new(p, d, c),
                                Piece::Slot(..) => {
                                    unreachable!("OpacityGroup rejects external ink")
                                }
                            },
                        )));
                    out.push(Local {
                        content: Content::Program(Sections::group(program, c, *alpha)),
                        at: (b.x, b.y),
                        clip,
                    });
                }
            }
            _ if is_shape(op) => {
                let (coats, shape) = shaded_prefix(ops);
                let (Command::InsetShadow {
                    bounds,
                    radius,
                    color,
                    ..
                }
                | Command::Fill {
                    bounds,
                    radius,
                    color,
                }) = shape
                else {
                    unreachable!()
                };
                // Match paint_primitive's device rounding before removing placement.
                let b = placed(*bounds);
                let radius = (*radius * s).round() as u32;
                let shadow = match shape {
                    Command::InsetShadow { blur, spread, .. } => Some((*blur * s, *spread * s)),
                    _ => None,
                };
                let key = Shape {
                    size: (b.width, b.height),
                    radius,
                    shadow: shadow.map(|(b, s)| (b.to_bits(), s.to_bits())),
                    color: color.bgra(),
                    coats: coats
                        .iter()
                        .map(|c| match c {
                            Command::Fill { color, .. } => color.bgra(),
                            _ => unreachable!(),
                        })
                        .collect(),
                };
                let ink = bindings
                    .shapes
                    .get(&key)
                    .and_then(Weak::upgrade)
                    .unwrap_or_else(|| {
                        let bounds =
                            retinue_render::Bounds::new(0., 0., b.width as f32, b.height as f32);
                        let radius = radius as f32;
                        let ink = Arc::new(match shadow {
                            Some((blur, spread)) => CanvasInk::shaded_shape(
                                Command::InsetShadow {
                                    bounds,
                                    radius,
                                    blur,
                                    spread,
                                    color: *color,
                                },
                                &key.coats,
                                &mut bindings.fonts,
                            ),
                            None => CanvasInk::prepare_unit(
                                &[Command::Fill {
                                    bounds,
                                    radius,
                                    color: *color,
                                }],
                                1.,
                                (0., 0.),
                                &mut bindings.fonts,
                            ),
                        });
                        bindings.shapes.insert(key, Arc::downgrade(&ink));
                        ink
                    });
                out.push(Local {
                    content: Content::Ink(ink),
                    at: (b.x, b.y),
                    clip,
                });
                ops = &tail[coats.len()..];
                continue;
            }
            _ => {
                let n = 1 + tail
                    .iter()
                    .take_while(|c| {
                        !is_shape(c)
                            && !matches!(
                                c,
                                Command::Translate { .. }
                                    | Command::Clip { .. }
                                    | Command::Fragment { .. }
                                    | Command::External { .. }
                                    | Command::Composite { .. }
                            )
                    })
                    .count();
                out.push(Local {
                    content: Content::Ink(Arc::new(CanvasInk::prepare_unit(
                        &ops[..n],
                        s,
                        at,
                        &mut bindings.fonts,
                    ))),
                    at: (0, 0),
                    clip,
                });
                ops = &ops[n..];
                continue;
            }
        }
        ops = tail;
    }
}

/// Never fold across a placement, clip, intervening image or change of outline.
fn shaded_prefix(ops: &[Command]) -> (&[Command], &Command) {
    let first = &ops[0];
    if let Command::Fill { bounds, radius, .. } = first {
        let n = ops
            .iter()
            .take_while(|op| {
                matches!(op,
                    Command::Fill { bounds: b, radius: r, .. } if bounds == b && radius == r
                )
            })
            .count();
        if let Some(
            shadow @ Command::InsetShadow {
                bounds: b,
                radius: r,
                ..
            },
        ) = ops.get(n)
            && bounds == b
            && radius == r
        {
            return (&ops[..n], shadow);
        }
    }
    (&[], first)
}

#[cfg(test)]
mod tests {
    use super::*;
    use retinue_render::{
        Bounds, Color, OpacityGroup, PaintInstance, ProgramStore,
        damage::Region,
        work::{Executor, Limits},
    };
    #[test]
    fn shaded_shapes_share_one_source_across_clips_but_not_coats_or_barriers() {
        use retinue_frame::sections::SurfaceProducts;
        let bounds = Bounds::new(0., 0., 14., 12.);
        let fill = |color| Command::Fill {
            bounds,
            radius: 2.,
            color: Color::rgb(color),
        };
        let shadow = Command::InsetShadow {
            bounds,
            radius: 2.,
            blur: 6.,
            spread: 1.,
            color: Color::rgb(0x388610),
        };
        let mut bindings = Bindings::default();
        let mut units = Vec::new();
        let ops = [fill(0x12553a), fill(0x764938), shadow.clone()];
        for x in [-2., 14.] {
            lower(&ops, 1.25, (x, 0.), None, &mut bindings, &mut units);
        }
        lower(
            &[fill(0x764938), fill(0x12553a), shadow.clone()],
            1.25,
            (30., 0.),
            None,
            &mut bindings,
            &mut units,
        );
        let [a, b, c] = &units[..] else {
            panic!("one producer per shape")
        };
        let (Content::Ink(left), Content::Ink(right), Content::Ink(other)) =
            (&a.content, &b.content, &c.content)
        else {
            unreachable!()
        };
        assert!(left.isolated_effect() && !left.sample_candidate());
        assert!(Arc::ptr_eq(left, right));
        assert!(!Arc::ptr_eq(left, other));
        let size = (58, 15);
        let full = Rect {
            width: size.0,
            height: size.1,
            ..Default::default()
        };
        let scene = Arc::new(Sections::local_ink(units.iter().enumerate().map(
            |(i, u)| {
                let Content::Ink(ink) = &u.content else {
                    unreachable!()
                };
                ((i as u64).into(), ink.clone(), u.at, full)
            },
        )));
        let render = |bank: &SurfaceProducts, rect: Rect| {
            let ink = scene
                .serial_target(size, &rect.into(), bank)
                .unwrap()
                .unwrap();
            let mut pixels = vec![0; (size.0 * size.1 * 4) as usize];
            let mut p = retinue_render::painter::Painter::new(&mut pixels, size.0, size.1).unwrap();
            ink.paint_on(&mut p, [35, 75, 90, 255]);
            p.finish().unwrap();
            pixels
        };
        let off = SurfaceProducts::new(0, std::num::NonZeroUsize::MIN);
        let on = SurfaceProducts::desktop();
        let reference = render(&off, full);
        assert_eq!(reference, render(&on, full));
        assert_ne!(&reference[4 * 58 * 6..][..4], &[35, 75, 90, 255]);
        assert_eq!(on.pixel_budget().0, 2 * 4 * 18 * 15);
        let strip = Rect {
            x: 12,
            width: 9,
            ..full
        };
        let repair = render(&on, strip);
        for y in 0..15 {
            let pos = (y * 58 + 12) * 4;
            assert_eq!(repair[pos..pos + 36], reference[pos..pos + 36]);
        }
        let clip = Command::Clip {
            bounds,
            commands: Arc::new(vec![shadow.clone()]),
        };
        for ops in [
            [fill(1), clip],
            [
                Command::Fill {
                    bounds,
                    radius: 1.,
                    color: Color::rgb(0),
                },
                shadow,
            ],
        ] {
            let mut units = Vec::new();
            lower(&ops, 1., (0., 0.), None, &mut bindings, &mut units);
            assert_eq!(units.len(), 2);
        }
    }
    #[test]
    fn later_opaque_write_only_trims_a_proven_single_remainder() {
        let fill = |y, h, radius, alpha| Command::Fill {
            bounds: Bounds::new(0., y, 20., h),
            radius,
            color: Color::rgba(0, 90, 0, alpha),
        };
        let clip = Rect {
            x: 0,
            y: 0,
            width: 20,
            height: 30,
        };
        for (next, expected) in [
            (fill(5., 25., 0., 255), Some(Rect { height: 5, ..clip })),
            (fill(0., 30., 0., 255), None),
            (fill(5., 10., 0., 255), Some(clip)),
            (fill(5., 25., 0., 254), Some(clip)),
            (fill(5., 25., 1., 255), Some(clip)),
        ] {
            let mut local = Vec::new();
            lower(
                &[fill(0., 30., 4., 255), next],
                1.,
                (0., 0.),
                None,
                &mut Bindings::default(),
                &mut local,
            );
            let mut batch = Vec::new();
            place(&local, 0.into(), (0, 0), clip, &mut batch, &mut Vec::new());
            assert_eq!(batch.pop().unwrap().3, clip);
            assert_eq!(batch.pop().map(|l| l.3), expected);
        }
    }
    #[test]
    fn shared_recording_keeps_fragments_but_never_swallows_pass_boundaries() {
        let mut store = ProgramStore::default();
        let make =
            |store: &mut ProgramStore, ops| store.compile(1.into(), (20., 10.), 1., Arc::new(ops));
        let shape = Command::InsetShadow {
            bounds: Bounds::new(1., 0., 10., 8.),
            radius: 2.,
            blur: 2.,
            spread: 1.,
            color: Color::rgb(0x635722),
        };
        let leaf = make(
            &mut store,
            vec![Command::Fill {
                bounds: Bounds::new(1., 0., 10., 8.),
                radius: 2.,
                color: Color::rgb(0x635722),
            }],
        );
        let effect = make(&mut store, vec![shape.clone()]);
        assert!(
            !make(
                &mut store,
                vec![Command::Fragment {
                    program: effect,
                    context: Default::default(),
                }]
            )
            .analysis()
            .direct
        );
        let block = make(
            &mut store,
            vec![Command::Translate {
                offset: (1.5, 0.),
                commands: Arc::new(vec![Command::Fragment {
                    program: leaf.clone(),
                    context: Default::default(),
                }]),
            }],
        );
        let mut bindings = Bindings::default();
        assert!(block.analysis().direct);
        let ink = bindings.recording(&block);
        assert!(Arc::ptr_eq(&ink, &bindings.recording(&block)));
        assert!(
            !make(
                &mut store,
                vec![Command::Composite {
                    group: OpacityGroup::new(leaf).unwrap(),
                    alpha: 128
                }]
            )
            .analysis()
            .direct
        );
        let external = make(
            &mut store,
            vec![Command::External {
                key: 7.into(),
                bounds: Bounds::new(0., 0., 5., 6.),
            }],
        );
        assert!(
            !make(
                &mut store,
                vec![Command::Fragment {
                    program: external,
                    context: Default::default()
                }]
            )
            .analysis()
            .direct
        );
        let mut local = Vec::new();
        for x in [0., 9.] {
            lower(
                std::slice::from_ref(&shape),
                1.,
                (x, 0.),
                None,
                &mut bindings,
                &mut local,
            );
        }
        let [a, b] = &local[..] else { unreachable!() };
        assert_ne!(a.at, b.at);
        assert!(
            matches!((&a.content,&b.content),(Content::Ink(a),Content::Ink(b)) if Arc::ptr_eq(a,b))
        );
    }

    #[test]
    fn nested_fractional_offsets_compose_before_slot_sampling() {
        let slot = Command::External {
            bounds: Bounds::new(0., 0., 4., 4.),
            key: 1.into(),
        };
        let step = |op| Command::Translate {
            offset: (0.375, 0.),
            commands: Arc::new(vec![op]),
        };
        let mut local = Vec::new();
        lower(
            &[step(step(slot))],
            1.2,
            (0., 0.),
            None,
            &mut Bindings::default(),
            &mut local,
        );
        assert_eq!(local[0].at, (1, 0));
    }
    #[test]
    fn unchanged_parent_rebinds_changed_child_without_rebuilding_group_ink() {
        let size = (32, 8);
        let screen = Rect {
            width: 32,
            height: 8,
            ..Default::default()
        };
        let mut store = ProgramStore::default();
        let fill = |w, color| Command::Fill {
            bounds: Bounds::new(0., 0., w, 8.),
            radius: 0.,
            color: Color::rgb(color),
        };
        let group = OpacityGroup::new(store.compile(
            0.into(),
            (6., 8.),
            1.,
            Arc::new(vec![fill(6., 0xff0000)]),
        ))
        .unwrap();
        let parent = store.compile(
            1.into(),
            (32., 8.),
            1.,
            Arc::new(vec![
                Command::Composite { group, alpha: 128 },
                Command::External {
                    bounds: Bounds::new(4., 0., 8., 8.),
                    key: 3.into(),
                },
                Command::Translate {
                    offset: (10., 0.),
                    commands: Arc::new(vec![fill(3., 0xff0000)]),
                },
            ]),
        );
        let mut f = PaintFrame::default();
        f.replace(
            size,
            1.,
            vec![PaintInstance::new(1.into(), parent, (1, 0), screen)],
            vec![],
        )
        .unwrap();
        let mut child = PaintFrame::default();
        let replace = |child: &mut PaintFrame, store: &mut ProgramStore, color| {
            let p = store.compile(2.into(), (8., 8.), 1., Arc::new(vec![fill(8., color)]));
            child
                .replace(
                    (8, 8),
                    1.,
                    vec![PaintInstance::new(2.into(), p, (0, 0), screen)],
                    vec![],
                )
                .unwrap();
        };
        let mut db = Programs::default();
        let resolve = |db: &mut Programs, child: &PaintFrame| {
            db.root(|db| {
                db.frame(&f, |db, k| {
                    assert_eq!(k, 3.into());
                    Ok((db.leaf(child)?, (0, 0)))
                })
            })
            .unwrap()
        };
        replace(&mut child, &mut store, 0x00ff00);
        let a = resolve(&mut db, &child);
        assert!(Arc::ptr_eq(&a, &resolve(&mut db, &child)));
        replace(&mut child, &mut store, 0x0000ff);
        let b = resolve(&mut db, &child);
        assert!(!Arc::ptr_eq(&a, &b));
        let damage = a.changes(&b).regions(size);
        assert_eq!(
            damage.bounds(),
            Rect {
                x: 5,
                width: 8,
                height: 8,
                y: 0
            }
        );
        let bank = Default::default();
        let lanes = std::num::NonZeroUsize::MIN;
        let pool = Executor::new(Limits {
            participants: lanes,
            tasks: 1,
        });
        let draw = |scene: &Arc<Sections>, pixels: &mut [u8], r: &Region| {
            let ink = scene
                .borrowed_target(size, r, &bank, &pool, lanes)
                .unwrap()
                .unwrap();
            let mut painter = retinue_render::painter::Painter::new(pixels, 32, 8).unwrap();
            ink.paint_on(&mut painter, [255; 4]);
            painter.finish().unwrap();
        };
        let mut incremental = vec![0; 32 * 8 * 4];
        draw(&a, &mut incremental, &screen.into());
        assert_eq!(&incremental[24..28], &[0, 255, 0, 255]);
        draw(&b, &mut incremental, &damage);
        let mut full = vec![0xcc; incremental.len()];
        draw(&b, &mut full, &screen.into());
        assert_eq!(incremental, full);
        assert_eq!(&full[8..12], &[127, 127, 255, 255]);
        assert_eq!(&full[24..28], &[255, 0, 0, 255]);
        assert_eq!(
            &full[44..48],
            &[0, 0, 255, 255],
            "following sibling overlays slot"
        );
        db.root(|_| Ok(Arc::default())).unwrap();
        assert!(
            db.roots.is_empty(),
            "unmounted pages release their recordings"
        );
    }
}
