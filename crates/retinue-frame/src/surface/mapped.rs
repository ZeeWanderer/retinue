//! One outstanding issue per mapped surface. A slot identifies an allocation
//! for its entire generation, not the last frame that happened to use it.
use super::{
    Drawn, Rejection, Target,
    repair::{Plan, RepairSurface, Revision},
};
use retinue_render::damage::Damage;

pub type Issue<S> = Plan<S, usize>;
pub type Finished<S> = Drawn<Revision<S>, usize>;

pub struct Mapped<S> {
    frames: RepairSurface<S>,
    slots: Vec<Option<Target<usize>>>,
    pending: Damage,
}

/// Buffer age certifies which accepted presentation the borrowed pixels match,
/// not which address or allocation the compositor will return next.
pub struct ByAge<S> {
    frames: RepairSurface<S>,
    recent: std::collections::VecDeque<Option<Target<()>>>,
    pending: Damage,
}
impl<S> Default for ByAge<S> {
    fn default() -> Self {
        Self {
            frames: RepairSurface::new(8),
            recent: Default::default(),
            pending: Damage::Full,
        }
    }
}
fn demand<S>(
    frames: &RepairSurface<S>,
    pending: &Damage,
    size: (u32, u32),
    scene: &S,
    changed: impl FnOnce(Option<&S>, &S) -> Damage,
) -> Option<Damage> {
    if *pending == Damage::Full || frames.accepted_size() != Some(size) {
        return Some(Damage::Full);
    }
    let d = pending.clone().union(changed(frames.accepted(), scene));
    (d != Damage::None).then_some(d)
}
impl<S> ByAge<S> {
    pub fn is_dirty(&self) -> bool {
        self.pending != Damage::None
    }
    pub fn invalidate(&mut self, d: Damage) {
        self.pending = std::mem::take(&mut self.pending).union(d);
    }
    pub fn resolve(
        &mut self,
        size: (u32, u32),
        scene: S,
        changed: impl FnOnce(Option<&S>, &S) -> Damage,
    ) -> Option<impl FnOnce(u8) -> Plan<S, ()> + '_> {
        let change = demand(&self.frames, &self.pending, size, &scene, changed)?;
        Some(move |age| {
            self.pending = Damage::None;
            let frame = self.frames.frame(scene, size, |_, _| change);
            let target = usize::from(age)
                .checked_sub(1)
                .and_then(|i| self.recent.get_mut(i))
                .and_then(Option::take)
                .unwrap_or_else(|| self.frames.target(()));
            self.frames.plan(target, frame)
        })
    }
    pub fn present<E>(
        &mut self,
        drawn: Drawn<Revision<S>, ()>,
        present: impl FnOnce(&Damage) -> Result<(), E>,
    ) -> Result<(), Rejection<E>> {
        let (target, result) = self.frames.submit(drawn, |_, _, d| present(d));
        if result.is_ok() {
            self.recent.push_front(Some(target));
            self.recent.truncate(8);
        } else {
            self.recent.clear();
            self.invalidate(Damage::Full);
        }
        result
    }
}

