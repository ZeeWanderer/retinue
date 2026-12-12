use super::*;
use crate::surface::repair::output::{Move, Plane, Translation};
use std::collections::HashMap;

/// An authored coordinate space. It describes motion, not whether pixels
/// may be copied: only the final ordered surface can establish that.
#[derive(Clone, Copy)]
pub struct Viewport {
    pub owner: u64,
    pub key: Key,
    pub clip: Rect,
    pub content: (i32, i32),
}

impl Viewport {
    pub(super) fn placed(&self, at: Position) -> Option<Self> {
        let clip = at.rect(self.clip);
        (!clip.is_empty()).then(|| Self {
            clip,
            content: at.point(self.content),
            ..*self
        })
    }
}

#[derive(Clone, Copy, PartialEq, Eq, Hash)]
struct AtomId {
    ink: usize,
    origin: (i64, i64),
    opacity: u8,
}
struct Atom<'a> {
    id: Option<AtomId>,
    bounds: Rect,
    crop: Option<(&'a CanvasInk, (i32, i32), Rect)>,
}

impl Sections {
    pub fn with_viewports(mut self, ports: impl IntoIterator<Item = Viewport>) -> Self {
        self.viewports
            .extend(ports.into_iter().filter(|v| !v.clip.is_empty()));
        self
    }

    fn signature(
        &self,
        area: Rect,
        shift: (i64, i64),
        mut backdrop: [u8; 4],
    ) -> ([u8; 4], Vec<Atom<'_>>) {
        let mut atoms = Vec::new();
        for (run, at) in self.runs() {
            if at.clip.intersection(area).is_empty() {
                continue;
            }
            if let Some(special) = &run.special {
                let bounds = at.rect(special.bounds()).intersection(area);
                if !bounds.is_empty() {
                    atoms.push(Atom {
                        id: None,
                        bounds,
                        crop: None,
                    });
                }
            }
            for s in &run.layers {
                if s.opacity == 0 {
                    continue;
                }
                let placed = Self::placed(s, at);
                let bounds = placed.coverage.intersection(area);
                if bounds.is_empty() {
                    continue;
                }
                let (x, y) = placed.origin;
                if bounds == area
                    && s.opacity == 255
                    && let (Ok(x), Ok(y)) = (
                        u32::try_from(i64::from(area.x) - i64::from(x)),
                        u32::try_from(i64::from(area.y) - i64::from(y)),
                    )
                    && let Some(color) = s.ink.uniform_at(Rect { x, y, ..area })
                {
                    backdrop = color.bgra();
                    atoms.clear();
                } else {
                    atoms.push(Atom {
                        id: Some(AtomId {
                            ink: Arc::as_ptr(&s.ink) as usize,
                            origin: (i64::from(x) + shift.0, i64::from(y) + shift.1),
                            opacity: s.opacity,
                        }),
                        bounds,
                        // A cut through an existing local image changes the
                        // consumer bounds, never the source pixels.
                        crop: (s.ink.rectangular_fill().is_none()
                            && !(s.opacity == 255 && Section::full_effect(&s.ink).is_some()))
                        .then_some((&s.ink, (x, y), placed.coverage)),
                    });
                }
            }
        }
        (backdrop, atoms)
    }

    // A free-moving assembly need not own a scroll viewport. Stable local ink
    // at a new placement is a cheap candidate, never proof about its siblings.
    fn moved_layer(&self, next: &Self) -> Option<Move> {
        self.runs()
            .zip(next.runs())
            .filter(|((old, p), (new, q))| p != q || !std::ptr::eq(*old, *new))
            .flat_map(|((old, p), (new, q))| {
                old.layers
                    .iter()
                    .zip(&new.layers)
                    .filter_map(move |(a, b)| {
                        if a.key != b.key
                            || a.opacity == 0
                            || a.opacity != b.opacity
                            || !Arc::ptr_eq(&a.ink, &b.ink)
                        {
                            return None;
                        }
                        let from = p.point(a.origin);
                        let to = q.point(b.origin);
                        if from == to {
                            return None;
                        }
                        let delta = (to.0.checked_sub(from.0)?, to.1.checked_sub(from.1)?);
                        Move::clipped(
                            Self::placed(a, p).coverage,
                            Self::placed(b, q).coverage,
                            delta,
                        )
                    })
            })
            .max_by_key(|m| u64::from(m.to.width) * u64::from(m.to.height))
    }

