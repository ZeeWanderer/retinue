//! Logical changes are relative to accepted output; physical repair is relative
//! to the acquired backing. Only accepted region deltas survive in the journal.
use super::{Drawn, Frame, Rejection, Stamp, Surface, Target};
use retinue_render::damage::{Damage, Region};
use std::collections::VecDeque;
pub mod output;

#[derive(Clone)]
pub struct Revision<S> {
    scene: S,
    size: (u32, u32),
    base: Option<Stamp>,
    change: Damage,
}

struct Edge {
    from: Stamp,
    to: Stamp,
    change: Damage,
}

pub struct RepairSurface<S> {
    owner: Surface<Revision<S>>,
    edges: VecDeque<Edge>,
    limit: usize,
}

pub struct Plan<S, B> {
    pub(super) frame: Frame<Revision<S>>,
    target: Target<B>,
    repair: Region,
}

/// Platform/input changes accompanying pixels already on screen. The proof
/// applies only to the exact accepted base against which changes were derived.
pub struct Effects<S>(Frame<Revision<S>>);

impl<S> Frame<Revision<S>> {
    pub fn into_effects(self) -> Result<Effects<S>, Self> {
        if self.scene.base.is_some() && self.scene.change == Damage::None {
            Ok(Effects(self))
        } else {
            Err(self)
        }
    }
}

impl<S, B> Plan<S, B> {
    pub fn repair(&self) -> &Region {
        &self.repair
    }

    /// When the target is current the caller can finish this on the owner,
    /// without constructing a painter or occupying a worker.
    pub fn issue<E>(
        self,
        paint: impl FnOnce(&S, &Region, &mut B) -> Result<(), E>,
    ) -> Result<Drawn<Revision<S>, B>, (Target<B>, Rejection<E>)> {
        let Self {
            frame,
            target,
            repair,
        } = self;
        target.draw(frame, |revision, _, backing| {
            if repair.is_empty() {
                Ok(())
            } else {
                paint(&revision.scene, &repair, backing)
            }
        })
    }
}

impl<S> RepairSurface<S> {
    pub fn new(history_limit: usize) -> Self {
        Self {
            owner: Surface::default(),
            edges: VecDeque::new(),
            limit: history_limit,
        }
    }
    pub fn reset(&mut self) {
        self.owner.reset();
        self.edges.clear();
    }
    pub fn target<B>(&self, backing: B) -> Target<B> {
        self.owner.target(backing)
    }
    pub fn accepted(&self) -> Option<&S> {
        self.owner.accepted().map(|f| &f.scene().scene)
    }
    pub(super) fn accepted_size(&self) -> Option<(u32, u32)> {
        self.owner.accepted().map(|f| f.scene().size)
    }
    pub fn accepted_stamp(&self) -> Option<Stamp> {
        self.owner.accepted().map(Frame::stamp)
    }

    /// Compute an edit once, against the picture actually accepted. Resize
    /// invalidates the coordinate space even if the allocation has spare room.
    pub fn frame(
        &mut self,
        scene: S,
        size: (u32, u32),
        changes: impl FnOnce(&S, &S) -> Damage,
    ) -> Frame<Revision<S>> {
        let old = self.owner.accepted();
        let change = old
            .filter(|f| f.scene().size == size)
            .map_or(Damage::Full, |f| changes(&f.scene().scene, &scene));
        self.owner.frame(Revision {
            scene,
            size,
            base: old.map(Frame::stamp),
            change,
        })
    }
    fn since(&self, stamp: Option<Stamp>) -> Damage {
        let (Some(base), Some(head)) = (stamp, self.owner.accepted()) else {
            return Damage::Full;
        };
        if base == head.stamp() {
            return Damage::None;
        }
        if base.generation != head.stamp().generation || base.serial > head.stamp().serial {
            return Damage::Full;
        }
        let mut change = Damage::None;
        for edge in self.edges.iter().rev() {
            if edge.change == Damage::None
                && base.serial >= edge.from.serial
                && base.serial <= edge.to.serial
            {
                return change;
            }
            change = change.union(edge.change.clone());
            if base == edge.from || change == Damage::Full {
                return change;
            }
        }
        Damage::Full
    }
    fn presentation(&self, f: &Frame<Revision<S>>) -> Damage {
        let head = self.owner.accepted().map(Frame::stamp);
        if head == Some(f.stamp()) {
            return Damage::None;
        }
        let rev = f.scene();
        if rev.base == head {
            rev.change.clone()
        } else {
            self.since(rev.base).union(rev.change.clone())
        }
    }
    pub fn plan<B>(&self, target: Target<B>, frame: Frame<Revision<S>>) -> Plan<S, B> {
        let rev = frame.scene();
        let known = target.known();
        let damage = if known.is_none() {
            Damage::Full
        } else if known == Some(frame.stamp()) {
            Damage::None
        } else if known == rev.base {
            rev.change.clone()
        } else {
            self.since(known).union(self.presentation(&frame))
        };
        Plan {
            repair: damage.regions(rev.size),
            target,
            frame,
        }
    }
    /// The host sees current presentation damage, not repair accumulated for
    /// an aged backing. Rebase if another prepared frame was accepted first.
    pub fn submit<B, E>(
        &mut self,
        drawn: Drawn<Revision<S>, B>,
        present: impl FnOnce(&B, &S, &Damage) -> Result<(), E>,
    ) -> (Target<B>, Result<(), Rejection<E>>) {
        let before = self.owner.accepted().map(Frame::stamp);
        let to = drawn.frame.stamp();
        let change = self.presentation(&drawn.frame);
        let result = self
            .owner
            .submit(drawn, |buf, rev| present(buf, &rev.scene, &change));
        if result.1.is_ok() {
            self.record(before, to, change);
        }
        result
    }

    /// No dummy backing, raster work, or pixel attachment. A successful host
    /// callback is still required before the new interaction snapshot is visible.
    pub fn submit_effects<E>(
        &mut self,
        Effects(frame): Effects<S>,
        host: impl FnOnce(&S) -> Result<(), E>,
    ) -> Result<(), Rejection<E>> {
        let before = self.accepted_stamp();
        if before != frame.scene().base {
            return Err(Rejection::Obsolete);
        }
        let to = frame.stamp();
        self.owner.accept(frame, |revision| host(&revision.scene))?;
        self.record(before, to, Damage::None);
        Ok(())
    }

    fn record(&mut self, before: Option<Stamp>, to: Stamp, change: Damage) {
        if let Some(from) = before
            && from != to
            && self.limit != 0
        {
            if change == Damage::None
                && let Some(last) = self.edges.back_mut()
                && last.change == Damage::None
            {
                last.to = to;
            } else {
                if self.edges.len() == self.limit {
                    self.edges.pop_front();
                }
                self.edges.push_back(Edge { from, to, change });
            }
        }
    }
}

#[cfg(test)]
mod tests;
