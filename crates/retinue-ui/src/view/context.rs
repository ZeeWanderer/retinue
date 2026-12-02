use std::{
    any::{Any, TypeId},
    collections::HashMap,
};

use crate::{
    environment::Environment,
    runtime::ViewId,
    state::{Mutation, State, Transaction, untracked},
    timeline::{Deadlines, FrameTime, TimelineSchedule},
    transition::{Animation, Interpolate, Tween},
};
use std::{cell::RefCell, rc::Rc, time::Duration};

#[derive(Hash, PartialEq, Eq)]
enum Slot {
    Named(&'static str),
    Property(TypeId, &'static str),
}

#[derive(Default)]
pub(crate) struct Owned(HashMap<(ViewId, Slot), Box<dyn Any>>);

pub struct ViewContext<'a> {
    pub(crate) id: ViewId,
    pub(crate) environment: &'a Environment,
    pub(crate) owned: &'a mut Owned,
    pub(crate) mutation: Option<Mutation>,
    pub(crate) time: FrameTime,
    pub(crate) deadlines: &'a mut Deadlines,
    pub(crate) frame_interval: Duration,
    pub(crate) motion_enabled: bool,
}

impl ViewContext<'_> {
    pub(crate) fn reborrow(&mut self) -> ViewContext<'_> {
        ViewContext {
            id: self.id,
            environment: self.environment,
            owned: self.owned,
            mutation: self.mutation,
            time: self.time,
            deadlines: self.deadlines,
            frame_interval: self.frame_interval,
            motion_enabled: self.motion_enabled,
        }
    }

    pub(crate) fn scoped<T>(
        &mut self,
        id: ViewId,
        body: impl FnOnce(&mut ViewContext<'_>) -> T,
    ) -> T {
        self.with_scope(id, self.environment, body)
    }

    pub(crate) fn with_scope<T>(
        &mut self,
        id: ViewId,
        environment: &Environment,
        body: impl FnOnce(&mut ViewContext<'_>) -> T,
    ) -> T {
        body(&mut ViewContext {
            id,
            environment,
            owned: self.owned,
            mutation: self.mutation,
            time: self.time,
            deadlines: self.deadlines,
            frame_interval: self.frame_interval,
            motion_enabled: self.motion_enabled,
        })
    }

    pub fn playback<P: crate::motion::MotionProgram>(
        &mut self,
        playback: &crate::motion::Playback<P>,
    ) -> P::Value {
        let enabled = self.motion_enabled
            && !self.environment.get::<crate::motion::ReduceMotion>()
            && !self.transaction().disables_animations;
        let (value, next) = playback.sample(self.time.instant, self.frame_interval, enabled);
        self.deadlines.motion |= next.is_some();
        self.deadlines.request(self.time.instant, next);
        value
    }

    pub fn properties<P: super::ViewProperties>(&mut self) -> P {
        P::resolve(self)
    }

    pub fn owned_property<P: 'static, T: Clone + 'static>(
        &mut self,
        name: &'static str,
        initialize: impl FnOnce() -> T,
    ) -> T {
        self.retain(Slot::Property(TypeId::of::<P>(), name), initialize)
    }

    /// Retained presentation value; model state already contains the final target.
    pub fn animated<T: Interpolate>(&mut self, name: &'static str, target: T) -> T {
        self.sample(name, target, None)
    }

    pub fn presented<T: crate::transition::Animatable>(
        &mut self,
        name: &'static str,
        mut target: T,
    ) -> T {
        target.set_animatable_data(self.animated(name, target.animatable_data()));
        target
    }

    pub fn animated_with<T: Interpolate>(
        &mut self,
        name: &'static str,
        target: T,
        animation: Animation,
    ) -> T {
        self.sample(name, target, Some(animation))
    }

    fn sample<T: Interpolate>(
        &mut self,
        name: &'static str,
        target: T,
        animation: Option<Animation>,
    ) -> T {
        let track = self.owned(name, || Rc::new(RefCell::new(Tween::new(target.clone()))));
        self.sample_track(&mut track.borrow_mut(), target, |inherited| {
            animation.or(inherited)
        })
    }

    pub(crate) fn sample_track<T: Interpolate>(
        &mut self,
        track: &mut Tween<T>,
        target: T,
        timing: impl FnOnce(Option<Animation>) -> Option<Animation>,
    ) -> T {
        let transaction = self.transaction();
        let reduced = !self.motion_enabled
            || self.environment.get::<crate::motion::ReduceMotion>()
            || transaction.disables_animations;
        if reduced {
            track.snap(target);
        } else if track.target() != &target {
            match timing(transaction.animation) {
                Some(animation) => track.set(target, self.time.instant, animation),
                None => track.snap(target),
            }
        }
        let value = track.value(self.time.instant);
        track.advance(self.time.instant);
        self.deadlines.motion |= track.moving();
        self.deadlines.request(
            self.time.instant,
            track.deadline(self.time.instant, self.frame_interval),
        );
        value
    }

    pub fn time(&mut self, schedule: impl TimelineSchedule) -> FrameTime {
        self.deadlines.wall_clock |= schedule.uses_wall_clock();
        self.deadlines
            .request(self.time.instant, schedule.next(self.time));
        self.time
    }

    pub fn id(&self) -> ViewId {
        self.id
    }

    pub fn environment(&self) -> &Environment {
        self.environment
    }

    pub fn mutation(&self) -> Option<Mutation> {
        self.mutation
    }

    /// The update transaction after inherited view modifiers. A clock tick by
    /// itself has no mutation and does not create a new animation.
    pub fn transaction(&self) -> Transaction {
        self.mutation.map_or_else(Transaction::default, |m| {
            self.environment.apply_transaction(m.transaction)
        })
    }

    /// Initialize once per retained view identity. Return a cheap model handle.
    pub fn owned<T: Clone + 'static>(
        &mut self,
        name: &'static str,
        initialize: impl FnOnce() -> T,
    ) -> T {
        self.retain(Slot::Named(name), initialize)
    }

    fn retain<T: Clone + 'static>(&mut self, slot: Slot, initialize: impl FnOnce() -> T) -> T {
        self.owned
            .0
            .entry((self.id, slot))
            .or_insert_with(|| Box::new(untracked(initialize)))
            .downcast_ref::<T>()
            .expect("a retained field changed type without changing view identity")
            .clone()
    }

    pub fn state<T: 'static>(
        &mut self,
        name: &'static str,
        initialize: impl FnOnce() -> T,
    ) -> State<T> {
        self.owned(name, || State::new(initialize()))
    }
}