    /// Prove one transfer from the accepted scene. Anything not in a common
    /// painter-ordered subsequence must be repaired at both its old and new
    /// footprints. This includes a stationary popup over a moving collection.
    pub fn translated(
        &self,
        next: &Self,
        clear: [u8; 4],
        next_clear: [u8; 4],
    ) -> Option<Translation> {
        let movement = self
            .viewports
            .iter()
            .filter_map(|a| {
                let b = next
                    .viewports
                    .iter()
                    .find(|b| b.owner == a.owner && b.key == a.key)?;
                let delta = (
                    b.content.0.checked_sub(a.content.0)?,
                    b.content.1.checked_sub(a.content.1)?,
                );
                (delta != (0, 0))
                    .then(|| Move::clipped(a.clip, b.clip, delta))
                    .flatten()
            })
            .max_by_key(|m| u64::from(m.to.width) * u64::from(m.to.height))
            .or_else(|| self.moved_layer(next))?;
        let shift = (
            i64::from(movement.to.x) - i64::from(movement.from.x),
            i64::from(movement.to.y) - i64::from(movement.from.y),
        );
        let (a, before) = self.signature(movement.from, shift, clear);
        let (b, after) = next.signature(movement.to, (0, 0), next_clear);
        if a != b {
            return None;
        }
        let mut plane = Plane::new(movement);
        let mut cursor = 0;
        // Usually scrolling preserves order. Build the recovery index only at
        // a mismatch. Duplicate occurrences link by ordinal in contiguous storage.
        let mut recovery = None;
        for atom in after {
            let matched = atom.id.and_then(|id| {
                if before.get(cursor).is_some_and(|a| a.id == Some(id)) {
                    return Some(cursor);
                }
                let (first, next) = recovery.get_or_insert_with(|| {
                    let mut first = HashMap::new();
                    let mut next = vec![usize::MAX; before.len()];
                    for i in (cursor..before.len()).rev() {
                        if let Some(id) = before[i].id {
                            next[i] = first.insert(id, i).unwrap_or(usize::MAX);
                        }
                    }
                    (first, next)
                });
                let i = first.get_mut(&id)?;
                while *i < cursor {
                    *i = next[*i];
                }
                (*i < before.len()).then_some(*i)
            });
            if let Some(i) = matched {
                for skipped in &before[cursor..i] {
                    plane.exclude(skipped.bounds, Rect::default());
                }
                plane.same(before[i].bounds, atom.bounds);
                if let (Some((_, from, a)), Some((ink, to, b))) = (before[i].crop, atom.crop) {
                    if atom.id.is_some_and(|id| id.opacity != 255) || ink.isolated_effect() {
                        // A changed isolation crop can also change the sampled image.
                        let same_crop = a.width == b.width
                            && a.height == b.height
                            && i64::from(a.x) + shift.0 == i64::from(b.x)
                            && i64::from(a.y) + shift.1 == i64::from(b.y);
                        if !same_crop {
                            plane.exclude(a, b);
                        }
                    } else {
                        ink.changed_crop((from, a), (to, b), |old, new| plane.exclude(old, new));
                    }
                }
                cursor = i + 1;
            } else {
                plane.exclude(Rect::default(), atom.bounds);
            }
        }
        for old in &before[cursor..] {
            plane.exclude(old.bounds, Rect::default());
        }
        Some(plane.finish())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use retinue_render::{Bounds, Color, Command};

    #[test]
    fn changed_local_crop_repairs_curved_ink_without_losing_the_moving_plane() {
        let port = Rect {
            width: 30,
            height: 12,
            ..Default::default()
        };
        let fill = |radius, h| {
            Arc::new(CanvasInk::prepare_unit(
                &[Command::Fill {
                    bounds: Bounds::new(0., 0., 6., h),
                    radius,
                    color: Color::rgb(0xfefefe),
                }],
                1.,
                (0., 0.),
                &mut Default::default(),
            ))
        };
        let rounded = fill(3., 10.);
        let flat = fill(0., 10.);
        let inside = fill(2., 4.);
        let scene = |dy| {
            Sections::local_ink([
                (1.into(), rounded.clone(), (0, 4 + dy), port),
                (2.into(), flat.clone(), (10, 6 + dy), port),
                (3.into(), inside.clone(), (20, 4 + dy), port),
            ])
            .with_viewports([Viewport {
                owner: 1,
                key: 0.into(),
                clip: port,
                content: (0, dy),
            }])
        };
        let moved = scene(0).translated(&scene(-3), [0; 4], [0; 4]).unwrap();
        let repairs = |x, y| {
            moved.exceptions.intersects(Rect {
                x,
                y,
                width: 1,
                height: 1,
            })
        };
        assert!(
            repairs(2, 8),
            "changed native clip through a rounded corner"
        );
        assert!(
            !repairs(2, 2),
            "the other visible corner kept its native crop"
        );
        assert!(
            !repairs(12, 6),
            "solid rectangle is invariant within the overlap"
        );
        assert!(!repairs(22, 2), "fully visible curved ink moves unchanged");
    }

    #[test]
    fn moved_panel_without_viewport_repairs_both_stationary_popup_footprints() {
        let ink = |width, color| {
            Arc::new(CanvasInk::prepare_unit(
                &[Command::Fill {
                    bounds: Bounds::new(0., 0., width, 10.),
                    radius: 0.,
                    color,
                }],
                1.,
                (0., 0.),
                &mut FontBindings::default(),
            ))
        };
        let panel = ink(60., Color::rgba(20, 40, 60, 180));
        let popup = ink(5., Color::rgb(0xffffff));
        let clip = Rect {
            x: 2,
            y: 0,
            width: 90,
            height: 10,
        };
        let scene = |x| {
            Sections::local_ink([
                (1.into(), panel.clone(), (x, 0), clip),
                (2.into(), popup.clone(), (20, 0), clip),
            ])
        };
        let old = scene(4);
        let new = scene(14);
        assert!(old.translated(&old, [0; 4], [0; 4]).is_none());
        let t = old.translated(&new, [0; 4], [0; 4]).unwrap();
        assert_eq!(
            (t.movement.from.x, t.movement.to.x, t.movement.to.width),
            (4, 14, 60)
        );
        let hole = |x| {
            t.exceptions.intersects(Rect {
                x,
                y: 5,
                width: 1,
                height: 1,
            })
        };
        assert!(hole(21) && hole(31));
        assert!(!hole(45));
        assert!(old.translated(&new, [0; 4], [255; 4]).is_none());

        // The same proof runs in surface coordinates through a moved, cropped mount.
        let old = Arc::new(old);
        let mount = |x| {
            Sections::compose([Mount::new(
                old.clone(),
                (x, 0),
                Rect {
                    x: 30,
                    y: 0,
                    width: 40,
                    height: 10,
                },
            )])
        };
        let t = mount(3).translated(&mount(13), [0; 4], [0; 4]).unwrap();
        assert_eq!(
            (t.movement.from.x, t.movement.to.x, t.movement.to.width),
            (30, 40, 30)
        );
        assert!(t.exceptions.is_empty());
    }

    #[test]
    fn stationary_popup_changed_ink_and_reordered_siblings_leave_holes() {
        let clip = Rect {
            x: 3,
            y: 0,
            width: 80,
            height: 10,
        };
        let tile = |c| {
            Arc::new(CanvasInk::prepare_unit(
                &[Command::Fill {
                    bounds: Bounds::new(0., 0., 6., 10.),
                    radius: 0.,
                    color: Color::rgb(c),
                }],
                1.,
                (0., 0.),
                &mut FontBindings::default(),
            ))
        };
        let ink: Vec<_> = (0..6).map(tile).collect();
        let scene = |dx: i32| {
            let mut runs = vec![(0, 7 + dx), (1, 25 + dx), (2, 29 + dx), (3, 45 + dx)];
            if dx != 0 {
                runs.swap(1, 2);
                runs[3].0 = 4;
            }
            runs.push((5, 62)); // Popup stays in window coordinates.
            Sections::local_ink(
                runs.into_iter()
                    .map(|(id, x)| ((id as u64).into(), ink[id].clone(), (x, 0), clip)),
            )
            .with_viewports([Viewport {
                owner: 1,
                key: 0.into(),
                clip,
                content: (dx, 0),
            }])
        };
        let a = scene(0);
        let b = scene(3);
        let r = a.translated(&b, [0; 4], [0; 4]).unwrap();
        let hole = |x| {
            r.exceptions.intersects(Rect {
                x,
                y: 5,
                width: 1,
                height: 1,
            })
        };
        assert!(!hole(12), "unchanged translated item");
        assert!(hole(33), "overlap of reordered siblings");
        assert!(hole(50), "replaced image");
        assert!(
            hole(62) && hole(70),
            "stationary popup and its translated shadow"
        );
        assert!(a.translated(&b, [0; 4], [255; 4]).is_none());
    }
}