impl<S> Default for Mapped<S> {
    fn default() -> Self {
        Self {
            frames: RepairSurface::new(8),
            slots: Vec::new(),
            pending: Damage::Full,
        }
    }
}
impl<S> Mapped<S> {
    pub fn offer(
        &self,
        plan: &Issue<S>,
        source: super::Stamp,
        prove: impl FnOnce(&S, &S) -> Option<super::repair::output::Translation>,
    ) -> Option<super::repair::output::Offer> {
        (self.frames.accepted_stamp() == Some(source))
            .then(|| self.frames.offer(&plan.frame, prove))
            .flatten()
    }
    /// Proof for an existing, distinct source allocation in this generation.
    pub fn slot_stamp(&self, slot: usize) -> Option<super::Stamp> {
        self.slots.get(slot)?.as_ref()?.known()
    }
    pub fn reset(&mut self) {
        *self = Self::default();
    }
    pub fn is_dirty(&self) -> bool {
        self.pending != Damage::None
    }
    pub fn invalidate(&mut self, damage: Damage) {
        self.pending = std::mem::take(&mut self.pending).union(damage);
    }
    /// Resolve visible changes before asking the compositor for a mapping.
    /// Dropping the returned binder leaves both exposure and slot history intact.
    pub fn resolve(
        &mut self,
        size: (u32, u32),
        scene: S,
        changed: impl FnOnce(Option<&S>, &S) -> Damage,
    ) -> Option<impl FnOnce(usize) -> Issue<S> + '_> {
        let change = demand(&self.frames, &self.pending, size, &scene, changed)?;
        Some(move |slot: usize| {
            self.pending = Damage::None;
            let frame = self.frames.frame(scene, size, |_, _| change);
            if slot >= self.slots.len() {
                self.slots.resize_with(slot + 1, || None);
            }
            // Taking the proof invalidates this allocation even if the issue is dropped.
            let target = self.slots[slot]
                .take()
                .unwrap_or_else(|| self.frames.target(slot));
            self.frames.plan(target, frame)
        })
    }
    pub fn present<E>(
        &mut self,
        drawn: Finished<S>,
        present: impl FnOnce(&Damage) -> Result<(), E>,
    ) -> Result<(), Rejection<E>> {
        let (target, result) = self.frames.submit(drawn, |_, _, damage| present(damage));
        if result.is_ok() {
            let slot = target.backing;
            self.slots[slot] = Some(target);
        } else {
            self.retry();
        }
        result
    }
    /// The discarded issue consumed invalidations but never displayed them.
    pub fn retry(&mut self) {
        self.invalidate(Damage::Full);
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn by_age_repairs_only_from_successful_presents_and_never_trusts_an_unknown_age() {
        let mut owner = ByAge::<u32>::default();
        let size = (16, 1);
        let edit = |x| {
            Damage::rect(retinue_render::Rect {
                x,
                y: 0,
                width: 1,
                height: 1,
            })
        };
        let next = |owner: &mut ByAge<u32>, age, epoch| {
            owner
                .resolve(size, epoch, |old, new| {
                    if old == Some(new) {
                        Damage::None
                    } else {
                        edit(*new)
                    }
                })
                .unwrap()(age)
        };
        for (epoch, age, expected) in [(0, 0, 16), (1, 0, 16), (2, 2, 2), (3, 1, 1), (4, 0, 16)] {
            let plan = next(&mut owner, age, epoch);
            assert_eq!(plan.repair().area(), expected, "age {age}, update {epoch}");
            let done = plan
                .issue(|_, _, _| Ok::<_, ()>(()))
                .unwrap_or_else(|_| panic!("failed draw"));
            owner
                .present(done, |d| {
                    if epoch != 0 {
                        assert_eq!(d.regions(size).area(), 1);
                    }
                    Ok::<_, ()>(())
                })
                .unwrap();
        }
        let failed = next(&mut owner, 1, 5)
            .issue(|_, _, _| Ok::<_, ()>(()))
            .unwrap_or_else(|_| panic!("failed draw"));
        assert!(owner.present(failed, |_| Err(())).is_err());
        assert_eq!(next(&mut owner, 1, 6).repair().area(), 16);
    }
    use retinue_render::Rect;
    #[test]
    fn repair_rotating_allocations_without_replaying_the_whole_scene_diff_on_exposure() {
        let mut m = Mapped::default();
        let size = (8, 1);
        let mut pixels = [[99u8; 8]; 3];
        let mut picture = [0u8; 8];
        let mut accepted = None;
        for (n, slot) in [2, 0, 2, 1, 0, 1, 1, 2].into_iter().enumerate() {
            picture[n] += 1;
            let full = n == 0 || n == 5;
            if full {
                m.invalidate(Damage::Full);
            }
            let plan = m
                .resolve(size, picture, |prior, _| {
                    assert!(!full, "exposure already requires full repair");
                    assert_eq!(prior, accepted.as_ref());
                    Damage::rect(Rect {
                        x: n as u32,
                        y: 0,
                        width: 1,
                        height: 1,
                    })
                })
                .unwrap()(slot);
            let done = plan
                .issue(|scene, repair, target| {
                    for r in repair.rects() {
                        let range = r.x as usize..(r.x + r.width) as usize;
                        pixels[*target][range.clone()].copy_from_slice(&scene[range]);
                    }
                    Ok::<_, ()>(())
                })
                .ok()
                .unwrap();
            assert_eq!(pixels[slot], picture);
            m.present(done, |change| {
                assert_eq!(change.regions(size).area(), if full { 8 } else { 1 });
                accepted = Some(picture);
                Ok::<_, ()>(())
            })
            .unwrap();
        }
    }
    #[test]
    fn failed_target_or_reset_cannot_publish_and_edits_during_issue_survive() {
        let mut mapped = Mapped::default();
        let size = (20, 10);
        let small = Damage::rect(Rect {
            x: 2,
            y: 5,
            width: 3,
            height: 2,
        });
        let start =
            |m: &mut Mapped<()>, slot| m.resolve(size, (), |_, _| Damage::None).unwrap()(slot);
        let finish = |plan: Issue<()>| plan.issue(|_, _, _| Ok::<_, ()>(())).ok().unwrap();
        let first = start(&mut mapped, 0);
        assert_eq!(first.repair().area(), 200);
        mapped.invalidate(small.clone());
        mapped
            .present(finish(first), |d| {
                assert_eq!(*d, Damage::Full);
                Ok::<_, ()>(())
            })
            .unwrap();
        let other = start(&mut mapped, 1);
        assert_eq!(other.repair().area(), 200);
        mapped
            .present(finish(other), |d| {
                assert_eq!(d, &small);
                Ok::<_, ()>(())
            })
            .unwrap();
        mapped.invalidate(small);
        let abandoned = start(&mut mapped, 0);
        assert_eq!(abandoned.repair().area(), 6);
        assert_eq!(
            mapped.present(finish(abandoned), |_| Err(())),
            Err(Rejection::Host(()))
        );
        let retry = start(&mut mapped, 0);
        assert_eq!(retry.repair().area(), 200);
        mapped.reset();
        assert_eq!(
            mapped.present(finish(retry), |_| panic!("obsolete native commit")),
            Err::<(), _>(Rejection::<()>::Obsolete)
        );
        assert_eq!(start(&mut mapped, 0).repair().area(), 200);
    }
    #[test]
    fn unchanged_ink_needs_no_allocation_and_waiting_for_a_slot_cannot_consume_exposure() {
        let mut m = Mapped::default();
        let same = |_: Option<&()>, _: &()| Damage::None;
        let size = (20, 10);
        drop(m.resolve(size, (), same).expect("first frame"));
        assert!(m.is_dirty());
        let plan = m.resolve(size, (), same).unwrap()(0);
        let done = plan.issue(|_, _, _| Ok::<_, ()>(())).ok().unwrap();
        m.present(done, |_| Ok::<_, ()>(())).unwrap();
        assert!(m.resolve(size, (), same).is_none());
        let small = Damage::rect(Rect {
            x: 2,
            y: 3,
            width: 4,
            height: 5,
        });
        m.invalidate(small);
        drop(m.resolve(size, (), same).expect("exposed while busy"));
        assert_eq!(m.resolve(size, (), same).unwrap()(0).repair().area(), 20);
        assert_eq!(
            m.resolve((21, 10), (), same).unwrap()(1).repair().area(),
            210
        );
    }
}
