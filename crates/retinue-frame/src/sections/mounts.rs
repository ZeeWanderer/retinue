use super::*;

type Native = dyn Fn(&mut Painter<'_>) -> Result<(), PainterError> + Send + Sync;
pub(super) enum Special {
    Native(Rect, Box<Native>),
    Group(Rect, Arc<Sections>, u8),
}
impl Special {
    pub(super) fn bounds(&self) -> Rect {
        match self {
            Self::Native(b, _) | Self::Group(b, ..) => *b,
        }
    }
}

/// A local program placed into its parent's painter order, not an offscreen image.
pub struct Mount {
    program: Arc<Sections>,
    at: Position,
}

#[derive(Clone, Copy, PartialEq, Eq)]
pub(super) struct Position {
    pub(super) origin: (i32, i32),
    pub(super) clip: Rect,
}

impl Position {
    pub const ROOT: Self = Self {
        origin: (0, 0),
        clip: Rect {
            x: 0,
            y: 0,
            width: u32::MAX,
            height: u32::MAX,
        },
    };
    pub fn point(self, p: (i32, i32)) -> (i32, i32) {
        (
            self.origin.0.saturating_add(p.0),
            self.origin.1.saturating_add(p.1),
        )
    }
    pub fn rect(self, r: Rect) -> Rect {
        if self.origin == (0, 0) {
            return if self == Self::ROOT {
                r
            } else {
                self.clip.intersection(r)
            };
        }
        let axis = |a: u32, n: u32, d: i32, c: u32, len: u32| {
            let a = i64::from(a) + i64::from(d);
            let start = a.clamp(i64::from(c), i64::from(c.saturating_add(len)));
            let end = (a + i64::from(n)).clamp(start, i64::from(c.saturating_add(len)));
            (start as u32, (end - start) as u32)
        };
        let (x, width) = axis(r.x, r.width, self.origin.0, self.clip.x, self.clip.width);
        let (y, height) = axis(r.y, r.height, self.origin.1, self.clip.y, self.clip.height);
        Rect {
            x,
            y,
            width,
            height,
        }
    }
}
impl Mount {
    pub fn new(program: Arc<Sections>, origin: (i32, i32), clip: Rect) -> Self {
        Self {
            program,
            at: Position { origin, clip },
        }
    }
}
impl Sections {
    /// Flatten only mounting instructions. Recordings and local layer tables
    /// remain shared even when the same program is placed twice.
    pub fn compose(children: impl IntoIterator<Item = Mount>) -> Self {
        let mut mounts = Vec::new();
        let mut viewports = Vec::new();
        for child in children {
            if child.at.clip.is_empty() {
                continue;
            }
            viewports.extend(
                child
                    .program
                    .viewports
                    .iter()
                    .filter_map(|v| v.placed(child.at)),
            );
            if child.program.mounts.is_empty() {
                if !child.program.layers.is_empty() || child.program.special.is_some() {
                    mounts.push(child);
                }
            } else {
                mounts.extend(child.program.mounts.iter().filter_map(|m| {
                    let clip = child.at.rect(m.at.clip);
                    (!clip.is_empty())
                        .then(|| Mount::new(m.program.clone(), child.at.point(m.at.origin), clip))
                }));
            }
        }
        // An opaque callback does not declare what it observes.
        let mut overwrite = Rect::default();
        for m in &mounts {
            if matches!(m.program.special, Some(Special::Native(..))) {
                break;
            }
            keep_larger(&mut overwrite, m.at.rect(m.program.overwrite));
        }
        Self {
            mounts,
            overwrite,
            viewports,
            ..Default::default()
        }
    }
    pub(super) fn runs(&self) -> impl DoubleEndedIterator<Item = (&Self, Position)> {
        self.mounts
            .is_empty()
            .then_some((self, Position::ROOT))
            .into_iter()
            .chain(self.mounts.iter().map(|m| (m.program.as_ref(), m.at)))
    }
    pub(super) fn mounted_changes(&self, next: &Self) -> Damage {
        let mut changes = Changes::default();
        let (mut a, mut b) = (self.runs(), next.runs());
        loop {
            match (a.next(), b.next()) {
                (None, None) => break,
                (Some((old, p)), Some((new, q))) if p == q => {
                    if std::ptr::eq(old, new) {
                        continue;
                    }
                    match old.changes(new) {
                        Damage::None => (),
                        Damage::Rect(r) => changes.include(p.rect(r)),
                        Damage::Region(rs) => {
                            for &r in rs.rects() {
                                changes.include(p.rect(r));
                            }
                        }
                        Damage::Full => changes.include(p.clip),
                    }
                }
                (left, right) => {
                    for (run, at) in left.into_iter().chain(right) {
                        run.add_coverage(at, &mut changes);
                    }
                }
            }
        }
        changes.finish()
    }
    pub(super) fn add_coverage(&self, at: Position, changes: &mut Changes) {
        if let Some(s) = &self.special {
            changes.include(at.rect(s.bounds()));
        }
        for s in &self.layers {
            if s.opacity != 0 {
                changes.include(Self::placed(s, at).coverage);
            }
        }
    }
}
