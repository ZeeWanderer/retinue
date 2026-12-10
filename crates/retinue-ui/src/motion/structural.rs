//! Presentation for a keyed hierarchy after its target layout has been accepted.
//! Target geometry is never changed to make room for a departing drawing.
use crate::{
    Bounds, Key, Rect,
    scene::Geometry,
    state::Transaction,
    transition::{Animation, Easing},
};
use rustc_hash::FxHashMap as Map;
use std::time::{Duration, Instant};
use std::{
    cell::{Cell, RefCell},
    rc::Rc,
};

mod targets;
#[cfg(test)]
mod tests;
pub(crate) use targets::Targets;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Edge {
    Top,
    Bottom,
    Left,
    Right,
}
/// Presentation of the ink only. Neither effect contributes a slot to layout.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum InkEffect {
    Fade,
    Move(Edge),
}

/// Connects the authored transaction to a custom recording host. Capture in
/// the view body; project only after the asynchronous graph accepts its layout.
#[derive(Clone)]
pub struct PresentationScope(Rc<Scope>);
#[derive(Default)]
struct Scope {
    targets: RefCell<Targets>,
    groups: Map<Key, InkEffect>,
    rules: RefCell<Map<Key, Transaction>>,
    sequence: Cell<u64>,
    pending: Cell<Transaction>,
    motion: RefCell<StructuralMotion>,
    interval: Cell<Duration>,
    next: Cell<Option<Instant>>,
}
impl PresentationScope {
    /// Sample a resolved, parent-first layout without coupling motion to a
    /// particular layout engine. Marked outgoing groups keep ink, not input.
    pub fn sample_layout(
        &self,
        boxes: &[MotionBox],
        t: Transaction,
        now: Instant,
        interval: Duration,
    ) -> Vec<Presented> {
        let mut motion = self.0.motion.borrow_mut();
        let result = motion.present_scoped(
            boxes.iter().copied(),
            t,
            now,
            |k| self.0.groups.get(&k).copied(),
            &Default::default(),
            &Default::default(),
        );
        self.0.next.set(motion.deadline(now, interval));
        result
    }
    /// Names identifying separately recorded ink. Other named boxes participate
    /// in placement only and do not allocate intermediate images.
    pub fn new(keys: impl IntoIterator<Item = Key>) -> Self {
        Self::with_effects(keys.into_iter().map(|key| (key, InkEffect::Fade)))
    }
    pub fn with_effects(groups: impl IntoIterator<Item = (Key, InkEffect)>) -> Self {
        Self(Rc::new(Scope {
            groups: groups.into_iter().collect(),
            ..Default::default()
        }))
    }
    pub fn capture(&self, cx: &crate::authoring::ViewContext<'_>) {
        let mut t = cx.transaction();
        t.disables_animations |= !cx.motion_enabled || cx.environment.get::<super::ReduceMotion>();
        if let Some(mutation) = cx.mutation
            && mutation.sequence >= self.0.sequence.get()
        {
            self.0.sequence.set(mutation.sequence);
            self.0.pending.set(t);
        } else if cx.mutation.is_none() && t.disables_animations {
            self.0.pending.set(t);
        }
        self.0.interval.set(cx.frame_interval);
    }
    pub(crate) fn capture_name(&self, key: Key, cx: &crate::authoring::ViewContext<'_>) {
        if cx.mutation.is_some() {
            let mut t = cx.transaction();
            t.disables_animations |=
                !cx.motion_enabled || cx.environment.get::<super::ReduceMotion>();
            self.0.rules.borrow_mut().insert(key, t);
        }
    }
    pub fn project(
        &self,
        graph: &crate::ir::InstanceGraph,
        now: Instant,
        enabled: bool,
    ) -> crate::ir::Result<Vec<Presented>> {
        let mut targets = self.0.targets.borrow_mut();
        targets.refresh(graph, false)?;
        Ok(self.project_targets(&targets, now, enabled))
    }
    pub(crate) fn is_group(&self, key: Key) -> bool {
        self.0.groups.contains_key(&key)
    }
    pub(crate) fn project_targets(
        &self,
        targets: &Targets,
        now: Instant,
        enabled: bool,
    ) -> Vec<Presented> {
        let mut t = self.0.pending.take();
        t.disables_animations |= !enabled;
        let mut motion = self.0.motion.borrow_mut();
        let result = motion.present_scoped(
            targets.geometry.iter().copied(),
            t,
            now,
            |key| self.0.groups.get(&key).copied(),
            &self.0.rules.take(),
            &targets.clips,
        );
        self.0.next.set(motion.deadline(now, self.0.interval.get()));
        result
    }
    pub fn next_deadline(&self) -> Option<Instant> {
        self.0.next.get()
    }
    pub fn reset(&self) {
        *self.0.targets.borrow_mut() = Default::default();
        *self.0.motion.borrow_mut() = Default::default();
        self.0.pending.take();
        self.0.rules.borrow_mut().clear();
        self.0.next.set(None);
    }
}

