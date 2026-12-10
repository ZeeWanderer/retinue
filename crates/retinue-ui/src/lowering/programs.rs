//! Resolve local recordings and external slots on the owner thread. Workers see
//! only immutable programs and declared image dependencies, never UI callbacks.
use retinue_frame::sections::{Mount, Sections};
use retinue_render::{
    Command, FrameRevision, Key, PaintExtent, PaintFrame, ProgramId, Rect,
    ink::{canvas::CanvasInk, text::FontBindings},
};
use std::{collections::HashMap, sync::Arc};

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
    recipes: HashMap<ProgramId, (FrameRevision, Vec<Local>)>,
    pieces: Vec<Piece>,
    children: Vec<(Program, Point)>,
    bound: Program,
}
#[derive(Default)]
pub struct Programs {
    fonts: FontBindings,
    roots: HashMap<u64, (u64, Frame)>,
    visit: u64,
}
impl Programs {
    pub fn root(&mut self, resolve: impl FnOnce(&mut Self) -> Output) -> Output {
        self.visit = self.visit.wrapping_add(1);
        let result = resolve(self);
        self.roots.retain(|_, (seen, _)| *seen == self.visit);
        self.fonts.reclaim();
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
                let (_, local) = entry.recipes.entry(p.id()).or_insert_with(|| {
                    let mut local = Vec::new();
                    lower(
                        p.commands(),
                        p.scale(),
                        (0., 0.),
                        None,
                        &mut self.fonts,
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
                entry.recipes.get_mut(&p.id()).unwrap().0 = rev;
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
    for l in locals {
        let at = add(origin, l.at);
        let c = l.clip.map_or(clip, |b| b.visible(origin, clip));
        if c.is_empty() {
            continue;
        }
        match &l.content {
            Content::Ink(i) => batch.push((key, i.clone(), at, c)),
            Content::Program(p) => {
                flush(batch, out);
                out.push(Piece::Fixed(p.clone(), at, c));
            }
            Content::Slot(k) => {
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
    fonts: &mut FontBindings,
    out: &mut Vec<Local>,
) {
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
                fonts,
                out,
            ),
            Command::Clip { bounds, commands } => {
                let c = clipped(placed(*bounds));
                if !c.is_empty() {
                    lower(commands, s, at, Some(c), fonts, out);
                }
            }
            Command::Fragment { program, .. } => lower(program.commands(), s, at, clip, fonts, out),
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
                        fonts,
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
            _ => {
                let n = 1 + tail
                    .iter()
                    .take_while(|c| {
                        !matches!(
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
                        fonts,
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

#[cfg(test)]
mod tests {
    use super::*;
    use retinue_render::{
        Bounds, Color, OpacityGroup, PaintInstance, ProgramStore,
        damage::Region,
        work::{Executor, Limits},
    };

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
            &mut FontBindings::default(),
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