#[derive(Clone, Copy)]
struct Track<const N: usize> {
    from: [f32; N],
    to: [f32; N],
    velocity: [f32; N],
    timing: Option<(Instant, Animation)>,
}
impl<const N: usize> Track<N> {
    fn at(v: [f32; N]) -> Self {
        Self {
            from: v,
            to: v,
            velocity: [0.; N],
            timing: None,
        }
    }
    fn sample(&self, now: Instant) -> ([f32; N], [f32; N]) {
        let Some((t, a)) = self.timing else {
            return (self.to, [0.; N]);
        };
        let dt = now.saturating_duration_since(t);
        if dt >= a.duration {
            return (self.to, [0.; N]);
        }
        let s = dt.as_secs_f32();
        let duration = a.duration.as_secs_f32();
        let mut value = self.to;
        let mut speed = [0.; N];
        if a.easing == Easing::Spring {
            let w = 10. / duration;
            let decay = (-w * s).exp();
            for i in 0..N {
                let dx = self.from[i] - self.to[i];
                let b = self.velocity[i] + w * dx;
                value[i] += (dx + b * s) * decay;
                speed[i] = (self.velocity[i] - w * b * s) * decay;
            }
        } else {
            let p = a.easing.sample(s / duration);
            for i in 0..N {
                value[i] = self.from[i] + (self.to[i] - self.from[i]) * p;
            }
        }
        (value, speed)
    }
    fn set(&mut self, to: [f32; N], now: Instant, a: Option<Animation>, snap: bool) {
        if snap {
            *self = Self::at(to);
            return;
        }
        if to == self.to {
            return;
        }
        let (from, velocity) = self.sample(now);
        let timing = a
            .filter(|a| !a.duration.is_zero() && now.checked_add(a.duration).is_some())
            .map(|a| (now, a));
        *self = Self {
            from,
            to,
            velocity,
            timing,
        };
    }
    fn advance(&mut self, now: Instant) -> Option<Instant> {
        let (start, a) = self.timing?;
        let end = start + a.duration;
        if now >= end {
            *self = Self::at(self.to);
            None
        } else {
            Some(end)
        }
    }
}

#[derive(Clone, Copy)]
pub struct MotionBox {
    pub key: Key,
    pub parent: Option<Key>,
    pub layout: Bounds,
    pub clip: Bounds,
    pub clip_axes: (bool, bool),
}
impl From<Geometry> for MotionBox {
    fn from(g: Geometry) -> Self {
        Self {
            key: g.key,
            parent: g.parent,
            layout: g.layout,
            clip: g.clip,
            clip_axes: (false, false),
        }
    }
}
#[derive(Clone, Copy)]
pub struct Presented {
    pub key: Key,
    pub parent: Option<Key>,
    pub bounds: Bounds,
    pub clip: Bounds,
    pub opacity: u8,
    /// Departing ink is never a hit, a data owner or a child of the next layout.
    pub live: bool,
}
impl Presented {
    /// Bounds for the unsigned pixel-recording API. Clipping to the current
    /// surface here would resize unchanged ink whenever it crosses an edge.
    pub fn recording_bounds(self, scale: f32) -> Rect {
        crate::scene::presentation_pixels(self.bounds, scale).visible(
            (0, 0),
            Rect {
                width: u32::MAX,
                height: u32::MAX,
                ..Rect::default()
            },
        )
    }

    pub fn pixels(self, size: (u32, u32), scale: f32) -> (Rect, Rect) {
        let surface = Rect {
            width: size.0,
            height: size.1,
            ..Rect::default()
        };
        let convert = |b| crate::scene::presentation_pixels(b, scale).visible((0, 0), surface);
        (convert(self.bounds), convert(self.clip))
    }
}
struct Entry {
    parent: Option<Key>,
    local: Track<4>,
    progress: Track<1>,
    target: Bounds,
    displayed: Bounds,
    axes: (bool, bool),
    presented_clip: Bounds,
    seen: bool,
    effect: Option<InkEffect>,
    parent_display: Bounds,
    parent_clip: Bounds,
    transaction: Transaction,
}
/// Retain one per presentation scope. Feed accepted targets in parent-first
/// order, using the nearest participating parent. Only marked ink groups fade;
/// ordinary named descendants inherit their parent's translation exactly once.
#[derive(Default)]
struct StructuralMotion {
    entries: Map<Key, Entry>,
    order: Vec<Key>,
    mounted: bool,
    end: Option<Instant>,
}
impl StructuralMotion {
    pub fn deadline(&self, now: Instant, interval: Duration) -> Option<Instant> {
        self.end.map(|end| {
            now.checked_add(interval)
                .filter(|t| *t > now)
                .map_or(end, |t| t.min(end))
        })
    }
    #[cfg(test)]
    fn present(
        &mut self,
        targets: impl IntoIterator<Item = Geometry>,
        transaction: Transaction,
        now: Instant,
        group: impl Fn(Key) -> bool,
    ) -> Vec<Presented> {
        self.present_scoped(
            targets,
            transaction,
            now,
            |key| group(key).then_some(InkEffect::Fade),
            &Map::default(),
            &Map::default(),
        )
    }
    fn present_scoped(
        &mut self,
        targets: impl IntoIterator<Item = impl Into<MotionBox>>,
        transaction: Transaction,
        now: Instant,
        effect: impl Fn(Key) -> Option<InkEffect>,
        rules: &Map<Key, Transaction>,
        clips: &Map<Key, (bool, bool)>,
    ) -> Vec<Presented> {
        let instant = transaction.disables_animations || !self.mounted;
        self.mounted = true;
        self.end = None;
        let mut result = Vec::new();
        for e in self.entries.values_mut() {
            e.seen = false;
        }
        for g in targets {
            let g = g.into();
            let parent = g
                .parent
                .and_then(|p| self.entries.get(&p))
                .filter(|e| e.seen);
            let intent = rules
                .get(&g.key)
                .copied()
                .unwrap_or_else(|| parent.map_or(transaction, |e| e.transaction));
            let snap = instant || intent.disables_animations;
            let a = intent.animation;
            let (parent_target, parent_display, parent_clip) = parent
                .map_or((Bounds::default(), Bounds::default(), g.clip), |e| {
                    (e.target, e.displayed, e.presented_clip)
                });
            let axes = clips.get(&g.key).copied().unwrap_or(g.clip_axes);
            let b = g.layout;
            let local = [
                b.x - parent_target.x,
                b.y - parent_target.y,
                b.width,
                b.height,
            ];
            let effect = effect(g.key);
            let e = self.entries.entry(g.key).or_insert_with(|| Entry {
                parent: g.parent,
                local: Track::at(local),
                progress: Track::at([if effect.is_some() && !snap && a.is_some() {
                    0.
                } else {
                    1.
                }]),
                target: b,
                displayed: b,
                axes,
                presented_clip: g.clip,
                seen: false,
                effect,
                parent_display,
                parent_clip,
                transaction: intent,
            });
            e.local.set(local, now, a, snap || e.parent != g.parent);
            e.progress.set([1.], now, a, snap);
            e.parent = g.parent;
            e.seen = true;
            e.target = b;
            e.axes = axes;
            e.effect = effect;
            e.transaction = intent;
            e.parent_display = parent_display;
            e.parent_clip = parent_clip;
            e.place(now);
            result.push(e.output(g.key, now));
        }
        // Departures don't reserve slots or keep descendants alive. The host
        // already has their recording. Apply any movement of a surviving parent.
        let mut gone = Vec::new();
        for &key in &self.order {
            let e = &self.entries[&key];
            if !e.seen && e.effect.is_some() {
                gone.push(key);
            }
        }
        let mut carriers = rustc_hash::FxHashSet::default();
        let live_count = result.len();
        for key in gone {
            let parent = self.entries[&key]
                .parent
                .and_then(|p| self.exit_parent(p, now, transaction, &mut carriers));
            let intent = parent.map_or(transaction, |(_, _, t)| t);
            let e = self.entries.get_mut(&key).unwrap();
            e.progress.set(
                [0.],
                now,
                intent.animation,
                instant || intent.disables_animations,
            );
            if let Some((p, clip, _)) = parent {
                e.parent_display = p;
                e.parent_clip = clip;
            }
            e.place(now);
            if e.progress.sample(now).0[0] > 0. || e.progress.advance(now).is_some() {
                result.push(e.output(key, now));
            }
        }
        self.entries.retain(|key, e| {
            let active = e.seen || e.effect.is_some() && e.progress.advance(now).is_some();
            if active {
                for end in [e.local.advance(now), e.progress.advance(now)]
                    .into_iter()
                    .flatten()
                {
                    self.end = Some(self.end.map_or(end, |t| t.min(end)));
                }
            }
            active || carriers.contains(key)
        });
        if self.end.is_none() && !carriers.is_empty() {
            self.entries.retain(|_, e| e.seen);
        }
        // Keep exits next to their old siblings even when an interruption swaps
        // live and departing roles. Otherwise painter order flips at the reversal.
        if result.len() > live_count {
            let mut exits: Map<_, _> = result.drain(live_count..).map(|n| (n.key, n)).collect();
            let mut before = Map::<Option<Key>, Vec<Presented>>::default();
            let mut anchor = None;
            for key in self.order.iter().rev() {
                if let Some(exit) = exits.remove(key) {
                    before.entry(anchor).or_default().push(exit);
                } else if self.entries.get(key).is_some_and(|e| e.seen) {
                    anchor = Some(*key);
                }
            }
            let mut ordered =
                Vec::with_capacity(result.len() + before.values().map(Vec::len).sum::<usize>());
            for node in result {
                ordered.extend(before.remove(&Some(node.key)).into_iter().flatten().rev());
                ordered.push(node);
            }
            ordered.extend(before.remove(&None).into_iter().flatten().rev());
            result = ordered;
        }
        self.order.clear();
        self.order.extend(result.iter().map(|node| node.key));
        result
    }

    // A removed layout wrapper owns no live view. Keep just its placement
    // track while an exiting descendant still needs that coordinate space.
    fn exit_parent(
        &mut self,
        key: Key,
        now: Instant,
        transaction: Transaction,
        carriers: &mut rustc_hash::FxHashSet<Key>,
    ) -> Option<(Bounds, Bounds, Transaction)> {
        let e = self.entries.get(&key)?;
        if !e.seen && carriers.insert(key) {
            let parent = e
                .parent
                .and_then(|k| self.exit_parent(k, now, transaction, carriers));
            let e = self.entries.get_mut(&key).unwrap();
            e.transaction = transaction;
            if let Some((bounds, clip, intent)) = parent {
                e.parent_display = bounds;
                e.parent_clip = clip;
                e.transaction = intent;
            }
            e.place(now);
        }
        let e = &self.entries[&key];
        Some((e.displayed, e.presented_clip, e.transaction))
    }
}
fn moving_clip(parent: Bounds, mut child: Bounds, axes: (bool, bool)) -> Bounds {
    if axes == (false, false) {
        return parent;
    }
    if !axes.0 {
        child.x = parent.x;
        child.width = parent.width;
    }
    if !axes.1 {
        child.y = parent.y;
        child.height = parent.height;
    }
    parent.intersection(child)
}
impl Entry {
    fn place(&mut self, now: Instant) {
        let [mut x, mut y, w, h] = self.local.sample(now).0;
        if let Some(InkEffect::Move(edge)) = self.effect {
            let distance = 1. - self.progress.sample(now).0[0];
            match edge {
                Edge::Top => y -= distance * h,
                Edge::Bottom => y += distance * h,
                Edge::Left => x -= distance * w,
                Edge::Right => x += distance * w,
            }
        }
        self.displayed = Bounds::new(
            self.parent_display.x + x,
            self.parent_display.y + y,
            w.max(0.),
            h.max(0.),
        );
        self.presented_clip = moving_clip(self.parent_clip, self.displayed, self.axes);
    }
    fn output(&self, key: Key, now: Instant) -> Presented {
        Presented {
            key,
            parent: self.parent,
            bounds: self.displayed,
            clip: self.presented_clip,
            opacity: if self.effect == Some(InkEffect::Fade) {
                (self.progress.sample(now).0[0].clamp(0., 1.) * 255.).round() as u8
            } else {
                255
            },
            live: self.seen,
        }
    }
}
